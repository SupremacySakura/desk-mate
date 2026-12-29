//! Android AAudio low-latency PCM player wrapping `deskmate_mobile_engine::audio_ring_buffer`.
//!
//! Parity port of `apps/android-client/app/src/main/cpp/audio_player.{hpp,cpp}`:
//! - Prefers `AAUDIO_SHARING_MODE_EXCLUSIVE` + `AAUDIO_PERFORMANCE_MODE_LOW_LATENCY`
//!   + `AAUDIO_USAGE_GAME`, falling back automatically to `SHARED`.
//! - Targets a buffer size of `min(capacity, 2 * frames_per_burst)`.
//! - `data_callback` is strictly zero-allocation, lock-free, and panic-safe
//!   (uses `AudioRingConsumer::pop_or_silence` directly over the SPSC ring).

use std::cell::UnsafeCell;
use std::ffi::{c_void, CStr};
use std::panic::{catch_unwind, AssertUnwindSafe};
use std::ptr;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::Arc;

use deskmate_mobile_engine::audio_ring_buffer::{
    AudioPcmRingBuffer, AudioRingConsumer, AudioRingDiagnostics, AudioRingProducer,
};

use crate::sys::{
    self, aaudio_data_callback_result_t, aaudio_performance_mode_t, aaudio_result_t,
    aaudio_sharing_mode_t, AAudioStream, AAudioStreamBuilder, AAUDIO_CALLBACK_RESULT_CONTINUE,
    AAUDIO_CALLBACK_RESULT_STOP, AAUDIO_DIRECTION_OUTPUT, AAUDIO_FORMAT_PCM_I16, AAUDIO_OK,
    AAUDIO_PERFORMANCE_MODE_LOW_LATENCY, AAUDIO_PERFORMANCE_MODE_POWER_SAVING,
    AAUDIO_SHARING_MODE_EXCLUSIVE, AAUDIO_SHARING_MODE_SHARED, AAUDIO_USAGE_GAME,
    ANDROID_LOG_ERROR, ANDROID_LOG_INFO, ANDROID_LOG_WARN,
};

const LOG_TAG: &CStr = c"DeskMateAudio";
const REOPEN_COOLDOWN_NS: i64 = 250_000_000;

/// Telemetry snapshot returned by [`AudioPlayer::diagnostics`].
#[derive(Debug, Clone, PartialEq)]
pub struct AudioDiagnostics {
    pub ring: AudioRingDiagnostics,
    pub is_open: bool,
    pub is_exclusive: bool,
    pub is_low_latency: bool,
    pub frames_per_burst: i32,
    pub buffer_size_frames: i32,
    pub buffer_capacity_frames: i32,
    pub mode: String,
}

impl Default for AudioDiagnostics {
    fn default() -> Self {
        Self {
            ring: AudioRingDiagnostics::default(),
            is_open: false,
            is_exclusive: false,
            is_low_latency: false,
            frames_per_burst: 0,
            buffer_size_frames: 0,
            buffer_capacity_frames: 0,
            mode: "未启用".to_string(),
        }
    }
}

fn sharing_mode_label(mode: aaudio_sharing_mode_t) -> &'static str {
    if mode == AAUDIO_SHARING_MODE_EXCLUSIVE {
        "EXCLUSIVE"
    } else {
        "SHARED"
    }
}

fn perf_mode_label(mode: aaudio_performance_mode_t) -> &'static str {
    if mode == AAUDIO_PERFORMANCE_MODE_LOW_LATENCY {
        "FAST"
    } else if mode == AAUDIO_PERFORMANCE_MODE_POWER_SAVING {
        "PS"
    } else {
        "NORMAL"
    }
}

