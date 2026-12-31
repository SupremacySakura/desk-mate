//! Hand-written minimal `extern "C"` declarations for HarmonyOS NEXT NDK media & system APIs.
//!
//! All enum discriminants, struct layouts, field orders, and symbol names are verified
//! directly against `/Applications/DevEco-Studio.app/Contents/sdk/default/openharmony/native/sysroot/usr/include/`:
//! - `hilog/log.h` -> `libhilog_ndk.z.so`
//! - `ohaudio/native_audiostream_base.h` -> `libohaudio.so`
//! - `ohaudio/native_audiostreambuilder.h` -> `libohaudio.so`
//! - `ohaudio/native_audiorenderer.h` -> `libohaudio.so`
//! - `ohaudio/native_audiocapturer.h` -> `libohaudio.so`
//! - `native_window/external_window.h` -> `libnative_window.so`
//! - `native_buffer/buffer_common.h` -> `OH_NativeBuffer_ColorSpace`
//! - `multimedia/player_framework/native_averrors.h` -> `libnative_media_core.so`
//! - `multimedia/player_framework/native_avbuffer_info.h` -> `OH_AVCodecBufferAttr`
//! - `multimedia/player_framework/native_avbuffer.h` -> `libnative_media_core.so`
//! - `multimedia/player_framework/native_avformat.h` -> `libnative_media_core.so`
//! - `multimedia/player_framework/native_avcodec_base.h` -> `libnative_media_codecbase.so`
//! - `multimedia/player_framework/native_avcapability.h` -> `libnative_media_codecbase.so`
//! - `multimedia/player_framework/native_avcodec_videodecoder.h` -> `libnative_media_vdec.so`
//! - `ace/xcomponent/native_interface_xcomponent.h` -> `libace_ndk.z.so`
//!
//! On non-OHOS hosts (`#[cfg(not(target_env = "ohos"))]`), safe in-memory mocks implement
//! the exact same Rust signatures so unit & integration tests run cleanly on macOS/Linux.

#![allow(
    non_camel_case_types,
    non_snake_case,
    non_upper_case_globals,
    dead_code
)]

#[cfg(target_env = "ohos")]
use std::ffi::c_uint;
use std::ffi::{c_char, c_int, c_void, CString};

// ---------------------------------------------------------------------------
// Opaque C handles
// ---------------------------------------------------------------------------

#[repr(C)]
pub struct OH_AudioStreamBuilder {
    _private: [u8; 0],
}

#[repr(C)]
pub struct OH_AudioRenderer {
    _private: [u8; 0],
}

#[repr(C)]
pub struct OH_AudioCapturer {
    _private: [u8; 0],
}

#[repr(C)]
pub struct OH_AVCodec {
    _private: [u8; 0],
}

#[repr(C)]
pub struct OH_AVFormat {
    _private: [u8; 0],
}

#[repr(C)]
pub struct OH_AVBuffer {
    _private: [u8; 0],
}

#[repr(C)]
pub struct OH_AVCapability {
    _private: [u8; 0],
}

#[repr(C)]
pub struct OHNativeWindow {
    _private: [u8; 0],
}

#[repr(C)]
pub struct OH_NativeXComponent {
    _private: [u8; 0],
}

// ---------------------------------------------------------------------------
// HiLog (`hilog/log.h`)
// ---------------------------------------------------------------------------

pub const LOG_DOMAIN_DESKMATE: u32 = 0x3210;

pub type LogType = c_int;
pub const LOG_APP: LogType = 0;

pub type LogLevel = c_int;
pub const LOG_DEBUG: LogLevel = 3;
pub const LOG_INFO: LogLevel = 4;
pub const LOG_WARN: LogLevel = 5;
pub const LOG_ERROR: LogLevel = 6;
pub const LOG_FATAL: LogLevel = 7;

// ---------------------------------------------------------------------------
// OHAudio (`ohaudio/native_audiostream_base.h`)
// ---------------------------------------------------------------------------

pub type OH_AudioStream_Result = c_int;
pub const AUDIOSTREAM_SUCCESS: OH_AudioStream_Result = 0;
pub const AUDIOSTREAM_ERROR_INVALID_PARAM: OH_AudioStream_Result = 1;
pub const AUDIOSTREAM_ERROR_ILLEGAL_STATE: OH_AudioStream_Result = 2;
pub const AUDIOSTREAM_ERROR_SYSTEM: OH_AudioStream_Result = 3;
pub const AUDIOSTREAM_ERROR_UNSUPPORTED_FORMAT: OH_AudioStream_Result = 4;
pub const AUDIOSTREAM_ERROR_UNSUPPORTED_ABILITY: OH_AudioStream_Result = 6_800_104;
pub const AUDIOSTREAM_ERROR_SERVICE_DIED: OH_AudioStream_Result = 6_800_302;

pub type OH_AudioStream_Type = c_int;
pub const AUDIOSTREAM_TYPE_RENDERER: OH_AudioStream_Type = 1;
pub const AUDIOSTREAM_TYPE_CAPTURER: OH_AudioStream_Type = 2;

pub type OH_AudioStream_SampleFormat = c_int;
pub const AUDIOSTREAM_SAMPLE_U8: OH_AudioStream_SampleFormat = 0;
pub const AUDIOSTREAM_SAMPLE_S16LE: OH_AudioStream_SampleFormat = 1;
pub const AUDIOSTREAM_SAMPLE_S24LE: OH_AudioStream_SampleFormat = 2;
pub const AUDIOSTREAM_SAMPLE_S32LE: OH_AudioStream_SampleFormat = 3;
pub const AUDIOSTREAM_SAMPLE_F32LE: OH_AudioStream_SampleFormat = 4;

pub type OH_AudioStream_EncodingType = c_int;
pub const AUDIOSTREAM_ENCODING_TYPE_RAW: OH_AudioStream_EncodingType = 0;
pub const AUDIOSTREAM_ENCODING_TYPE_AUDIOVIVID: OH_AudioStream_EncodingType = 1;
pub const AUDIOSTREAM_ENCODING_TYPE_E_AC3: OH_AudioStream_EncodingType = 2;

pub type OH_AudioStream_Usage = c_int;
pub const AUDIOSTREAM_USAGE_UNKNOWN: OH_AudioStream_Usage = 0;
pub const AUDIOSTREAM_USAGE_MUSIC: OH_AudioStream_Usage = 1;
pub const AUDIOSTREAM_USAGE_VOICE_COMMUNICATION: OH_AudioStream_Usage = 2;
pub const AUDIOSTREAM_USAGE_MOVIE: OH_AudioStream_Usage = 10;
pub const AUDIOSTREAM_USAGE_GAME: OH_AudioStream_Usage = 11;

pub type OH_AudioStream_LatencyMode = c_int;
pub const AUDIOSTREAM_LATENCY_MODE_NORMAL: OH_AudioStream_LatencyMode = 0;
pub const AUDIOSTREAM_LATENCY_MODE_FAST: OH_AudioStream_LatencyMode = 1;

pub type OH_AudioStream_SourceType = c_int;
pub const AUDIOSTREAM_SOURCE_TYPE_INVALID: OH_AudioStream_SourceType = -1;
pub const AUDIOSTREAM_SOURCE_TYPE_MIC: OH_AudioStream_SourceType = 0;
pub const AUDIOSTREAM_SOURCE_TYPE_VOICE_RECOGNITION: OH_AudioStream_SourceType = 1;
pub const AUDIOSTREAM_SOURCE_TYPE_VOICE_COMMUNICATION: OH_AudioStream_SourceType = 7;

pub type OH_AudioStream_Event = c_int;
pub const AUDIOSTREAM_EVENT_ROUTING_CHANGED: OH_AudioStream_Event = 0;

pub type OH_AudioInterrupt_ForceType = c_int;
pub const AUDIOSTREAM_INTERRUPT_FORCE: OH_AudioInterrupt_ForceType = 0;
pub const AUDIOSTREAM_INTERRUPT_SHARE: OH_AudioInterrupt_ForceType = 1;

pub type OH_AudioInterrupt_Hint = c_int;
pub const AUDIOSTREAM_INTERRUPT_HINT_NONE: OH_AudioInterrupt_Hint = 0;
pub const AUDIOSTREAM_INTERRUPT_HINT_RESUME: OH_AudioInterrupt_Hint = 1;
pub const AUDIOSTREAM_INTERRUPT_HINT_PAUSE: OH_AudioInterrupt_Hint = 2;
pub const AUDIOSTREAM_INTERRUPT_HINT_STOP: OH_AudioInterrupt_Hint = 3;
pub const AUDIOSTREAM_INTERRUPT_HINT_DUCK: OH_AudioInterrupt_Hint = 4;
pub const AUDIOSTREAM_INTERRUPT_HINT_UNDUCK: OH_AudioInterrupt_Hint = 5;
pub const AUDIOSTREAM_INTERRUPT_HINT_MUTE: OH_AudioInterrupt_Hint = 6;
pub const AUDIOSTREAM_INTERRUPT_HINT_UNMUTE: OH_AudioInterrupt_Hint = 7;

/// Matches `OH_AudioRenderer_Callbacks_Struct` (`native_audiostream_base.h`).
#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct OH_AudioRenderer_Callbacks {
    pub OH_AudioRenderer_OnWriteData: Option<
        unsafe extern "C" fn(
            renderer: *mut OH_AudioRenderer,
            user_data: *mut c_void,
            buffer: *mut c_void,
            length: i32,
        ) -> i32,
    >,
    pub OH_AudioRenderer_OnStreamEvent: Option<
        unsafe extern "C" fn(
            renderer: *mut OH_AudioRenderer,
            user_data: *mut c_void,
            event: OH_AudioStream_Event,
        ) -> i32,
    >,
    pub OH_AudioRenderer_OnInterruptEvent: Option<
        unsafe extern "C" fn(
            renderer: *mut OH_AudioRenderer,
            user_data: *mut c_void,
            force_type: OH_AudioInterrupt_ForceType,
            hint: OH_AudioInterrupt_Hint,
        ) -> i32,
    >,
    pub OH_AudioRenderer_OnError: Option<
        unsafe extern "C" fn(
            renderer: *mut OH_AudioRenderer,
            user_data: *mut c_void,
            error: OH_AudioStream_Result,
        ) -> i32,
    >,
}

/// Matches `OH_AudioCapturer_Callbacks_Struct` (`native_audiostream_base.h`).
#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct OH_AudioCapturer_Callbacks {
    pub OH_AudioCapturer_OnReadData: Option<
        unsafe extern "C" fn(
            capturer: *mut OH_AudioCapturer,
            user_data: *mut c_void,
            buffer: *mut c_void,
            length: i32,
        ) -> i32,
    >,
    pub OH_AudioCapturer_OnStreamEvent: Option<
        unsafe extern "C" fn(
            capturer: *mut OH_AudioCapturer,
            user_data: *mut c_void,
            event: OH_AudioStream_Event,
        ) -> i32,
    >,
    pub OH_AudioCapturer_OnInterruptEvent: Option<
        unsafe extern "C" fn(
            capturer: *mut OH_AudioCapturer,
            user_data: *mut c_void,
            force_type: OH_AudioInterrupt_ForceType,
            hint: OH_AudioInterrupt_Hint,
        ) -> i32,
    >,
    pub OH_AudioCapturer_OnError: Option<
        unsafe extern "C" fn(
            capturer: *mut OH_AudioCapturer,
            user_data: *mut c_void,
            error: OH_AudioStream_Result,
        ) -> i32,
    >,
}

