//! Android MediaCodec Surface video decoder with dedicated input/output threads.
//!
//! Parity port of `apps/android-client/app/src/main/cpp/video_decoder.{hpp,cpp}`:
//! - Reuses `deskmate_mobile_engine::video_recovery_policy::{DecoderJitterTracker, LanFramePacer}`
//!   and `deskmate_protocol::protocol::{ColorProfileMode, DynamicRangeMode, K_MAX_VIDEO_FRAME_PAYLOAD}`.
//! - Preserves full `AMediaFormat` configuration: 4 MiB `MAX_INPUT_SIZE` cap,
//!   `color-range=2`, HDR10 PQ (`color-standard=6`, `color-transfer=6`) vs SDR
//!   (`color-transfer=3`, `StandardSrgb` locks `color-standard=1`), low-latency
//!   hints (`low-latency=1`, `priority=0`, `operating-rate`) with baseline fallback.
//! - Applies LTPO 60–144 Hz `FIXED_SOURCE` frame rate via dynamic `dlsym` probe.
//! - Guarantees UAF-free `ANativeWindow` acquisition/release and `set_surface` /
//!   `flush` / `close` lifecycle ordering.

use std::collections::VecDeque;
use std::ffi::{c_int, CStr, CString};
use std::ptr;
use std::sync::atomic::{AtomicBool, AtomicI32, AtomicI64, AtomicU64, AtomicUsize, Ordering};
use std::sync::{Arc, Condvar, Mutex, RwLock};
use std::thread::{self, JoinHandle};
use std::time::Duration;

use deskmate_mobile_engine::video_recovery_policy::{
    DecoderJitterSnapshot, DecoderJitterTracker, LanFramePacer,
};
use deskmate_protocol::protocol::{ColorProfileMode, DynamicRangeMode, K_MAX_VIDEO_FRAME_PAYLOAD};

use crate::sys::{
    self, AMediaCodec, AMediaCodecBufferInfo, AMediaFormat, ANativeWindow,
    AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM, AMEDIACODEC_BUFFER_FLAG_KEY_FRAME,
    AMEDIACODEC_INFO_OUTPUT_BUFFERS_CHANGED, AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED,
    AMEDIACODEC_INFO_TRY_AGAIN_LATER, AMEDIAFORMAT_KEY_COLOR_RANGE,
    AMEDIAFORMAT_KEY_COLOR_STANDARD, AMEDIAFORMAT_KEY_COLOR_TRANSFER, AMEDIAFORMAT_KEY_FRAME_RATE,
    AMEDIAFORMAT_KEY_HEIGHT, AMEDIAFORMAT_KEY_LOW_LATENCY, AMEDIAFORMAT_KEY_MAX_INPUT_SIZE,
    AMEDIAFORMAT_KEY_MIME, AMEDIAFORMAT_KEY_OPERATING_RATE, AMEDIAFORMAT_KEY_PRIORITY,
    AMEDIAFORMAT_KEY_WIDTH, AMEDIA_OK, ANDROID_LOG_INFO, ANDROID_LOG_WARN,
};

const LOG_TAG: &CStr = c"DeskMateDecoder";
const MAX_QUEUED: usize = 32;
const MIN_IDR_REQUEST_INTERVAL_NS: i64 = 2_000_000_000;
const MAX_CODEC_INPUT_SIZE: usize = 4 * 1024 * 1024;
const JITTER_WINDOW_NS: i64 = 5_000_000_000;

/// Configuration passed to [`VideoDecoder::open`].
#[derive(Debug, Clone)]
pub struct DecoderConfig {
    pub mime: String,
    pub width: i32,
    pub height: i32,
    pub frame_rate: f64,
    pub color_mode: i32,
    pub is_10bit: bool,
    pub dynamic_range_mode: i32,
    pub preferred_codec_name: String,
    pub lan_mode: bool,
}

impl Default for DecoderConfig {
    fn default() -> Self {
        Self {
            mime: "video/avc".to_string(),
            width: 0,
            height: 0,
            frame_rate: 60.0,
            color_mode: ColorProfileMode::Auto as i32,
            is_10bit: false,
            dynamic_range_mode: DynamicRangeMode::SDR_8_BIT.as_u8() as i32,
            preferred_codec_name: String::new(),
            lan_mode: false,
        }
    }
}

/// Reason a recovery IDR request was raised by [`VideoDecoder`].
#[repr(i32)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum KeyframeRequestReason {
    #[default]
    None = 0,
    FirstFrame = 1,
    QueueOverflow = 2,
    InputFailure = 3,
    DecoderError = 4,
}

impl KeyframeRequestReason {
    const fn from_i32(value: i32) -> Self {
        match value {
            1 => Self::FirstFrame,
            2 => Self::QueueOverflow,
            3 => Self::InputFailure,
            4 => Self::DecoderError,
            _ => Self::None,
        }
    }
}

/// Lock-free atomic telemetry counters readable across worker stalls or rebuilds.
#[derive(Debug)]
pub struct Counters {
    pub submitted: AtomicU64,
    pub decoded: AtomicU64,
    pub rendered: AtomicU64,
    pub keyframes_rendered: AtomicU64,
    pub dropped: AtomicU64,
    pub errors: AtomicU64,
    pub idr_cooldown_rejects: AtomicU64,
    pub push_max_gap_us: AtomicU64,
    pub out_min_gap_us: AtomicU64,
    pub out_avg_gap_us: AtomicU64,
    pub out_max_gap_us: AtomicU64,
    pub frames_5s: AtomicU64,
    pub push_jitter_2x: AtomicU64,
    pub push_jitter_3x: AtomicU64,
    pub out_jitter_2x: AtomicU64,
    pub out_jitter_3x: AtomicU64,
    pub win_push_jitter_2x: AtomicU64,
    pub win_push_jitter_3x: AtomicU64,
    pub win_out_jitter_2x: AtomicU64,
    pub win_out_jitter_3x: AtomicU64,
    pub decode_avg_us: AtomicI64,
}

impl Default for Counters {
    fn default() -> Self {
        Self {
            submitted: AtomicU64::new(0),
            decoded: AtomicU64::new(0),
            rendered: AtomicU64::new(0),
            keyframes_rendered: AtomicU64::new(0),
            dropped: AtomicU64::new(0),
            errors: AtomicU64::new(0),
            idr_cooldown_rejects: AtomicU64::new(0),
            push_max_gap_us: AtomicU64::new(0),
            out_min_gap_us: AtomicU64::new(0),
            out_avg_gap_us: AtomicU64::new(0),
            out_max_gap_us: AtomicU64::new(0),
            frames_5s: AtomicU64::new(0),
            push_jitter_2x: AtomicU64::new(0),
            push_jitter_3x: AtomicU64::new(0),
            out_jitter_2x: AtomicU64::new(0),
            out_jitter_3x: AtomicU64::new(0),
            win_push_jitter_2x: AtomicU64::new(0),
            win_push_jitter_3x: AtomicU64::new(0),
            win_out_jitter_2x: AtomicU64::new(0),
            win_out_jitter_3x: AtomicU64::new(0),
            decode_avg_us: AtomicI64::new(-1),
        }
    }
}

