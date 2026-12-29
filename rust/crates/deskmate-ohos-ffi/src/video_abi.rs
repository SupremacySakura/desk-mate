use std::ffi::{c_char, c_void, CStr};
use std::sync::{RwLock, RwLockReadGuard, RwLockWriteGuard};

use deskmate_mobile_engine::IdrRequestResult;
use deskmate_protocol::protocol::K_MAX_VIDEO_FRAME_PAYLOAD;
use deskmate_transport::performance_diagnostics::RecoveryRequestSource;

use crate::sys::OHNativeWindow;
use crate::video_decoder::{DecoderConfig, DecoderStats, VideoDecoder};

#[repr(C)]
struct NativeDecoderConfig {
    mime: *const c_char,
    width: i32,
    height: i32,
    frame_rate: f64,
    is_10bit: bool,
    dynamic_range_mode: i32,
}

#[repr(C)]
struct DecoderState {
    open: bool,
    surface_attached: bool,
    attached_window: *mut OHNativeWindow,
}

#[repr(C)]
struct NativeCapabilities {
    supports_hevc_main10: bool,
    supports_hdr10: bool,
    supports_hevc_444: bool,
    codec_name: [u8; 256],
}

#[repr(C)]
pub(crate) struct VideoApi {
    create: extern "C" fn(i32) -> *mut c_void,
    destroy: unsafe extern "C" fn(*mut c_void),
    open: unsafe extern "C" fn(
        *const c_void,
        *const NativeDecoderConfig,
        *mut OHNativeWindow,
        bool,
    ) -> bool,
    close: unsafe extern "C" fn(*const c_void),
    reconfigure: unsafe extern "C" fn(*const c_void, *const NativeDecoderConfig) -> bool,
    push: unsafe extern "C" fn(*const c_void, *const u8, usize, i64, bool) -> bool,
    set_surface: unsafe extern "C" fn(*const c_void, *mut OHNativeWindow) -> bool,
    set_color_profile: unsafe extern "C" fn(*const c_void, i32, i32, bool),
    set_color_mode: unsafe extern "C" fn(*const c_void, i32),
    set_dynamic_range: unsafe extern "C" fn(*const c_void, i32),
    stats: unsafe extern "C" fn(*const c_void, *mut DecoderStats),
    state: unsafe extern "C" fn(*const c_void) -> DecoderState,
    error: unsafe extern "C" fn(*const c_void, *mut u8, usize),
    consume_keyframe: unsafe extern "C" fn(*const c_void) -> bool,
    consume_recovery: unsafe extern "C" fn(*const c_void) -> bool,
    sync_throttle: unsafe extern "C" fn(*const c_void, i64),
    has_keyframe: unsafe extern "C" fn(*const c_void, i64, i64) -> bool,
    keyframe_source: unsafe extern "C" fn(*const c_void) -> u8,
    complete_keyframe: unsafe extern "C" fn(*const c_void, i64, u8, u8),
    probe: unsafe extern "C" fn(*mut NativeCapabilities),
}

#[no_mangle]
extern "C" fn dm_ohos_video_v1() -> *const VideoApi {
    static API: VideoApi = VideoApi {
        create,
        destroy,
        open,
        close,
        reconfigure,
        push,
        set_surface,
        set_color_profile,
        set_color_mode,
        set_dynamic_range,
        stats,
        state,
        error,
        consume_keyframe,
        consume_recovery,
        sync_throttle,
        has_keyframe,
        keyframe_source,
        complete_keyframe,
        probe,
    };
    &API
}

unsafe fn shared<'handle>(handle: *const c_void) -> RwLockReadGuard<'handle, VideoDecoder> {
    unsafe { &*handle.cast::<RwLock<VideoDecoder>>() }
        .read()
        .unwrap_or_else(|err| err.into_inner())
}

unsafe fn exclusive<'handle>(handle: *const c_void) -> RwLockWriteGuard<'handle, VideoDecoder> {
    unsafe { &*handle.cast::<RwLock<VideoDecoder>>() }
        .write()
        .unwrap_or_else(|err| err.into_inner())
}

unsafe fn config(raw: *const NativeDecoderConfig) -> Option<DecoderConfig> {
    let raw = unsafe { raw.as_ref() }?;
    if raw.mime.is_null() {
        return None;
    }
    let mime = unsafe { CStr::from_ptr(raw.mime) }.to_str().ok()?;
    if !matches!(mime, "video/avc" | "video/hevc") {
        return None;
    }
    Some(DecoderConfig {
        mime: mime.to_string(),
        width: raw.width,
        height: raw.height,
        frame_rate: raw.frame_rate,
        color_mode: 0,
        is_10bit: raw.is_10bit,
        dynamic_range_mode: raw.dynamic_range_mode,
        preferred_codec_name: String::new(),
    })
}

