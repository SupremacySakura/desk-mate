//! Hand-written minimal Android NDK media/audio/window/log `extern "C"` bindings.
//!
//! Zero external `-sys` crate dependencies. On non-Android hosts a thread-safe
//! mock backend is compiled so unit and integration tests can exercise full
//! decoder/audio lifecycle and error-recovery paths via `cargo test`.
//!
//! Intentionally links only `mediandk`, `android`, `aaudio`, and `log` on
//! Android (never `EGL` or `GLESv2`).

#![allow(non_camel_case_types, non_snake_case, dead_code)]

use std::ffi::{c_char, c_int, c_long, c_void, CStr};

// ---------------------------------------------------------------------------
// Opaque NDK types & ABI structs
// ---------------------------------------------------------------------------

#[repr(C)]
pub struct ANativeWindow {
    _private: [u8; 0],
}

#[repr(C)]
pub struct AMediaFormat {
    _private: [u8; 0],
}

#[repr(C)]
pub struct AMediaCodec {
    _private: [u8; 0],
}

#[repr(C)]
pub struct AMediaCrypto {
    _private: [u8; 0],
}

#[repr(C)]
pub struct AAudioStreamBuilder {
    _private: [u8; 0],
}

#[repr(C)]
pub struct AAudioStream {
    _private: [u8; 0],
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
pub struct AMediaCodecBufferInfo {
    pub offset: i32,
    pub size: i32,
    pub presentationTimeUs: i64,
    pub flags: u32,
}

// ---------------------------------------------------------------------------
// Scalar type aliases & callback function pointers
// ---------------------------------------------------------------------------

pub type media_status_t = i32;
pub type aaudio_result_t = i32;
pub type aaudio_direction_t = i32;
pub type aaudio_format_t = i32;
pub type aaudio_sharing_mode_t = i32;
pub type aaudio_performance_mode_t = i32;
pub type aaudio_usage_t = i32;
pub type aaudio_input_preset_t = i32;
pub type aaudio_data_callback_result_t = i32;

pub type AAudioStream_dataCallback = Option<
    unsafe extern "C" fn(
        stream: *mut AAudioStream,
        user_data: *mut c_void,
        audio_data: *mut c_void,
        num_frames: i32,
    ) -> aaudio_data_callback_result_t,
>;

pub type AAudioStream_errorCallback = Option<
    unsafe extern "C" fn(stream: *mut AAudioStream, user_data: *mut c_void, error: aaudio_result_t),
>;

pub type ANativeWindow_setFrameRate_fn =
    unsafe extern "C" fn(window: *mut ANativeWindow, frame_rate: f32, compatibility: i8) -> i32;

pub type AAudioStreamBuilder_setUsage_fn =
    unsafe extern "C" fn(builder: *mut AAudioStreamBuilder, usage: aaudio_usage_t);

// ---------------------------------------------------------------------------
// Android NDK constants
// ---------------------------------------------------------------------------

// android/log.h
pub const ANDROID_LOG_INFO: c_int = 4;
pub const ANDROID_LOG_WARN: c_int = 5;
pub const ANDROID_LOG_ERROR: c_int = 6;

// android/native_window.h
pub const ANATIVEWINDOW_FRAME_RATE_COMPATIBILITY_FIXED_SOURCE: i8 = 1;

// media/NdkMediaError.h & NdkMediaCodec.h
pub const AMEDIA_OK: media_status_t = 0;
pub const AMEDIACODEC_BUFFER_FLAG_KEY_FRAME: u32 = 1;
pub const AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM: u32 = 4;
pub const AMEDIACODEC_INFO_TRY_AGAIN_LATER: isize = -1;
pub const AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED: isize = -2;
pub const AMEDIACODEC_INFO_OUTPUT_BUFFERS_CHANGED: isize = -3;

// media/NdkMediaFormat.h standard keys
pub const AMEDIAFORMAT_KEY_MIME: &CStr = c"mime";
pub const AMEDIAFORMAT_KEY_WIDTH: &CStr = c"width";
pub const AMEDIAFORMAT_KEY_HEIGHT: &CStr = c"height";
pub const AMEDIAFORMAT_KEY_MAX_INPUT_SIZE: &CStr = c"max-input-size";
pub const AMEDIAFORMAT_KEY_FRAME_RATE: &CStr = c"frame-rate";
pub const AMEDIAFORMAT_KEY_COLOR_RANGE: &CStr = c"color-range";
pub const AMEDIAFORMAT_KEY_COLOR_STANDARD: &CStr = c"color-standard";
pub const AMEDIAFORMAT_KEY_COLOR_TRANSFER: &CStr = c"color-transfer";
pub const AMEDIAFORMAT_KEY_LOW_LATENCY: &CStr = c"low-latency";
pub const AMEDIAFORMAT_KEY_PRIORITY: &CStr = c"priority";
pub const AMEDIAFORMAT_KEY_OPERATING_RATE: &CStr = c"operating-rate";

// aaudio/AAudio.h
pub const AAUDIO_OK: aaudio_result_t = 0;
pub const AAUDIO_DIRECTION_OUTPUT: aaudio_direction_t = 0;
pub const AAUDIO_DIRECTION_INPUT: aaudio_direction_t = 1;
pub const AAUDIO_FORMAT_PCM_I16: aaudio_format_t = 1;
pub const AAUDIO_SHARING_MODE_EXCLUSIVE: aaudio_sharing_mode_t = 0;
pub const AAUDIO_SHARING_MODE_SHARED: aaudio_sharing_mode_t = 1;
pub const AAUDIO_PERFORMANCE_MODE_NONE: aaudio_performance_mode_t = 10;
pub const AAUDIO_PERFORMANCE_MODE_POWER_SAVING: aaudio_performance_mode_t = 11;
pub const AAUDIO_PERFORMANCE_MODE_LOW_LATENCY: aaudio_performance_mode_t = 12;
pub const AAUDIO_USAGE_GAME: aaudio_usage_t = 14;
pub const AAUDIO_INPUT_PRESET_VOICE_COMMUNICATION: aaudio_input_preset_t = 7;
pub const AAUDIO_CALLBACK_RESULT_CONTINUE: aaudio_data_callback_result_t = 0;
pub const AAUDIO_CALLBACK_RESULT_STOP: aaudio_data_callback_result_t = 1;

// ---------------------------------------------------------------------------
// Real Android NDK bindings
// ---------------------------------------------------------------------------

#[cfg(target_os = "android")]
mod android_impl {
    use super::*;
    use std::sync::OnceLock;

    const CLOCK_MONOTONIC: c_int = 1;
    const PRIO_PROCESS: c_int = 0;

    #[repr(C)]
    struct Timespec {
        tv_sec: c_long,
        tv_nsec: c_long,
    }

    #[cfg(target_pointer_width = "64")]
    const fn rtld_default() -> *mut c_void {
        std::ptr::null_mut()
    }

    #[cfg(target_pointer_width = "32")]
    const fn rtld_default() -> *mut c_void {
        0xffff_ffff_usize as *mut c_void
    }