// ---------------------------------------------------------------------------
// AVCodec / AVBuffer / AVFormat / AVCapability
// ---------------------------------------------------------------------------

pub type OH_AVErrCode = c_int;
pub const AV_ERR_OK: OH_AVErrCode = 0;
pub const AV_ERR_NO_MEMORY: OH_AVErrCode = 1;
pub const AV_ERR_OPERATE_NOT_PERMIT: OH_AVErrCode = 2;
pub const AV_ERR_INVALID_VAL: OH_AVErrCode = 3;
pub const AV_ERR_IO: OH_AVErrCode = 4;
pub const AV_ERR_TIMEOUT: OH_AVErrCode = 5;
pub const AV_ERR_UNKNOWN: OH_AVErrCode = 6;
pub const AV_ERR_SERVICE_DIED: OH_AVErrCode = 7;
pub const AV_ERR_INVALID_STATE: OH_AVErrCode = 8;
pub const AV_ERR_UNSUPPORT: OH_AVErrCode = 9;
pub const AV_ERR_INPUT_DATA_ERROR: OH_AVErrCode = 10;
pub const AV_ERR_UNSUPPORTED_FORMAT: OH_AVErrCode = 11;
pub const AV_ERR_STREAM_CHANGED: OH_AVErrCode = 5_410_005;
pub const AV_ERR_TRY_AGAIN_LATER: OH_AVErrCode = 5_410_006;

pub type OH_AVCodecBufferFlags = u32;
pub const AVCODEC_BUFFER_FLAGS_NONE: OH_AVCodecBufferFlags = 0;
pub const AVCODEC_BUFFER_FLAGS_EOS: OH_AVCodecBufferFlags = 1 << 0;
pub const AVCODEC_BUFFER_FLAGS_SYNC_FRAME: OH_AVCodecBufferFlags = 1 << 1;
pub const AVCODEC_BUFFER_FLAGS_INCOMPLETE_FRAME: OH_AVCodecBufferFlags = 1 << 2;
pub const AVCODEC_BUFFER_FLAGS_CODEC_DATA: OH_AVCodecBufferFlags = 1 << 3;
pub const AVCODEC_BUFFER_FLAGS_DISCARD: OH_AVCodecBufferFlags = 1 << 4;
pub const AVCODEC_BUFFER_FLAGS_DISPOSABLE: OH_AVCodecBufferFlags = 1 << 5;

/// Matches `OH_AVCodecBufferAttr` (`native_avbuffer_info.h`).
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct OH_AVCodecBufferAttr {
    pub pts: i64,
    pub size: i32,
    pub offset: i32,
    pub flags: u32,
}

pub type OH_AVPixelFormat = c_int;
pub const AV_PIXEL_FORMAT_YUVI420: OH_AVPixelFormat = 1;
pub const AV_PIXEL_FORMAT_NV12: OH_AVPixelFormat = 2;
pub const AV_PIXEL_FORMAT_NV21: OH_AVPixelFormat = 3;
pub const AV_PIXEL_FORMAT_SURFACE_FORMAT: OH_AVPixelFormat = 4;
pub const AV_PIXEL_FORMAT_RGBA: OH_AVPixelFormat = 5;
pub const AV_PIXEL_FORMAT_RGBA1010102: OH_AVPixelFormat = 6;

pub type OH_AVCodecCategory = c_int;
pub const HARDWARE: OH_AVCodecCategory = 0;
pub const SOFTWARE: OH_AVCodecCategory = 1;

pub type OH_HEVCProfile = c_int;
pub const HEVC_PROFILE_MAIN: OH_HEVCProfile = 0;
pub const HEVC_PROFILE_MAIN_10: OH_HEVCProfile = 1;
pub const HEVC_PROFILE_MAIN_STILL: OH_HEVCProfile = 2;
pub const HEVC_PROFILE_MAIN_10_HDR10: OH_HEVCProfile = 3;
pub const HEVC_PROFILE_MAIN_10_HDR10_PLUS: OH_HEVCProfile = 4;

pub type OH_HEVCLevel = c_int;
pub const HEVC_LEVEL_1: OH_HEVCLevel = 0;
pub const HEVC_LEVEL_2: OH_HEVCLevel = 1;
pub const HEVC_LEVEL_21: OH_HEVCLevel = 2;
pub const HEVC_LEVEL_3: OH_HEVCLevel = 3;
pub const HEVC_LEVEL_31: OH_HEVCLevel = 4;
pub const HEVC_LEVEL_4: OH_HEVCLevel = 5;
pub const HEVC_LEVEL_41: OH_HEVCLevel = 6;

pub type OH_AVCodecOnError =
    Option<unsafe extern "C" fn(codec: *mut OH_AVCodec, error_code: i32, user_data: *mut c_void)>;
pub type OH_AVCodecOnStreamChanged = Option<
    unsafe extern "C" fn(codec: *mut OH_AVCodec, format: *mut OH_AVFormat, user_data: *mut c_void),
>;
pub type OH_AVCodecOnNeedInputBuffer = Option<
    unsafe extern "C" fn(
        codec: *mut OH_AVCodec,
        index: u32,
        buffer: *mut OH_AVBuffer,
        user_data: *mut c_void,
    ),
>;
pub type OH_AVCodecOnNewOutputBuffer = Option<
    unsafe extern "C" fn(
        codec: *mut OH_AVCodec,
        index: u32,
        buffer: *mut OH_AVBuffer,
        user_data: *mut c_void,
    ),
>;

/// Matches `OH_AVCodecCallback` (`native_avcodec_base.h`).
#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct OH_AVCodecCallback {
    pub onError: OH_AVCodecOnError,
    pub onStreamChanged: OH_AVCodecOnStreamChanged,
    pub onNeedInputBuffer: OH_AVCodecOnNeedInputBuffer,
    pub onNewOutputBuffer: OH_AVCodecOnNewOutputBuffer,
}

// ---------------------------------------------------------------------------
// NativeWindow & NativeBuffer ColorSpace (`external_window.h`, `buffer_common.h`)
// ---------------------------------------------------------------------------

pub type NativeWindowOperation = c_int;
pub const SET_BUFFER_GEOMETRY: NativeWindowOperation = 0;

pub type OH_NativeBuffer_ColorSpace = c_int;
pub const OH_COLORSPACE_NONE: OH_NativeBuffer_ColorSpace = 0;
pub const OH_COLORSPACE_BT601_EBU_FULL: OH_NativeBuffer_ColorSpace = 1;
pub const OH_COLORSPACE_BT601_SMPTE_C_FULL: OH_NativeBuffer_ColorSpace = 2;
pub const OH_COLORSPACE_BT709_FULL: OH_NativeBuffer_ColorSpace = 3;
pub const OH_COLORSPACE_BT2020_HLG_FULL: OH_NativeBuffer_ColorSpace = 4;
pub const OH_COLORSPACE_BT2020_PQ_FULL: OH_NativeBuffer_ColorSpace = 5;
pub const OH_COLORSPACE_BT601_EBU_LIMIT: OH_NativeBuffer_ColorSpace = 6;
pub const OH_COLORSPACE_BT601_SMPTE_C_LIMIT: OH_NativeBuffer_ColorSpace = 7;
pub const OH_COLORSPACE_BT709_LIMIT: OH_NativeBuffer_ColorSpace = 8;
pub const OH_COLORSPACE_BT2020_HLG_LIMIT: OH_NativeBuffer_ColorSpace = 9;
pub const OH_COLORSPACE_BT2020_PQ_LIMIT: OH_NativeBuffer_ColorSpace = 10;
pub const OH_COLORSPACE_SRGB_FULL: OH_NativeBuffer_ColorSpace = 11;
pub const OH_COLORSPACE_P3_FULL: OH_NativeBuffer_ColorSpace = 12;
pub const OH_COLORSPACE_P3_HLG_FULL: OH_NativeBuffer_ColorSpace = 13;
pub const OH_COLORSPACE_P3_PQ_FULL: OH_NativeBuffer_ColorSpace = 14;
pub const OH_COLORSPACE_ADOBERGB_FULL: OH_NativeBuffer_ColorSpace = 15;
pub const OH_COLORSPACE_SRGB_LIMIT: OH_NativeBuffer_ColorSpace = 16;
pub const OH_COLORSPACE_P3_LIMIT: OH_NativeBuffer_ColorSpace = 17;

// ---------------------------------------------------------------------------
// OH_NativeXComponent (`ace/xcomponent/native_interface_xcomponent.h`)
// ---------------------------------------------------------------------------

pub const OH_NATIVE_XCOMPONENT_OBJ: &str = "__NATIVE_XCOMPONENT_OBJ__";
pub const OH_NATIVE_XCOMPONENT_MAX_TOUCH_POINTS_NUMBER: usize = 10;
pub const OH_XCOMPONENT_ID_LEN_MAX: usize = 128;

pub const OH_NATIVEXCOMPONENT_RESULT_SUCCESS: i32 = 0;
pub const OH_NATIVEXCOMPONENT_RESULT_FAILED: i32 = -1;
pub const OH_NATIVEXCOMPONENT_RESULT_BAD_PARAMETER: i32 = -2;

pub type OH_NativeXComponent_TouchEventType = c_int;
pub const OH_NATIVEXCOMPONENT_DOWN: OH_NativeXComponent_TouchEventType = 0;
pub const OH_NATIVEXCOMPONENT_UP: OH_NativeXComponent_TouchEventType = 1;
pub const OH_NATIVEXCOMPONENT_MOVE: OH_NativeXComponent_TouchEventType = 2;
pub const OH_NATIVEXCOMPONENT_CANCEL: OH_NativeXComponent_TouchEventType = 3;
pub const OH_NATIVEXCOMPONENT_UNKNOWN: OH_NativeXComponent_TouchEventType = 4;

pub type OH_NativeXComponent_TouchPointToolType = c_int;
pub const OH_NATIVEXCOMPONENT_TOOL_TYPE_UNKNOWN: OH_NativeXComponent_TouchPointToolType = 0;
pub const OH_NATIVEXCOMPONENT_TOOL_TYPE_FINGER: OH_NativeXComponent_TouchPointToolType = 1;
pub const OH_NATIVEXCOMPONENT_TOOL_TYPE_PEN: OH_NativeXComponent_TouchPointToolType = 2;
pub const OH_NATIVEXCOMPONENT_TOOL_TYPE_RUBBER: OH_NativeXComponent_TouchPointToolType = 3;
pub const OH_NATIVEXCOMPONENT_TOOL_TYPE_BRUSH: OH_NativeXComponent_TouchPointToolType = 4;
pub const OH_NATIVEXCOMPONENT_TOOL_TYPE_PENCIL: OH_NativeXComponent_TouchPointToolType = 5;
pub const OH_NATIVEXCOMPONENT_TOOL_TYPE_AIRBRUSH: OH_NativeXComponent_TouchPointToolType = 6;
pub const OH_NATIVEXCOMPONENT_TOOL_TYPE_MOUSE: OH_NativeXComponent_TouchPointToolType = 7;
pub const OH_NATIVEXCOMPONENT_TOOL_TYPE_LENS: OH_NativeXComponent_TouchPointToolType = 8;

