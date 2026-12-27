//! Low-latency HarmonyOS `OHAudio` PCM renderer backed by `AudioPcmRingBuffer`.
//!
//! Mirror of `apps/harmonyos-client/entry/src/main/cpp/audio_player.{hpp,cpp}`.
//!
//! Real-time safety contract:
//! - Inside `on_write_data`, `on_interrupt_event`, and `on_error`:
//!   - zero heap allocations,
//!   - zero mutex/lock acquisitions,
//!   - wrapped in `std::panic::catch_unwind` so panics never unwind across FFI.

use std::ffi::c_void;
use std::panic::{catch_unwind, AssertUnwindSafe};
use std::ptr;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::Arc;

use deskmate_mobile_engine::audio_ring_buffer::{
    AudioPcmRingBuffer, AudioRingConsumer, AudioRingDiagnostics, AudioRingProducer,
};

use crate::sys::{
    self, hilog_error, hilog_info, hilog_warn, AUDIOSTREAM_ENCODING_TYPE_RAW,
    AUDIOSTREAM_INTERRUPT_HINT_PAUSE, AUDIOSTREAM_INTERRUPT_HINT_RESUME,
    AUDIOSTREAM_INTERRUPT_HINT_STOP, AUDIOSTREAM_LATENCY_MODE_FAST,
    AUDIOSTREAM_LATENCY_MODE_NORMAL, AUDIOSTREAM_SAMPLE_S16LE, AUDIOSTREAM_SUCCESS,
    AUDIOSTREAM_TYPE_RENDERER, AUDIOSTREAM_USAGE_GAME, LOG_DOMAIN_DESKMATE,
};

const LOG_TAG: &str = "DeskMateAudio";

/// Diagnostic snapshot exposed to upper layers / N-API.
#[derive(Debug, Clone, PartialEq)]
pub struct AudioDiagnostics {
    pub ring: AudioRingDiagnostics,
    pub is_open: bool,
    pub latency_mode_fast: bool,
    pub callback_frames: i32,
    pub mode: String,
}

impl Default for AudioDiagnostics {
    fn default() -> Self {
        Self {
            ring: AudioRingDiagnostics::default(),
            is_open: false,
            latency_mode_fast: false,
            callback_frames: 0,
            mode: "未启用".to_string(),
        }
    }
}

fn format_mode_label(is_open: bool, latency_mode_fast: bool, callback_frames: i32) -> String {
    if !is_open {
        return "未启用".to_string();
    }
    let mode = if latency_mode_fast { "FAST" } else { "NORMAL" };
    if callback_frames > 0 {
        format!("{mode} {callback_frames}f")
    } else {
        mode.to_string()
    }
}

/// Callback-owned context freed strictly after `OH_AudioRenderer_Stop` + `Release`.
struct RendererCallbackCtx {
    consumer: AudioRingConsumer<'static>,
    needs_restart: Arc<AtomicBool>,
    reset_requested: Arc<AtomicBool>,
}

struct ActiveRenderer {
    renderer: *mut sys::OH_AudioRenderer,
    producer: Option<AudioRingProducer<'static>>,
    ctx_ptr: *mut RendererCallbackCtx,
    ring_ptr: *mut AudioPcmRingBuffer,
    last_ring_diag: AudioRingDiagnostics,
}

impl ActiveRenderer {
    fn teardown(&mut self) {
        if !self.renderer.is_null() {
            // SAFETY: `self.renderer` was returned by `OH_AudioStreamBuilder_GenerateRenderer`
            // and stopping + releasing guarantees no further callback invocations.
            unsafe {
                let _ = sys::OH_AudioRenderer_Stop(self.renderer);
                let _ = sys::OH_AudioRenderer_Release(self.renderer);
            }
            self.renderer = ptr::null_mut();
        }
        // Snapshot ring stats before releasing producer/consumer.
        if let Some(producer) = self.producer.take() {
            self.last_ring_diag = producer.diagnostics();
        }
        if !self.ctx_ptr.is_null() {
            // SAFETY: callbacks have stopped, so exclusive ownership returns here.
            unsafe {
                drop(Box::from_raw(self.ctx_ptr));
            }
            self.ctx_ptr = ptr::null_mut();
        }
        if !self.ring_ptr.is_null() {
            // SAFETY: both `producer` and `consumer` (inside `ctx_ptr`) have been dropped.
            unsafe {
                drop(Box::from_raw(self.ring_ptr));
            }
            self.ring_ptr = ptr::null_mut();
        }
    }
}