    #[link(name = "mediandk")]
    extern "C" {
        pub fn AMediaFormat_new() -> *mut AMediaFormat;
        pub fn AMediaFormat_delete(format: *mut AMediaFormat) -> media_status_t;
        pub fn AMediaFormat_setString(
            format: *mut AMediaFormat,
            name: *const c_char,
            value: *const c_char,
        );
        pub fn AMediaFormat_setInt32(format: *mut AMediaFormat, name: *const c_char, value: i32);
        pub fn AMediaFormat_getInt32(
            format: *mut AMediaFormat,
            name: *const c_char,
            out: *mut i32,
        ) -> bool;

        pub fn AMediaCodec_createCodecByName(name: *const c_char) -> *mut AMediaCodec;
        pub fn AMediaCodec_createDecoderByType(mime_type: *const c_char) -> *mut AMediaCodec;
        pub fn AMediaCodec_delete(codec: *mut AMediaCodec) -> media_status_t;
        pub fn AMediaCodec_configure(
            codec: *mut AMediaCodec,
            format: *const AMediaFormat,
            surface: *mut ANativeWindow,
            crypto: *mut AMediaCrypto,
            flags: u32,
        ) -> media_status_t;
        pub fn AMediaCodec_setOutputSurface(
            codec: *mut AMediaCodec,
            surface: *mut ANativeWindow,
        ) -> media_status_t;
        pub fn AMediaCodec_start(codec: *mut AMediaCodec) -> media_status_t;
        pub fn AMediaCodec_stop(codec: *mut AMediaCodec) -> media_status_t;
        pub fn AMediaCodec_flush(codec: *mut AMediaCodec) -> media_status_t;
        pub fn AMediaCodec_getInputBuffer(
            codec: *mut AMediaCodec,
            idx: usize,
            out_size: *mut usize,
        ) -> *mut u8;
        pub fn AMediaCodec_dequeueInputBuffer(codec: *mut AMediaCodec, timeout_us: i64) -> isize;
        pub fn AMediaCodec_queueInputBuffer(
            codec: *mut AMediaCodec,
            idx: usize,
            offset: c_long,
            size: usize,
            time: u64,
            flags: u32,
        ) -> media_status_t;
        pub fn AMediaCodec_dequeueOutputBuffer(
            codec: *mut AMediaCodec,
            info: *mut AMediaCodecBufferInfo,
            timeout_us: i64,
        ) -> isize;
        pub fn AMediaCodec_getOutputFormat(codec: *mut AMediaCodec) -> *mut AMediaFormat;
        pub fn AMediaCodec_releaseOutputBuffer(
            codec: *mut AMediaCodec,
            idx: usize,
            render: bool,
        ) -> media_status_t;
        pub fn AMediaCodec_releaseOutputBufferAtTime(
            codec: *mut AMediaCodec,
            idx: usize,
            timestamp_ns: i64,
        ) -> media_status_t;
    }

    #[link(name = "android")]
    extern "C" {
        pub fn ANativeWindow_acquire(window: *mut ANativeWindow);
        pub fn ANativeWindow_release(window: *mut ANativeWindow);
    }

    #[link(name = "aaudio")]
    extern "C" {
        pub fn AAudio_convertResultToText(return_code: aaudio_result_t) -> *const c_char;
        pub fn AAudio_createStreamBuilder(
            builder: *mut *mut AAudioStreamBuilder,
        ) -> aaudio_result_t;
        pub fn AAudioStreamBuilder_setDirection(
            builder: *mut AAudioStreamBuilder,
            direction: aaudio_direction_t,
        );
        pub fn AAudioStreamBuilder_setSampleRate(
            builder: *mut AAudioStreamBuilder,
            sample_rate: i32,
        );
        pub fn AAudioStreamBuilder_setChannelCount(
            builder: *mut AAudioStreamBuilder,
            channel_count: i32,
        );
        pub fn AAudioStreamBuilder_setFormat(
            builder: *mut AAudioStreamBuilder,
            format: aaudio_format_t,
        );
        pub fn AAudioStreamBuilder_setSharingMode(
            builder: *mut AAudioStreamBuilder,
            sharing_mode: aaudio_sharing_mode_t,
        );
        pub fn AAudioStreamBuilder_setPerformanceMode(
            builder: *mut AAudioStreamBuilder,
            mode: aaudio_performance_mode_t,
        );
        pub fn AAudioStreamBuilder_setDataCallback(
            builder: *mut AAudioStreamBuilder,
            callback: AAudioStream_dataCallback,
            user_data: *mut c_void,
        );
        pub fn AAudioStreamBuilder_setErrorCallback(
            builder: *mut AAudioStreamBuilder,
            callback: AAudioStream_errorCallback,
            user_data: *mut c_void,
        );
        pub fn AAudioStreamBuilder_openStream(
            builder: *mut AAudioStreamBuilder,
            stream: *mut *mut AAudioStream,
        ) -> aaudio_result_t;
        pub fn AAudioStreamBuilder_delete(builder: *mut AAudioStreamBuilder) -> aaudio_result_t;
        pub fn AAudioStream_close(stream: *mut AAudioStream) -> aaudio_result_t;
        pub fn AAudioStream_requestStart(stream: *mut AAudioStream) -> aaudio_result_t;
        pub fn AAudioStream_requestStop(stream: *mut AAudioStream) -> aaudio_result_t;
        pub fn AAudioStream_setBufferSizeInFrames(
            stream: *mut AAudioStream,
            num_frames: i32,
        ) -> aaudio_result_t;
        pub fn AAudioStream_getBufferSizeInFrames(stream: *mut AAudioStream) -> i32;
        pub fn AAudioStream_getFramesPerBurst(stream: *mut AAudioStream) -> i32;
        pub fn AAudioStream_getBufferCapacityInFrames(stream: *mut AAudioStream) -> i32;
        pub fn AAudioStream_getSharingMode(stream: *mut AAudioStream) -> aaudio_sharing_mode_t;
        pub fn AAudioStream_getPerformanceMode(
            stream: *mut AAudioStream,
        ) -> aaudio_performance_mode_t;
    }

    #[link(name = "log")]
    extern "C" {
        pub fn __android_log_write(prio: c_int, tag: *const c_char, text: *const c_char) -> c_int;
    }

    extern "C" {
        fn dlsym(handle: *mut c_void, symbol: *const c_char) -> *mut c_void;
        fn clock_gettime(clk_id: c_int, tp: *mut Timespec) -> c_int;
        fn pthread_self() -> usize;
        fn pthread_setname_np(thread: usize, name: *const c_char) -> c_int;
        fn setpriority(which: c_int, who: u32, prio: c_int) -> c_int;
        fn write(fd: c_int, buf: *const c_void, count: usize) -> isize;
    }

    /// Resolves `ANativeWindow_setFrameRate` (API 30+) lazily via `dlsym(RTLD_DEFAULT, ...)`.
    pub fn resolve_set_frame_rate() -> Option<ANativeWindow_setFrameRate_fn> {
        static FN: OnceLock<Option<ANativeWindow_setFrameRate_fn>> = OnceLock::new();
        *FN.get_or_init(|| {
            // SAFETY: `dlsym` with `RTLD_DEFAULT` and a static NUL-terminated symbol name
            // is safe; if present, `ANativeWindow_setFrameRate` has the exact NDK ABI signature.
            unsafe {
                let sym = dlsym(rtld_default(), c"ANativeWindow_setFrameRate".as_ptr());
                if sym.is_null() {
                    None
                } else {
                    Some(std::mem::transmute::<
                        *mut c_void,
                        ANativeWindow_setFrameRate_fn,
                    >(sym))
                }
            }
        })
    }