/// Snapshot returned by [`VideoDecoder::stats`].
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct Stats {
    pub submitted: u64,
    pub decoded: u64,
    pub rendered: u64,
    pub keyframes_rendered: u64,
    pub dropped: u64,
    pub errors: u64,
    pub idr_cooldown_rejects: u64,
    pub width: i32,
    pub height: i32,
    pub push_max_gap_ms: f64,
    pub out_min_gap_ms: f64,
    pub out_avg_gap_ms: f64,
    pub out_max_gap_ms: f64,
    pub frames_5s: u64,
    pub push_jitter_2x: u64,
    pub push_jitter_3x: u64,
    pub out_jitter_2x: u64,
    pub out_jitter_3x: u64,
    pub win_push_jitter_2x: u64,
    pub win_push_jitter_3x: u64,
    pub win_out_jitter_2x: u64,
    pub win_out_jitter_3x: u64,
    pub decode_avg_ms: f64,
}

impl Default for Stats {
    fn default() -> Self {
        Self {
            submitted: 0,
            decoded: 0,
            rendered: 0,
            keyframes_rendered: 0,
            dropped: 0,
            errors: 0,
            idr_cooldown_rejects: 0,
            width: 0,
            height: 0,
            push_max_gap_ms: 0.0,
            out_min_gap_ms: 0.0,
            out_avg_gap_ms: 0.0,
            out_max_gap_ms: 0.0,
            frames_5s: 0,
            push_jitter_2x: 0,
            push_jitter_3x: 0,
            out_jitter_2x: 0,
            out_jitter_3x: 0,
            win_push_jitter_2x: 0,
            win_push_jitter_3x: 0,
            win_out_jitter_2x: 0,
            win_out_jitter_3x: 0,
            decode_avg_ms: -1.0,
        }
    }
}

/// RAII wrapper retaining a reference on an `ANativeWindow*`.
pub(crate) struct WindowRef(*mut ANativeWindow);

// SAFETY: Android `ANativeWindow` refcounting (`acquire`/`release`) is thread-safe.
unsafe impl Send for WindowRef {}
unsafe impl Sync for WindowRef {}

impl WindowRef {
    /// Adopt the reference returned by Android's `ANativeWindow_fromSurface`.
    /// # Safety
    /// A non-null pointer must carry an owned native-window reference.
    #[cfg(target_os = "android")]
    pub(crate) unsafe fn from_acquired(ptr: *mut ANativeWindow) -> Option<Self> {
        (!ptr.is_null()).then(|| Self(ptr))
    }

    /// # Safety
    /// `ptr` must be a valid, non-null `ANativeWindow*`.
    unsafe fn acquire(ptr: *mut ANativeWindow) -> Option<Self> {
        if ptr.is_null() {
            return None;
        }
        sys::ANativeWindow_acquire(ptr);
        Some(Self(ptr))
    }

    pub(crate) fn as_ptr(&self) -> *mut ANativeWindow {
        self.0
    }
}

impl Drop for WindowRef {
    fn drop(&mut self) {
        if !self.0.is_null() {
            // SAFETY: Paired with `ANativeWindow_acquire` in `WindowRef::acquire`.
            unsafe {
                sys::ANativeWindow_release(self.0);
            }
            self.0 = ptr::null_mut();
        }
    }
}

/// RAII owner of an `AMediaFormat*`.
struct FormatGuard(*mut AMediaFormat);

impl Drop for FormatGuard {
    fn drop(&mut self) {
        if !self.0.is_null() {
            // SAFETY: Owned format allocated by `AMediaFormat_new` / `AMediaCodec_getOutputFormat`.
            unsafe {
                let _ = sys::AMediaFormat_delete(self.0);
            }
            self.0 = ptr::null_mut();
        }
    }
}

/// Wrapper for `*mut AMediaCodec` stored inside `SharedState`.
/// Only created before threads spawn and stopped/deleted strictly after threads join.
struct CodecPtr(*mut AMediaCodec);

// SAFETY: Android `AMediaCodec` supports concurrent input and output buffer calls;
// `flush` / `setOutputSurface` are serialized via `SharedState::codec_op_lock`.
unsafe impl Send for CodecPtr {}
unsafe impl Sync for CodecPtr {}

struct PendingFrame {
    bytes: Vec<u8>,
    pts_us: i64,
    keyframe: bool,
    gop_gen: u64,
}

#[derive(Default)]
struct TimingState {
    inflight_pts_ns: VecDeque<(i64, i64)>,
    pending_keyframe_pts_us: VecDeque<i64>,
}

struct SharedState {
    wake_fd: c_int,
    queue: Mutex<VecDeque<PendingFrame>>,
    cv: Condvar,
    stop: AtomicBool,
    open: AtomicBool,
    queued_depth: AtomicUsize,
    /// Read lock held by input/output worker threads across individual NDK calls;
    /// write lock held exclusively by `flush()` and `set_surface()`.
    codec_op_lock: RwLock<()>,
    flush_epoch: AtomicU64,
    gop_gen: AtomicU64,
    corrupted_gop_gen: AtomicU64,
    codec: Mutex<Option<CodecPtr>>,
    frame_pacer: Mutex<LanFramePacer>,
    last_push_ns: AtomicI64,
    win_push_max_ns: AtomicI64,
    jitter: Mutex<DecoderJitterTracker>,
    timing: Mutex<TimingState>,
    awaiting_keyframe: AtomicBool,
    needs_keyframe_request: AtomicBool,
    pending_keyframe_reason: AtomicI32,
    last_idr_request_ns: AtomicI64,
    counters: Arc<Counters>,
    width: AtomicI32,
    height: AtomicI32,
    error: Mutex<String>,
}

impl SharedState {
    fn new(wake_fd: c_int, counters: Arc<Counters>) -> Self {
        Self {
            wake_fd,
            queue: Mutex::new(VecDeque::new()),
            cv: Condvar::new(),
            stop: AtomicBool::new(false),
            open: AtomicBool::new(false),
            queued_depth: AtomicUsize::new(0),
            codec_op_lock: RwLock::new(()),
            flush_epoch: AtomicU64::new(0),
            gop_gen: AtomicU64::new(0),
            corrupted_gop_gen: AtomicU64::new(0),
            codec: Mutex::new(None),
            frame_pacer: Mutex::new(LanFramePacer::new()),
            last_push_ns: AtomicI64::new(0),
            win_push_max_ns: AtomicI64::new(0),
            jitter: Mutex::new(DecoderJitterTracker::new(JITTER_WINDOW_NS)),
            timing: Mutex::new(TimingState::default()),
            awaiting_keyframe: AtomicBool::new(true),
            needs_keyframe_request: AtomicBool::new(false),
            pending_keyframe_reason: AtomicI32::new(KeyframeRequestReason::None as i32),
            last_idr_request_ns: AtomicI64::new(0),
            counters,
            width: AtomicI32::new(0),
            height: AtomicI32::new(0),
            error: Mutex::new(String::new()),
        }
    }

    fn set_error(&self, message: String) {
        if let Ok(mut guard) = self.error.lock() {
            *guard = message;
        }
    }

    fn codec_raw(&self) -> *mut AMediaCodec {
        self.codec
            .lock()
            .ok()
            .and_then(|g| g.as_ref().map(|c| c.0))
            .unwrap_or(ptr::null_mut())
    }

    fn fail_active_gop(&self, failed_gop_gen: u64, now_ns: i64, reason: KeyframeRequestReason) {
        self.corrupted_gop_gen
            .fetch_max(failed_gop_gen, Ordering::AcqRel);
        let mut has_newer_keyframe = false;
        {
            let mut q = self.queue.lock().unwrap_or_else(|e| e.into_inner());
            let mut purged = 0u64;
            while let Some(front) = q.front() {
                if front.keyframe && front.gop_gen > failed_gop_gen {
                    has_newer_keyframe = true;
                    break;
                }
                if !front.keyframe || front.gop_gen <= failed_gop_gen {
                    q.pop_front();
                    purged += 1;
                } else {
                    break;
                }
            }
            if purged > 0 {
                self.counters.dropped.fetch_add(purged, Ordering::Relaxed);
                self.queued_depth.store(q.len(), Ordering::Relaxed);
            }
            if !has_newer_keyframe {
                self.awaiting_keyframe.store(true, Ordering::Release);
            }
        }
        if !has_newer_keyframe {
            self.request_keyframe_if_cooled(now_ns, reason);
        }
    }