fn write_text(text: &str, buffer: &mut [u8]) {
    if let Some(max) = buffer.len().checked_sub(1) {
        let len = text.floor_char_boundary(max);
        buffer[..len].copy_from_slice(&text.as_bytes()[..len]);
        buffer[len] = 0;
    }
}

extern "C" fn create(wake_fd: i32) -> *mut c_void {
    Box::into_raw(Box::new(RwLock::new(VideoDecoder::new(wake_fd)))).cast()
}
unsafe extern "C" fn destroy(handle: *mut c_void) {
    if !handle.is_null() {
        drop(unsafe { Box::from_raw(handle.cast::<RwLock<VideoDecoder>>()) });
    }
}
unsafe extern "C" fn open(
    handle: *const c_void,
    raw: *const NativeDecoderConfig,
    window: *mut OHNativeWindow,
    lan: bool,
) -> bool {
    if handle.is_null() {
        return false;
    }
    unsafe { config(raw) }
        .is_some_and(|config| unsafe { exclusive(handle).open(&config, window, lan) })
}
unsafe extern "C" fn close(handle: *const c_void) {
    if handle.is_null() {
        return;
    }
    unsafe { exclusive(handle) }.close();
}
unsafe extern "C" fn reconfigure(handle: *const c_void, raw: *const NativeDecoderConfig) -> bool {
    if handle.is_null() {
        return false;
    }
    unsafe { config(raw) }.is_some_and(|config| unsafe { exclusive(handle) }.reconfigure(&config))
}
unsafe extern "C" fn push(
    handle: *const c_void,
    data: *const u8,
    size: usize,
    pts: i64,
    keyframe: bool,
) -> bool {
    if handle.is_null() || data.is_null() || size == 0 || size > K_MAX_VIDEO_FRAME_PAYLOAD {
        return false;
    }
    let frame = unsafe { std::slice::from_raw_parts(data, size) }.to_vec();
    unsafe { shared(handle) }.push(frame, pts, keyframe)
}
unsafe extern "C" fn set_surface(handle: *const c_void, window: *mut OHNativeWindow) -> bool {
    if handle.is_null() {
        return false;
    }
    unsafe { exclusive(handle).set_surface(window) }
}
unsafe extern "C" fn set_color_profile(
    handle: *const c_void,
    color: i32,
    range: i32,
    ten_bit: bool,
) {
    if handle.is_null() {
        return;
    }
    unsafe { exclusive(handle) }.set_color_profile_state(color, range, ten_bit);
}
unsafe extern "C" fn set_color_mode(handle: *const c_void, mode: i32) {
    if handle.is_null() {
        return;
    }
    unsafe { exclusive(handle) }.set_color_mode(mode);
}
unsafe extern "C" fn set_dynamic_range(handle: *const c_void, mode: i32) {
    if handle.is_null() {
        return;
    }
    unsafe { exclusive(handle) }.set_dynamic_range_mode(mode);
}
unsafe extern "C" fn stats(handle: *const c_void, out: *mut DecoderStats) {
    if handle.is_null() || out.is_null() {
        return;
    }
    unsafe { out.write(shared(handle).stats()) };
}
unsafe extern "C" fn state(handle: *const c_void) -> DecoderState {
    if handle.is_null() {
        return DecoderState {
            open: false,
            surface_attached: false,
            attached_window: std::ptr::null_mut(),
        };
    }
    let decoder = unsafe { shared(handle) };
    DecoderState {
        open: decoder.is_open(),
        surface_attached: decoder.surface_attached(),
        attached_window: decoder.attached_window(),
    }
}
unsafe extern "C" fn error(handle: *const c_void, out: *mut u8, size: usize) {
    if out.is_null() || size == 0 || size > isize::MAX as usize {
        return;
    }
    if handle.is_null() {
        write_text("", unsafe { std::slice::from_raw_parts_mut(out, size) });
        return;
    }
    let error = unsafe { shared(handle) }.last_error();
    write_text(&error, unsafe { std::slice::from_raw_parts_mut(out, size) });
}
unsafe extern "C" fn consume_keyframe(handle: *const c_void) -> bool {
    if handle.is_null() {
        return false;
    }
    unsafe { shared(handle) }.consume_keyframe_request()
}
unsafe extern "C" fn consume_recovery(handle: *const c_void) -> bool {
    if handle.is_null() {
        return false;
    }
    unsafe { shared(handle) }.consume_recovery_request()
}
unsafe extern "C" fn sync_throttle(handle: *const c_void, time_ns: i64) {
    if handle.is_null() {
        return;
    }
    unsafe { shared(handle) }.sync_idr_throttle_anchor(time_ns);
}
unsafe extern "C" fn has_keyframe(handle: *const c_void, now: i64, last_idr: i64) -> bool {
    if handle.is_null() {
        return false;
    }
    unsafe { shared(handle) }.has_pending_keyframe_request(now, last_idr)
}
unsafe extern "C" fn keyframe_source(handle: *const c_void) -> u8 {
    if handle.is_null() {
        return RecoveryRequestSource::Unknown as u8;
    }
    unsafe { shared(handle) }.pending_keyframe_request_source() as u8
}
unsafe extern "C" fn complete_keyframe(handle: *const c_void, now: i64, result: u8, source: u8) {
    if handle.is_null() {
        return;
    }
    let result = match result {
        0 => IdrRequestResult::Accepted,
        1 => IdrRequestResult::Duplicate,
        3 => IdrRequestResult::Throttled,
        4 => IdrRequestResult::SuppressedInFlight,
        _ => IdrRequestResult::InvalidState,
    };
    let source = match source {
        1 => RecoveryRequestSource::PeerRequest,
        2 => RecoveryRequestSource::Congestion,
        3 => RecoveryRequestSource::FirstFrame,
        4 => RecoveryRequestSource::QueueOverflow,
        5 => RecoveryRequestSource::InputFailure,
        6 => RecoveryRequestSource::RenderStall,
        7 => RecoveryRequestSource::ForegroundResume,
        8 => RecoveryRequestSource::DecoderError,
        9 => RecoveryRequestSource::StreamChange,
        _ => RecoveryRequestSource::Unknown,
    };
    let source = (source != RecoveryRequestSource::Unknown).then_some(source);
    unsafe { shared(handle) }.complete_keyframe_request(now, result, source);
}
unsafe extern "C" fn probe(out: *mut NativeCapabilities) {
    if out.is_null() {
        return;
    }
    let capabilities = VideoDecoder::probe_hardware_capabilities();
    let mut result = NativeCapabilities {
        supports_hevc_main10: capabilities.supports_hevc_main10,
        supports_hdr10: capabilities.supports_hdr10,
        supports_hevc_444: capabilities.supports_hevc_444,
        codec_name: [0; 256],
    };
    write_text(&capabilities.hevc_hw_codec_name, &mut result.codec_name);
    unsafe { out.write(result) };
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::ptr;

    #[test]
    fn video_vtable_guards_null_handles_and_outputs() {
        let api = unsafe { &*dm_ohos_video_v1() };
        unsafe {
            (api.destroy)(ptr::null_mut());
            assert!(!(api.open)(
                ptr::null(),
                ptr::null(),
                ptr::null_mut(),
                false
            ));
            (api.close)(ptr::null());
            assert!(!(api.reconfigure)(ptr::null(), ptr::null()));
            assert!(!(api.push)(ptr::null(), ptr::null(), 0, 0, false));
            assert!(!(api.set_surface)(ptr::null(), ptr::null_mut()));
            (api.set_color_profile)(ptr::null(), 0, 0, false);
            (api.set_color_mode)(ptr::null(), 0);
            (api.set_dynamic_range)(ptr::null(), 0);
            (api.stats)(ptr::null(), ptr::null_mut());
            let st = (api.state)(ptr::null());
            assert!(!st.open);
            assert!(!st.surface_attached);
            assert!(st.attached_window.is_null());
            (api.error)(ptr::null(), ptr::null_mut(), 0);
            let mut err_buf = [0xFFu8; 8];
            (api.error)(ptr::null(), err_buf.as_mut_ptr(), err_buf.len());
            assert_eq!(err_buf[0], 0);
            assert!(!(api.consume_keyframe)(ptr::null()));
            assert!(!(api.consume_recovery)(ptr::null()));
            (api.sync_throttle)(ptr::null(), 0);
            assert!(!(api.has_keyframe)(ptr::null(), 0, 0));
            assert_eq!(
                (api.keyframe_source)(ptr::null()),
                RecoveryRequestSource::Unknown as u8
            );
            (api.complete_keyframe)(ptr::null(), 0, 0, 0);
            (api.probe)(ptr::null_mut());
        }
    }
}