pub type OH_NativeXComponent_EventSourceType = c_int;
pub const OH_NATIVEXCOMPONENT_SOURCE_TYPE_UNKNOWN: OH_NativeXComponent_EventSourceType = 0;
pub const OH_NATIVEXCOMPONENT_SOURCE_TYPE_MOUSE: OH_NativeXComponent_EventSourceType = 1;
pub const OH_NATIVEXCOMPONENT_SOURCE_TYPE_TOUCHSCREEN: OH_NativeXComponent_EventSourceType = 2;
pub const OH_NATIVEXCOMPONENT_SOURCE_TYPE_TOUCHPAD: OH_NativeXComponent_EventSourceType = 3;
pub const OH_NATIVEXCOMPONENT_SOURCE_TYPE_JOYSTICK: OH_NativeXComponent_EventSourceType = 4;
pub const OH_NATIVEXCOMPONENT_SOURCE_TYPE_KEYBOARD: OH_NativeXComponent_EventSourceType = 5;

/// Matches `OH_NativeXComponent_TouchPoint` (`native_interface_xcomponent.h`).
#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct OH_NativeXComponent_TouchPoint {
    pub id: i32,
    pub screenX: f32,
    pub screenY: f32,
    pub x: f32,
    pub y: f32,
    pub event_type: OH_NativeXComponent_TouchEventType,
    pub size: f64,
    pub force: f32,
    pub deviceId: i64,
    pub timeStamp: i64,
    pub isPressed: bool,
}

/// Matches `OH_NativeXComponent_TouchEvent` (`native_interface_xcomponent.h`).
#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct OH_NativeXComponent_TouchEvent {
    pub id: i32,
    pub screenX: f32,
    pub screenY: f32,
    pub x: f32,
    pub y: f32,
    pub event_type: OH_NativeXComponent_TouchEventType,
    pub size: f64,
    pub force: f32,
    pub deviceId: i64,
    pub timeStamp: i64,
    pub touchPoints: [OH_NativeXComponent_TouchPoint; OH_NATIVE_XCOMPONENT_MAX_TOUCH_POINTS_NUMBER],
    pub numPoints: u32,
}

/// Matches `OH_NativeXComponent_ExpectedRateRange` (`native_interface_xcomponent.h`).
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct OH_NativeXComponent_ExpectedRateRange {
    pub min: i32,
    pub max: i32,
    pub expected: i32,
}

/// Matches `OH_NativeXComponent_Callback` (`native_interface_xcomponent.h`).
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct OH_NativeXComponent_Callback {
    pub OnSurfaceCreated:
        Option<unsafe extern "C" fn(component: *mut OH_NativeXComponent, window: *mut c_void)>,
    pub OnSurfaceChanged:
        Option<unsafe extern "C" fn(component: *mut OH_NativeXComponent, window: *mut c_void)>,
    pub OnSurfaceDestroyed:
        Option<unsafe extern "C" fn(component: *mut OH_NativeXComponent, window: *mut c_void)>,
    pub DispatchTouchEvent:
        Option<unsafe extern "C" fn(component: *mut OH_NativeXComponent, window: *mut c_void)>,
}

pub type SetExpectedFrameRateRangeFn = unsafe extern "C" fn(
    component: *mut OH_NativeXComponent,
    range: *mut OH_NativeXComponent_ExpectedRateRange,
) -> i32;

// ---------------------------------------------------------------------------
// Real OHOS NDK linkage
// ---------------------------------------------------------------------------

#[cfg(target_env = "ohos")]
mod platform {
    use super::*;
    use std::ptr;
    use std::sync::OnceLock;

    const RTLD_DEFAULT: *mut c_void = ptr::null_mut();

    extern "C" {
        fn dlsym(handle: *mut c_void, symbol: *const c_char) -> *mut c_void;
    }

    #[link(name = "hilog_ndk.z")]
    extern "C" {
        pub fn OH_LOG_Print(
            log_type: LogType,
            level: LogLevel,
            domain: c_uint,
            tag: *const c_char,
            fmt: *const c_char,
            ...
        ) -> c_int;
        pub fn OH_LOG_IsLoggable(domain: c_uint, tag: *const c_char, level: LogLevel) -> bool;
    }

    #[link(name = "ohaudio")]
    extern "C" {
        pub fn OH_AudioStreamBuilder_Create(
            builder: *mut *mut OH_AudioStreamBuilder,
            stream_type: OH_AudioStream_Type,
        ) -> OH_AudioStream_Result;
        pub fn OH_AudioStreamBuilder_Destroy(
            builder: *mut OH_AudioStreamBuilder,
        ) -> OH_AudioStream_Result;
        pub fn OH_AudioStreamBuilder_SetSamplingRate(
            builder: *mut OH_AudioStreamBuilder,
            rate: i32,
        ) -> OH_AudioStream_Result;
        pub fn OH_AudioStreamBuilder_SetChannelCount(
            builder: *mut OH_AudioStreamBuilder,
            channel_count: i32,
        ) -> OH_AudioStream_Result;
        pub fn OH_AudioStreamBuilder_SetSampleFormat(
            builder: *mut OH_AudioStreamBuilder,
            format: OH_AudioStream_SampleFormat,
        ) -> OH_AudioStream_Result;
        pub fn OH_AudioStreamBuilder_SetEncodingType(
            builder: *mut OH_AudioStreamBuilder,
            encoding_type: OH_AudioStream_EncodingType,
        ) -> OH_AudioStream_Result;
        pub fn OH_AudioStreamBuilder_SetLatencyMode(
            builder: *mut OH_AudioStreamBuilder,
            latency_mode: OH_AudioStream_LatencyMode,
        ) -> OH_AudioStream_Result;
        pub fn OH_AudioStreamBuilder_SetRendererInfo(
            builder: *mut OH_AudioStreamBuilder,
            usage: OH_AudioStream_Usage,
        ) -> OH_AudioStream_Result;
        pub fn OH_AudioStreamBuilder_SetCapturerInfo(
            builder: *mut OH_AudioStreamBuilder,
            source_type: OH_AudioStream_SourceType,
        ) -> OH_AudioStream_Result;
        pub fn OH_AudioStreamBuilder_SetFrameSizeInCallback(
            builder: *mut OH_AudioStreamBuilder,
            frame_size: i32,
        ) -> OH_AudioStream_Result;
        pub fn OH_AudioStreamBuilder_SetRendererCallback(
            builder: *mut OH_AudioStreamBuilder,
            callbacks: OH_AudioRenderer_Callbacks,
            user_data: *mut c_void,
        ) -> OH_AudioStream_Result;
        pub fn OH_AudioStreamBuilder_SetCapturerCallback(
            builder: *mut OH_AudioStreamBuilder,
            callbacks: OH_AudioCapturer_Callbacks,
            user_data: *mut c_void,
        ) -> OH_AudioStream_Result;
        pub fn OH_AudioStreamBuilder_GenerateRenderer(
            builder: *mut OH_AudioStreamBuilder,
            audio_renderer: *mut *mut OH_AudioRenderer,
        ) -> OH_AudioStream_Result;
        pub fn OH_AudioStreamBuilder_GenerateCapturer(
            builder: *mut OH_AudioStreamBuilder,
            audio_capturer: *mut *mut OH_AudioCapturer,
        ) -> OH_AudioStream_Result;

        pub fn OH_AudioRenderer_Start(renderer: *mut OH_AudioRenderer) -> OH_AudioStream_Result;
        pub fn OH_AudioRenderer_Stop(renderer: *mut OH_AudioRenderer) -> OH_AudioStream_Result;
        pub fn OH_AudioRenderer_Release(renderer: *mut OH_AudioRenderer) -> OH_AudioStream_Result;
        pub fn OH_AudioRenderer_GetLatencyMode(
            renderer: *mut OH_AudioRenderer,
            latency_mode: *mut OH_AudioStream_LatencyMode,
        ) -> OH_AudioStream_Result;
        pub fn OH_AudioRenderer_GetFrameSizeInCallback(
            renderer: *mut OH_AudioRenderer,
            frame_size: *mut i32,
        ) -> OH_AudioStream_Result;

        pub fn OH_AudioCapturer_Start(capturer: *mut OH_AudioCapturer) -> OH_AudioStream_Result;
        pub fn OH_AudioCapturer_Stop(capturer: *mut OH_AudioCapturer) -> OH_AudioStream_Result;
        pub fn OH_AudioCapturer_Release(capturer: *mut OH_AudioCapturer) -> OH_AudioStream_Result;
    }

    #[link(name = "native_media_codecbase")]
    extern "C" {
        pub static OH_AVCODEC_MIMETYPE_VIDEO_AVC: *const c_char;
        pub static OH_AVCODEC_MIMETYPE_VIDEO_HEVC: *const c_char;
        pub static OH_MD_KEY_MAX_INPUT_SIZE: *const c_char;
        pub static OH_MD_KEY_WIDTH: *const c_char;
        pub static OH_MD_KEY_HEIGHT: *const c_char;
        pub static OH_MD_KEY_PIXEL_FORMAT: *const c_char;
        pub static OH_MD_KEY_FRAME_RATE: *const c_char;
        pub static OH_MD_KEY_VIDEO_PIC_WIDTH: *const c_char;
        pub static OH_MD_KEY_VIDEO_PIC_HEIGHT: *const c_char;
        pub static OH_MD_KEY_VIDEO_ENABLE_LOW_LATENCY: *const c_char;

        pub fn OH_AVCodec_GetCapabilityByCategory(
            mime: *const c_char,
            is_encoder: bool,
            category: OH_AVCodecCategory,
        ) -> *mut OH_AVCapability;
        pub fn OH_AVCapability_GetName(capability: *mut OH_AVCapability) -> *const c_char;
        pub fn OH_AVCapability_GetSupportedProfiles(
            capability: *mut OH_AVCapability,
            profiles: *mut *const i32,
            profile_num: *mut u32,
        ) -> OH_AVErrCode;
        pub fn OH_AVCapability_AreProfileAndLevelSupported(
            capability: *mut OH_AVCapability,
            profile: i32,
            level: i32,
        ) -> bool;
    }

    #[link(name = "native_media_core")]
    extern "C" {
        pub fn OH_AVFormat_CreateVideoFormat(
            mime_type: *const c_char,
            width: i32,
            height: i32,
        ) -> *mut OH_AVFormat;
        pub fn OH_AVFormat_Destroy(format: *mut OH_AVFormat);
        pub fn OH_AVFormat_SetIntValue(
            format: *mut OH_AVFormat,
            key: *const c_char,
            value: i32,
        ) -> bool;
        pub fn OH_AVFormat_SetDoubleValue(
            format: *mut OH_AVFormat,
            key: *const c_char,
            value: f64,
        ) -> bool;
        pub fn OH_AVFormat_GetIntValue(
            format: *mut OH_AVFormat,
            key: *const c_char,
            out: *mut i32,
        ) -> bool;

        pub fn OH_AVBuffer_GetBufferAttr(
            buffer: *mut OH_AVBuffer,
            attr: *mut OH_AVCodecBufferAttr,
        ) -> OH_AVErrCode;
        pub fn OH_AVBuffer_SetBufferAttr(
            buffer: *mut OH_AVBuffer,
            attr: *const OH_AVCodecBufferAttr,
        ) -> OH_AVErrCode;
        pub fn OH_AVBuffer_GetAddr(buffer: *mut OH_AVBuffer) -> *mut u8;
        pub fn OH_AVBuffer_GetCapacity(buffer: *mut OH_AVBuffer) -> i32;
    }