    /// Resolves `AAudioStreamBuilder_setUsage` (API 28+) lazily via `dlsym(RTLD_DEFAULT, ...)`.
    /// Required so binaries built against API 26 NDK stubs still load on API 26-27 devices
    /// while enabling `AAUDIO_USAGE_GAME` on API 28+.
    ///
    /// # Safety
    /// `builder` must be a live AAudio builder.
    pub unsafe fn aaudio_stream_builder_set_usage(
        builder: *mut AAudioStreamBuilder,
        usage: aaudio_usage_t,
    ) {
        static FN: OnceLock<Option<AAudioStreamBuilder_setUsage_fn>> = OnceLock::new();
        let resolved = *FN.get_or_init(|| {
            // SAFETY: `dlsym` with `RTLD_DEFAULT` and a static NUL-terminated symbol name.
            let sym = dlsym(rtld_default(), c"AAudioStreamBuilder_setUsage".as_ptr());
            if sym.is_null() {
                None
            } else {
                Some(std::mem::transmute::<
                    *mut c_void,
                    AAudioStreamBuilder_setUsage_fn,
                >(sym))
            }
        });
        if let Some(f) = resolved {
            f(builder, usage);
        }
    }

    /// Applies the input preset on API 28 and later.
    ///
    /// # Safety
    /// `builder` must be a live AAudio builder.
    pub unsafe fn AAudioStreamBuilder_setInputPreset(
        builder: *mut AAudioStreamBuilder,
        input_preset: aaudio_input_preset_t,
    ) {
        type SetInputPreset = unsafe extern "C" fn(*mut AAudioStreamBuilder, aaudio_input_preset_t);
        static FUNCTION: OnceLock<Option<SetInputPreset>> = OnceLock::new();
        let resolved = FUNCTION.get_or_init(|| {
            let entry = unsafe {
                dlsym(
                    rtld_default(),
                    c"AAudioStreamBuilder_setInputPreset".as_ptr(),
                )
            };
            if entry.is_null() {
                None
            } else {
                Some(unsafe { std::mem::transmute::<*mut c_void, SetInputPreset>(entry) })
            }
        });
        if let Some(apply) = resolved {
            unsafe { apply(builder, input_preset) };
        }
    }

    pub fn monotonic_now_ns() -> i64 {
        let mut ts = Timespec {
            tv_sec: 0,
            tv_nsec: 0,
        };
        // SAFETY: `ts` is a valid stack `Timespec`.
        unsafe {
            let _ = clock_gettime(CLOCK_MONOTONIC, &mut ts);
        }
        #[cfg(target_pointer_width = "64")]
        let (seconds, nanoseconds) = (ts.tv_sec, ts.tv_nsec);
        #[cfg(target_pointer_width = "32")]
        let (seconds, nanoseconds) = (i64::from(ts.tv_sec), i64::from(ts.tv_nsec));
        seconds
            .saturating_mul(1_000_000_000)
            .saturating_add(nanoseconds)
    }

    pub fn set_current_thread_name(name: &CStr) {
        // SAFETY: `pthread_self()` returns the calling thread handle and `name` is NUL-terminated.
        unsafe {
            let _ = pthread_setname_np(pthread_self(), name.as_ptr());
        }
    }

    pub fn set_decoder_thread_priority() {
        // SAFETY: Setting nice value -8 for the calling thread (who = 0).
        unsafe {
            let _ = setpriority(PRIO_PROCESS, 0, -8);
        }
    }

    pub fn write_wake_fd(fd: c_int) -> isize {
        if fd < 0 {
            return 0;
        }
        let value: u64 = 1;
        // SAFETY: `value` is a valid 8-byte buffer on the stack.
        unsafe {
            write(
                fd,
                (&value as *const u64).cast::<c_void>(),
                std::mem::size_of::<u64>(),
            )
        }
    }
}

// ---------------------------------------------------------------------------
// Host mock / stub backend (non-Android targets for `cargo test`)
// ---------------------------------------------------------------------------

#[cfg(not(target_os = "android"))]
pub mod mock {
    use super::*;
    use std::collections::VecDeque;
    use std::sync::atomic::{AtomicBool, AtomicI32, AtomicUsize, Ordering};
    use std::sync::{Mutex, MutexGuard, OnceLock};
    use std::time::{Duration, Instant};

    #[derive(Debug, Clone, PartialEq, Eq)]
    pub struct RecordedInput {
        pub pts_us: u64,
        pub flags: u32,
        pub first_byte: u8,
        pub size: usize,
    }

    #[derive(Debug, Clone, Default)]
    pub struct MockFormat {
        pub mime: String,
        pub width: i32,
        pub height: i32,
        pub max_input_size: i32,
        pub frame_rate: i32,
        pub color_range: i32,
        pub color_transfer: i32,
        pub color_standard: i32,
        pub low_latency: i32,
        pub priority: i32,
        pub operating_rate: i32,
    }

    impl MockFormat {
        pub fn new_unset() -> Self {
            Self {
                color_range: -1,
                color_transfer: -1,
                color_standard: -1,
                low_latency: -1,
                priority: -1,
                operating_rate: -1,
                ..Self::default()
            }
        }
    }

    #[derive(Debug, Default)]
    pub struct CodecMockData {
        pub inputs: Vec<RecordedInput>,
        pub staging_buffer: Vec<u8>,
        pub last_pts_us: u64,
        pub output_format_width: i32,
        pub output_format_height: i32,
        pub configured_formats: Vec<MockFormat>,
        pub configured_color_range: i32,
        pub configured_color_transfer: i32,
        pub configured_color_standard: i32,
        pub configured_max_input_size: i32,
        pub configured_frame_rate: i32,
        pub configured_low_latency: i32,
        pub configured_priority: i32,
        pub configured_operating_rate: i32,
        pub configured_mime: String,
        pub last_created_by_name: String,
        pub create_by_type_calls: usize,
        pub output_surfaces: Vec<usize>,
        pub flush_calls: usize,
        pub stop_calls: usize,
        pub delete_calls: usize,
        pub window_acquire_calls: usize,
        pub window_release_calls: usize,
        pub set_frame_rate_calls: Vec<(f32, i8)>,
        pub pending_outputs: VecDeque<AMediaCodecBufferInfo>,
    }

    pub struct CodecMockState {
        pub stall_input: AtomicBool,
        pub fail_next_dequeue: AtomicBool,
        pub fail_next_queue: AtomicBool,
        pub small_next_buffer: AtomicBool,
        pub fail_next_create_by_name: AtomicBool,
        pub fail_configure_with_low_latency: AtomicBool,
        pub fail_next_configure: AtomicBool,
        pub fail_next_start: AtomicBool,
        pub fail_next_flush: AtomicBool,
        pub fail_next_set_output_surface: AtomicBool,
        pub emit_output_count: AtomicI32,
        pub emit_eos_next: AtomicBool,
        pub emit_format_changed_next: AtomicBool,
        pub dequeue_calls: AtomicI32,
        pub returned_empty_slots: AtomicI32,
        pub data: Mutex<CodecMockData>,
        pub on_flush: Mutex<Option<Box<dyn FnOnce() + Send>>>,
    }