    fn request_keyframe_if_cooled(&self, now_ns: i64, reason: KeyframeRequestReason) {
        let stamp = now_ns.max(1);
        let mut last = self.last_idr_request_ns.load(Ordering::Relaxed);
        loop {
            if last != 0 && stamp - last < MIN_IDR_REQUEST_INTERVAL_NS {
                self.counters
                    .idr_cooldown_rejects
                    .fetch_add(1, Ordering::Relaxed);
                return;
            }
            match self.last_idr_request_ns.compare_exchange_weak(
                last,
                stamp,
                Ordering::AcqRel,
                Ordering::Relaxed,
            ) {
                Ok(_) => {
                    self.pending_keyframe_reason
                        .store(reason as i32, Ordering::Release);
                    self.needs_keyframe_request.store(true, Ordering::Release);
                    if self.wake_fd >= 0 {
                        let _ = sys::write_wake_fd(self.wake_fd);
                    }
                    return;
                }
                Err(cur) => last = cur,
            }
        }
    }
}

/// Builds a configured `AMediaFormat*` matching the C++ reference implementation.
fn build_format(config: &DecoderConfig, low_latency_hints: bool) -> Option<FormatGuard> {
    let mime_c = CString::new(config.mime.as_str()).ok()?;
    // SAFETY: `AMediaFormat_new` returns a newly allocated format or null.
    let format = unsafe { sys::AMediaFormat_new() };
    if format.is_null() {
        return None;
    }
    let guard = FormatGuard(format);
    let max_input_size = K_MAX_VIDEO_FRAME_PAYLOAD.min(MAX_CODEC_INPUT_SIZE) as i32;
    let rounded_fps = config.frame_rate.round().max(1.0) as i32;
    let operating_fps = config.frame_rate.ceil().max(1.0) as i32;

    // SAFETY: `guard.0` is non-null and all keys/values are valid NUL-terminated C strings.
    unsafe {
        sys::AMediaFormat_setString(guard.0, AMEDIAFORMAT_KEY_MIME.as_ptr(), mime_c.as_ptr());
        sys::AMediaFormat_setInt32(guard.0, AMEDIAFORMAT_KEY_WIDTH.as_ptr(), config.width);
        sys::AMediaFormat_setInt32(guard.0, AMEDIAFORMAT_KEY_HEIGHT.as_ptr(), config.height);
        sys::AMediaFormat_setInt32(
            guard.0,
            AMEDIAFORMAT_KEY_MAX_INPUT_SIZE.as_ptr(),
            max_input_size,
        );
        sys::AMediaFormat_setInt32(guard.0, AMEDIAFORMAT_KEY_FRAME_RATE.as_ptr(), rounded_fps);
        // Always signal limited range (COLOR_RANGE_LIMITED = 2).
        sys::AMediaFormat_setInt32(guard.0, AMEDIAFORMAT_KEY_COLOR_RANGE.as_ptr(), 2);

        if config.is_10bit
            && config.dynamic_range_mode == i32::from(DynamicRangeMode::HDR10_PQ.as_u8())
        {
            // HDR10 PQ: COLOR_STANDARD_BT2020 (6) + COLOR_TRANSFER_ST2084 (6).
            sys::AMediaFormat_setInt32(guard.0, AMEDIAFORMAT_KEY_COLOR_STANDARD.as_ptr(), 6);
            sys::AMediaFormat_setInt32(guard.0, AMEDIAFORMAT_KEY_COLOR_TRANSFER.as_ptr(), 6);
        } else {
            // SDR (8-bit or 10-bit SDR): COLOR_TRANSFER_SDR_VIDEO (3); lock BT.709 (1)
            // in StandardSrgb mode and let bitstream VUI drive primaries in Auto/P3.
            sys::AMediaFormat_setInt32(guard.0, AMEDIAFORMAT_KEY_COLOR_TRANSFER.as_ptr(), 3);
            if config.color_mode == ColorProfileMode::StandardSrgb as i32 {
                sys::AMediaFormat_setInt32(guard.0, AMEDIAFORMAT_KEY_COLOR_STANDARD.as_ptr(), 1);
            }
        }

        if low_latency_hints {
            sys::AMediaFormat_setInt32(guard.0, AMEDIAFORMAT_KEY_LOW_LATENCY.as_ptr(), 1);
            sys::AMediaFormat_setInt32(guard.0, AMEDIAFORMAT_KEY_PRIORITY.as_ptr(), 0);
            sys::AMediaFormat_setInt32(
                guard.0,
                AMEDIAFORMAT_KEY_OPERATING_RATE.as_ptr(),
                operating_fps,
            );
        }
    }
    Some(guard)
}

fn create_codec(config: &DecoderConfig) -> *mut AMediaCodec {
    if config.is_10bit && !config.preferred_codec_name.is_empty() {
        if let Ok(name_c) = CString::new(config.preferred_codec_name.as_str()) {
            // SAFETY: `name_c` is a valid NUL-terminated string.
            let named = unsafe { sys::AMediaCodec_createCodecByName(name_c.as_ptr()) };
            if !named.is_null() {
                sys::android_log(
                    ANDROID_LOG_INFO,
                    LOG_TAG,
                    &format!(
                        "created 10-bit HW decoder by name={}",
                        config.preferred_codec_name
                    ),
                );
                return named;
            }
            sys::android_log(
                ANDROID_LOG_WARN,
                LOG_TAG,
                &format!(
                    "AMediaCodec_createCodecByName({}) returned null, falling back to mime",
                    config.preferred_codec_name
                ),
            );
        }
    }
    let Ok(mime_c) = CString::new(config.mime.as_str()) else {
        return ptr::null_mut();
    };
    // SAFETY: `mime_c` is a valid NUL-terminated string.
    unsafe { sys::AMediaCodec_createDecoderByType(mime_c.as_ptr()) }
}

/// Low-latency MediaCodec Surface decoder with dedicated input/output threads.
pub struct VideoDecoder {
    wake_fd: c_int,
    shared: Arc<SharedState>,
    window: Option<WindowRef>,
    config: DecoderConfig,
    input_thread: Option<JoinHandle<()>>,
    output_thread: Option<JoinHandle<()>>,
}

impl Default for VideoDecoder {
    fn default() -> Self {
        Self::new(-1)
    }
}

impl Drop for VideoDecoder {
    fn drop(&mut self) {
        self.close();
    }
}

impl VideoDecoder {
    #[must_use]
    pub fn new(wake_fd: c_int) -> Self {
        let counters = Arc::new(Counters::default());
        Self {
            wake_fd,
            shared: Arc::new(SharedState::new(wake_fd, counters)),
            window: None,
            config: DecoderConfig::default(),
            input_thread: None,
            output_thread: None,
        }
    }

    #[must_use]
    pub fn is_open(&self) -> bool {
        self.shared.open.load(Ordering::Acquire)
    }

    #[must_use]
    pub fn counters(&self) -> Arc<Counters> {
        Arc::clone(&self.shared.counters)
    }