impl Drop for ActiveRenderer {
    fn drop(&mut self) {
        self.teardown();
    }
}

// SAFETY: `ActiveRenderer` owns the renderer handle and ring storage; `OHAudio` guarantees
// callback access only touches `RendererCallbackCtx` (consumer + atomics) while running.
unsafe impl Send for ActiveRenderer {}

/// Low-latency PCM audio player wrapping `OH_AudioRenderer`.
pub struct AudioPlayer {
    active: Option<ActiveRenderer>,
    sample_rate_hz: u32,
    channels: u8,
    is_lan: bool,
    latency_mode_fast: bool,
    callback_frames: i32,
    needs_restart: Arc<AtomicBool>,
    reset_requested: Arc<AtomicBool>,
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
            sample_rate_hz: 0,
            channels: 0,
            is_lan: false,
            latency_mode_fast: false,
            callback_frames: 0,
            needs_restart: Arc::new(AtomicBool::new(false)),
            reset_requested: Arc::new(AtomicBool::new(false)),
        }
    }

    pub fn set_transport_mode(&mut self, is_lan: bool) {
        self.is_lan = is_lan;
        if let Some(active) = self.active.as_ref() {
            if let Some(producer) = active.producer.as_ref() {
                producer.set_transport_mode(is_lan);
            }
        }
    }

    pub fn open(&mut self, sample_rate_hz: u32, channels: u8) -> bool {
        if sample_rate_hz == 0 || channels == 0 {
            return false;
        }
        if self.active.is_some()
            && self.sample_rate_hz == sample_rate_hz
            && self.channels == channels
            && !self.needs_restart.load(Ordering::Acquire)
        {
            return true;
        }
        self.close();

        let mut builder: *mut sys::OH_AudioStreamBuilder = ptr::null_mut();
        // SAFETY: valid out pointer passed to `OH_AudioStreamBuilder_Create`.
        let create_res =
            unsafe { sys::OH_AudioStreamBuilder_Create(&mut builder, AUDIOSTREAM_TYPE_RENDERER) };
        if create_res != AUDIOSTREAM_SUCCESS || builder.is_null() {
            hilog_error(
                LOG_DOMAIN_DESKMATE,
                LOG_TAG,
                &format!("OH_AudioStreamBuilder_Create failed: {create_res}"),
            );
            return false;
        }

        let requested_frame_size = (sample_rate_hz / 200).max(64) as i32;
        // SAFETY: `builder` is valid until `OH_AudioStreamBuilder_Destroy` below.
        unsafe {
            let _ = sys::OH_AudioStreamBuilder_SetSamplingRate(builder, sample_rate_hz as i32);
            let _ = sys::OH_AudioStreamBuilder_SetChannelCount(builder, i32::from(channels));
            let _ = sys::OH_AudioStreamBuilder_SetSampleFormat(builder, AUDIOSTREAM_SAMPLE_S16LE);
            let _ =
                sys::OH_AudioStreamBuilder_SetEncodingType(builder, AUDIOSTREAM_ENCODING_TYPE_RAW);
            let _ = sys::OH_AudioStreamBuilder_SetRendererInfo(builder, AUDIOSTREAM_USAGE_GAME);
            let _ =
                sys::OH_AudioStreamBuilder_SetLatencyMode(builder, AUDIOSTREAM_LATENCY_MODE_FAST);
            let frame_size_res =
                sys::OH_AudioStreamBuilder_SetFrameSizeInCallback(builder, requested_frame_size);
            if frame_size_res != AUDIOSTREAM_SUCCESS {
                hilog_warn(
                    LOG_DOMAIN_DESKMATE,
                    LOG_TAG,
                    &format!(
                        "OH_AudioStreamBuilder_SetFrameSizeInCallback({requested_frame_size}) returned {frame_size_res}"
                    ),
                );
            }
        }

        let mut ring = AudioPcmRingBuffer::default();
        ring.set_transport_mode(self.is_lan);
        ring.configure_format(sample_rate_hz, channels);
        let ring_ptr = Box::into_raw(Box::new(ring));
        // SAFETY: `ring_ptr` lives strictly longer than both `producer` and `consumer`
        // (guaranteed by `ActiveRenderer::teardown`).
        let (producer, consumer): (AudioRingProducer<'static>, AudioRingConsumer<'static>) =
            unsafe { (*ring_ptr).split() };

        self.needs_restart.store(false, Ordering::Release);
        self.reset_requested.store(false, Ordering::Release);

        let ctx_ptr = Box::into_raw(Box::new(RendererCallbackCtx {
            consumer,
            needs_restart: Arc::clone(&self.needs_restart),
            reset_requested: Arc::clone(&self.reset_requested),
        }));

        let callbacks = sys::OH_AudioRenderer_Callbacks {
            OH_AudioRenderer_OnWriteData: Some(Self::on_write_data),
            OH_AudioRenderer_OnStreamEvent: None,
            OH_AudioRenderer_OnInterruptEvent: Some(Self::on_interrupt_event),
            OH_AudioRenderer_OnError: Some(Self::on_error),
        };

        let mut renderer: *mut sys::OH_AudioRenderer = ptr::null_mut();
        // SAFETY: `builder` and `ctx_ptr` are valid; builder is destroyed immediately after generate.
        let gen_res = unsafe {
            let _ = sys::OH_AudioStreamBuilder_SetRendererCallback(
                builder,
                callbacks,
                ctx_ptr.cast::<c_void>(),
            );
            let res = sys::OH_AudioStreamBuilder_GenerateRenderer(builder, &mut renderer);
            let _ = sys::OH_AudioStreamBuilder_Destroy(builder);
            res
        };
        if gen_res != AUDIOSTREAM_SUCCESS || renderer.is_null() {
            hilog_error(
                LOG_DOMAIN_DESKMATE,
                LOG_TAG,
                &format!("OH_AudioStreamBuilder_GenerateRenderer failed: {gen_res}"),
            );
            {
                let _producer = producer;
            }
            // SAFETY: renderer creation failed, so no callback holds `ctx_ptr`.
            unsafe {
                drop(Box::from_raw(ctx_ptr));
                drop(Box::from_raw(ring_ptr));
            }
            return false;
        }

        let mut actual_mode = AUDIOSTREAM_LATENCY_MODE_NORMAL;
        let mut actual_frame_size = 0i32;
        // SAFETY: `renderer` is valid.
        let (mode_res, fs_res) = unsafe {
            (
                sys::OH_AudioRenderer_GetLatencyMode(renderer, &mut actual_mode),
                sys::OH_AudioRenderer_GetFrameSizeInCallback(renderer, &mut actual_frame_size),
            )
        };
        let is_fast =
            mode_res == AUDIOSTREAM_SUCCESS && actual_mode == AUDIOSTREAM_LATENCY_MODE_FAST;
        if fs_res != AUDIOSTREAM_SUCCESS {
            actual_frame_size = 0;
        }

        // SAFETY: `renderer` is valid and callback context is already live.
        let start_res = unsafe { sys::OH_AudioRenderer_Start(renderer) };
        if start_res != AUDIOSTREAM_SUCCESS {
            hilog_error(
                LOG_DOMAIN_DESKMATE,
                LOG_TAG,
                &format!("OH_AudioRenderer_Start failed: {start_res}"),
            );
            unsafe {
                let _ = sys::OH_AudioRenderer_Release(renderer);
            }
            {
                let _producer = producer;
            }
            unsafe {
                drop(Box::from_raw(ctx_ptr));
                drop(Box::from_raw(ring_ptr));
            }
            return false;
        }

        let last_ring_diag = producer.diagnostics();
        self.active = Some(ActiveRenderer {
            renderer,
            producer: Some(producer),
            ctx_ptr,
            ring_ptr,
            last_ring_diag,
        });
        self.sample_rate_hz = sample_rate_hz;
        self.channels = channels;
        self.latency_mode_fast = is_fast;
        self.callback_frames = actual_frame_size;

        hilog_info(
            LOG_DOMAIN_DESKMATE,
            LOG_TAG,
            &format!(
                "OHAudio renderer started {sample_rate_hz}Hz {channels}ch mode={} callbackFrames={actual_frame_size} lan={}",
                if is_fast { "FAST" } else { "NORMAL" },
                u8::from(self.is_lan),
            ),
        );
        true
    }

    pub fn push(&mut self, pcm_data: &[u8]) {
        if pcm_data.is_empty() {
            return;
        }
        if self.needs_restart.load(Ordering::Acquire)
            && self.sample_rate_hz > 0
            && self.channels > 0
        {
            let _ = self.open(self.sample_rate_hz, self.channels);
        }
        if let Some(active) = self.active.as_ref() {
            if let Some(producer) = active.producer.as_ref() {
                if self.reset_requested.swap(false, Ordering::AcqRel) {
                    producer.request_reset();
                }
                let _ = producer.push(pcm_data);
            }
        }
    }

    pub fn reset_buffer(&mut self) {
        if let Some(active) = self.active.as_ref() {
            if let Some(producer) = active.producer.as_ref() {
                producer.request_reset();
            }
        }
        self.reset_requested.store(false, Ordering::Release);
    }

    pub fn close(&mut self) {
        if let Some(mut active) = self.active.take() {
            active.teardown();
        }
        self.sample_rate_hz = 0;
        self.channels = 0;
        self.latency_mode_fast = false;
        self.callback_frames = 0;
        self.needs_restart.store(false, Ordering::Release);
        self.reset_requested.store(false, Ordering::Release);
    }

    #[must_use]
    pub fn is_open(&self) -> bool {
        self.active.is_some()
    }

    #[must_use]
    pub const fn sample_rate_hz(&self) -> u32 {
        self.sample_rate_hz
    }

    #[must_use]
    pub const fn channels(&self) -> u8 {
        self.channels
    }

    #[must_use]
    pub fn diagnostics(&self) -> AudioDiagnostics {
        if let Some(active) = self.active.as_ref() {
            let ring = active
                .producer
                .as_ref()
                .map_or(active.last_ring_diag, AudioRingProducer::diagnostics);
            AudioDiagnostics {
                ring,
                is_open: true,
                latency_mode_fast: self.latency_mode_fast,
                callback_frames: self.callback_frames,
                mode: format_mode_label(true, self.latency_mode_fast, self.callback_frames),
            }
        } else {
            AudioDiagnostics::default()
        }
    }

    #[must_use]
    pub fn needs_restart(&self) -> bool {
        self.needs_restart.load(Ordering::Acquire)
    }

    // -----------------------------------------------------------------------
    // OHAudio C callbacks (zero heap allocation, lock-free, panic-isolated)
    // -----------------------------------------------------------------------

    unsafe extern "C" fn on_write_data(
        _renderer: *mut sys::OH_AudioRenderer,
        user_data: *mut c_void,
        buffer: *mut c_void,
        length: i32,
    ) -> i32 {
        let _ = catch_unwind(AssertUnwindSafe(|| {
            if buffer.is_null() || length <= 0 {
                return;
            }
            let out = std::slice::from_raw_parts_mut(buffer.cast::<u8>(), length as usize);
            if user_data.is_null() {
                out.fill(0);
                return;
            }
            let ctx = &mut *user_data.cast::<RendererCallbackCtx>();
            let _ = ctx.consumer.pop_or_silence(out);
        }));
        0
    }

    unsafe extern "C" fn on_interrupt_event(
        _renderer: *mut sys::OH_AudioRenderer,
        user_data: *mut c_void,
        _force_type: sys::OH_AudioInterrupt_ForceType,
        hint: sys::OH_AudioInterrupt_Hint,
    ) -> i32 {
        let _ = catch_unwind(AssertUnwindSafe(|| {
            if user_data.is_null() {
                return;
            }
            let ctx = &*user_data.cast::<RendererCallbackCtx>();
            if hint == AUDIOSTREAM_INTERRUPT_HINT_PAUSE || hint == AUDIOSTREAM_INTERRUPT_HINT_STOP {
                ctx.reset_requested.store(true, Ordering::Release);
            } else if hint == AUDIOSTREAM_INTERRUPT_HINT_RESUME {
                ctx.needs_restart.store(true, Ordering::Release);
            }
        }));
        0
    }

    unsafe extern "C" fn on_error(
        _renderer: *mut sys::OH_AudioRenderer,
        user_data: *mut c_void,
        _error: sys::OH_AudioStream_Result,
    ) -> i32 {
        let _ = catch_unwind(AssertUnwindSafe(|| {
            if user_data.is_null() {
                return;
            }
            let ctx = &*user_data.cast::<RendererCallbackCtx>();
            ctx.needs_restart.store(true, Ordering::Release);
        }));
        0
    }
}