    #[link(name = "native_media_vdec")]
    extern "C" {
        pub fn OH_VideoDecoder_CreateByMime(mime: *const c_char) -> *mut OH_AVCodec;
        pub fn OH_VideoDecoder_CreateByName(name: *const c_char) -> *mut OH_AVCodec;
        pub fn OH_VideoDecoder_Destroy(codec: *mut OH_AVCodec) -> OH_AVErrCode;
        pub fn OH_VideoDecoder_RegisterCallback(
            codec: *mut OH_AVCodec,
            callback: OH_AVCodecCallback,
            user_data: *mut c_void,
        ) -> OH_AVErrCode;
        pub fn OH_VideoDecoder_SetSurface(
            codec: *mut OH_AVCodec,
            window: *mut OHNativeWindow,
        ) -> OH_AVErrCode;
        pub fn OH_VideoDecoder_Configure(
            codec: *mut OH_AVCodec,
            format: *mut OH_AVFormat,
        ) -> OH_AVErrCode;
        pub fn OH_VideoDecoder_Prepare(codec: *mut OH_AVCodec) -> OH_AVErrCode;
        pub fn OH_VideoDecoder_Start(codec: *mut OH_AVCodec) -> OH_AVErrCode;
        pub fn OH_VideoDecoder_Stop(codec: *mut OH_AVCodec) -> OH_AVErrCode;
        pub fn OH_VideoDecoder_Flush(codec: *mut OH_AVCodec) -> OH_AVErrCode;
        pub fn OH_VideoDecoder_Reset(codec: *mut OH_AVCodec) -> OH_AVErrCode;
        pub fn OH_VideoDecoder_PushInputBuffer(codec: *mut OH_AVCodec, index: u32) -> OH_AVErrCode;
        pub fn OH_VideoDecoder_RenderOutputBuffer(
            codec: *mut OH_AVCodec,
            index: u32,
        ) -> OH_AVErrCode;
        pub fn OH_VideoDecoder_RenderOutputBufferAtTime(
            codec: *mut OH_AVCodec,
            index: u32,
            render_timestamp_ns: i64,
        ) -> OH_AVErrCode;
    }

    #[link(name = "native_window")]
    extern "C" {
        pub fn OH_NativeWindow_NativeWindowHandleOpt(
            window: *mut OHNativeWindow,
            code: c_int,
            ...
        ) -> i32;
        pub fn OH_NativeWindow_NativeObjectReference(obj: *mut c_void) -> i32;
        pub fn OH_NativeWindow_NativeObjectUnreference(obj: *mut c_void) -> i32;
        pub fn OH_NativeWindow_SetColorSpace(
            window: *mut OHNativeWindow,
            color_space: OH_NativeBuffer_ColorSpace,
        ) -> i32;
    }

    #[link(name = "ace_ndk.z")]
    extern "C" {
        pub fn OH_NativeXComponent_GetXComponentId(
            component: *mut OH_NativeXComponent,
            id: *mut c_char,
            size: *mut u64,
        ) -> i32;
        pub fn OH_NativeXComponent_GetXComponentSize(
            component: *mut OH_NativeXComponent,
            window: *const c_void,
            width: *mut u64,
            height: *mut u64,
        ) -> i32;
        pub fn OH_NativeXComponent_GetTouchEvent(
            component: *mut OH_NativeXComponent,
            window: *const c_void,
            touch_event: *mut OH_NativeXComponent_TouchEvent,
        ) -> i32;
        pub fn OH_NativeXComponent_GetTouchPointToolType(
            component: *mut OH_NativeXComponent,
            point_index: u32,
            tool_type: *mut OH_NativeXComponent_TouchPointToolType,
        ) -> i32;
        pub fn OH_NativeXComponent_RegisterCallback(
            component: *mut OH_NativeXComponent,
            callback: *mut OH_NativeXComponent_Callback,
        ) -> i32;
    }

    /// # Safety
    /// `window` must be a live native window for the duration of the call.
    pub unsafe fn native_window_set_buffer_geometry(
        window: *mut OHNativeWindow,
        width: i32,
        height: i32,
    ) -> i32 {
        OH_NativeWindow_NativeWindowHandleOpt(window, SET_BUFFER_GEOMETRY, width, height)
    }

    pub fn resolve_set_expected_frame_rate_range() -> Option<SetExpectedFrameRateRangeFn> {
        static FN_PTR: OnceLock<usize> = OnceLock::new();
        let addr = *FN_PTR.get_or_init(|| {
            // SAFETY: `dlsym` is invoked with `RTLD_DEFAULT` and a static null-terminated name.
            let sym = unsafe {
                dlsym(
                    RTLD_DEFAULT,
                    c"OH_NativeXComponent_SetExpectedFrameRateRange".as_ptr(),
                )
            };
            sym as usize
        });
        if addr == 0 {
            None
        } else {
            // SAFETY: `addr` was resolved directly for `OH_NativeXComponent_SetExpectedFrameRateRange`.
            Some(unsafe { std::mem::transmute::<usize, SetExpectedFrameRateRangeFn>(addr) })
        }
    }

    pub fn mimetype_video_avc() -> *const c_char {
        unsafe { OH_AVCODEC_MIMETYPE_VIDEO_AVC }
    }
    pub fn mimetype_video_hevc() -> *const c_char {
        unsafe { OH_AVCODEC_MIMETYPE_VIDEO_HEVC }
    }
    pub fn md_key_max_input_size() -> *const c_char {
        unsafe { OH_MD_KEY_MAX_INPUT_SIZE }
    }
    pub fn md_key_width() -> *const c_char {
        unsafe { OH_MD_KEY_WIDTH }
    }
    pub fn md_key_height() -> *const c_char {
        unsafe { OH_MD_KEY_HEIGHT }
    }
    pub fn md_key_pixel_format() -> *const c_char {
        unsafe { OH_MD_KEY_PIXEL_FORMAT }
    }
    pub fn md_key_frame_rate() -> *const c_char {
        unsafe { OH_MD_KEY_FRAME_RATE }
    }
    pub fn md_key_video_pic_width() -> *const c_char {
        unsafe { OH_MD_KEY_VIDEO_PIC_WIDTH }
    }
    pub fn md_key_video_pic_height() -> *const c_char {
        unsafe { OH_MD_KEY_VIDEO_PIC_HEIGHT }
    }
    pub fn md_key_video_enable_low_latency() -> *const c_char {
        unsafe { OH_MD_KEY_VIDEO_ENABLE_LOW_LATENCY }
    }

    pub fn hilog_print_str(level: LogLevel, domain: u32, tag: &str, message: &str) {
        let Ok(c_tag) = CString::new(tag) else {
            return;
        };
        let Ok(c_msg) = CString::new(message) else {
            return;
        };
        // SAFETY: constant format string `"%{public}s"` prevents format injection; API 8+.
        unsafe {
            let _ = OH_LOG_Print(
                LOG_APP,
                level,
                domain,
                c_tag.as_ptr(),
                c"%{public}s".as_ptr(),
                c_msg.as_ptr(),
            );
        }
    }
}

// ---------------------------------------------------------------------------
// Non-OHOS host mock backend for unit & integration tests
// ---------------------------------------------------------------------------

#[cfg(not(target_env = "ohos"))]
pub mod mock {
    #![allow(clippy::missing_safety_doc, clippy::not_unsafe_ptr_arg_deref)]

    use super::*;
    use std::collections::HashMap;
    use std::sync::{Mutex, OnceLock};

    #[derive(Debug, Clone)]
    pub struct MockAudioBuilderState {
        pub stream_type: OH_AudioStream_Type,
        pub sample_rate_hz: i32,
        pub channels: i32,
        pub sample_format: OH_AudioStream_SampleFormat,
        pub encoding_type: OH_AudioStream_EncodingType,
        pub latency_mode: OH_AudioStream_LatencyMode,
        pub renderer_usage: OH_AudioStream_Usage,
        pub capturer_source: OH_AudioStream_SourceType,
        pub callback_frame_size: i32,
        pub renderer_callbacks: OH_AudioRenderer_Callbacks,
        pub capturer_callbacks: OH_AudioCapturer_Callbacks,
        pub user_data: usize,
    }

    #[derive(Debug, Clone)]
    pub struct MockAudioRendererState {
        pub sample_rate_hz: i32,
        pub channels: i32,
        pub usage: OH_AudioStream_Usage,
        pub latency_mode: OH_AudioStream_LatencyMode,
        pub callback_frame_size: i32,
        pub started: bool,
        pub stopped: bool,
        pub callbacks: OH_AudioRenderer_Callbacks,
        pub user_data: usize,
    }

    #[derive(Debug, Clone)]
    pub struct MockAudioCapturerState {
        pub sample_rate_hz: i32,
        pub channels: i32,
        pub source_type: OH_AudioStream_SourceType,
        pub latency_mode: OH_AudioStream_LatencyMode,
        pub started: bool,
        pub stopped: bool,
        pub callbacks: OH_AudioCapturer_Callbacks,
        pub user_data: usize,
    }

    #[derive(Debug, Clone, Default)]
    pub struct MockAvFormatState {
        pub mime: String,
        pub ints: HashMap<String, i32>,
        pub doubles: HashMap<String, f64>,
    }

    #[derive(Debug)]
    pub struct MockAvBufferState {
        pub data: Vec<u8>,
        pub attr: OH_AVCodecBufferAttr,
        pub fail_next_set_attr_with: Option<OH_AVErrCode>,
    }

    #[derive(Debug, Clone)]
    pub struct MockWindowState {
        pub ref_count: i32,
        pub width: i32,
        pub height: i32,
        pub color_space: OH_NativeBuffer_ColorSpace,
        pub reject_hdr10: bool,
        pub color_space_history: Vec<OH_NativeBuffer_ColorSpace>,
    }

    #[derive(Debug, Clone)]
    pub struct MockDecoderState {
        pub created_by_name: Option<String>,
        pub mime: String,
        pub configured: bool,
        pub prepared: bool,
        pub started: bool,
        pub stopped: bool,
        pub flushes: u32,
        pub resets: u32,
        pub surface: usize,
        pub format: Option<MockAvFormatState>,
        pub callbacks: OH_AVCodecCallback,
        pub user_data: usize,
        pub pushed_inputs: Vec<(u32, OH_AVCodecBufferAttr, Vec<u8>)>,
        pub rendered_outputs: Vec<(u32, i64)>,
        pub fail_next_push_with: Option<OH_AVErrCode>,
        pub fail_next_render_with: Option<OH_AVErrCode>,
    }