    impl CodecMockState {
        fn new() -> Self {
            Self {
                stall_input: AtomicBool::new(false),
                fail_next_dequeue: AtomicBool::new(false),
                fail_next_queue: AtomicBool::new(false),
                small_next_buffer: AtomicBool::new(false),
                fail_next_create_by_name: AtomicBool::new(false),
                fail_configure_with_low_latency: AtomicBool::new(false),
                fail_next_configure: AtomicBool::new(false),
                fail_next_start: AtomicBool::new(false),
                fail_next_flush: AtomicBool::new(false),
                fail_next_set_output_surface: AtomicBool::new(false),
                emit_output_count: AtomicI32::new(0),
                emit_eos_next: AtomicBool::new(false),
                emit_format_changed_next: AtomicBool::new(false),
                dequeue_calls: AtomicI32::new(0),
                returned_empty_slots: AtomicI32::new(0),
                data: Mutex::new(CodecMockData {
                    staging_buffer: vec![0u8; 4096],
                    configured_color_range: -1,
                    configured_color_transfer: -1,
                    configured_color_standard: -1,
                    configured_max_input_size: -1,
                    configured_frame_rate: -1,
                    configured_low_latency: -1,
                    configured_priority: -1,
                    configured_operating_rate: -1,
                    ..CodecMockData::default()
                }),
                on_flush: Mutex::new(None),
            }
        }

        pub fn reset(&self) {
            self.stall_input.store(false, Ordering::Release);
            self.fail_next_dequeue.store(false, Ordering::Release);
            self.fail_next_queue.store(false, Ordering::Release);
            self.small_next_buffer.store(false, Ordering::Release);
            self.fail_next_create_by_name
                .store(false, Ordering::Release);
            self.fail_configure_with_low_latency
                .store(false, Ordering::Release);
            self.fail_next_configure.store(false, Ordering::Release);
            self.fail_next_start.store(false, Ordering::Release);
            self.fail_next_flush.store(false, Ordering::Release);
            self.fail_next_set_output_surface
                .store(false, Ordering::Release);
            self.emit_output_count.store(0, Ordering::Release);
            self.emit_eos_next.store(false, Ordering::Release);
            self.emit_format_changed_next
                .store(false, Ordering::Release);
            self.dequeue_calls.store(0, Ordering::Release);
            self.returned_empty_slots.store(0, Ordering::Release);
            if let Ok(mut hook) = self.on_flush.lock() {
                *hook = None;
            }
            if let Ok(mut d) = self.data.lock() {
                *d = CodecMockData {
                    staging_buffer: vec![0u8; 4096],
                    configured_color_range: -1,
                    configured_color_transfer: -1,
                    configured_color_standard: -1,
                    configured_max_input_size: -1,
                    configured_frame_rate: -1,
                    configured_low_latency: -1,
                    configured_priority: -1,
                    configured_operating_rate: -1,
                    ..CodecMockData::default()
                };
            }
        }
    }

    pub struct AudioMockData {
        pub open_attempts: Vec<(
            aaudio_sharing_mode_t,
            aaudio_performance_mode_t,
            aaudio_usage_t,
        )>,
        pub requested_buffer_size_frames: Vec<i32>,
        pub sample_rate: i32,
        pub channel_count: i32,
        pub direction: aaudio_direction_t,
        pub format: aaudio_format_t,
        pub input_preset: aaudio_input_preset_t,
        pub start_calls: usize,
        pub stop_calls: usize,
        pub close_calls: usize,
        pub active_stream_ptr: usize,
        pub last_data_callback: AAudioStream_dataCallback,
        pub last_error_callback: AAudioStream_errorCallback,
        pub last_user_data: usize,
    }

    impl Default for AudioMockData {
        fn default() -> Self {
            Self {
                open_attempts: Vec::new(),
                requested_buffer_size_frames: Vec::new(),
                sample_rate: 0,
                channel_count: 0,
                direction: -1,
                format: -1,
                input_preset: -1,
                start_calls: 0,
                stop_calls: 0,
                close_calls: 0,
                active_stream_ptr: 0,
                last_data_callback: None,
                last_error_callback: None,
                last_user_data: 0,
            }
        }
    }

    pub struct AudioMockState {
        pub fail_exclusive_open: AtomicBool,
        pub fail_all_open: AtomicBool,
        pub fail_request_start: AtomicBool,
        pub frames_per_burst: AtomicI32,
        pub buffer_capacity_frames: AtomicI32,
        pub actual_sharing_override: AtomicI32,
        pub actual_perf_override: AtomicI32,
        pub data: Mutex<AudioMockData>,
    }

    impl AudioMockState {
        fn new() -> Self {
            Self {
                fail_exclusive_open: AtomicBool::new(false),
                fail_all_open: AtomicBool::new(false),
                fail_request_start: AtomicBool::new(false),
                frames_per_burst: AtomicI32::new(192),
                buffer_capacity_frames: AtomicI32::new(1920),
                actual_sharing_override: AtomicI32::new(-1),
                actual_perf_override: AtomicI32::new(-1),
                data: Mutex::new(AudioMockData::default()),
            }
        }

        pub fn reset(&self) {
            self.fail_exclusive_open.store(false, Ordering::Release);
            self.fail_all_open.store(false, Ordering::Release);
            self.fail_request_start.store(false, Ordering::Release);
            self.frames_per_burst.store(192, Ordering::Release);
            self.buffer_capacity_frames.store(1920, Ordering::Release);
            self.actual_sharing_override.store(-1, Ordering::Release);
            self.actual_perf_override.store(-1, Ordering::Release);
            if let Ok(mut d) = self.data.lock() {
                *d = AudioMockData::default();
            }
        }

        /// Invokes the last registered AAudio data callback on the mock stream.
        pub fn invoke_data_callback(&self, audio_data: &mut [u8], num_frames: i32) -> i32 {
            let (cb, stream_ptr, user_data) = {
                let d = self.data.lock().unwrap();
                (d.last_data_callback, d.active_stream_ptr, d.last_user_data)
            };
            if let Some(f) = cb {
                // SAFETY: Caller provides valid mutable buffer and stream is active.
                unsafe {
                    f(
                        stream_ptr as *mut AAudioStream,
                        user_data as *mut c_void,
                        audio_data.as_mut_ptr().cast::<c_void>(),
                        num_frames,
                    )
                }
            } else {
                AAUDIO_CALLBACK_RESULT_STOP
            }
        }

        /// Invokes the last registered AAudio error callback on the mock stream.
        pub fn invoke_error_callback(&self, error: aaudio_result_t) {
            let (cb, stream_ptr, user_data) = {
                let d = self.data.lock().unwrap();
                (d.last_error_callback, d.active_stream_ptr, d.last_user_data)
            };
            if let Some(f) = cb {
                // SAFETY: Stream callback pointer is valid while open.
                unsafe {
                    f(
                        stream_ptr as *mut AAudioStream,
                        user_data as *mut c_void,
                        error,
                    )
                }
            }
        }
    }

    pub fn codec_mock() -> &'static CodecMockState {
        static STATE: OnceLock<CodecMockState> = OnceLock::new();
        STATE.get_or_init(CodecMockState::new)
    }