fn format_mode_label(
    is_open: bool,
    sharing: aaudio_sharing_mode_t,
    perf: aaudio_performance_mode_t,
    frames_per_burst: i32,
    buffer_size_frames: i32,
) -> String {
    if !is_open {
        return "未启用".to_string();
    }
    if frames_per_burst > 0 && buffer_size_frames > 0 {
        let bursts = ((buffer_size_frames + frames_per_burst / 2) / frames_per_burst).max(1);
        format!(
            "{} {} {}x{}f",
            sharing_mode_label(sharing),
            perf_mode_label(perf),
            bursts,
            frames_per_burst
        )
    } else {
        format!("{} {}", sharing_mode_label(sharing), perf_mode_label(perf))
    }
}

/// Pinned callback state passed to AAudio as `user_data`.
///
/// Ownership contract:
/// - `ring_ptr` owns the heap-allocated `AudioPcmRingBuffer` via `Box::into_raw`.
/// - `producer` and `consumer` are disjoint SPSC halves split from `*ring_ptr`.
/// - Neither `ring_ptr` nor the halves are ever aliased as `&mut AudioPcmRingBuffer`
///   while `CallbackContext` is alive.
/// - `Drop` drops `producer` and `consumer` strictly before reconstructing and
///   dropping the `Box<AudioPcmRingBuffer>`.
/// - `AudioPlayer::close` strictly calls `AAudioStream_requestStop` and
///   `AAudioStream_close` strictly before dropping `CallbackContext`.
struct CallbackContext {
    channels: u8,
    needs_reopen: Arc<AtomicBool>,
    producer: Option<AudioRingProducer<'static>>,
    consumer: UnsafeCell<Option<AudioRingConsumer<'static>>>,
    ring_ptr: *mut AudioPcmRingBuffer,
}

// SAFETY: `CallbackContext` is only shared with the AAudio callback thread via
// the single-consumer `consumer` handle (inside `UnsafeCell`, accessed only by
// the sole AAudio callback thread) and atomic `needs_reopen`; the control thread
// exclusively accesses `producer`. The context is dropped only after
// `AAudioStream_close` returns.
unsafe impl Send for CallbackContext {}
unsafe impl Sync for CallbackContext {}

impl CallbackContext {
    fn new(
        ring: Box<AudioPcmRingBuffer>,
        channels: u8,
        needs_reopen: Arc<AtomicBool>,
    ) -> *mut Self {
        let ring_ptr = Box::into_raw(ring);
        // SAFETY: `ring_ptr` is uniquely owned here and kept at a stable heap
        // address until `Drop` runs after both halves are dropped and AAudio
        // has fully closed the stream.
        let (producer, consumer) = unsafe {
            let (p, c) = (*ring_ptr).split();
            (
                std::mem::transmute::<AudioRingProducer<'_>, AudioRingProducer<'static>>(p),
                std::mem::transmute::<AudioRingConsumer<'_>, AudioRingConsumer<'static>>(c),
            )
        };
        Box::into_raw(Box::new(Self {
            channels,
            needs_reopen,
            producer: Some(producer),
            consumer: UnsafeCell::new(Some(consumer)),
            ring_ptr,
        }))
    }

    fn take_ring(&mut self) -> Box<AudioPcmRingBuffer> {
        // Drop both split handles before reclaiming unique ownership of `ring_ptr`.
        self.producer.take();
        self.consumer.get_mut().take();
        let ptr = self.ring_ptr;
        self.ring_ptr = ptr::null_mut();
        // SAFETY: Both borrows (`producer`, `consumer`) have been dropped, and
        // `ptr` came from `Box::into_raw` in `new`.
        unsafe { Box::from_raw(ptr) }
    }
}

impl Drop for CallbackContext {
    fn drop(&mut self) {
        self.producer.take();
        self.consumer.get_mut().take();
        if !self.ring_ptr.is_null() {
            // SAFETY: Both borrows have been dropped, and `ring_ptr` came from `Box::into_raw`.
            unsafe {
                drop(Box::from_raw(self.ring_ptr));
            }
            self.ring_ptr = ptr::null_mut();
        }
    }
}

struct ActiveStream {
    stream: *mut AAudioStream,
    ctx: *mut CallbackContext,
}

// SAFETY: `ActiveStream` is owned exclusively by `AudioPlayer` and closed before dropping.
unsafe impl Send for ActiveStream {}