    #[derive(Debug, Clone)]
    pub struct MockCapabilityConfig {
        pub codec_name: String,
        pub profiles: Vec<i32>,
        pub supported_profile_levels: Vec<(i32, i32)>,
    }

    impl Default for MockCapabilityConfig {
        fn default() -> Self {
            Self {
                codec_name: "OMX.ohos.hevc.decoder.mock".to_string(),
                profiles: vec![
                    HEVC_PROFILE_MAIN,
                    HEVC_PROFILE_MAIN_10,
                    HEVC_PROFILE_MAIN_10_HDR10,
                ],
                supported_profile_levels: vec![
                    (HEVC_PROFILE_MAIN, HEVC_LEVEL_41),
                    (HEVC_PROFILE_MAIN_10, HEVC_LEVEL_41),
                ],
            }
        }
    }

    #[derive(Debug, Default)]
    pub struct MockRegistry {
        pub next_handle: usize,
        pub audio_builders: HashMap<usize, MockAudioBuilderState>,
        pub audio_renderers: HashMap<usize, MockAudioRendererState>,
        pub audio_capturers: HashMap<usize, MockAudioCapturerState>,
        pub formats: HashMap<usize, MockAvFormatState>,
        pub buffers: HashMap<usize, MockAvBufferState>,
        pub windows: HashMap<usize, MockWindowState>,
        pub decoders: HashMap<usize, MockDecoderState>,
        pub capability: MockCapabilityConfig,
        pub fail_voice_comm_source: bool,
        pub fail_fast_mode: bool,
        pub logs: Vec<(LogLevel, u32, String, String)>,
        pub expected_rate_ranges: Vec<OH_NativeXComponent_ExpectedRateRange>,
        pub mock_expected_rate_fn_present: bool,
    }

    impl MockRegistry {
        pub(crate) fn alloc_handle(&mut self) -> usize {
            self.next_handle = self.next_handle.wrapping_add(16).max(0x1000);
            self.next_handle
        }
    }

    pub fn registry() -> &'static Mutex<MockRegistry> {
        static REG: OnceLock<Mutex<MockRegistry>> = OnceLock::new();
        REG.get_or_init(|| {
            Mutex::new(MockRegistry {
                next_handle: 0x1000,
                capability: MockCapabilityConfig::default(),
                mock_expected_rate_fn_present: true,
                ..MockRegistry::default()
            })
        })
    }

    /// Creates a mock native window with ref_count = 1.
    pub fn create_window(reject_hdr10: bool) -> *mut OHNativeWindow {
        let mut reg = registry().lock().unwrap();
        let handle = reg.alloc_handle();
        reg.windows.insert(
            handle,
            MockWindowState {
                ref_count: 1,
                width: 0,
                height: 0,
                color_space: OH_COLORSPACE_NONE,
                reject_hdr10,
                color_space_history: Vec::new(),
            },
        );
        handle as *mut OHNativeWindow
    }

    pub fn window_snapshot(window: *mut OHNativeWindow) -> Option<MockWindowState> {
        let reg = registry().lock().unwrap();
        reg.windows.get(&(window as usize)).cloned()
    }

    pub fn create_av_buffer(capacity: usize) -> *mut OH_AVBuffer {
        let mut reg = registry().lock().unwrap();
        let handle = reg.alloc_handle();
        reg.buffers.insert(
            handle,
            MockAvBufferState {
                data: vec![0u8; capacity],
                attr: OH_AVCodecBufferAttr::default(),
                fail_next_set_attr_with: None,
            },
        );
        handle as *mut OH_AVBuffer
    }

    pub fn destroy_av_buffer(buffer: *mut OH_AVBuffer) {
        let mut reg = registry().lock().unwrap();
        reg.buffers.remove(&(buffer as usize));
    }

    pub fn create_av_format(mime: &str, width: i32, height: i32) -> *mut OH_AVFormat {
        let mut reg = registry().lock().unwrap();
        let handle = reg.alloc_handle();
        let mut ints = HashMap::new();
        ints.insert("width".to_string(), width);
        ints.insert("height".to_string(), height);
        reg.formats.insert(
            handle,
            MockAvFormatState {
                mime: mime.to_string(),
                ints,
                doubles: HashMap::new(),
            },
        );
        handle as *mut OH_AVFormat
    }

    pub fn destroy_av_format(format: *mut OH_AVFormat) {
        let mut reg = registry().lock().unwrap();
        reg.formats.remove(&(format as usize));
    }

    pub fn set_av_format_int(format: *mut OH_AVFormat, key: &str, value: i32) {
        let mut reg = registry().lock().unwrap();
        if let Some(fmt) = reg.formats.get_mut(&(format as usize)) {
            fmt.ints.insert(key.to_string(), value);
        }
    }

    pub fn set_av_buffer_attr(buffer: *mut OH_AVBuffer, attr: OH_AVCodecBufferAttr) {
        let mut reg = registry().lock().unwrap();
        if let Some(buf) = reg.buffers.get_mut(&(buffer as usize)) {
            buf.attr = attr;
        }
    }

    pub fn last_renderer_handle() -> Option<*mut OH_AudioRenderer> {
        let reg = registry().lock().unwrap();
        reg.audio_renderers
            .keys()
            .copied()
            .max()
            .map(|h| h as *mut OH_AudioRenderer)
    }

    pub fn renderer_snapshot(renderer: *mut OH_AudioRenderer) -> Option<MockAudioRendererState> {
        let reg = registry().lock().unwrap();
        reg.audio_renderers.get(&(renderer as usize)).cloned()
    }

    pub fn last_capturer_handle() -> Option<*mut OH_AudioCapturer> {
        let reg = registry().lock().unwrap();
        reg.audio_capturers
            .keys()
            .copied()
            .max()
            .map(|h| h as *mut OH_AudioCapturer)
    }

    pub fn capturer_snapshot(capturer: *mut OH_AudioCapturer) -> Option<MockAudioCapturerState> {
        let reg = registry().lock().unwrap();
        reg.audio_capturers.get(&(capturer as usize)).cloned()
    }

    pub fn last_decoder_handle() -> Option<*mut OH_AVCodec> {
        let reg = registry().lock().unwrap();
        reg.decoders
            .keys()
            .copied()
            .max()
            .map(|h| h as *mut OH_AVCodec)
    }

    pub fn decoder_snapshot(codec: *mut OH_AVCodec) -> Option<MockDecoderState> {
        let reg = registry().lock().unwrap();
        reg.decoders.get(&(codec as usize)).cloned()
    }

    pub fn set_decoder_failures(
        codec: *mut OH_AVCodec,
        push_err: Option<OH_AVErrCode>,
        render_err: Option<OH_AVErrCode>,
    ) {
        let mut reg = registry().lock().unwrap();
        if let Some(dec) = reg.decoders.get_mut(&(codec as usize)) {
            dec.fail_next_push_with = push_err;
            dec.fail_next_render_with = render_err;
        }
    }

    pub fn invoke_renderer_write(renderer: *mut OH_AudioRenderer, out: &mut [u8]) -> i32 {
        let (cb, user_data) = {
            let reg = registry().lock().unwrap();
            let Some(r) = reg.audio_renderers.get(&(renderer as usize)) else {
                return -1;
            };
            (r.callbacks.OH_AudioRenderer_OnWriteData, r.user_data)
        };
        if let Some(f) = cb {
            unsafe {
                f(
                    renderer,
                    user_data as *mut c_void,
                    out.as_mut_ptr().cast::<c_void>(),
                    out.len() as i32,
                )
            }
        } else {
            -1
        }
    }

    pub fn invoke_renderer_interrupt(
        renderer: *mut OH_AudioRenderer,
        force: OH_AudioInterrupt_ForceType,
        hint: OH_AudioInterrupt_Hint,
    ) -> i32 {
        let (cb, user_data) = {
            let reg = registry().lock().unwrap();
            let Some(r) = reg.audio_renderers.get(&(renderer as usize)) else {
                return -1;
            };
            (r.callbacks.OH_AudioRenderer_OnInterruptEvent, r.user_data)
        };
        if let Some(f) = cb {
            unsafe { f(renderer, user_data as *mut c_void, force, hint) }
        } else {
            -1
        }
    }

    pub fn invoke_renderer_error(
        renderer: *mut OH_AudioRenderer,
        err: OH_AudioStream_Result,
    ) -> i32 {
        let (cb, user_data) = {
            let reg = registry().lock().unwrap();
            let Some(r) = reg.audio_renderers.get(&(renderer as usize)) else {
                return -1;
            };
            (r.callbacks.OH_AudioRenderer_OnError, r.user_data)
        };
        if let Some(f) = cb {
            unsafe { f(renderer, user_data as *mut c_void, err) }
        } else {
            -1
        }
    }

    pub fn invoke_capturer_read(capturer: *mut OH_AudioCapturer, pcm: &[u8]) -> i32 {
        let (cb, user_data) = {
            let reg = registry().lock().unwrap();
            let Some(c) = reg.audio_capturers.get(&(capturer as usize)) else {
                return -1;
            };
            (c.callbacks.OH_AudioCapturer_OnReadData, c.user_data)
        };
        if let Some(f) = cb {
            let mut copy = pcm.to_vec();
            unsafe {
                f(
                    capturer,
                    user_data as *mut c_void,
                    copy.as_mut_ptr().cast::<c_void>(),
                    copy.len() as i32,
                )
            }
        } else {
            -1
        }
    }

    pub fn invoke_capturer_interrupt(
        capturer: *mut OH_AudioCapturer,
        force: OH_AudioInterrupt_ForceType,
        hint: OH_AudioInterrupt_Hint,
    ) -> i32 {
        let (cb, user_data) = {
            let reg = registry().lock().unwrap();
            let Some(c) = reg.audio_capturers.get(&(capturer as usize)) else {
                return -1;
            };
            (c.callbacks.OH_AudioCapturer_OnInterruptEvent, c.user_data)
        };
        if let Some(f) = cb {
            unsafe { f(capturer, user_data as *mut c_void, force, hint) }
        } else {
            -1
        }
    }

    pub fn invoke_decoder_input_ready(
        codec: *mut OH_AVCodec,
        index: u32,
        buffer: *mut OH_AVBuffer,
    ) {
        let (cb, user_data) = {
            let reg = registry().lock().unwrap();
            let Some(d) = reg.decoders.get(&(codec as usize)) else {
                return;
            };
            (d.callbacks.onNeedInputBuffer, d.user_data)
        };
        if let Some(f) = cb {
            unsafe { f(codec, index, buffer, user_data as *mut c_void) };
        }
    }

    pub fn invoke_decoder_output_ready(
        codec: *mut OH_AVCodec,
        index: u32,
        buffer: *mut OH_AVBuffer,
    ) {
        let (cb, user_data) = {
            let reg = registry().lock().unwrap();
            let Some(d) = reg.decoders.get(&(codec as usize)) else {
                return;
            };
            (d.callbacks.onNewOutputBuffer, d.user_data)
        };
        if let Some(f) = cb {
            unsafe { f(codec, index, buffer, user_data as *mut c_void) };
        }
    }

    pub fn invoke_decoder_error(codec: *mut OH_AVCodec, code: i32) {
        let (cb, user_data) = {
            let reg = registry().lock().unwrap();
            let Some(d) = reg.decoders.get(&(codec as usize)) else {
                return;
            };
            (d.callbacks.onError, d.user_data)
        };
        if let Some(f) = cb {
            unsafe { f(codec, code, user_data as *mut c_void) };
        }
    }

    pub fn invoke_decoder_stream_changed(codec: *mut OH_AVCodec, format: *mut OH_AVFormat) {
        let (cb, user_data) = {
            let reg = registry().lock().unwrap();
            let Some(d) = reg.decoders.get(&(codec as usize)) else {
                return;
            };
            (d.callbacks.onStreamChanged, d.user_data)
        };
        if let Some(f) = cb {
            unsafe { f(codec, format, user_data as *mut c_void) };
        }
    }
}