    pub fn audio_mock() -> &'static AudioMockState {
        static STATE: OnceLock<AudioMockState> = OnceLock::new();
        STATE.get_or_init(AudioMockState::new)
    }

    /// Serializes host tests sharing the process-global mock backend.
    pub fn test_lock() -> MutexGuard<'static, ()> {
        static LOCK: OnceLock<Mutex<()>> = OnceLock::new();
        LOCK.get_or_init(|| Mutex::new(()))
            .lock()
            .unwrap_or_else(|e| e.into_inner())
    }

    pub fn reset_all_mocks() {
        codec_mock().reset();
        audio_mock().reset();
    }

    #[derive(Default)]
    pub(crate) struct MockStreamInner {
        sharing_mode: aaudio_sharing_mode_t,
        perf_mode: aaudio_performance_mode_t,
        frames_per_burst: i32,
        buffer_capacity: i32,
        buffer_size: i32,
    }

    #[derive(Default)]
    pub(crate) struct MockBuilderInner {
        direction: aaudio_direction_t,
        sample_rate: i32,
        channel_count: i32,
        format: aaudio_format_t,
        input_preset: aaudio_input_preset_t,
        sharing_mode: aaudio_sharing_mode_t,
        perf_mode: aaudio_performance_mode_t,
        usage: aaudio_usage_t,
        data_cb: AAudioStream_dataCallback,
        error_cb: AAudioStream_errorCallback,
        user_data: *mut c_void,
        error_user_data: *mut c_void,
    }

    pub(crate) struct MockCodecInner {
        _id: usize,
    }

    static NEXT_CODEC_ID: AtomicUsize = AtomicUsize::new(1);

    pub(crate) fn monotonic_now_ns() -> i64 {
        static EPOCH: OnceLock<Instant> = OnceLock::new();
        let epoch = EPOCH.get_or_init(Instant::now);
        epoch.elapsed().as_nanos().min(i64::MAX as u128) as i64
    }

    pub(crate) unsafe fn AMediaFormat_new() -> *mut AMediaFormat {
        Box::into_raw(Box::new(MockFormat::new_unset())).cast::<AMediaFormat>()
    }

    pub(crate) unsafe fn AMediaFormat_delete(format: *mut AMediaFormat) -> media_status_t {
        if !format.is_null() {
            drop(Box::from_raw(format.cast::<MockFormat>()));
        }
        AMEDIA_OK
    }

    pub(crate) unsafe fn AMediaFormat_setString(
        format: *mut AMediaFormat,
        name: *const c_char,
        value: *const c_char,
    ) {
        if format.is_null() || name.is_null() || value.is_null() {
            return;
        }
        let fmt = &mut *format.cast::<MockFormat>();
        let key = CStr::from_ptr(name).to_string_lossy();
        let val = CStr::from_ptr(value).to_string_lossy().into_owned();
        if key == "mime" {
            fmt.mime = val;
        }
    }

    pub(crate) unsafe fn AMediaFormat_setInt32(
        format: *mut AMediaFormat,
        name: *const c_char,
        value: i32,
    ) {
        if format.is_null() || name.is_null() {
            return;
        }
        let fmt = &mut *format.cast::<MockFormat>();
        match CStr::from_ptr(name).to_str().unwrap_or("") {
            "width" => fmt.width = value,
            "height" => fmt.height = value,
            "max-input-size" => fmt.max_input_size = value,
            "frame-rate" => fmt.frame_rate = value,
            "color-range" => fmt.color_range = value,
            "color-transfer" => fmt.color_transfer = value,
            "color-standard" => fmt.color_standard = value,
            "low-latency" => fmt.low_latency = value,
            "priority" => fmt.priority = value,
            "operating-rate" => fmt.operating_rate = value,
            _ => {}
        }
    }

    pub(crate) unsafe fn AMediaFormat_getInt32(
        format: *mut AMediaFormat,
        name: *const c_char,
        out: *mut i32,
    ) -> bool {
        if format.is_null() || name.is_null() || out.is_null() {
            return false;
        }
        let fmt = &*format.cast::<MockFormat>();
        match CStr::from_ptr(name).to_str().unwrap_or("") {
            "width" => {
                *out = fmt.width;
                true
            }
            "height" => {
                *out = fmt.height;
                true
            }
            _ => false,
        }
    }

    pub(crate) unsafe fn AMediaCodec_createCodecByName(name: *const c_char) -> *mut AMediaCodec {
        let state = codec_mock();
        if state.fail_next_create_by_name.swap(false, Ordering::AcqRel) {
            return std::ptr::null_mut();
        }
        let mut d = state.data.lock().unwrap();
        d.last_created_by_name = if name.is_null() {
            String::new()
        } else {
            CStr::from_ptr(name).to_string_lossy().into_owned()
        };
        let id = NEXT_CODEC_ID.fetch_add(1, Ordering::Relaxed);
        Box::into_raw(Box::new(MockCodecInner { _id: id })).cast::<AMediaCodec>()
    }

    pub(crate) unsafe fn AMediaCodec_createDecoderByType(
        _mime_type: *const c_char,
    ) -> *mut AMediaCodec {
        let state = codec_mock();
        let mut d = state.data.lock().unwrap();
        d.create_by_type_calls += 1;
        let id = NEXT_CODEC_ID.fetch_add(1, Ordering::Relaxed);
        Box::into_raw(Box::new(MockCodecInner { _id: id })).cast::<AMediaCodec>()
    }

    pub(crate) unsafe fn AMediaCodec_configure(
        _codec: *mut AMediaCodec,
        format: *const AMediaFormat,
        surface: *mut ANativeWindow,
        _crypto: *mut AMediaCrypto,
        _flags: u32,
    ) -> media_status_t {
        let state = codec_mock();
        if state.fail_next_configure.swap(false, Ordering::AcqRel) {
            return -10001;
        }
        if !format.is_null() {
            let fmt = (*format.cast::<MockFormat>()).clone();
            let has_ll = fmt.low_latency > 0;
            let mut d = state.data.lock().unwrap();
            d.configured_mime = fmt.mime.clone();
            d.configured_color_range = fmt.color_range;
            d.configured_color_transfer = fmt.color_transfer;
            d.configured_color_standard = fmt.color_standard;
            d.configured_max_input_size = fmt.max_input_size;
            d.configured_frame_rate = fmt.frame_rate;
            d.configured_low_latency = fmt.low_latency;
            d.configured_priority = fmt.priority;
            d.configured_operating_rate = fmt.operating_rate;
            d.configured_formats.push(fmt);
            d.output_surfaces.push(surface as usize);
            drop(d);
            if has_ll
                && state
                    .fail_configure_with_low_latency
                    .load(Ordering::Acquire)
            {
                return -10002;
            }
        }
        AMEDIA_OK
    }

    pub(crate) unsafe fn AMediaCodec_setOutputSurface(
        _codec: *mut AMediaCodec,
        surface: *mut ANativeWindow,
    ) -> media_status_t {
        let state = codec_mock();
        if state
            .fail_next_set_output_surface
            .swap(false, Ordering::AcqRel)
        {
            return -10003;
        }
        let mut d = state.data.lock().unwrap();
        d.output_surfaces.push(surface as usize);
        AMEDIA_OK
    }

    pub(crate) unsafe fn AMediaCodec_start(_codec: *mut AMediaCodec) -> media_status_t {
        let state = codec_mock();
        if state.fail_next_start.swap(false, Ordering::AcqRel) {
            return -10004;
        }
        AMEDIA_OK
    }

    pub(crate) unsafe fn AMediaCodec_stop(_codec: *mut AMediaCodec) -> media_status_t {
        codec_mock()
            .data
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .stop_calls += 1;
        AMEDIA_OK
    }

    pub(crate) unsafe fn AMediaCodec_flush(_codec: *mut AMediaCodec) -> media_status_t {
        let state = codec_mock();
        state.data.lock().unwrap().flush_calls += 1;
        let hook = state.on_flush.lock().unwrap().take();
        if let Some(f) = hook {
            f();
        }
        if state.fail_next_flush.swap(false, Ordering::AcqRel) {
            return -10005;
        }
        AMEDIA_OK
    }

    pub(crate) unsafe fn AMediaCodec_delete(codec: *mut AMediaCodec) -> media_status_t {
        codec_mock()
            .data
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .delete_calls += 1;
        if !codec.is_null() {
            drop(Box::from_raw(codec.cast::<MockCodecInner>()));
        }
        AMEDIA_OK
    }

    pub(crate) unsafe fn AMediaCodec_dequeueInputBuffer(
        _codec: *mut AMediaCodec,
        _timeout_us: i64,
    ) -> isize {
        let state = codec_mock();
        state.dequeue_calls.fetch_add(1, Ordering::AcqRel);
        if state.fail_next_dequeue.swap(false, Ordering::AcqRel) {
            return -10000;
        }
        if state.stall_input.load(Ordering::Acquire) {
            std::thread::sleep(Duration::from_millis(1));
            return AMEDIACODEC_INFO_TRY_AGAIN_LATER;
        }
        0
    }

    pub(crate) unsafe fn AMediaCodec_getInputBuffer(
        _codec: *mut AMediaCodec,
        _idx: usize,
        out_size: *mut usize,
    ) -> *mut u8 {
        let state = codec_mock();
        let mut d = state.data.lock().unwrap();
        if state.small_next_buffer.swap(false, Ordering::AcqRel) {
            if !out_size.is_null() {
                *out_size = 1;
            }
            return d.staging_buffer.as_mut_ptr();
        }
        if !out_size.is_null() {
            *out_size = d.staging_buffer.len();
        }
        d.staging_buffer.as_mut_ptr()
    }

    pub(crate) unsafe fn AMediaCodec_queueInputBuffer(
        _codec: *mut AMediaCodec,
        _idx: usize,
        _offset: c_long,
        size: usize,
        time: u64,
        flags: u32,
    ) -> media_status_t {
        let state = codec_mock();
        if state.fail_next_queue.swap(false, Ordering::AcqRel) {
            return -10000;
        }
        if size == 0 && time == 0 && flags == 0 {
            state.returned_empty_slots.fetch_add(1, Ordering::Relaxed);
            return AMEDIA_OK;
        }
        let mut d = state.data.lock().unwrap();
        let first_byte = if size > 0 { d.staging_buffer[0] } else { 0 };
        d.inputs.push(RecordedInput {
            pts_us: time,
            flags,
            first_byte,
            size,
        });
        d.last_pts_us = time;
        state.emit_output_count.fetch_add(1, Ordering::Release);
        AMEDIA_OK
    }

    pub(crate) unsafe fn AMediaCodec_dequeueOutputBuffer(
        _codec: *mut AMediaCodec,
        info: *mut AMediaCodecBufferInfo,
        _timeout_us: i64,
    ) -> isize {
        let state = codec_mock();
        if state.emit_format_changed_next.swap(false, Ordering::AcqRel) {
            return AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED;
        }
        if state.emit_eos_next.swap(false, Ordering::AcqRel) {
            if !info.is_null() {
                *info = AMediaCodecBufferInfo {
                    offset: 0,
                    size: 0,
                    presentationTimeUs: 0,
                    flags: AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM,
                };
            }
            return 0;
        }
        let mut count = state.emit_output_count.load(Ordering::Acquire);
        while count > 0 {
            match state.emit_output_count.compare_exchange_weak(
                count,
                count - 1,
                Ordering::AcqRel,
                Ordering::Acquire,
            ) {
                Ok(_) => {
                    if !info.is_null() {
                        let d = state.data.lock().unwrap();
                        *info = AMediaCodecBufferInfo {
                            offset: 0,
                            size: 64,
                            presentationTimeUs: d.last_pts_us as i64,
                            flags: 0,
                        };
                    }
                    return 0;
                }
                Err(cur) => count = cur,
            }
        }
        std::thread::sleep(Duration::from_millis(1));
        AMEDIACODEC_INFO_TRY_AGAIN_LATER
    }

    pub(crate) unsafe fn AMediaCodec_getOutputFormat(
        _codec: *mut AMediaCodec,
    ) -> *mut AMediaFormat {
        let state = codec_mock();
        let d = state.data.lock().unwrap();
        let mut fmt = MockFormat::new_unset();
        fmt.width = d.output_format_width;
        fmt.height = d.output_format_height;
        Box::into_raw(Box::new(fmt)).cast::<AMediaFormat>()
    }

    pub(crate) unsafe fn AMediaCodec_releaseOutputBuffer(
        _codec: *mut AMediaCodec,
        _idx: usize,
        _render: bool,
    ) -> media_status_t {
        AMEDIA_OK
    }

    pub(crate) unsafe fn AMediaCodec_releaseOutputBufferAtTime(
        _codec: *mut AMediaCodec,
        _idx: usize,
        _timestamp_ns: i64,
    ) -> media_status_t {
        AMEDIA_OK
    }

    pub(crate) unsafe fn ANativeWindow_acquire(_window: *mut ANativeWindow) {
        codec_mock().data.lock().unwrap().window_acquire_calls += 1;
    }

    pub(crate) unsafe fn ANativeWindow_release(_window: *mut ANativeWindow) {
        codec_mock()
            .data
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .window_release_calls += 1;
    }

    pub(crate) unsafe fn mock_set_frame_rate(
        _window: *mut ANativeWindow,
        frame_rate: f32,
        compatibility: i8,
    ) -> i32 {
        codec_mock()
            .data
            .lock()
            .unwrap()
            .set_frame_rate_calls
            .push((frame_rate, compatibility));
        0
    }

    pub(crate) unsafe fn AAudio_convertResultToText(return_code: aaudio_result_t) -> *const c_char {
        match return_code {
            AAUDIO_OK => c"AAUDIO_OK".as_ptr(),
            -899 => c"AAUDIO_ERROR_DISCONNECTED".as_ptr(),
            _ => c"AAUDIO_ERROR".as_ptr(),
        }
    }

    pub(crate) unsafe fn AAudio_createStreamBuilder(
        builder: *mut *mut AAudioStreamBuilder,
    ) -> aaudio_result_t {
        if builder.is_null() {
            return -1;
        }
        *builder =
            Box::into_raw(Box::new(MockBuilderInner::default())).cast::<AAudioStreamBuilder>();
        AAUDIO_OK
    }

    pub(crate) unsafe fn AAudioStreamBuilder_setDirection(
        builder: *mut AAudioStreamBuilder,
        direction: aaudio_direction_t,
    ) {
        if !builder.is_null() {
            (*builder.cast::<MockBuilderInner>()).direction = direction;
        }
    }

    pub(crate) unsafe fn AAudioStreamBuilder_setSampleRate(
        builder: *mut AAudioStreamBuilder,
        sample_rate: i32,
    ) {
        if !builder.is_null() {
            (*builder.cast::<MockBuilderInner>()).sample_rate = sample_rate;
        }
    }

    pub(crate) unsafe fn AAudioStreamBuilder_setChannelCount(
        builder: *mut AAudioStreamBuilder,
        channel_count: i32,
    ) {
        if !builder.is_null() {
            (*builder.cast::<MockBuilderInner>()).channel_count = channel_count;
        }
    }

    pub(crate) unsafe fn AAudioStreamBuilder_setFormat(
        builder: *mut AAudioStreamBuilder,
        format: aaudio_format_t,
    ) {
        if !builder.is_null() {
            (*builder.cast::<MockBuilderInner>()).format = format;
        }
    }

    pub(crate) unsafe fn AAudioStreamBuilder_setInputPreset(
        builder: *mut AAudioStreamBuilder,
        input_preset: aaudio_input_preset_t,
    ) {
        if !builder.is_null() {
            (*builder.cast::<MockBuilderInner>()).input_preset = input_preset;
        }
    }

    pub(crate) unsafe fn AAudioStreamBuilder_setSharingMode(
        builder: *mut AAudioStreamBuilder,
        sharing_mode: aaudio_sharing_mode_t,
    ) {
        if !builder.is_null() {
            (*builder.cast::<MockBuilderInner>()).sharing_mode = sharing_mode;
        }
    }

    pub(crate) unsafe fn AAudioStreamBuilder_setPerformanceMode(
        builder: *mut AAudioStreamBuilder,
        mode: aaudio_performance_mode_t,
    ) {
        if !builder.is_null() {
            (*builder.cast::<MockBuilderInner>()).perf_mode = mode;
        }
    }

    pub(crate) unsafe fn aaudio_stream_builder_set_usage(
        builder: *mut AAudioStreamBuilder,
        usage: aaudio_usage_t,
    ) {
        if !builder.is_null() {
            (*builder.cast::<MockBuilderInner>()).usage = usage;
        }
    }

    pub(crate) unsafe fn AAudioStreamBuilder_setDataCallback(
        builder: *mut AAudioStreamBuilder,
        callback: AAudioStream_dataCallback,
        user_data: *mut c_void,
    ) {
        if !builder.is_null() {
            let b = &mut *builder.cast::<MockBuilderInner>();
            b.data_cb = callback;
            b.user_data = user_data;
        }
    }

    pub(crate) unsafe fn AAudioStreamBuilder_setErrorCallback(
        builder: *mut AAudioStreamBuilder,
        callback: AAudioStream_errorCallback,
        user_data: *mut c_void,
    ) {
        if !builder.is_null() {
            let b = &mut *builder.cast::<MockBuilderInner>();
            b.error_cb = callback;
            b.error_user_data = user_data;
        }
    }

    pub(crate) unsafe fn AAudioStreamBuilder_openStream(
        builder: *mut AAudioStreamBuilder,
        stream: *mut *mut AAudioStream,
    ) -> aaudio_result_t {
        if builder.is_null() || stream.is_null() {
            return -1;
        }
        let b = &*builder.cast::<MockBuilderInner>();
        let state = audio_mock();
        {
            let mut d = state.data.lock().unwrap();
            d.open_attempts.push((b.sharing_mode, b.perf_mode, b.usage));
            d.sample_rate = b.sample_rate;
            d.channel_count = b.channel_count;
            d.direction = b.direction;
            d.format = b.format;
            d.input_preset = b.input_preset;
        }
        if state.fail_all_open.load(Ordering::Acquire) {
            *stream = std::ptr::null_mut();
            return -899;
        }
        if b.sharing_mode == AAUDIO_SHARING_MODE_EXCLUSIVE
            && state.fail_exclusive_open.load(Ordering::Acquire)
        {
            *stream = std::ptr::null_mut();
            return -899;
        }
        let actual_sharing = state.actual_sharing_override.load(Ordering::Acquire);
        let actual_perf = state.actual_perf_override.load(Ordering::Acquire);
        let burst = state.frames_per_burst.load(Ordering::Acquire);
        let cap = state.buffer_capacity_frames.load(Ordering::Acquire);
        let s = Box::new(MockStreamInner {
            sharing_mode: if actual_sharing >= 0 {
                actual_sharing
            } else {
                b.sharing_mode
            },
            perf_mode: if actual_perf >= 0 {
                actual_perf
            } else {
                b.perf_mode
            },
            frames_per_burst: burst,
            buffer_capacity: cap,
            buffer_size: burst * 2,
        });
        let raw = Box::into_raw(s).cast::<AAudioStream>();
        *stream = raw;
        let mut d = state.data.lock().unwrap();
        d.active_stream_ptr = raw as usize;
        d.last_data_callback = b.data_cb;
        d.last_error_callback = b.error_cb;
        d.last_user_data = b.user_data as usize;
        AAUDIO_OK
    }

    pub(crate) unsafe fn AAudioStreamBuilder_delete(
        builder: *mut AAudioStreamBuilder,
    ) -> aaudio_result_t {
        if !builder.is_null() {
            drop(Box::from_raw(builder.cast::<MockBuilderInner>()));
        }
        AAUDIO_OK
    }

    pub(crate) unsafe fn AAudioStream_requestStart(stream: *mut AAudioStream) -> aaudio_result_t {
        if stream.is_null() {
            return -1;
        }
        let state = audio_mock();
        state.data.lock().unwrap().start_calls += 1;
        if state.fail_request_start.swap(false, Ordering::AcqRel) {
            return -899;
        }
        AAUDIO_OK
    }

    pub(crate) unsafe fn AAudioStream_requestStop(_stream: *mut AAudioStream) -> aaudio_result_t {
        audio_mock().data.lock().unwrap().stop_calls += 1;
        AAUDIO_OK
    }

    pub(crate) unsafe fn AAudioStream_close(stream: *mut AAudioStream) -> aaudio_result_t {
        let state = audio_mock();
        let mut d = state.data.lock().unwrap();
        d.close_calls += 1;
        if d.active_stream_ptr == stream as usize {
            d.active_stream_ptr = 0;
            d.last_data_callback = None;
            d.last_error_callback = None;
            d.last_user_data = 0;
        }
        drop(d);
        if !stream.is_null() {
            drop(Box::from_raw(stream.cast::<MockStreamInner>()));
        }
        AAUDIO_OK
    }

    pub(crate) unsafe fn AAudioStream_setBufferSizeInFrames(
        stream: *mut AAudioStream,
        num_frames: i32,
    ) -> aaudio_result_t {
        if stream.is_null() {
            return -1;
        }
        let s = &mut *stream.cast::<MockStreamInner>();
        audio_mock()
            .data
            .lock()
            .unwrap()
            .requested_buffer_size_frames
            .push(num_frames);
        s.buffer_size = num_frames.clamp(0, s.buffer_capacity);
        s.buffer_size
    }

    pub(crate) unsafe fn AAudioStream_getBufferSizeInFrames(stream: *mut AAudioStream) -> i32 {
        if stream.is_null() {
            0
        } else {
            (*stream.cast::<MockStreamInner>()).buffer_size
        }
    }

    pub(crate) unsafe fn AAudioStream_getFramesPerBurst(stream: *mut AAudioStream) -> i32 {
        if stream.is_null() {
            0
        } else {
            (*stream.cast::<MockStreamInner>()).frames_per_burst
        }
    }

    pub(crate) unsafe fn AAudioStream_getBufferCapacityInFrames(stream: *mut AAudioStream) -> i32 {
        if stream.is_null() {
            0
        } else {
            (*stream.cast::<MockStreamInner>()).buffer_capacity
        }
    }

    pub(crate) unsafe fn AAudioStream_getSharingMode(
        stream: *mut AAudioStream,
    ) -> aaudio_sharing_mode_t {
        if stream.is_null() {
            AAUDIO_SHARING_MODE_SHARED
        } else {
            (*stream.cast::<MockStreamInner>()).sharing_mode
        }
    }

    pub(crate) unsafe fn AAudioStream_getPerformanceMode(
        stream: *mut AAudioStream,
    ) -> aaudio_performance_mode_t {
        if stream.is_null() {
            AAUDIO_PERFORMANCE_MODE_NONE
        } else {
            (*stream.cast::<MockStreamInner>()).perf_mode
        }
    }

    #[cfg(unix)]
    pub(crate) fn write_wake_fd(fd: c_int) -> isize {
        if fd < 0 {
            return 0;
        }
        extern "C" {
            fn write(fd: c_int, buf: *const c_void, count: usize) -> isize;
        }
        let value: u64 = 1;
        // SAFETY: `value` is a valid 8-byte buffer on the stack.
        unsafe {
            write(
                fd,
                (&value as *const u64).cast::<c_void>(),
                std::mem::size_of::<u64>(),
            )
        }
    }

    #[cfg(not(unix))]
    pub(crate) fn write_wake_fd(_fd: c_int) -> isize {
        0
    }
}

