use std::ffi::{c_char, c_void, CStr};
use std::sync::{Arc, RwLock, RwLockReadGuard};

use deskmate_protocol::protocol::K_MAX_VIDEO_FRAME_PAYLOAD;

use crate::sys::ANativeWindow;
use crate::video_decoder::{Counters, DecoderConfig, Stats, VideoDecoder};

#[repr(C)]
struct NativeConfig {
    mime: *const c_char,
    width: i32,
    height: i32,
    frame_rate: f64,
    color_mode: i32,
    is_10bit: bool,
    dynamic_range_mode: i32,
    preferred_codec: *const c_char,
    lan_mode: bool,
}

#[repr(C)]
pub(crate) struct VideoApi {
    create: extern "C" fn(i32) -> *mut c_void,
    destroy: unsafe extern "C" fn(*mut c_void),
    new_counters: extern "C" fn() -> *const c_void,
    drop_counters: unsafe extern "C" fn(*const c_void),
    counter_stats: unsafe extern "C" fn(*const c_void, *mut Stats),
    open: unsafe extern "C" fn(
        *const c_void,
        *const NativeConfig,
        *mut ANativeWindow,
        *const c_void,
        *mut u8,
        usize,
    ) -> bool,
    close: unsafe extern "C" fn(*const c_void),
    is_open: unsafe extern "C" fn(*const c_void) -> bool,
    push: unsafe extern "C" fn(*const c_void, *const u8, usize, i64, bool) -> bool,
    stats: unsafe extern "C" fn(*const c_void, *mut Stats),
    error: unsafe extern "C" fn(*const c_void, *mut u8, usize),
    consume_keyframe: unsafe extern "C" fn(*const c_void) -> i32,
}

#[no_mangle]
pub extern "C" fn dm_android_video_v1() -> *const VideoApi {
    static API: VideoApi = VideoApi {
        create,
        destroy,
        new_counters,
        drop_counters,
        counter_stats,
        open,
        close,
        is_open,
        push,
        stats,
        error,
        consume_keyframe,
    };
    &API
}

unsafe fn shared<'handle>(handle: *const c_void) -> RwLockReadGuard<'handle, VideoDecoder> {
    unsafe { &*handle.cast::<RwLock<VideoDecoder>>() }
        .read()
        .unwrap_or_else(|err| err.into_inner())
}

unsafe fn config(raw: *const NativeConfig) -> Option<DecoderConfig> {
    let raw = unsafe { raw.as_ref() }?;
    if raw.mime.is_null() || raw.preferred_codec.is_null() {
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
        color_mode: raw.color_mode,
        is_10bit: raw.is_10bit,
        dynamic_range_mode: raw.dynamic_range_mode,
        preferred_codec_name: unsafe { CStr::from_ptr(raw.preferred_codec) }
            .to_str()
            .ok()?
            .to_string(),
        lan_mode: raw.lan_mode,
    })
}

unsafe fn write_error(text: &str, out: *mut u8, size: usize) {
    if out.is_null() || size == 0 || size > isize::MAX as usize {
        return;
    }
    let len = text.floor_char_boundary(size - 1);
    unsafe {
        std::ptr::copy_nonoverlapping(text.as_ptr(), out, len);
        out.add(len).write(0);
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

extern "C" fn new_counters() -> *const c_void {
    Arc::into_raw(Arc::new(Counters::default())).cast()
}

unsafe extern "C" fn drop_counters(handle: *const c_void) {
    if !handle.is_null() {
        drop(unsafe { Arc::from_raw(handle.cast::<Counters>()) });
    }
}

unsafe extern "C" fn counter_stats(handle: *const c_void, out: *mut Stats) {
    if handle.is_null() || out.is_null() {
        return;
    }
    unsafe { out.write(VideoDecoder::snapshot_counters(&*handle.cast::<Counters>())) };
}

unsafe extern "C" fn open(
    handle: *const c_void,
    raw: *const NativeConfig,
    window: *mut ANativeWindow,
    counters: *const c_void,
    out_error: *mut u8,
    size: usize,
) -> bool {
    if handle.is_null() {
        unsafe { write_error("invalid decoder handle", out_error, size) };
        return false;
    }
    let Some(config) = (unsafe { config(raw) }) else {
        unsafe { write_error("invalid decoder config", out_error, size) };
        return false;
    };
    let counters = if counters.is_null() {
        None
    } else {
        let raw = counters.cast::<Counters>();
        unsafe {
            Arc::increment_strong_count(raw);
            Some(Arc::from_raw(raw))
        }
    };
    let mut decoder = unsafe { &*handle.cast::<RwLock<VideoDecoder>>() }
        .write()
        .unwrap_or_else(|err| err.into_inner());
    match unsafe { decoder.open(&config, window, counters) } {
        Ok(()) => true,
        Err(error) => {
            unsafe { write_error(&error, out_error, size) };
            false
        }
    }
}

unsafe extern "C" fn close(handle: *const c_void) {
    if handle.is_null() {
        return;
    }
    unsafe { &*handle.cast::<RwLock<VideoDecoder>>() }
        .write()
        .unwrap_or_else(|err| err.into_inner())
        .close();
}

unsafe extern "C" fn is_open(handle: *const c_void) -> bool {
    if handle.is_null() {
        return false;
    }
    unsafe { shared(handle) }.is_open()
}

unsafe extern "C" fn push(
    handle: *const c_void,
    data: *const u8,
    size: usize,
    pts_us: i64,
    keyframe: bool,
) -> bool {
    if handle.is_null() || data.is_null() || size == 0 || size > K_MAX_VIDEO_FRAME_PAYLOAD {
        return false;
    }
    let frame = unsafe { std::slice::from_raw_parts(data, size) }.to_vec();
    unsafe { shared(handle) }.push(frame, pts_us, keyframe)
}

unsafe extern "C" fn stats(handle: *const c_void, out: *mut Stats) {
    if handle.is_null() || out.is_null() {
        return;
    }
    unsafe { out.write(shared(handle).stats()) };
}

unsafe extern "C" fn error(handle: *const c_void, out: *mut u8, size: usize) {
    if handle.is_null() {
        unsafe { write_error("", out, size) };
        return;
    }
    let message = unsafe { shared(handle) }.last_error();
    unsafe { write_error(&message, out, size) };
}

unsafe extern "C" fn consume_keyframe(handle: *const c_void) -> i32 {
    if handle.is_null() {
        return 0;
    }
    unsafe { shared(handle) }
        .consume_keyframe_request_with_reason()
        .map_or(0, |reason| reason as i32)
}