#[cfg(not(target_env = "ohos"))]
#[allow(clippy::missing_safety_doc, clippy::not_unsafe_ptr_arg_deref)]
mod platform {
    use super::*;
    use std::ffi::CStr;
    use std::ptr;

    fn cstr_to_string(ptr: *const c_char) -> String {
        if ptr.is_null() {
            return String::new();
        }
        unsafe { CStr::from_ptr(ptr) }
            .to_string_lossy()
            .into_owned()
    }

    pub fn mimetype_video_avc() -> *const c_char {
        c"video/avc".as_ptr()
    }
    pub fn mimetype_video_hevc() -> *const c_char {
        c"video/hevc".as_ptr()
    }
    pub fn md_key_max_input_size() -> *const c_char {
        c"max_input_size".as_ptr()
    }
    pub fn md_key_width() -> *const c_char {
        c"width".as_ptr()
    }
    pub fn md_key_height() -> *const c_char {
        c"height".as_ptr()
    }
    pub fn md_key_pixel_format() -> *const c_char {
        c"pixel_format".as_ptr()
    }
    pub fn md_key_frame_rate() -> *const c_char {
        c"frame_rate".as_ptr()
    }
    pub fn md_key_video_pic_width() -> *const c_char {
        c"video_picture_width".as_ptr()
    }
    pub fn md_key_video_pic_height() -> *const c_char {
        c"video_picture_height".as_ptr()
    }
    pub fn md_key_video_enable_low_latency() -> *const c_char {
        c"video_enable_low_latency".as_ptr()
    }

    pub fn hilog_print_str(level: LogLevel, domain: u32, tag: &str, message: &str) {
        if let Ok(mut reg) = mock::registry().lock() {
            reg.logs
                .push((level, domain, tag.to_string(), message.to_string()));
        }
    }

    pub unsafe fn OH_AudioStreamBuilder_Create(
        builder: *mut *mut OH_AudioStreamBuilder,
        stream_type: OH_AudioStream_Type,
    ) -> OH_AudioStream_Result {
        if builder.is_null() {
            return AUDIOSTREAM_ERROR_INVALID_PARAM;
        }
        let mut reg = mock::registry().lock().unwrap();
        let handle = reg.alloc_handle();
        reg.audio_builders.insert(
            handle,
            mock::MockAudioBuilderState {
                stream_type,
                sample_rate_hz: 0,
                channels: 0,
                sample_format: AUDIOSTREAM_SAMPLE_S16LE,
                encoding_type: AUDIOSTREAM_ENCODING_TYPE_RAW,
                latency_mode: AUDIOSTREAM_LATENCY_MODE_NORMAL,
                renderer_usage: AUDIOSTREAM_USAGE_UNKNOWN,
                capturer_source: AUDIOSTREAM_SOURCE_TYPE_INVALID,
                callback_frame_size: 0,
                renderer_callbacks: OH_AudioRenderer_Callbacks::default(),
                capturer_callbacks: OH_AudioCapturer_Callbacks::default(),
                user_data: 0,
            },
        );
        *builder = handle as *mut OH_AudioStreamBuilder;
        AUDIOSTREAM_SUCCESS
    }

    pub unsafe fn OH_AudioStreamBuilder_Destroy(
        builder: *mut OH_AudioStreamBuilder,
    ) -> OH_AudioStream_Result {
        if builder.is_null() {
            return AUDIOSTREAM_ERROR_INVALID_PARAM;
        }
        let mut reg = mock::registry().lock().unwrap();
        reg.audio_builders.remove(&(builder as usize));
        AUDIOSTREAM_SUCCESS
    }

    pub unsafe fn OH_AudioStreamBuilder_SetSamplingRate(
        builder: *mut OH_AudioStreamBuilder,
        rate: i32,
    ) -> OH_AudioStream_Result {
        let mut reg = mock::registry().lock().unwrap();
        let Some(b) = reg.audio_builders.get_mut(&(builder as usize)) else {
            return AUDIOSTREAM_ERROR_INVALID_PARAM;
        };
        b.sample_rate_hz = rate;
        AUDIOSTREAM_SUCCESS
    }

    pub unsafe fn OH_AudioStreamBuilder_SetChannelCount(
        builder: *mut OH_AudioStreamBuilder,
        channel_count: i32,
    ) -> OH_AudioStream_Result {
        let mut reg = mock::registry().lock().unwrap();
        let Some(b) = reg.audio_builders.get_mut(&(builder as usize)) else {
            return AUDIOSTREAM_ERROR_INVALID_PARAM;
        };
        b.channels = channel_count;
        AUDIOSTREAM_SUCCESS
    }

    pub unsafe fn OH_AudioStreamBuilder_SetSampleFormat(
        builder: *mut OH_AudioStreamBuilder,
        format: OH_AudioStream_SampleFormat,
    ) -> OH_AudioStream_Result {
        let mut reg = mock::registry().lock().unwrap();
        let Some(b) = reg.audio_builders.get_mut(&(builder as usize)) else {
            return AUDIOSTREAM_ERROR_INVALID_PARAM;
        };
        b.sample_format = format;
        AUDIOSTREAM_SUCCESS
    }

    pub unsafe fn OH_AudioStreamBuilder_SetEncodingType(
        builder: *mut OH_AudioStreamBuilder,
        encoding_type: OH_AudioStream_EncodingType,
    ) -> OH_AudioStream_Result {
        let mut reg = mock::registry().lock().unwrap();
        let Some(b) = reg.audio_builders.get_mut(&(builder as usize)) else {
            return AUDIOSTREAM_ERROR_INVALID_PARAM;
        };
        b.encoding_type = encoding_type;
        AUDIOSTREAM_SUCCESS
    }

    pub unsafe fn OH_AudioStreamBuilder_SetLatencyMode(
        builder: *mut OH_AudioStreamBuilder,
        latency_mode: OH_AudioStream_LatencyMode,
    ) -> OH_AudioStream_Result {
        let mut reg = mock::registry().lock().unwrap();
        let Some(b) = reg.audio_builders.get_mut(&(builder as usize)) else {
            return AUDIOSTREAM_ERROR_INVALID_PARAM;
        };
        b.latency_mode = latency_mode;
        AUDIOSTREAM_SUCCESS
    }

    pub unsafe fn OH_AudioStreamBuilder_SetRendererInfo(
        builder: *mut OH_AudioStreamBuilder,
        usage: OH_AudioStream_Usage,
    ) -> OH_AudioStream_Result {
        let mut reg = mock::registry().lock().unwrap();
        let Some(b) = reg.audio_builders.get_mut(&(builder as usize)) else {
            return AUDIOSTREAM_ERROR_INVALID_PARAM;
        };
        b.renderer_usage = usage;
        AUDIOSTREAM_SUCCESS
    }

    pub unsafe fn OH_AudioStreamBuilder_SetCapturerInfo(
        builder: *mut OH_AudioStreamBuilder,
        source_type: OH_AudioStream_SourceType,
    ) -> OH_AudioStream_Result {
        let mut reg = mock::registry().lock().unwrap();
        let fail_vc = reg.fail_voice_comm_source;
        let Some(b) = reg.audio_builders.get_mut(&(builder as usize)) else {
            return AUDIOSTREAM_ERROR_INVALID_PARAM;
        };
        if fail_vc && source_type == AUDIOSTREAM_SOURCE_TYPE_VOICE_COMMUNICATION {
            return AUDIOSTREAM_ERROR_UNSUPPORTED_FORMAT;
        }
        b.capturer_source = source_type;
        AUDIOSTREAM_SUCCESS
    }

    pub unsafe fn OH_AudioStreamBuilder_SetFrameSizeInCallback(
        builder: *mut OH_AudioStreamBuilder,
        frame_size: i32,
    ) -> OH_AudioStream_Result {
        let mut reg = mock::registry().lock().unwrap();
        let Some(b) = reg.audio_builders.get_mut(&(builder as usize)) else {
            return AUDIOSTREAM_ERROR_INVALID_PARAM;
        };
        b.callback_frame_size = frame_size;
        AUDIOSTREAM_SUCCESS
    }

    pub unsafe fn OH_AudioStreamBuilder_SetRendererCallback(
        builder: *mut OH_AudioStreamBuilder,
        callbacks: OH_AudioRenderer_Callbacks,
        user_data: *mut c_void,
    ) -> OH_AudioStream_Result {
        let mut reg = mock::registry().lock().unwrap();
        let Some(b) = reg.audio_builders.get_mut(&(builder as usize)) else {
            return AUDIOSTREAM_ERROR_INVALID_PARAM;
        };
        b.renderer_callbacks = callbacks;
        b.user_data = user_data as usize;
        AUDIOSTREAM_SUCCESS
    }

    pub unsafe fn OH_AudioStreamBuilder_SetCapturerCallback(
        builder: *mut OH_AudioStreamBuilder,
        callbacks: OH_AudioCapturer_Callbacks,
        user_data: *mut c_void,
    ) -> OH_AudioStream_Result {
        let mut reg = mock::registry().lock().unwrap();
        let Some(b) = reg.audio_builders.get_mut(&(builder as usize)) else {
            return AUDIOSTREAM_ERROR_INVALID_PARAM;
        };
        b.capturer_callbacks = callbacks;
        b.user_data = user_data as usize;
        AUDIOSTREAM_SUCCESS
    }

    pub unsafe fn OH_AudioStreamBuilder_GenerateRenderer(
        builder: *mut OH_AudioStreamBuilder,
        audio_renderer: *mut *mut OH_AudioRenderer,
    ) -> OH_AudioStream_Result {
        if audio_renderer.is_null() {
            return AUDIOSTREAM_ERROR_INVALID_PARAM;
        }
        let mut reg = mock::registry().lock().unwrap();
        let fail_fast = reg.fail_fast_mode;
        let Some(b) = reg.audio_builders.get(&(builder as usize)).cloned() else {
            return AUDIOSTREAM_ERROR_INVALID_PARAM;
        };
        let handle = reg.alloc_handle();
        let effective_mode = if fail_fast {
            AUDIOSTREAM_LATENCY_MODE_NORMAL
        } else {
            b.latency_mode
        };
        reg.audio_renderers.insert(
            handle,
            mock::MockAudioRendererState {
                sample_rate_hz: b.sample_rate_hz,
                channels: b.channels,
                usage: b.renderer_usage,
                latency_mode: effective_mode,
                callback_frame_size: b.callback_frame_size,
                started: false,
                stopped: false,
                callbacks: b.renderer_callbacks,
                user_data: b.user_data,
            },
        );
        *audio_renderer = handle as *mut OH_AudioRenderer;
        AUDIOSTREAM_SUCCESS
    }