/// Real-time AAudio output player backed by a lock-free adaptive SPSC PCM ring buffer.
pub struct AudioPlayer {
    active: Option<ActiveStream>,
    idle_ring: Option<Box<AudioPcmRingBuffer>>,
    sample_rate_hz: u32,
    channels: u8,
    is_lan: bool,
    actual_exclusive: bool,
    actual_low_latency: bool,
    frames_per_burst: i32,
    buffer_size_frames: i32,
    buffer_capacity_frames: i32,
    actual_mode: String,
    needs_reopen: Arc<AtomicBool>,
    last_reopen_attempt_ns: i64,
}

impl Default for AudioPlayer {
    fn default() -> Self {
        Self::new()
    }
}

impl Drop for AudioPlayer {
    fn drop(&mut self) {
        self.close();
    }
}

impl AudioPlayer {
    #[must_use]
    pub fn new() -> Self {
        Self {
            active: None,
            idle_ring: Some(Box::new(AudioPcmRingBuffer::default())),
            sample_rate_hz: 0,
            channels: 0,
            is_lan: false,
            actual_exclusive: false,
            actual_low_latency: false,
            frames_per_burst: 0,
            buffer_size_frames: 0,
            buffer_capacity_frames: 0,
            actual_mode: "未启用".to_string(),
            needs_reopen: Arc::new(AtomicBool::new(false)),
            last_reopen_attempt_ns: 0,
        }
    }

    #[must_use]
    pub fn is_open(&self) -> bool {
        self.active.is_some()
    }

    #[must_use]
    pub fn needs_reopen(&self) -> bool {
        self.needs_reopen.load(Ordering::Acquire)
    }

    #[must_use]
    pub fn sample_rate_hz(&self) -> u32 {
        self.sample_rate_hz
    }

    #[must_use]
    pub fn channels(&self) -> u8 {
        self.channels
    }

    pub fn set_transport_mode(&mut self, is_lan: bool) {
        self.is_lan = is_lan;
        if let Some(active) = &self.active {
            // SAFETY: `active.ctx` is live while `active` exists; only `producer` is touched here.
            if let Some(producer) = unsafe { &(*active.ctx).producer } {
                producer.set_transport_mode(is_lan);
            }
        } else if let Some(ring) = &self.idle_ring {
            ring.set_transport_mode(is_lan);
        }
    }

    pub fn open(&mut self, sample_rate_hz: u32, channels: u8) -> bool {
        let is_reopen = self.needs_reopen()
            && self.sample_rate_hz == sample_rate_hz
            && self.channels == channels;
        self.open_inner(sample_rate_hz, channels, is_reopen)
    }