    /// Opens and starts the decoder bound to `window` (retains an `ANativeWindow` reference).
    ///
    /// # Safety
    /// If non-null, `window` must be a valid `ANativeWindow*`.
    pub unsafe fn open(
        &mut self,
        config: &DecoderConfig,
        window: *mut ANativeWindow,
        external_counters: Option<Arc<Counters>>,
    ) -> Result<(), String> {
        self.close();
        let counters = external_counters.unwrap_or_else(|| Arc::new(Counters::default()));
        self.shared = Arc::new(SharedState::new(self.wake_fd, counters));

        let Some(window_ref) = WindowRef::acquire(window) else {
            return Err("decoder surface is not available".to_string());
        };

        let codec = self.configure(config, window_ref.as_ptr())?;
        self.window = Some(window_ref);
        self.config = config.clone();

        if let Ok(mut guard) = self.shared.codec.lock() {
            *guard = Some(CodecPtr(codec));
        }

        self.shared.awaiting_keyframe.store(true, Ordering::Release);
        self.shared
            .needs_keyframe_request
            .store(false, Ordering::Release);
        self.shared
            .pending_keyframe_reason
            .store(KeyframeRequestReason::None as i32, Ordering::Release);
        self.shared.last_idr_request_ns.store(0, Ordering::Release);
        self.shared.stop.store(false, Ordering::Release);
        self.shared.open.store(true, Ordering::Release);

        let shared_in = Arc::clone(&self.shared);
        let in_handle = thread::spawn(move || input_loop(shared_in));

        let shared_out = Arc::clone(&self.shared);
        let frame_rate = config.frame_rate;
        let lan_mode = config.lan_mode;
        let out_handle = thread::spawn(move || output_loop(shared_out, frame_rate, lan_mode));

        self.input_thread = Some(in_handle);
        self.output_thread = Some(out_handle);
        Ok(())
    }

    /// Replaces the output surface on a running decoder without UAF, or closes
    /// the decoder if `window` is null.
    ///
    /// # Safety
    /// If non-null, `window` must be a valid `ANativeWindow*`.
    pub unsafe fn set_surface(&mut self, window: *mut ANativeWindow) -> Result<(), String> {
        if window.is_null() {
            self.close();
            return Ok(());
        }
        let Some(new_window_ref) = WindowRef::acquire(window) else {
            self.close();
            return Ok(());
        };
        if !self.is_open() {
            self.window = Some(new_window_ref);
            return Ok(());
        }

        // Hold write lock so neither worker thread calls into MediaCodec during swap.
        let _op_guard = self
            .shared
            .codec_op_lock
            .write()
            .unwrap_or_else(|e| e.into_inner());
        self.shared.flush_epoch.fetch_add(1, Ordering::AcqRel);
        let codec = self.shared.codec_raw();
        if codec.is_null() {
            return Err("decoder codec is not active".to_string());
        }
        let status = sys::AMediaCodec_setOutputSurface(codec, new_window_ref.as_ptr());
        if status != AMEDIA_OK {
            return Err(format!("AMediaCodec_setOutputSurface failed: {status}"));
        }
        // Old window is dropped (released) only AFTER `setOutputSurface` succeeds.
        self.window = Some(new_window_ref);
        if let Some(win) = &self.window {
            if let Some(rc) = sys::apply_window_frame_rate(win.as_ptr(), self.config.frame_rate) {
                sys::android_log(
                    ANDROID_LOG_INFO,
                    LOG_TAG,
                    &format!("ANativeWindow_setFrameRate(FIXED_SOURCE) rc={rc}"),
                );
            }
        }
        Ok(())
    }

    /// Flushes queued frames and the underlying `AMediaCodec`, returning to
    /// `awaiting_keyframe` state cleanly.
    pub fn flush(&mut self) -> Result<(), String> {
        if !self.is_open() {
            return Ok(());
        }
        // Hold `codec_op_lock.write()` and `queue` across `AMediaCodec_flush` and
        // the `awaiting_keyframe` reset so no concurrent `push(keyframe)` can clear
        // `awaiting_keyframe` and submit before the flush completes.
        // Lock order: `codec_op_lock` -> `queue` -> `timing` -> `frame_pacer`.
        // Workers and `push()` never acquire `codec_op_lock` while holding any of
        // those inner locks, so the lock graph is strictly acyclic.
        let _op_guard = self
            .shared
            .codec_op_lock
            .write()
            .unwrap_or_else(|e| e.into_inner());
        let mut q = self.shared.queue.lock().unwrap_or_else(|e| e.into_inner());
        self.shared.flush_epoch.fetch_add(1, Ordering::AcqRel);
        let flush_result = {
            let codec = self.shared.codec_raw();
            if codec.is_null() {
                Ok(())
            } else {
                // SAFETY: Write lock guarantees no worker thread is executing codec calls.
                let status = unsafe { sys::AMediaCodec_flush(codec) };
                if status != AMEDIA_OK {
                    Err(format!("AMediaCodec_flush failed: {status}"))
                } else {
                    Ok(())
                }
            }
        };
        q.clear();
        self.shared.queued_depth.store(0, Ordering::Relaxed);
        self.shared.awaiting_keyframe.store(true, Ordering::Release);
        self.shared
            .needs_keyframe_request
            .store(false, Ordering::Release);
        self.shared
            .pending_keyframe_reason
            .store(KeyframeRequestReason::None as i32, Ordering::Release);
        self.shared.last_idr_request_ns.store(0, Ordering::Release);
        drop(q);
        {
            let mut t = self.shared.timing.lock().unwrap_or_else(|e| e.into_inner());
            t.inflight_pts_ns.clear();
            t.pending_keyframe_pts_us.clear();
        }
        if let Ok(mut pacer) = self.shared.frame_pacer.lock() {
            pacer.reset();
        }
        flush_result
    }

    /// Stops worker threads, stops/deletes the codec, and releases the retained surface.
    pub fn close(&mut self) {
        self.shared.open.store(false, Ordering::Release);
        self.shared.stop.store(true, Ordering::Release);
        {
            let mut q = self.shared.queue.lock().unwrap_or_else(|e| e.into_inner());
            q.clear();
            self.shared.queued_depth.store(0, Ordering::Relaxed);
        }
        {
            let mut t = self.shared.timing.lock().unwrap_or_else(|e| e.into_inner());
            t.inflight_pts_ns.clear();
            t.pending_keyframe_pts_us.clear();
        }
        self.shared.cv.notify_all();

        // Join both worker threads strictly BEFORE stopping/deleting codec or releasing window.
        if let Some(handle) = self.input_thread.take() {
            let _ = handle.join();
        }
        if let Some(handle) = self.output_thread.take() {
            let _ = handle.join();
        }

        let codec = self
            .shared
            .codec
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .take();
        if let Some(CodecPtr(raw)) = codec {
            if !raw.is_null() {
                // SAFETY: Both worker threads have exited; codec is uniquely owned here.
                unsafe {
                    let _ = sys::AMediaCodec_stop(raw);
                    let _ = sys::AMediaCodec_delete(raw);
                }
            }
        }
        // Release `ANativeWindow` strictly AFTER codec stop/delete.
        self.window.take();

        if let Ok(mut pacer) = self.shared.frame_pacer.lock() {
            pacer.reset();
        }
        self.shared
            .needs_keyframe_request
            .store(false, Ordering::Release);
        self.shared
            .pending_keyframe_reason
            .store(KeyframeRequestReason::None as i32, Ordering::Release);
        self.shared.last_idr_request_ns.store(0, Ordering::Release);
    }