    pub unsafe fn OH_AudioStreamBuilder_GenerateCapturer(
        builder: *mut OH_AudioStreamBuilder,
        audio_capturer: *mut *mut OH_AudioCapturer,
    ) -> OH_AudioStream_Result {
        if audio_capturer.is_null() {
            return AUDIOSTREAM_ERROR_INVALID_PARAM;
        }
        let mut reg = mock::registry().lock().unwrap();
        let Some(b) = reg.audio_builders.get(&(builder as usize)).cloned() else {
            return AUDIOSTREAM_ERROR_INVALID_PARAM;
        };
        let handle = reg.alloc_handle();
        reg.audio_capturers.insert(
            handle,
            mock::MockAudioCapturerState {
                sample_rate_hz: b.sample_rate_hz,
                channels: b.channels,
                source_type: b.capturer_source,
                latency_mode: b.latency_mode,
                started: false,
                stopped: false,
                callbacks: b.capturer_callbacks,
                user_data: b.user_data,
            },
        );
        *audio_capturer = handle as *mut OH_AudioCapturer;
        AUDIOSTREAM_SUCCESS
    }

    pub unsafe fn OH_AudioRenderer_Start(renderer: *mut OH_AudioRenderer) -> OH_AudioStream_Result {
        let mut reg = mock::registry().lock().unwrap();
        let Some(r) = reg.audio_renderers.get_mut(&(renderer as usize)) else {
            return AUDIOSTREAM_ERROR_INVALID_PARAM;
        };
        r.started = true;
        r.stopped = false;
        AUDIOSTREAM_SUCCESS
    }

    pub unsafe fn OH_AudioRenderer_Stop(renderer: *mut OH_AudioRenderer) -> OH_AudioStream_Result {
        let mut reg = mock::registry().lock().unwrap();
        let Some(r) = reg.audio_renderers.get_mut(&(renderer as usize)) else {
            return AUDIOSTREAM_ERROR_INVALID_PARAM;
        };
        r.stopped = true;
        r.started = false;
        AUDIOSTREAM_SUCCESS
    }

    pub unsafe fn OH_AudioRenderer_Release(
        renderer: *mut OH_AudioRenderer,
    ) -> OH_AudioStream_Result {
        let mut reg = mock::registry().lock().unwrap();
        reg.audio_renderers.remove(&(renderer as usize));
        AUDIOSTREAM_SUCCESS
    }

    pub unsafe fn OH_AudioRenderer_GetLatencyMode(
        renderer: *mut OH_AudioRenderer,
        latency_mode: *mut OH_AudioStream_LatencyMode,
    ) -> OH_AudioStream_Result {
        if latency_mode.is_null() {
            return AUDIOSTREAM_ERROR_INVALID_PARAM;
        }
        let reg = mock::registry().lock().unwrap();
        let Some(r) = reg.audio_renderers.get(&(renderer as usize)) else {
            return AUDIOSTREAM_ERROR_INVALID_PARAM;
        };
        *latency_mode = r.latency_mode;
        AUDIOSTREAM_SUCCESS
    }

    pub unsafe fn OH_AudioRenderer_GetFrameSizeInCallback(
        renderer: *mut OH_AudioRenderer,
        frame_size: *mut i32,
    ) -> OH_AudioStream_Result {
        if frame_size.is_null() {
            return AUDIOSTREAM_ERROR_INVALID_PARAM;
        }
        let reg = mock::registry().lock().unwrap();
        let Some(r) = reg.audio_renderers.get(&(renderer as usize)) else {
            return AUDIOSTREAM_ERROR_INVALID_PARAM;
        };
        *frame_size = r.callback_frame_size;
        AUDIOSTREAM_SUCCESS
    }

    pub unsafe fn OH_AudioCapturer_Start(capturer: *mut OH_AudioCapturer) -> OH_AudioStream_Result {
        let mut reg = mock::registry().lock().unwrap();
        let Some(c) = reg.audio_capturers.get_mut(&(capturer as usize)) else {
            return AUDIOSTREAM_ERROR_INVALID_PARAM;
        };
        c.started = true;
        c.stopped = false;
        AUDIOSTREAM_SUCCESS
    }

    pub unsafe fn OH_AudioCapturer_Stop(capturer: *mut OH_AudioCapturer) -> OH_AudioStream_Result {
        let mut reg = mock::registry().lock().unwrap();
        let Some(c) = reg.audio_capturers.get_mut(&(capturer as usize)) else {
            return AUDIOSTREAM_ERROR_INVALID_PARAM;
        };
        c.stopped = true;
        c.started = false;
        AUDIOSTREAM_SUCCESS
    }

    pub unsafe fn OH_AudioCapturer_Release(
        capturer: *mut OH_AudioCapturer,
    ) -> OH_AudioStream_Result {
        let mut reg = mock::registry().lock().unwrap();
        reg.audio_capturers.remove(&(capturer as usize));
        AUDIOSTREAM_SUCCESS
    }

    pub unsafe fn OH_AVCodec_GetCapabilityByCategory(
        mime: *const c_char,
        is_encoder: bool,
        category: OH_AVCodecCategory,
    ) -> *mut OH_AVCapability {
        if is_encoder || category != HARDWARE {
            return ptr::null_mut();
        }
        if cstr_to_string(mime) != "video/hevc" {
            return ptr::null_mut();
        }
        let reg = mock::registry().lock().unwrap();
        if reg.capability.codec_name.is_empty() {
            ptr::null_mut()
        } else {
            0xCAFE_usize as *mut OH_AVCapability
        }
    }

    pub unsafe fn OH_AVCapability_GetName(capability: *mut OH_AVCapability) -> *const c_char {
        if capability.is_null() {
            return ptr::null();
        }
        static CACHED_NAME: std::sync::OnceLock<CString> = std::sync::OnceLock::new();
        let reg = mock::registry().lock().unwrap();
        let name = reg.capability.codec_name.clone();
        drop(reg);
        let c = CACHED_NAME.get_or_init(|| CString::new(name).unwrap_or_default());
        c.as_ptr()
    }

    pub unsafe fn OH_AVCapability_GetSupportedProfiles(
        capability: *mut OH_AVCapability,
        profiles: *mut *const i32,
        profile_num: *mut u32,
    ) -> OH_AVErrCode {
        if capability.is_null() || profiles.is_null() || profile_num.is_null() {
            return AV_ERR_INVALID_VAL;
        }
        static CACHED_PROFILES: std::sync::OnceLock<Vec<i32>> = std::sync::OnceLock::new();
        let reg = mock::registry().lock().unwrap();
        let list = reg.capability.profiles.clone();
        drop(reg);
        let stored = CACHED_PROFILES.get_or_init(|| list);
        *profiles = stored.as_ptr();
        *profile_num = stored.len() as u32;
        AV_ERR_OK
    }

    pub unsafe fn OH_AVCapability_AreProfileAndLevelSupported(
        capability: *mut OH_AVCapability,
        profile: i32,
        level: i32,
    ) -> bool {
        if capability.is_null() {
            return false;
        }
        let reg = mock::registry().lock().unwrap();
        reg.capability
            .supported_profile_levels
            .contains(&(profile, level))
    }

    pub unsafe fn OH_AVFormat_CreateVideoFormat(
        mime_type: *const c_char,
        width: i32,
        height: i32,
    ) -> *mut OH_AVFormat {
        mock::create_av_format(&cstr_to_string(mime_type), width, height)
    }

    pub unsafe fn OH_AVFormat_Destroy(format: *mut OH_AVFormat) {
        mock::destroy_av_format(format);
    }

    pub unsafe fn OH_AVFormat_SetIntValue(
        format: *mut OH_AVFormat,
        key: *const c_char,
        value: i32,
    ) -> bool {
        let mut reg = mock::registry().lock().unwrap();
        let Some(fmt) = reg.formats.get_mut(&(format as usize)) else {
            return false;
        };
        fmt.ints.insert(cstr_to_string(key), value);
        true
    }

    pub unsafe fn OH_AVFormat_SetDoubleValue(
        format: *mut OH_AVFormat,
        key: *const c_char,
        value: f64,
    ) -> bool {
        let mut reg = mock::registry().lock().unwrap();
        let Some(fmt) = reg.formats.get_mut(&(format as usize)) else {
            return false;
        };
        fmt.doubles.insert(cstr_to_string(key), value);
        true
    }

    pub unsafe fn OH_AVFormat_GetIntValue(
        format: *mut OH_AVFormat,
        key: *const c_char,
        out: *mut i32,
    ) -> bool {
        if out.is_null() {
            return false;
        }
        let reg = mock::registry().lock().unwrap();
        let Some(fmt) = reg.formats.get(&(format as usize)) else {
            return false;
        };
        if let Some(&val) = fmt.ints.get(&cstr_to_string(key)) {
            *out = val;
            true
        } else {
            false
        }
    }

    pub unsafe fn OH_AVBuffer_GetBufferAttr(
        buffer: *mut OH_AVBuffer,
        attr: *mut OH_AVCodecBufferAttr,
    ) -> OH_AVErrCode {
        if buffer.is_null() || attr.is_null() {
            return AV_ERR_INVALID_VAL;
        }
        let reg = mock::registry().lock().unwrap();
        let Some(buf) = reg.buffers.get(&(buffer as usize)) else {
            return AV_ERR_INVALID_VAL;
        };
        *attr = buf.attr;
        AV_ERR_OK
    }

    pub unsafe fn OH_AVBuffer_SetBufferAttr(
        buffer: *mut OH_AVBuffer,
        attr: *const OH_AVCodecBufferAttr,
    ) -> OH_AVErrCode {
        if buffer.is_null() || attr.is_null() {
            return AV_ERR_INVALID_VAL;
        }
        let mut reg = mock::registry().lock().unwrap();
        let Some(buf) = reg.buffers.get_mut(&(buffer as usize)) else {
            return AV_ERR_INVALID_VAL;
        };
        if let Some(err) = buf.fail_next_set_attr_with.take() {
            return err;
        }
        buf.attr = *attr;
        AV_ERR_OK
    }

    pub unsafe fn OH_AVBuffer_GetAddr(buffer: *mut OH_AVBuffer) -> *mut u8 {
        let mut reg = mock::registry().lock().unwrap();
        let Some(buf) = reg.buffers.get_mut(&(buffer as usize)) else {
            return ptr::null_mut();
        };
        buf.data.as_mut_ptr()
    }

    pub unsafe fn OH_AVBuffer_GetCapacity(buffer: *mut OH_AVBuffer) -> i32 {
        let reg = mock::registry().lock().unwrap();
        let Some(buf) = reg.buffers.get(&(buffer as usize)) else {
            return -1;
        };
        buf.data.len() as i32
    }

    fn insert_decoder(created_by_name: Option<String>, mime: String) -> *mut OH_AVCodec {
        let mut reg = mock::registry().lock().unwrap();
        let handle = reg.alloc_handle();
        reg.decoders.insert(
            handle,
            mock::MockDecoderState {
                created_by_name,
                mime,
                configured: false,
                prepared: false,
                started: false,
                stopped: false,
                flushes: 0,
                resets: 0,
                surface: 0,
                format: None,
                callbacks: OH_AVCodecCallback::default(),
                user_data: 0,
                pushed_inputs: Vec::new(),
                rendered_outputs: Vec::new(),
                fail_next_push_with: None,
                fail_next_render_with: None,
            },
        );
        handle as *mut OH_AVCodec
    }