    fn open_inner(&mut self, sample_rate_hz: u32, channels: u8, is_reopen: bool) -> bool {
        if sample_rate_hz == 0 || channels == 0 {
            return false;
        }
        if self.active.is_some()
            && self.sample_rate_hz == sample_rate_hz
            && self.channels == channels
            && !self.needs_reopen()
        {
            return true;
        }
        if is_reopen {
            let now_ns = sys::monotonic_now_ns();
            if self.last_reopen_attempt_ns != 0
                && now_ns.saturating_sub(self.last_reopen_attempt_ns) < REOPEN_COOLDOWN_NS
            {
                return false;
            }
            self.last_reopen_attempt_ns = now_ns.max(1);
        }
        self.close_inner(!is_reopen);
        if is_reopen {
            self.sample_rate_hz = sample_rate_hz;
            self.channels = channels;
            self.needs_reopen.store(true, Ordering::Release);
        }

        let mut ring = self
            .idle_ring
            .take()
            .unwrap_or_else(|| Box::new(AudioPcmRingBuffer::default()));
        ring.set_transport_mode(self.is_lan);
        ring.configure_format(sample_rate_hz, channels);

        let ctx = CallbackContext::new(ring, channels, Arc::clone(&self.needs_reopen));
        let user_data = ctx.cast::<c_void>();

        // Try EXCLUSIVE + LOW_LATENCY + USAGE_GAME first, then fall back to SHARED.
        let mut stream: *mut AAudioStream = ptr::null_mut();
        let mut res = unsafe {
            try_open_stream(
                sample_rate_hz,
                channels,
                AAUDIO_SHARING_MODE_EXCLUSIVE,
                user_data,
                &mut stream,
            )
        };
        if res != AAUDIO_OK || stream.is_null() {
            sys::android_log(
                ANDROID_LOG_WARN,
                LOG_TAG,
                "AAudio EXCLUSIVE open failed; falling back to SHARED",
            );
            stream = ptr::null_mut();
            res = unsafe {
                try_open_stream(
                    sample_rate_hz,
                    channels,
                    AAUDIO_SHARING_MODE_SHARED,
                    user_data,
                    &mut stream,
                )
            };
        }
        if res != AAUDIO_OK || stream.is_null() {
            sys::android_log(
                ANDROID_LOG_ERROR,
                LOG_TAG,
                &format!(
                    "AAudioStreamBuilder_openStream failed: {}",
                    sys::aaudio_result_text(res)
                ),
            );
            // SAFETY: Stream was never opened; reclaim raw context uniquely.
            let mut ctx_box = unsafe { Box::from_raw(ctx) };
            self.idle_ring = Some(ctx_box.take_ring());
            return false;
        }

        // Target 2 * frames_per_burst capped to buffer capacity.
        let frames_per_burst = unsafe { sys::AAudioStream_getFramesPerBurst(stream) };
        let capacity = unsafe { sys::AAudioStream_getBufferCapacityInFrames(stream) };
        if frames_per_burst > 0 && capacity > 0 {
            let target = capacity.min(frames_per_burst.saturating_mul(2));
            let buf_res = unsafe { sys::AAudioStream_setBufferSizeInFrames(stream, target) };
            if buf_res < 0 {
                sys::android_log(
                    ANDROID_LOG_WARN,
                    LOG_TAG,
                    &format!(
                        "AAudioStream_setBufferSizeInFrames({target}) failed: {}",
                        sys::aaudio_result_text(buf_res)
                    ),
                );
            }
        }

        self.needs_reopen.store(false, Ordering::Release);
        self.sample_rate_hz = sample_rate_hz;
        self.channels = channels;

        let start_res = unsafe { sys::AAudioStream_requestStart(stream) };
        if start_res != AAUDIO_OK {
            sys::android_log(
                ANDROID_LOG_ERROR,
                LOG_TAG,
                &format!(
                    "AAudioStream_requestStart failed: {}",
                    sys::aaudio_result_text(start_res)
                ),
            );
            unsafe {
                let _ = sys::AAudioStream_close(stream);
            }
            if is_reopen {
                self.needs_reopen.store(true, Ordering::Release);
            } else {
                self.sample_rate_hz = 0;
                self.channels = 0;
            }
            // SAFETY: `AAudioStream_close` has completed; reclaim raw context uniquely.
            let mut ctx_box = unsafe { Box::from_raw(ctx) };
            self.idle_ring = Some(ctx_box.take_ring());
            return false;
        }

        self.last_reopen_attempt_ns = 0;
        let actual_sharing = unsafe { sys::AAudioStream_getSharingMode(stream) };
        let actual_perf = unsafe { sys::AAudioStream_getPerformanceMode(stream) };
        self.actual_exclusive = actual_sharing == AAUDIO_SHARING_MODE_EXCLUSIVE;
        self.actual_low_latency = actual_perf == AAUDIO_PERFORMANCE_MODE_LOW_LATENCY;
        self.frames_per_burst = unsafe { sys::AAudioStream_getFramesPerBurst(stream) };
        self.buffer_size_frames = unsafe { sys::AAudioStream_getBufferSizeInFrames(stream) };
        self.buffer_capacity_frames =
            unsafe { sys::AAudioStream_getBufferCapacityInFrames(stream) };
        self.actual_mode = format_mode_label(
            true,
            actual_sharing,
            actual_perf,
            self.frames_per_burst,
            self.buffer_size_frames,
        );
        self.active = Some(ActiveStream { stream, ctx });

        sys::android_log(
            ANDROID_LOG_INFO,
            LOG_TAG,
            &format!(
                "AAudio stream started {}Hz {}ch mode={} burst={} buf={} cap={} lan={}",
                self.sample_rate_hz,
                self.channels,
                self.actual_mode,
                self.frames_per_burst,
                self.buffer_size_frames,
                self.buffer_capacity_frames,
                i32::from(self.is_lan),
            ),
        );
        true
    }