    pub fn push(&self, access_unit: Vec<u8>, pts_us: i64, keyframe: bool) -> bool {
        push_to_shared(&self.shared, access_unit, pts_us, keyframe)
    }

    /// Updates cached color profile / dynamic range settings.
    /// Returns `true` if no codec reconfigure is required, or `false` when the
    /// open `AMediaCodec` must be reopened to activate the new color standard /
    /// transfer format.
    pub fn apply_color_profile(
        &mut self,
        color_mode: i32,
        dynamic_range_mode: i32,
        is_10bit: bool,
    ) -> bool {
        let changed = self.config.color_mode != color_mode
            || self.config.dynamic_range_mode != dynamic_range_mode
            || self.config.is_10bit != is_10bit;
        self.config.color_mode = color_mode;
        self.config.dynamic_range_mode = dynamic_range_mode;
        self.config.is_10bit = is_10bit;
        !self.is_open() || !changed
    }

    pub fn consume_keyframe_request(&self) -> bool {
        self.consume_keyframe_request_with_reason().is_some()
    }

    pub fn consume_keyframe_request_with_reason(&self) -> Option<KeyframeRequestReason> {
        if !self
            .shared
            .needs_keyframe_request
            .swap(false, Ordering::AcqRel)
        {
            return None;
        }
        Some(KeyframeRequestReason::from_i32(
            self.shared.pending_keyframe_reason.load(Ordering::Acquire),
        ))
    }

    #[must_use]
    pub fn stats(&self) -> Stats {
        Stats {
            width: self.shared.width.load(Ordering::Relaxed),
            height: self.shared.height.load(Ordering::Relaxed),
            ..Self::snapshot_counters(&self.shared.counters)
        }
    }

    pub(crate) fn snapshot_counters(c: &Counters) -> Stats {
        let decode_us = c.decode_avg_us.load(Ordering::Relaxed);
        Stats {
            submitted: c.submitted.load(Ordering::Relaxed),
            decoded: c.decoded.load(Ordering::Relaxed),
            rendered: c.rendered.load(Ordering::Relaxed),
            keyframes_rendered: c.keyframes_rendered.load(Ordering::Relaxed),
            dropped: c.dropped.load(Ordering::Relaxed),
            errors: c.errors.load(Ordering::Relaxed),
            idr_cooldown_rejects: c.idr_cooldown_rejects.load(Ordering::Relaxed),
            width: 0,
            height: 0,
            push_max_gap_ms: c.push_max_gap_us.load(Ordering::Relaxed) as f64 / 1000.0,
            out_min_gap_ms: c.out_min_gap_us.load(Ordering::Relaxed) as f64 / 1000.0,
            out_avg_gap_ms: c.out_avg_gap_us.load(Ordering::Relaxed) as f64 / 1000.0,
            out_max_gap_ms: c.out_max_gap_us.load(Ordering::Relaxed) as f64 / 1000.0,
            frames_5s: c.frames_5s.load(Ordering::Relaxed),
            push_jitter_2x: c.push_jitter_2x.load(Ordering::Relaxed),
            push_jitter_3x: c.push_jitter_3x.load(Ordering::Relaxed),
            out_jitter_2x: c.out_jitter_2x.load(Ordering::Relaxed),
            out_jitter_3x: c.out_jitter_3x.load(Ordering::Relaxed),
            win_push_jitter_2x: c.win_push_jitter_2x.load(Ordering::Relaxed),
            win_push_jitter_3x: c.win_push_jitter_3x.load(Ordering::Relaxed),
            win_out_jitter_2x: c.win_out_jitter_2x.load(Ordering::Relaxed),
            win_out_jitter_3x: c.win_out_jitter_3x.load(Ordering::Relaxed),
            decode_avg_ms: if decode_us >= 0 {
                decode_us as f64 / 1000.0
            } else {
                -1.0
            },
        }
    }

    #[must_use]
    pub fn last_error(&self) -> String {
        self.shared
            .error
            .lock()
            .map(|g| g.clone())
            .unwrap_or_default()
    }

    fn configure(
        &self,
        config: &DecoderConfig,
        window: *mut ANativeWindow,
    ) -> Result<*mut AMediaCodec, String> {
        let mut codec = create_codec(config);
        if codec.is_null() {
            return Err(format!(
                "AMediaCodec_createDecoderByType failed for {}",
                config.mime
            ));
        }

        let Some(ll_format) = build_format(config, true) else {
            unsafe {
                let _ = sys::AMediaCodec_delete(codec);
            }
            return Err("AMediaFormat_new failed".to_string());
        };
        let mut status =
            unsafe { sys::AMediaCodec_configure(codec, ll_format.0, window, ptr::null_mut(), 0) };
        drop(ll_format);

        if status != AMEDIA_OK {
            sys::android_log(
                ANDROID_LOG_WARN,
                LOG_TAG,
                &format!(
                    "AMediaCodec_configure with low-latency hints failed ({status}), retrying baseline"
                ),
            );
            unsafe {
                let _ = sys::AMediaCodec_delete(codec);
            }
            codec = create_codec(config);
            if codec.is_null() {
                return Err(format!(
                    "AMediaCodec_createDecoderByType failed for {}",
                    config.mime
                ));
            }
            let Some(baseline) = build_format(config, false) else {
                unsafe {
                    let _ = sys::AMediaCodec_delete(codec);
                }
                return Err("AMediaFormat_new failed".to_string());
            };
            status = unsafe {
                sys::AMediaCodec_configure(codec, baseline.0, window, ptr::null_mut(), 0)
            };
            drop(baseline);
        }

        if status != AMEDIA_OK {
            unsafe {
                let _ = sys::AMediaCodec_delete(codec);
            }
            return Err(format!("AMediaCodec_configure failed: {status}"));
        }

        let started = unsafe { sys::AMediaCodec_start(codec) };
        if started != AMEDIA_OK {
            unsafe {
                let _ = sys::AMediaCodec_delete(codec);
            }
            return Err(format!("AMediaCodec_start failed: {started}"));
        }

        // Apply LTPO 60–144 Hz FIXED_SOURCE hint on API 30+ via dynamic dlsym probe.
        if let Some(rc) = unsafe { sys::apply_window_frame_rate(window, config.frame_rate) } {
            sys::android_log(
                ANDROID_LOG_INFO,
                LOG_TAG,
                &format!(
                    "ANativeWindow_setFrameRate({:.0}, FIXED_SOURCE) rc={rc}",
                    config.frame_rate.round().clamp(60.0, 144.0)
                ),
            );
        }

        if let Ok(mut pacer) = self.shared.frame_pacer.lock() {
            pacer.reset();
        }
        self.shared.queued_depth.store(0, Ordering::Relaxed);
        self.shared.last_push_ns.store(0, Ordering::Relaxed);
        self.shared.win_push_max_ns.store(0, Ordering::Relaxed);
        if let Ok(mut tracker) = self.shared.jitter.lock() {
            tracker.reset(config.frame_rate);
        }
        self.shared
            .needs_keyframe_request
            .store(false, Ordering::Release);
        self.shared
            .pending_keyframe_reason
            .store(KeyframeRequestReason::None as i32, Ordering::Release);
        self.shared.last_idr_request_ns.store(0, Ordering::Release);
        if let Ok(mut timing) = self.shared.timing.lock() {
            timing.inflight_pts_ns.clear();
            timing.pending_keyframe_pts_us.clear();
        }
        let c = &self.shared.counters;
        c.decode_avg_us.store(-1, Ordering::Relaxed);
        c.win_push_jitter_2x.store(0, Ordering::Relaxed);
        c.win_push_jitter_3x.store(0, Ordering::Relaxed);
        c.win_out_jitter_2x.store(0, Ordering::Relaxed);
        c.win_out_jitter_3x.store(0, Ordering::Relaxed);
        self.shared.width.store(config.width, Ordering::Relaxed);
        self.shared.height.store(config.height, Ordering::Relaxed);
        self.shared.set_error(String::new());
        sys::android_log(
            ANDROID_LOG_INFO,
            LOG_TAG,
            &format!(
                "decoder open {} {}x{}@{:.2}",
                config.mime, config.width, config.height, config.frame_rate
            ),
        );
        Ok(codec)
    }
}