    pub unsafe fn OH_VideoDecoder_CreateByMime(mime: *const c_char) -> *mut OH_AVCodec {
        let m = cstr_to_string(mime);
        if m.is_empty() {
            return ptr::null_mut();
        }
        insert_decoder(None, m)
    }

    pub unsafe fn OH_VideoDecoder_CreateByName(name: *const c_char) -> *mut OH_AVCodec {
        let n = cstr_to_string(name);
        if n.is_empty() {
            return ptr::null_mut();
        }
        insert_decoder(Some(n), "video/hevc".to_string())
    }

    pub unsafe fn OH_VideoDecoder_Destroy(codec: *mut OH_AVCodec) -> OH_AVErrCode {
        let mut reg = mock::registry().lock().unwrap();
        if reg.decoders.remove(&(codec as usize)).is_some() {
            AV_ERR_OK
        } else {
            AV_ERR_INVALID_VAL
        }
    }

    pub unsafe fn OH_VideoDecoder_RegisterCallback(
        codec: *mut OH_AVCodec,
        callback: OH_AVCodecCallback,
        user_data: *mut c_void,
    ) -> OH_AVErrCode {
        let mut reg = mock::registry().lock().unwrap();
        let Some(d) = reg.decoders.get_mut(&(codec as usize)) else {
            return AV_ERR_INVALID_VAL;
        };
        d.callbacks = callback;
        d.user_data = user_data as usize;
        AV_ERR_OK
    }

    pub unsafe fn OH_VideoDecoder_SetSurface(
        codec: *mut OH_AVCodec,
        window: *mut OHNativeWindow,
    ) -> OH_AVErrCode {
        let mut reg = mock::registry().lock().unwrap();
        let Some(d) = reg.decoders.get_mut(&(codec as usize)) else {
            return AV_ERR_INVALID_VAL;
        };
        d.surface = window as usize;
        AV_ERR_OK
    }

    pub unsafe fn OH_VideoDecoder_Configure(
        codec: *mut OH_AVCodec,
        format: *mut OH_AVFormat,
    ) -> OH_AVErrCode {
        let mut reg = mock::registry().lock().unwrap();
        let fmt = reg.formats.get(&(format as usize)).cloned();
        let Some(d) = reg.decoders.get_mut(&(codec as usize)) else {
            return AV_ERR_INVALID_VAL;
        };
        d.configured = true;
        d.format = fmt;
        AV_ERR_OK
    }

    pub unsafe fn OH_VideoDecoder_Prepare(codec: *mut OH_AVCodec) -> OH_AVErrCode {
        let mut reg = mock::registry().lock().unwrap();
        let Some(d) = reg.decoders.get_mut(&(codec as usize)) else {
            return AV_ERR_INVALID_VAL;
        };
        d.prepared = true;
        AV_ERR_OK
    }

    pub unsafe fn OH_VideoDecoder_Start(codec: *mut OH_AVCodec) -> OH_AVErrCode {
        let mut reg = mock::registry().lock().unwrap();
        let Some(d) = reg.decoders.get_mut(&(codec as usize)) else {
            return AV_ERR_INVALID_VAL;
        };
        d.started = true;
        d.stopped = false;
        AV_ERR_OK
    }

    pub unsafe fn OH_VideoDecoder_Stop(codec: *mut OH_AVCodec) -> OH_AVErrCode {
        let mut reg = mock::registry().lock().unwrap();
        let Some(d) = reg.decoders.get_mut(&(codec as usize)) else {
            return AV_ERR_INVALID_VAL;
        };
        d.stopped = true;
        d.started = false;
        AV_ERR_OK
    }

    pub unsafe fn OH_VideoDecoder_Flush(codec: *mut OH_AVCodec) -> OH_AVErrCode {
        let mut reg = mock::registry().lock().unwrap();
        let Some(d) = reg.decoders.get_mut(&(codec as usize)) else {
            return AV_ERR_INVALID_VAL;
        };
        d.flushes += 1;
        AV_ERR_OK
    }

    pub unsafe fn OH_VideoDecoder_Reset(codec: *mut OH_AVCodec) -> OH_AVErrCode {
        let mut reg = mock::registry().lock().unwrap();
        let Some(d) = reg.decoders.get_mut(&(codec as usize)) else {
            return AV_ERR_INVALID_VAL;
        };
        d.resets += 1;
        d.started = false;
        d.prepared = false;
        AV_ERR_OK
    }

    pub unsafe fn OH_VideoDecoder_PushInputBuffer(
        codec: *mut OH_AVCodec,
        index: u32,
    ) -> OH_AVErrCode {
        let mut reg = mock::registry().lock().unwrap();
        let Some(d) = reg.decoders.get_mut(&(codec as usize)) else {
            return AV_ERR_INVALID_VAL;
        };
        if let Some(err) = d.fail_next_push_with.take() {
            return err;
        }
        d.pushed_inputs
            .push((index, OH_AVCodecBufferAttr::default(), Vec::new()));
        AV_ERR_OK
    }

    pub unsafe fn OH_VideoDecoder_RenderOutputBuffer(
        codec: *mut OH_AVCodec,
        index: u32,
    ) -> OH_AVErrCode {
        OH_VideoDecoder_RenderOutputBufferAtTime(codec, index, 0)
    }

    pub unsafe fn OH_VideoDecoder_RenderOutputBufferAtTime(
        codec: *mut OH_AVCodec,
        index: u32,
        render_timestamp_ns: i64,
    ) -> OH_AVErrCode {
        let mut reg = mock::registry().lock().unwrap();
        let Some(d) = reg.decoders.get_mut(&(codec as usize)) else {
            return AV_ERR_INVALID_VAL;
        };
        if let Some(err) = d.fail_next_render_with.take() {
            return err;
        }
        d.rendered_outputs.push((index, render_timestamp_ns));
        AV_ERR_OK
    }

    pub unsafe fn OH_NativeWindow_NativeObjectReference(obj: *mut c_void) -> i32 {
        if obj.is_null() {
            return -1;
        }
        let mut reg = mock::registry().lock().unwrap();
        let Some(w) = reg.windows.get_mut(&(obj as usize)) else {
            return -1;
        };
        w.ref_count += 1;
        0
    }

    pub unsafe fn OH_NativeWindow_NativeObjectUnreference(obj: *mut c_void) -> i32 {
        if obj.is_null() {
            return -1;
        }
        let mut reg = mock::registry().lock().unwrap();
        let Some(w) = reg.windows.get_mut(&(obj as usize)) else {
            return -1;
        };
        w.ref_count -= 1;
        0
    }

    pub unsafe fn OH_NativeWindow_SetColorSpace(
        window: *mut OHNativeWindow,
        color_space: OH_NativeBuffer_ColorSpace,
    ) -> i32 {
        let mut reg = mock::registry().lock().unwrap();
        let Some(w) = reg.windows.get_mut(&(window as usize)) else {
            return -1;
        };
        w.color_space_history.push(color_space);
        if w.reject_hdr10 && color_space == OH_COLORSPACE_BT2020_PQ_LIMIT {
            return -2;
        }
        w.color_space = color_space;
        0
    }

    pub unsafe fn native_window_set_buffer_geometry(
        window: *mut OHNativeWindow,
        width: i32,
        height: i32,
    ) -> i32 {
        let mut reg = mock::registry().lock().unwrap();
        let Some(w) = reg.windows.get_mut(&(window as usize)) else {
            return -1;
        };
        w.width = width;
        w.height = height;
        0
    }

    unsafe extern "C" fn mock_set_expected_frame_rate_range(
        _component: *mut OH_NativeXComponent,
        range: *mut OH_NativeXComponent_ExpectedRateRange,
    ) -> i32 {
        if range.is_null() {
            return OH_NATIVEXCOMPONENT_RESULT_BAD_PARAMETER;
        }
        let mut reg = mock::registry().lock().unwrap();
        reg.expected_rate_ranges.push(*range);
        OH_NATIVEXCOMPONENT_RESULT_SUCCESS
    }

    pub fn resolve_set_expected_frame_rate_range() -> Option<SetExpectedFrameRateRangeFn> {
        let reg = mock::registry().lock().unwrap();
        if reg.mock_expected_rate_fn_present {
            Some(mock_set_expected_frame_rate_range)
        } else {
            None
        }
    }
}

pub use platform::*;

/// Returns the system monotonic clock (`CLOCK_MONOTONIC`) in nanoseconds,
/// matching the timebase expected by `OH_VideoDecoder_RenderOutputBufferAtTime`.
#[cfg(unix)]
pub fn monotonic_now_ns() -> i64 {
    #[repr(C)]
    struct Timespec {
        tv_sec: std::ffi::c_long,
        tv_nsec: std::ffi::c_long,
    }
    #[cfg(target_os = "macos")]
    const CLOCK_MONOTONIC: c_int = 6;
    #[cfg(not(target_os = "macos"))]
    const CLOCK_MONOTONIC: c_int = 1;
    extern "C" {
        fn clock_gettime(clk_id: c_int, tp: *mut Timespec) -> c_int;
    }
    let mut ts = Timespec {
        tv_sec: 0,
        tv_nsec: 0,
    };
    // SAFETY: `ts` is a valid stack-allocated `Timespec`.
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

#[cfg(not(unix))]
pub fn monotonic_now_ns() -> i64 {
    use std::sync::OnceLock;
    use std::time::Instant;
    static EPOCH: OnceLock<Instant> = OnceLock::new();
    let start = *EPOCH.get_or_init(Instant::now);
    start.elapsed().as_nanos().min(i64::MAX as u128) as i64
}

/// Safe wrapper invoking `OH_NativeXComponent_SetExpectedFrameRateRange` resolved via `dlsym`.
/// Invokes the native expected-frame-rate function for a live component.
///
/// # Safety
/// `component` must be a valid `OH_NativeXComponent*` for the duration of the call.
pub unsafe fn set_expected_frame_rate_range(
    component: *mut OH_NativeXComponent,
    mut range: OH_NativeXComponent_ExpectedRateRange,
) -> Option<i32> {
    if component.is_null() {
        return Some(OH_NATIVEXCOMPONENT_RESULT_BAD_PARAMETER);
    }
    let func = resolve_set_expected_frame_rate_range()?;
    // SAFETY: `component` is non-null and `range` lives for the synchronous call.
    Some(func(component, &mut range))
}

pub fn hilog_debug(domain: u32, tag: &str, message: &str) {
    hilog_print_str(LOG_DEBUG, domain, tag, message);
}

pub fn hilog_info(domain: u32, tag: &str, message: &str) {
    hilog_print_str(LOG_INFO, domain, tag, message);
}

pub fn hilog_warn(domain: u32, tag: &str, message: &str) {
    hilog_print_str(LOG_WARN, domain, tag, message);
}

pub fn hilog_error(domain: u32, tag: &str, message: &str) {
    hilog_print_str(LOG_ERROR, domain, tag, message);
}