// ---------------------------------------------------------------------------
// Unified platform re-exports
// ---------------------------------------------------------------------------

#[cfg(target_os = "android")]
pub use android_impl::{
    __android_log_write, aaudio_stream_builder_set_usage, monotonic_now_ns,
    set_current_thread_name, set_decoder_thread_priority, write_wake_fd,
    AAudioStreamBuilder_delete, AAudioStreamBuilder_openStream,
    AAudioStreamBuilder_setChannelCount, AAudioStreamBuilder_setDataCallback,
    AAudioStreamBuilder_setDirection, AAudioStreamBuilder_setErrorCallback,
    AAudioStreamBuilder_setFormat, AAudioStreamBuilder_setInputPreset,
    AAudioStreamBuilder_setPerformanceMode, AAudioStreamBuilder_setSampleRate,
    AAudioStreamBuilder_setSharingMode, AAudioStream_close, AAudioStream_getBufferCapacityInFrames,
    AAudioStream_getBufferSizeInFrames, AAudioStream_getFramesPerBurst,
    AAudioStream_getPerformanceMode, AAudioStream_getSharingMode, AAudioStream_requestStart,
    AAudioStream_requestStop, AAudioStream_setBufferSizeInFrames, AAudio_convertResultToText,
    AAudio_createStreamBuilder, AMediaCodec_configure, AMediaCodec_createCodecByName,
    AMediaCodec_createDecoderByType, AMediaCodec_delete, AMediaCodec_dequeueInputBuffer,
    AMediaCodec_dequeueOutputBuffer, AMediaCodec_flush, AMediaCodec_getInputBuffer,
    AMediaCodec_getOutputFormat, AMediaCodec_queueInputBuffer, AMediaCodec_releaseOutputBuffer,
    AMediaCodec_releaseOutputBufferAtTime, AMediaCodec_setOutputSurface, AMediaCodec_start,
    AMediaCodec_stop, AMediaFormat_delete, AMediaFormat_getInt32, AMediaFormat_new,
    AMediaFormat_setInt32, AMediaFormat_setString, ANativeWindow_acquire, ANativeWindow_release,
};