fn push_to_shared(shared: &SharedState, access_unit: Vec<u8>, pts_us: i64, keyframe: bool) -> bool {
    if !shared.open.load(Ordering::Acquire) || access_unit.is_empty() {
        return false;
    }
    let now_ns = sys::monotonic_now_ns();
    {
        let prev = shared.last_push_ns.swap(now_ns, Ordering::Relaxed);
        if prev > 0 && now_ns > prev {
            let gap = now_ns - prev;
            let mut cur_max = shared.win_push_max_ns.load(Ordering::Relaxed);
            while gap > cur_max {
                match shared.win_push_max_ns.compare_exchange_weak(
                    cur_max,
                    gap,
                    Ordering::Relaxed,
                    Ordering::Relaxed,
                ) {
                    Ok(_) => break,
                    Err(actual) => cur_max = actual,
                }
            }
        }
        if let Ok(mut tracker) = shared.jitter.lock() {
            tracker.on_push(now_ns);
            let jsnap = tracker.snapshot();
            shared
                .counters
                .win_push_jitter_2x
                .store(jsnap.win_push_jitter_2x_frames, Ordering::Relaxed);
            shared
                .counters
                .win_push_jitter_3x
                .store(jsnap.win_push_jitter_3x_frames, Ordering::Relaxed);
        }
    }

    if !keyframe && shared.awaiting_keyframe.load(Ordering::Acquire) {
        if shared.last_idr_request_ns.load(Ordering::Relaxed) != 0 {
            shared.request_keyframe_if_cooled(now_ns, KeyframeRequestReason::FirstFrame);
        }
        shared.counters.dropped.fetch_add(1, Ordering::Relaxed);
        return false;
    }

    {
        let mut q = shared.queue.lock().unwrap_or_else(|e| e.into_inner());
        if !shared.open.load(Ordering::Acquire) {
            return false;
        }
        if !keyframe && shared.awaiting_keyframe.load(Ordering::Acquire) {
            if shared.last_idr_request_ns.load(Ordering::Relaxed) != 0 {
                shared.request_keyframe_if_cooled(now_ns, KeyframeRequestReason::FirstFrame);
            }
            shared.counters.dropped.fetch_add(1, Ordering::Relaxed);
            return false;
        }
        let gop_gen = if keyframe {
            let was_awaiting = shared.awaiting_keyframe.swap(false, Ordering::AcqRel);
            shared
                .needs_keyframe_request
                .store(false, Ordering::Release);
            if q.len() > 2 || (was_awaiting && !q.is_empty()) {
                // A fresh keyframe supersedes stale queued frames without breaking
                // GOP reference order.
                shared
                    .counters
                    .dropped
                    .fetch_add(q.len() as u64, Ordering::Relaxed);
                q.clear();
            }
            shared.gop_gen.fetch_add(1, Ordering::AcqRel) + 1
        } else {
            if q.len() >= MAX_QUEUED {
                // Never pop from the front of an active GOP: drop incoming P-frames
                // and request a recovery IDR gated by cooldown.
                shared.awaiting_keyframe.store(true, Ordering::Release);
                shared.request_keyframe_if_cooled(now_ns, KeyframeRequestReason::QueueOverflow);
                shared.counters.dropped.fetch_add(1, Ordering::Relaxed);
                return false;
            }
            shared.gop_gen.load(Ordering::Acquire)
        };
        q.push_back(PendingFrame {
            bytes: access_unit,
            pts_us,
            keyframe,
            gop_gen,
        });
        shared.queued_depth.store(q.len(), Ordering::Relaxed);
    }
    shared.counters.submitted.fetch_add(1, Ordering::Relaxed);
    shared.cv.notify_one();
    true
}

fn input_loop(shared: Arc<SharedState>) {
    sys::set_current_thread_name(c"dm-dec-in");
    sys::set_decoder_thread_priority();

    loop {
        let frame = {
            let mut q = shared.queue.lock().unwrap_or_else(|e| e.into_inner());
            while !shared.stop.load(Ordering::Acquire) && q.is_empty() {
                q = shared.cv.wait(q).unwrap_or_else(|e| e.into_inner());
            }
            if shared.stop.load(Ordering::Acquire) {
                return;
            }
            let item = q.pop_front();
            shared.queued_depth.store(q.len(), Ordering::Relaxed);
            match item {
                Some(f) => {
                    if !f.keyframe && f.gop_gen <= shared.corrupted_gop_gen.load(Ordering::Acquire)
                    {
                        shared.counters.dropped.fetch_add(1, Ordering::Relaxed);
                        continue;
                    }
                    f
                }
                None => continue,
            }
        };

        let codec = shared.codec_raw();
        if codec.is_null() {
            return;
        }

        while !shared.stop.load(Ordering::Acquire) {
            let (index, epoch) = {
                let _op = shared
                    .codec_op_lock
                    .read()
                    .unwrap_or_else(|e| e.into_inner());
                let ep = shared.flush_epoch.load(Ordering::Acquire);
                // SAFETY: Read lock prevents `flush`/`setOutputSurface` during call;
                // codec lives until after this thread joins.
                let idx = unsafe { sys::AMediaCodec_dequeueInputBuffer(codec, 5000) };
                (idx, ep)
            };
            if index >= 0 {
                let mut capacity: usize = 0;
                let mut stale_after_flush = false;
                let buf_ok_and_queued = {
                    let _op = shared
                        .codec_op_lock
                        .read()
                        .unwrap_or_else(|e| e.into_inner());
                    if shared.flush_epoch.load(Ordering::Acquire) != epoch {
                        stale_after_flush = true;
                        None
                    } else {
                        // SAFETY: `index >= 0` is a valid dequeued input buffer index
                        // from the current flush epoch.
                        let buffer = unsafe {
                            sys::AMediaCodec_getInputBuffer(codec, index as usize, &mut capacity)
                        };
                        if !buffer.is_null() && capacity >= frame.bytes.len() {
                            unsafe {
                                ptr::copy_nonoverlapping(
                                    frame.bytes.as_ptr(),
                                    buffer,
                                    frame.bytes.len(),
                                );
                            }
                            let flags = if frame.keyframe {
                                AMEDIACODEC_BUFFER_FLAG_KEY_FRAME
                            } else {
                                0
                            };
                            let push_ns = sys::monotonic_now_ns();
                            let queued = unsafe {
                                sys::AMediaCodec_queueInputBuffer(
                                    codec,
                                    index as usize,
                                    0,
                                    frame.bytes.len(),
                                    frame.pts_us as u64,
                                    flags,
                                )
                            };
                            Some((queued, push_ns))
                        } else {
                            unsafe {
                                let _ = sys::AMediaCodec_queueInputBuffer(
                                    codec,
                                    index as usize,
                                    0,
                                    0,
                                    0,
                                    0,
                                );
                            }
                            None
                        }
                    }
                };
                if stale_after_flush {
                    break;
                }
                match buf_ok_and_queued {
                    Some((AMEDIA_OK, push_ns)) => {
                        if let Ok(mut timing) = shared.timing.lock() {
                            if timing.inflight_pts_ns.len() >= 64 {
                                timing.inflight_pts_ns.pop_front();
                            }
                            timing.inflight_pts_ns.push_back((frame.pts_us, push_ns));
                            if frame.keyframe {
                                if timing.pending_keyframe_pts_us.len() >= 32 {
                                    timing.pending_keyframe_pts_us.pop_front();
                                }
                                timing.pending_keyframe_pts_us.push_back(frame.pts_us);
                            }
                        }
                    }
                    Some((queued, push_ns)) => {
                        shared.counters.errors.fetch_add(1, Ordering::Relaxed);
                        shared.counters.dropped.fetch_add(1, Ordering::Relaxed);
                        shared.fail_active_gop(
                            frame.gop_gen,
                            push_ns,
                            KeyframeRequestReason::DecoderError,
                        );
                        shared.set_error(format!("AMediaCodec_queueInputBuffer failed: {queued}"));
                    }
                    None => {
                        shared.counters.errors.fetch_add(1, Ordering::Relaxed);
                        shared.counters.dropped.fetch_add(1, Ordering::Relaxed);
                        shared.fail_active_gop(
                            frame.gop_gen,
                            sys::monotonic_now_ns(),
                            KeyframeRequestReason::InputFailure,
                        );
                        shared
                            .set_error("decoder input buffer unavailable or too small".to_string());
                    }
                }
                break;
            }
            if index == AMEDIACODEC_INFO_TRY_AGAIN_LATER {
                continue;
            }
            shared.counters.errors.fetch_add(1, Ordering::Relaxed);
            shared.counters.dropped.fetch_add(1, Ordering::Relaxed);
            shared.fail_active_gop(
                frame.gop_gen,
                sys::monotonic_now_ns(),
                KeyframeRequestReason::InputFailure,
            );
            shared.set_error(format!("AMediaCodec_dequeueInputBuffer failed: {index}"));
            thread::sleep(Duration::from_millis(2));
            break;
        }
    }
}