    pub fn push(&mut self, pcm_data: &[u8]) {
        if pcm_data.is_empty() {
            return;
        }
        if self.needs_reopen() && self.sample_rate_hz > 0 && self.channels > 0 {
            let sr = self.sample_rate_hz;
            let ch = self.channels;
            let _ = self.open_inner(sr, ch, true);
        }
        if let Some(active) = &self.active {
            // SAFETY: `active.ctx` is live while `active` exists; only `producer` is touched here.
            if let Some(producer) = unsafe { &(*active.ctx).producer } {
                let _ = producer.push(pcm_data);
            }
        }
    }

    pub fn reset_buffer(&mut self) {
        if let Some(active) = &self.active {
            // SAFETY: `active.ctx` is live while `active` exists; only `producer` is touched here.
            if let Some(producer) = unsafe { &(*active.ctx).producer } {
                producer.request_reset();
            }
        } else if let Some(ring) = &mut self.idle_ring {
            ring.reset();
        }
    }

    pub fn close(&mut self) {
        self.close_inner(true);
    }

    fn close_inner(&mut self, clear_desired_format: bool) {
        if let Some(active) = self.active.take() {
            // Stop and close the AAudio stream strictly BEFORE touching or dropping
            // `CallbackContext` so no callback can ever race with teardown.
            // SAFETY: `active.stream` is a live `AAudioStream*` returned by `openStream`.
            unsafe {
                let _ = sys::AAudioStream_requestStop(active.stream);
                let _ = sys::AAudioStream_close(active.stream);
            }
            // SAFETY: AAudio stream is closed, so we regain unique ownership of `active.ctx`.
            let mut ctx_box = unsafe { Box::from_raw(active.ctx) };
            let mut ring = ctx_box.take_ring();
            ring.reset();
            self.idle_ring = Some(ring);
        } else if let Some(ring) = &mut self.idle_ring {
            ring.reset();
        }
        if clear_desired_format {
            self.sample_rate_hz = 0;
            self.channels = 0;
            self.needs_reopen.store(false, Ordering::Release);
            self.last_reopen_attempt_ns = 0;
        }
        self.actual_exclusive = false;
        self.actual_low_latency = false;
        self.frames_per_burst = 0;
        self.buffer_size_frames = 0;
        self.buffer_capacity_frames = 0;
        self.actual_mode = "未启用".to_string();
    }

    #[must_use]
    pub fn diagnostics(&self) -> AudioDiagnostics {
        let ring = if let Some(active) = &self.active {
            // SAFETY: `active.ctx` is live while `active` exists; only `producer` is touched here.
            unsafe { &(*active.ctx).producer }
                .as_ref()
                .map(AudioRingProducer::diagnostics)
                .unwrap_or_default()
        } else {
            self.idle_ring
                .as_ref()
                .map(|r| r.diagnostics())
                .unwrap_or_default()
        };
        if self.active.is_some() {
            AudioDiagnostics {
                ring,
                is_open: true,
                is_exclusive: self.actual_exclusive,
                is_low_latency: self.actual_low_latency,
                frames_per_burst: self.frames_per_burst,
                buffer_size_frames: self.buffer_size_frames,
                buffer_capacity_frames: self.buffer_capacity_frames,
                mode: self.actual_mode.clone(),
            }
        } else {
            AudioDiagnostics {
                ring,
                ..AudioDiagnostics::default()
            }
        }
    }
}