#[cfg(not(target_os = "android"))]
pub(crate) use mock::{
    aaudio_stream_builder_set_usage, monotonic_now_ns, write_wake_fd, AAudioStreamBuilder_delete,
    AAudioStreamBuilder_openStream, AAudioStreamBuilder_setChannelCount,
    AAudioStreamBuilder_setDataCallback, AAudioStreamBuilder_setDirection,
    AAudioStreamBuilder_setErrorCallback, AAudioStreamBuilder_setFormat,
    AAudioStreamBuilder_setInputPreset, AAudioStreamBuilder_setPerformanceMode,
    AAudioStreamBuilder_setSampleRate, AAudioStreamBuilder_setSharingMode, AAudioStream_close,
    AAudioStream_getBufferCapacityInFrames, AAudioStream_getBufferSizeInFrames,
    AAudioStream_getFramesPerBurst, AAudioStream_getPerformanceMode, AAudioStream_getSharingMode,
    AAudioStream_requestStart, AAudioStream_requestStop, AAudioStream_setBufferSizeInFrames,
    AAudio_convertResultToText, AAudio_createStreamBuilder, AMediaCodec_configure,
    AMediaCodec_createCodecByName, AMediaCodec_createDecoderByType, AMediaCodec_delete,
    AMediaCodec_dequeueInputBuffer, AMediaCodec_dequeueOutputBuffer, AMediaCodec_flush,
    AMediaCodec_getInputBuffer, AMediaCodec_getOutputFormat, AMediaCodec_queueInputBuffer,
    AMediaCodec_releaseOutputBuffer, AMediaCodec_releaseOutputBufferAtTime,
    AMediaCodec_setOutputSurface, AMediaCodec_start, AMediaCodec_stop, AMediaFormat_delete,
    AMediaFormat_getInt32, AMediaFormat_new, AMediaFormat_setInt32, AMediaFormat_setString,
    ANativeWindow_acquire, ANativeWindow_release,
};