fn output_loop(shared: Arc<SharedState>, frame_rate: f64, lan_mode: bool) {
    sys::set_current_thread_name(c"dm-dec-out");
    sys::set_decoder_thread_priority();

    let mut win_start_ns: i64 = 0;
    let mut last_out_ns: i64 = 0;
    let mut win_out_min_ns: i64 = 0;
    let mut win_out_max_ns: i64 = 0;
    let mut win_out_sum_ns: i64 = 0;
    let mut win_frames: u64 = 0;
    let mut decode_ema_us: f64 = -1.0;

    while !shared.stop.load(Ordering::Acquire) {
        let codec = shared.codec_raw();
        if codec.is_null() {
            return;
        }
        let mut info = AMediaCodecBufferInfo::default();
        let (output, epoch) = {
            let _op = shared
                .codec_op_lock
                .read()
                .unwrap_or_else(|e| e.into_inner());
            let ep = shared.flush_epoch.load(Ordering::Acquire);
            // SAFETY: Read lock prevents `flush`/`setOutputSurface` during call;
            // codec lives until after this thread joins.
            let out = unsafe { sys::AMediaCodec_dequeueOutputBuffer(codec, &mut info, 10_000) };
            (out, ep)
        };
        if output >= 0 {
            if (info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) == 0 {
                let now_ns = sys::monotonic_now_ns();
                let q_depth = shared.queued_depth.load(Ordering::Relaxed);
                let target_ns = shared
                    .frame_pacer
                    .lock()
                    .map(|mut p| p.next_render_target_ns(now_ns, frame_rate, lan_mode, q_depth))
                    .unwrap_or(now_ns);
                let release_status = {
                    let _op = shared
                        .codec_op_lock
                        .read()
                        .unwrap_or_else(|e| e.into_inner());
                    if shared.flush_epoch.load(Ordering::Acquire) != epoch {
                        continue;
                    }
                    shared.counters.decoded.fetch_add(1, Ordering::Relaxed);
                    unsafe {
                        sys::AMediaCodec_releaseOutputBufferAtTime(
                            codec,
                            output as usize,
                            target_ns,
                        )
                    }
                };
                if release_status != AMEDIA_OK {
                    shared.counters.errors.fetch_add(1, Ordering::Relaxed);
                    shared.set_error(format!(
                        "AMediaCodec_releaseOutputBufferAtTime failed: {release_status}"
                    ));
                    continue;
                }
                let rendered = shared.counters.rendered.fetch_add(1, Ordering::Relaxed) + 1;
                if let Ok(mut timing) = shared.timing.lock() {
                    if let Some(&front_kf) = timing.pending_keyframe_pts_us.front() {
                        if info.presentationTimeUs >= front_kf {
                            while let Some(&kf) = timing.pending_keyframe_pts_us.front() {
                                if kf <= info.presentationTimeUs {
                                    timing.pending_keyframe_pts_us.pop_front();
                                } else {
                                    break;
                                }
                            }
                            shared
                                .counters
                                .keyframes_rendered
                                .fetch_add(1, Ordering::Relaxed);
                        }
                    }
                    if let Some(pos) = timing
                        .inflight_pts_ns
                        .iter()
                        .position(|(pts, _)| *pts == info.presentationTimeUs)
                    {
                        let (_, push_ns) = timing.inflight_pts_ns[pos];
                        let sample_us = (now_ns - push_ns) as f64 / 1000.0;
                        if (0.0..500_000.0).contains(&sample_us) {
                            decode_ema_us = if decode_ema_us < 0.0 {
                                sample_us
                            } else {
                                decode_ema_us * 0.8 + sample_us * 0.2
                            };
                            shared
                                .counters
                                .decode_avg_us
                                .store(decode_ema_us.round() as i64, Ordering::Relaxed);
                        }
                        timing.inflight_pts_ns.drain(..=pos);
                    }
                }

                let mut jitter_rolled = false;
                let mut jsnap = DecoderJitterSnapshot::default();
                if let Ok(mut tracker) = shared.jitter.lock() {
                    jitter_rolled = tracker.on_output(now_ns);
                    jsnap = tracker.snapshot();
                }
                let c = &shared.counters;
                c.win_push_jitter_2x
                    .store(jsnap.win_push_jitter_2x_frames, Ordering::Relaxed);
                c.win_push_jitter_3x
                    .store(jsnap.win_push_jitter_3x_frames, Ordering::Relaxed);
                c.win_out_jitter_2x
                    .store(jsnap.win_out_jitter_2x_frames, Ordering::Relaxed);
                c.win_out_jitter_3x
                    .store(jsnap.win_out_jitter_3x_frames, Ordering::Relaxed);
                if jitter_rolled {
                    c.push_jitter_2x
                        .store(jsnap.push_jitter_2x_frames, Ordering::Relaxed);
                    c.push_jitter_3x
                        .store(jsnap.push_jitter_3x_frames, Ordering::Relaxed);
                    c.out_jitter_2x
                        .store(jsnap.out_jitter_2x_frames, Ordering::Relaxed);
                    c.out_jitter_3x
                        .store(jsnap.out_jitter_3x_frames, Ordering::Relaxed);
                }

                if win_start_ns == 0 {
                    win_start_ns = now_ns;
                }
                if last_out_ns > 0 && now_ns > last_out_ns {
                    let gap = now_ns - last_out_ns;
                    win_out_sum_ns += gap;
                    if win_out_min_ns == 0 || gap < win_out_min_ns {
                        win_out_min_ns = gap;
                    }
                    if gap > win_out_max_ns {
                        win_out_max_ns = gap;
                    }
                }
                last_out_ns = now_ns;
                win_frames += 1;
                let elapsed_ns = now_ns - win_start_ns;
                if elapsed_ns >= JITTER_WINDOW_NS {
                    let push_max_ns = shared.win_push_max_ns.swap(0, Ordering::Relaxed);
                    let fps_5s = win_frames as f64 * 1_000_000_000.0 / elapsed_ns as f64;
                    let push_max_us = (push_max_ns.max(0) / 1000) as u64;
                    let out_min_us = (win_out_min_ns.max(0) / 1000) as u64;
                    let out_avg_us = if win_frames > 0 {
                        ((win_out_sum_ns.max(0) / win_frames as i64) / 1000) as u64
                    } else {
                        0
                    };
                    let out_max_us = (win_out_max_ns.max(0) / 1000) as u64;
                    c.push_max_gap_us.store(push_max_us, Ordering::Relaxed);
                    c.out_min_gap_us.store(out_min_us, Ordering::Relaxed);
                    c.out_avg_gap_us.store(out_avg_us, Ordering::Relaxed);
                    c.out_max_gap_us.store(out_max_us, Ordering::Relaxed);
                    c.frames_5s.store(win_frames, Ordering::Relaxed);
                    sys::android_log(
                        ANDROID_LOG_INFO,
                        LOG_TAG,
                        &format!(
                            "jitter5s fps={fps_5s:.2} target={frame_rate:.2} pushMax={:.2}ms out(min={:.2} avg={:.2} max={:.2})ms rendered={rendered} dropped={} err={}",
                            push_max_us as f64 / 1000.0,
                            out_min_us as f64 / 1000.0,
                            out_avg_us as f64 / 1000.0,
                            out_max_us as f64 / 1000.0,
                            c.dropped.load(Ordering::Relaxed),
                            c.errors.load(Ordering::Relaxed),
                        ),
                    );
                    win_start_ns = now_ns;
                    win_out_min_ns = 0;
                    win_out_max_ns = 0;
                    win_out_sum_ns = 0;
                    win_frames = 0;
                }
            } else {
                let _op = shared
                    .codec_op_lock
                    .read()
                    .unwrap_or_else(|e| e.into_inner());
                if shared.flush_epoch.load(Ordering::Acquire) != epoch {
                    continue;
                }
                unsafe {
                    let _ = sys::AMediaCodec_releaseOutputBuffer(codec, output as usize, false);
                }
                shared.awaiting_keyframe.store(true, Ordering::Release);
            }
            continue;
        }
        if output == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED {
            let _op = shared
                .codec_op_lock
                .read()
                .unwrap_or_else(|e| e.into_inner());
            let format = unsafe { sys::AMediaCodec_getOutputFormat(codec) };
            if !format.is_null() {
                let _guard = FormatGuard(format);
                let mut width: i32 = 0;
                let mut height: i32 = 0;
                unsafe {
                    let _ = sys::AMediaFormat_getInt32(
                        format,
                        AMEDIAFORMAT_KEY_WIDTH.as_ptr(),
                        &mut width,
                    );
                    let _ = sys::AMediaFormat_getInt32(
                        format,
                        AMEDIAFORMAT_KEY_HEIGHT.as_ptr(),
                        &mut height,
                    );
                }
                if width > 0 {
                    shared.width.store(width, Ordering::Relaxed);
                }
                if height > 0 {
                    shared.height.store(height, Ordering::Relaxed);
                }
            }
            continue;
        }
        if output == AMEDIACODEC_INFO_TRY_AGAIN_LATER
            || output == AMEDIACODEC_INFO_OUTPUT_BUFFERS_CHANGED
        {
            continue;
        }
        shared.counters.errors.fetch_add(1, Ordering::Relaxed);
        shared.set_error(format!("AMediaCodec_dequeueOutputBuffer failed: {output}"));
        thread::sleep(Duration::from_millis(2));
    }
}