unsafe fn try_open_stream(
    sample_rate_hz: u32,
    channels: u8,
    sharing_mode: aaudio_sharing_mode_t,
    user_data: *mut c_void,
    out_stream: *mut *mut AAudioStream,
) -> aaudio_result_t {
    let mut builder: *mut AAudioStreamBuilder = ptr::null_mut();
    let res = sys::AAudio_createStreamBuilder(&mut builder);
    if res != AAUDIO_OK || builder.is_null() {
        return res;
    }
    sys::AAudioStreamBuilder_setDirection(builder, AAUDIO_DIRECTION_OUTPUT);
    sys::AAudioStreamBuilder_setSampleRate(builder, sample_rate_hz as i32);
    sys::AAudioStreamBuilder_setChannelCount(builder, i32::from(channels));
    sys::AAudioStreamBuilder_setFormat(builder, AAUDIO_FORMAT_PCM_I16);
    sys::AAudioStreamBuilder_setSharingMode(builder, sharing_mode);
    sys::AAudioStreamBuilder_setPerformanceMode(builder, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
    sys::aaudio_stream_builder_set_usage(builder, AAUDIO_USAGE_GAME);
    sys::AAudioStreamBuilder_setDataCallback(builder, Some(data_callback), user_data);
    sys::AAudioStreamBuilder_setErrorCallback(builder, Some(error_callback), user_data);

    let open_res = sys::AAudioStreamBuilder_openStream(builder, out_stream);
    let _ = sys::AAudioStreamBuilder_delete(builder);
    open_res
}

/// Real-time AAudio data callback.
///
/// Hard real-time guarantees:
/// - ZERO heap allocation.
/// - ZERO locks / blocking syscalls.
/// - ZERO panics crossing the FFI boundary.
unsafe extern "C" fn data_callback(
    _stream: *mut AAudioStream,
    user_data: *mut c_void,
    audio_data: *mut c_void,
    num_frames: i32,
) -> aaudio_data_callback_result_t {
    let result = catch_unwind(AssertUnwindSafe(|| {
        if audio_data.is_null() || num_frames <= 0 {
            return AAUDIO_CALLBACK_RESULT_CONTINUE;
        }
        if user_data.is_null() {
            return AAUDIO_CALLBACK_RESULT_STOP;
        }
        // SAFETY: `user_data` points to a live `CallbackContext` for the entire
        // duration the stream is open; shared reference avoids aliasing UB while
        // `data_callback` has exclusive access to `*ctx.consumer.get()`.
        let ctx = &*user_data.cast::<CallbackContext>();
        if ctx.channels == 0 {
            return AAUDIO_CALLBACK_RESULT_STOP;
        }
        let Some(byte_count) = (num_frames as usize)
            .checked_mul(usize::from(ctx.channels))
            .and_then(|n| n.checked_mul(std::mem::size_of::<i16>()))
        else {
            return AAUDIO_CALLBACK_RESULT_STOP;
        };
        let Some(consumer) = (*ctx.consumer.get()).as_mut() else {
            return AAUDIO_CALLBACK_RESULT_STOP;
        };
        let out = std::slice::from_raw_parts_mut(audio_data.cast::<u8>(), byte_count);
        let _ = consumer.pop_or_silence(out);
        AAUDIO_CALLBACK_RESULT_CONTINUE
    }));
    result.unwrap_or(AAUDIO_CALLBACK_RESULT_STOP)
}

unsafe extern "C" fn error_callback(
    _stream: *mut AAudioStream,
    user_data: *mut c_void,
    error: aaudio_result_t,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        sys::android_log(ANDROID_LOG_WARN, LOG_TAG, sys::aaudio_result_text(error));
        if !user_data.is_null() {
            // SAFETY: `user_data` points to a live `CallbackContext` until after `close()`.
            let ctx = &*user_data.cast::<CallbackContext>();
            ctx.needs_reopen.store(true, Ordering::Release);
        }
    }));
}