#[cfg(not(target_os = "android"))]
pub fn set_current_thread_name(_name: &CStr) {}

#[cfg(not(target_os = "android"))]
pub fn set_decoder_thread_priority() {}

/// Writes a log line to Android logcat (no-op on non-Android hosts).
/// Uses a fixed stack buffer so it is safe to call from real-time callbacks.
pub fn android_log(prio: c_int, tag: &CStr, msg: &str) {
    #[cfg(target_os = "android")]
    {
        let mut buf = [0u8; 512];
        let bytes = msg.as_bytes();
        let copy_len = bytes.len().min(buf.len() - 1);
        for (i, &b) in bytes[..copy_len].iter().enumerate() {
            buf[i] = if b == 0 { b'?' } else { b };
        }
        buf[copy_len] = 0;
        // SAFETY: `tag` and `buf` are both valid NUL-terminated C strings.
        unsafe {
            let _ = __android_log_write(prio, tag.as_ptr(), buf.as_ptr().cast::<c_char>());
        }
    }
    #[cfg(not(target_os = "android"))]
    {
        let _ = (prio, tag, msg);
    }
}

/// Applies LTPO target refresh rate (clamped to 60–144 Hz, `FIXED_SOURCE`) to
/// `window` via dynamic `dlsym(RTLD_DEFAULT, "ANativeWindow_setFrameRate")`.
///
/// # Safety
/// `window`, if non-null, must be a valid `ANativeWindow*`.
pub unsafe fn apply_window_frame_rate(window: *mut ANativeWindow, frame_rate: f64) -> Option<i32> {
    if window.is_null() {
        return None;
    }
    let hz = frame_rate.round().clamp(60.0, 144.0) as f32;
    #[cfg(target_os = "android")]
    {
        let f = android_impl::resolve_set_frame_rate()?;
        let rc = f(
            window,
            hz,
            ANATIVEWINDOW_FRAME_RATE_COMPATIBILITY_FIXED_SOURCE,
        );
        Some(rc)
    }
    #[cfg(not(target_os = "android"))]
    {
        let rc = mock::mock_set_frame_rate(
            window,
            hz,
            ANATIVEWINDOW_FRAME_RATE_COMPATIBILITY_FIXED_SOURCE,
        );
        Some(rc)
    }
}

/// Converts an AAudio result code to a human-readable string slice.
pub fn aaudio_result_text(code: aaudio_result_t) -> &'static str {
    // SAFETY: any `aaudio_result_t` is accepted; the returned static string is checked below.
    let ptr = unsafe { AAudio_convertResultToText(code) };
    if ptr.is_null() {
        return "AAUDIO_ERROR_UNKNOWN";
    }
    // SAFETY: `AAudio_convertResultToText` returns a pointer to a static NUL-terminated string.
    unsafe { CStr::from_ptr(ptr) }
        .to_str()
        .unwrap_or("AAUDIO_ERROR_UNKNOWN")
}