#[cfg(all(test, not(target_os = "android")))]
mod tests {
    use super::*;

    #[test]
    fn flush_serializes_concurrent_keyframe_push_after_codec_flush() {
        let _guard = sys::mock::test_lock();
        sys::mock::reset_all_mocks();

        let mut decoder = VideoDecoder::default();
        let cfg = DecoderConfig {
            mime: "video/avc".to_string(),
            width: 1280,
            height: 720,
            frame_rate: 60.0,
            ..DecoderConfig::default()
        };
        unsafe {
            decoder
                .open(&cfg, 0x4100 as *mut ANativeWindow, None)
                .unwrap();
        }
        assert!(decoder.push(vec![1, 2, 3, 4], 100, true));
        let deadline = std::time::Instant::now() + Duration::from_secs(1);
        while sys::mock::codec_mock()
            .data
            .lock()
            .unwrap()
            .inputs
            .is_empty()
            && std::time::Instant::now() < deadline
        {
            thread::sleep(Duration::from_millis(2));
        }

        let shared_for_hook = Arc::clone(&decoder.shared);
        let push_finished = Arc::new(AtomicBool::new(false));
        let push_finished_hook = Arc::clone(&push_finished);
        let finished_during_flush = Arc::new(AtomicBool::new(false));
        let finished_during_flush_hook = Arc::clone(&finished_during_flush);
        let pusher_handle: Arc<Mutex<Option<JoinHandle<bool>>>> = Arc::new(Mutex::new(None));
        let pusher_handle_hook = Arc::clone(&pusher_handle);

        *sys::mock::codec_mock().on_flush.lock().unwrap() = Some(Box::new(move || {
            let shared_t = Arc::clone(&shared_for_hook);
            let done_t = Arc::clone(&push_finished_hook);
            let h = thread::spawn(move || {
                let ok = push_to_shared(&shared_t, vec![9, 9, 9, 9], 200, true);
                done_t.store(true, Ordering::Release);
                ok
            });
            // Wait long enough for the concurrent keyframe pusher to hit `queue.lock()`.
            thread::sleep(Duration::from_millis(40));
            finished_during_flush_hook.store(
                push_finished_hook.load(Ordering::Acquire),
                Ordering::Release,
            );
            *pusher_handle_hook.lock().unwrap() = Some(h);
        }));

        decoder.flush().unwrap();
        assert!(
            !finished_during_flush.load(Ordering::Acquire),
            "concurrent push(keyframe) must block behind flush() until AMediaCodec_flush finishes"
        );

        let pushed = pusher_handle
            .lock()
            .unwrap()
            .take()
            .expect("pusher spawned")
            .join()
            .unwrap();
        assert!(pushed);

        // Post-flush keyframe must survive flush and reach AMediaCodec.
        let deadline = std::time::Instant::now() + Duration::from_secs(1);
        while sys::mock::codec_mock().data.lock().unwrap().inputs.len() < 2
            && std::time::Instant::now() < deadline
        {
            thread::sleep(Duration::from_millis(2));
        }
        {
            let data = sys::mock::codec_mock().data.lock().unwrap();
            assert_eq!(data.inputs.len(), 2);
            assert_eq!(data.inputs[1].pts_us, 200);
            assert_ne!(data.inputs[1].flags & AMEDIACODEC_BUFFER_FLAG_KEY_FRAME, 0);
        }

        drop(sys::mock::codec_mock().on_flush.lock().unwrap().take());
        decoder.close();
    }
}
