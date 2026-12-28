//! Pure-Rust `MobileSessionRuntime` bindings for the HarmonyOS NAPI thin bridge.
//!
//! Exposes `dm_ohos_runtime_v1()` (the versioned `MobileRuntimeApi` table) plus a
//! flat, pointer-simple `dm_ohos_rt_*` C surface so the C++ NAPI bridge never
//! mirrors large Rust structs. Session start helpers build `DeviceSessionConfig`
//! via `MobileSessionRuntime::build_session_config` so mirrored preferences
//! (`preferred_codec`, dynamic range, display metrics, timeouts) apply to both
//! USB and LAN sessions.

use std::ffi::{c_char, c_int, c_void, CStr};
use std::panic::{catch_unwind, AssertUnwindSafe};
use std::ptr;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::Arc;

use deskmate_mobile_engine::engine_abi::write_utf8_to_buf;
use deskmate_mobile_engine::engine_abi::EngineClipboardCallbackFn;
use deskmate_mobile_engine::runtime_abi::{
    MobileRuntimeApi, RuntimeDeviceConfigC, MOBILE_RUNTIME_ABI_VERSION,
};
use deskmate_mobile_engine::{ClipboardCallback, ClipboardSendResult, MobileSessionRuntime};
use deskmate_protocol::lan_policy::{
    parse_pairing_uri, validate_lan_address, LanPairingEndpoint, LanPolicyError,
    K_DEFAULT_LAN_CONTROL_PORT,
};
use deskmate_protocol::protocol::{ClientPlatform, LanFecMode};
use deskmate_transport::lan_socket::{enumerate_local_lan_ipv4, is_peer_on_usb_network};

use crate::audio_player::AudioPlayer;
use crate::mic_capturer::MicCapturer;
use crate::video_decoder::VideoDecoder;

pub type OhosRuntime = MobileSessionRuntime<VideoDecoder, AudioPlayer, MicCapturer>;

static RUNTIME_API: MobileRuntimeApi = MobileRuntimeApi::for_runtime::<OhosRuntime>();
static LAST_LAN_USER_INITIATED: AtomicBool = AtomicBool::new(false);

const ARKTS_FEC_HIGH: i64 = 1;
const ARKTS_FEC_OFF: i64 = 2;

fn api() -> &'static MobileRuntimeApi {
    &RUNTIME_API
}

fn base_device_config() -> RuntimeDeviceConfigC {
    RuntimeDeviceConfigC {
        width: 1920,
        height: 1200,
        refresh_hz: 60,
        client_platform: ClientPlatform::HarmonyOS as u8,
        supports_hevc: true,
        supports_p010: VideoDecoder::probe_hardware_capabilities().supports_hevc_main10,
        supports_clipboard_sync: true,
        supports_readiness_feedback: true,
        supports_input_share: false,
    }
}

unsafe fn runtime_ref<'a>(handle: *const c_void) -> Option<&'a OhosRuntime> {
    unsafe { handle.cast::<OhosRuntime>().as_ref() }
}

unsafe fn runtime_mut<'a>(handle: *mut c_void) -> Option<&'a mut OhosRuntime> {
    unsafe { handle.cast::<OhosRuntime>().as_mut() }
}

unsafe fn cstr_string(ptr: *const c_char) -> String {
    if ptr.is_null() {
        return String::new();
    }
    unsafe { CStr::from_ptr(ptr) }
        .to_string_lossy()
        .into_owned()
}

unsafe fn write_json<F>(out_buf: *mut c_char, out_cap: usize, make: F) -> usize
where
    F: FnOnce() -> String,
{
    let text = make();
    unsafe { write_utf8_to_buf(&text, out_buf, out_cap) }
}

#[no_mangle]
pub extern "C" fn dm_ohos_runtime_v1() -> *const MobileRuntimeApi {
    &RUNTIME_API
}

#[no_mangle]
pub extern "C" fn dm_ohos_runtime_abi_version() -> u32 {
    MOBILE_RUNTIME_ABI_VERSION
}

#[no_mangle]
pub extern "C" fn dm_ohos_runtime_create() -> *mut c_void {
    catch_unwind(|| {
        let runtime = OhosRuntime::new(
            VideoDecoder::new(-1),
            AudioPlayer::new(),
            MicCapturer::new(),
        );
        let caps = VideoDecoder::probe_hardware_capabilities();
        runtime.set_client_hdr_capabilities(
            caps.supports_hevc_main10,
            caps.supports_hdr10,
            &caps.hevc_hw_codec_name,
        );
        runtime.set_client_hevc444_support(caps.supports_hevc_444);
        LAST_LAN_USER_INITIATED.store(false, Ordering::Release);
        Box::into_raw(Box::new(runtime)).cast::<c_void>()
    })
    .unwrap_or(ptr::null_mut())
}

/// # Safety
/// `handle` must be a live pointer returned by `dm_ohos_runtime_create`.
#[no_mangle]
pub unsafe extern "C" fn dm_ohos_runtime_destroy(handle: *mut c_void) {
    let _ = catch_unwind(AssertUnwindSafe(|| unsafe {
        if let Some(rt) = runtime_mut(handle) {
            rt.set_clipboard_callback(None);
            rt.stop();
        }
        drop(Box::from_raw(handle.cast::<OhosRuntime>()));
    }));
}

/// # Safety
/// `handle` must be a live runtime handle; `window` is borrowed by the decoder.
#[no_mangle]
pub unsafe extern "C" fn dm_ohos_rt_start_usb(handle: *mut c_void, fd: c_int) -> bool {
    catch_unwind(AssertUnwindSafe(|| unsafe {
        let Some(rt) = runtime_mut(handle) else {
            return false;
        };
        if fd <= 0 {
            return false;
        }
        if rt.is_lan_running() {
            if rt.lan_is_usb_ip() || LAST_LAN_USER_INITIATED.load(Ordering::Acquire) {
                return false;
            }
            rt.stop_lan();
        }
        if rt.is_usb_running() {
            return true;
        }
        rt.stop();
        let config = rt.build_session_config(base_device_config());
        let started = rt.start_usb(fd, config).is_ok();
        if started {
            LAST_LAN_USER_INITIATED.store(false, Ordering::Release);
        }
        started
    }))
    .unwrap_or(false)
}

fn parse_ohos_lan_connect_options(
    json: &str,
    allow_loopback: bool,
) -> Option<deskmate_mobile_engine::LanConnectOptions> {
    let host_ip = json_string_field(json, "hostIp").unwrap_or_default();
    let explicit_tcp_port = json_field_value_start(json, "tcpPort").is_some();
    let tcp_port = json_i64_field(json, "tcpPort", i64::from(K_DEFAULT_LAN_CONTROL_PORT))
        .clamp(1, 65_535) as u16;
    let pin = json_string_field(json, "pin").unwrap_or_default();
    let qr_uri = json_string_field(json, "qrUri").unwrap_or_default();
    let expected_fingerprint = json_string_field(json, "expectedFingerprint").unwrap_or_default();
    let trust_store_path = json_string_field(json, "trustStorePath").unwrap_or_default();
    let mut device_name = json_string_field(json, "clientName").unwrap_or_default();
    if device_name.is_empty() {
        device_name = "HarmonyOS DeskMate".to_owned();
    }
    let fec_raw = json_i64_field(json, "fecMode", 0);
    let fec_mode = match fec_raw {
        ARKTS_FEC_HIGH => LanFecMode::High as u8,
        ARKTS_FEC_OFF => LanFecMode::Off as u8,
        _ => LanFecMode::Auto as u8,
    };
    let prefer_udp_video = json_bool_field(json, "preferUdpVideo", true);
    let allow_preempt_usb = json_bool_field(json, "allowPreemptUsb", false);

    let mut target_ip = host_ip;
    let mut target_port = tcp_port;
    if !qr_uri.is_empty() {
        let mut parsed = LanPairingEndpoint::default();
        if parse_pairing_uri(&qr_uri, &mut parsed, allow_loopback) != LanPolicyError::Ok {
            return None;
        }
        target_ip = parsed.ip;
        if parsed.port > 0 && (!explicit_tcp_port || tcp_port == K_DEFAULT_LAN_CONTROL_PORT) {
            target_port = parsed.port;
        }
    }
    if validate_lan_address(&target_ip, allow_loopback, None) != LanPolicyError::Ok {
        return None;
    }

    let target_is_usb_ip = is_peer_on_usb_network(&target_ip, &enumerate_local_lan_ipv4());
    Some(deskmate_mobile_engine::LanConnectOptions {
        host_ip: target_ip,
        tcp_port: target_port,
        pin,
        qr_uri,
        expected_fingerprint,
        trust_store_path,
        device_name,
        fec_mode,
        prefer_udp_video,
        allow_preempt_usb,
        target_is_usb_ip_hint: target_is_usb_ip,
    })
}

/// # Safety
/// `handle` must be a live runtime handle and `config_json` a valid C string.
#[no_mangle]
pub unsafe extern "C" fn dm_ohos_rt_start_lan_json(
    handle: *mut c_void,
    config_json: *const c_char,
) -> bool {
    catch_unwind(AssertUnwindSafe(|| unsafe {
        let Some(rt) = runtime_mut(handle) else {
            return false;
        };
        let json = cstr_string(config_json);
        let Some(options) = parse_ohos_lan_connect_options(&json, false) else {
            return false;
        };
        let allow_preempt_usb = options.allow_preempt_usb;
        let config = rt.build_session_config(base_device_config());
        match rt.start_lan_with_config(options, config) {
            Ok(()) => {
                LAST_LAN_USER_INITIATED.store(allow_preempt_usb, Ordering::Release);
                true
            }
            Err(_) => false,
        }
    }))
    .unwrap_or(false)
}

macro_rules! simple_bool_fn {
    ($name:ident, $method:ident) => {
        /// # Safety
        /// `handle` must be a live runtime handle.
        #[no_mangle]
        pub unsafe extern "C" fn $name(handle: *const c_void) -> bool {
            catch_unwind(AssertUnwindSafe(|| unsafe {
                runtime_ref(handle).is_some_and(|rt| rt.$method())
            }))
            .unwrap_or(false)
        }
    };
}

simple_bool_fn!(dm_ohos_rt_is_running, is_running);
simple_bool_fn!(dm_ohos_rt_is_lan_running, is_lan_running);

/// # Safety
/// `handle` must be a live runtime handle.
#[no_mangle]
pub unsafe extern "C" fn dm_ohos_rt_reconnect_session(handle: *const c_void) -> bool {
    catch_unwind(AssertUnwindSafe(|| unsafe {
        runtime_ref(handle).is_some_and(OhosRuntime::reconnect_session)
    }))
    .unwrap_or(false)
}

/// # Safety
/// `handle` must be a live runtime handle.
#[no_mangle]
pub unsafe extern "C" fn dm_ohos_rt_request_stop(handle: *const c_void) -> bool {
    catch_unwind(AssertUnwindSafe(|| unsafe {
        if let Some(rt) = runtime_ref(handle) {
            rt.request_stop();
            return true;
        }
        false
    }))
    .unwrap_or(false)
}

/// # Safety
/// `handle` must be a live runtime handle.
#[no_mangle]
pub unsafe extern "C" fn dm_ohos_rt_stop_session(handle: *mut c_void) -> bool {
    catch_unwind(AssertUnwindSafe(|| unsafe {
        if let Some(rt) = runtime_mut(handle) {
            rt.stop();
            LAST_LAN_USER_INITIATED.store(false, Ordering::Release);
            return true;
        }
        false
    }))
    .unwrap_or(false)
}

/// # Safety
/// `handle` must be a live runtime handle.
#[no_mangle]
pub unsafe extern "C" fn dm_ohos_rt_stop_lan(handle: *mut c_void) -> bool {
    catch_unwind(AssertUnwindSafe(|| unsafe {
        if let Some(rt) = handle.cast::<OhosRuntime>().as_mut() {
            rt.stop_lan();
            LAST_LAN_USER_INITIATED.store(false, Ordering::Release);
            return true;
        }
        false
    }))
    .unwrap_or(false)
}

/// # Safety
/// `handle` must be a live runtime handle. Non-null `window` must remain valid
/// until detached with null or session stop.
#[no_mangle]
pub unsafe extern "C" fn dm_ohos_rt_set_surface(handle: *const c_void, window: *mut c_void) {
    let _ = catch_unwind(AssertUnwindSafe(|| unsafe {
        if let Some(rt) = runtime_ref(handle) {
            rt.set_surface(window);
        }
    }));
}

/// # Safety
/// `handle` must be a live runtime handle.
#[no_mangle]
pub unsafe extern "C" fn dm_ohos_rt_set_viewport(handle: *const c_void, width: u32, height: u32) {
    let _ = catch_unwind(AssertUnwindSafe(|| unsafe {
        if let Some(rt) = runtime_ref(handle) {
            rt.set_viewport(width, height);
        }
    }));
}

/// # Safety
/// `handle` must be a live runtime handle.
#[no_mangle]
pub unsafe extern "C" fn dm_ohos_rt_set_display_metrics(
    handle: *const c_void,
    width: u32,
    height: u32,
    refresh_hz: u32,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| unsafe {
        if let Some(rt) = runtime_ref(handle) {
            let w = width & !1;
            let h = height & !1;
            if w < 640 || h < 480 {
                return;
            }
            rt.set_display_metrics(w, h, 1.0, refresh_hz);
        }
    }));
}

/// # Safety
/// `handle` must be live and `codec` a valid C string.
#[no_mangle]
pub unsafe extern "C" fn dm_ohos_rt_set_preferred_codec(
    handle: *const c_void,
    codec: *const c_char,
) -> bool {
    catch_unwind(AssertUnwindSafe(|| unsafe {
        let Some(rt) = runtime_ref(handle) else {
            return false;
        };
        let raw = cstr_string(codec);
        let norm = match raw.as_str() {
            "hevc" => "hevc",
            "h264" => "h264",
            _ => "auto",
        };
        rt.set_preferred_codec(norm);
        true
    }))
    .unwrap_or(false)
}

/// # Safety
/// `handle` must be a live runtime handle.
#[no_mangle]
pub unsafe extern "C" fn dm_ohos_rt_set_preferred_refresh_hz(
    handle: *const c_void,
    encoded_hz: u32,
) -> bool {
    catch_unwind(AssertUnwindSafe(|| unsafe {
        let Some(rt) = runtime_ref(handle) else {
            return false;
        };
        let norm = match encoded_hz {
            60 | 5994 | 90 | 120 | 11988 | 144 => encoded_hz,
            _ => 0,
        };
        rt.set_preferred_refresh_hz(norm);
        true
    }))
    .unwrap_or(false)
}

/// # Safety
/// `handle` must be a live runtime handle.
#[no_mangle]
pub unsafe extern "C" fn dm_ohos_rt_set_preferred_resolution(
    handle: *const c_void,
    width: u32,
    height: u32,
) -> bool {
    catch_unwind(AssertUnwindSafe(|| unsafe {
        if let Some(rt) = runtime_ref(handle) {
            rt.set_preferred_resolution(width, height);
            return true;
        }
        false
    }))
    .unwrap_or(false)
}

macro_rules! unary_bool_pref {
    ($name:ident, $method:ident) => {
        /// # Safety
        /// `handle` must be a live runtime handle.
        #[no_mangle]
        pub unsafe extern "C" fn $name(handle: *const c_void, enabled: bool) -> bool {
            catch_unwind(AssertUnwindSafe(|| unsafe {
                if let Some(rt) = runtime_ref(handle) {
                    rt.$method(enabled);
                    return true;
                }
                false
            }))
            .unwrap_or(false)
        }
    };
}

unary_bool_pref!(dm_ohos_rt_set_touch_enabled, set_touch_enabled);

/// # Safety
/// `handle` must be a live runtime handle.
#[no_mangle]
pub unsafe extern "C" fn dm_ohos_rt_set_display_gesture_gate(
    handle: *const c_void,
    gated: bool,
) -> bool {
    catch_unwind(AssertUnwindSafe(|| unsafe {
        if let Some(rt) = runtime_ref(handle) {
            rt.set_display_gesture_gate(gated);
            return true;
        }
        false
    }))
    .unwrap_or(false)
}

/// # Safety
/// `handle` must be a live runtime handle.
#[no_mangle]
pub unsafe extern "C" fn dm_ohos_rt_set_display_multi_finger_config(
    handle: *const c_void,
    three_enabled: bool,
    four_enabled: bool,
) -> bool {
    catch_unwind(AssertUnwindSafe(|| unsafe {
        if let Some(rt) = runtime_ref(handle) {
            rt.set_display_multi_finger_config(three_enabled, four_enabled);
            return true;
        }
        false
    }))
    .unwrap_or(false)
}

/// # Safety
/// `handle` must be a live runtime handle.
#[no_mangle]
pub unsafe extern "C" fn dm_ohos_rt_set_display_trackpad_tuning(
    handle: *const c_void,
    pointer_speed: f32,
    scroll_speed: f32,
) -> u32 {
    catch_unwind(AssertUnwindSafe(|| unsafe {
        runtime_ref(handle).map_or(0, |rt| {
            rt.set_display_trackpad_tuning(pointer_speed, scroll_speed)
        })
    }))
    .unwrap_or(0)
}
unary_bool_pref!(
    dm_ohos_rt_set_audio_playback_enabled,
    set_audio_playback_enabled
);

/// # Safety
/// `handle` must be a live runtime handle.
#[no_mangle]
pub unsafe extern "C" fn dm_ohos_rt_set_work_mode(handle: *const c_void, mode: u8) -> bool {
    catch_unwind(AssertUnwindSafe(|| unsafe {
        runtime_ref(handle).is_some_and(|rt| rt.set_work_mode(mode))
    }))
    .unwrap_or(false)
}

/// # Safety
/// `handle` must be a live runtime handle.
#[no_mangle]
pub unsafe extern "C" fn dm_ohos_rt_set_stream_quality(
    handle: *const c_void,
    preset: u8,
    max_bitrate_mbps: u16,
) -> bool {
    catch_unwind(AssertUnwindSafe(|| unsafe {
        runtime_ref(handle).is_some_and(|rt| rt.set_stream_quality(preset, max_bitrate_mbps))
    }))
    .unwrap_or(false)
}

/// # Safety
/// `handle` must be a live runtime handle.
#[no_mangle]
pub unsafe extern "C" fn dm_ohos_rt_set_color_profile(handle: *const c_void, mode: u8) -> bool {
    catch_unwind(AssertUnwindSafe(|| unsafe {
        runtime_ref(handle).is_some_and(|rt| rt.set_color_profile(mode))
    }))
    .unwrap_or(false)
}

/// # Safety
/// `handle` must be a live runtime handle.
#[no_mangle]
pub unsafe extern "C" fn dm_ohos_rt_set_dynamic_range_mode(
    handle: *const c_void,
    mode: u8,
) -> bool {
    catch_unwind(AssertUnwindSafe(|| unsafe {
        runtime_ref(handle).is_some_and(|rt| rt.set_dynamic_range_mode(mode))
    }))
    .unwrap_or(false)
}

/// # Safety
/// `handle` must be live and `event` a valid C string.
#[no_mangle]
pub unsafe extern "C" fn dm_ohos_rt_note_lifecycle(
    handle: *const c_void,
    event: *const c_char,
) -> bool {
    catch_unwind(AssertUnwindSafe(|| unsafe {
        if let Some(rt) = runtime_ref(handle) {
            rt.note_lifecycle(&cstr_string(event));
            return true;
        }
        false
    }))
    .unwrap_or(false)
}

/// # Safety
/// `handle` must be a live runtime handle.
#[no_mangle]
#[allow(clippy::too_many_arguments)]
pub unsafe extern "C" fn dm_ohos_rt_send_input(
    handle: *const c_void,
    kind: u8,
    pointer_id: u8,
    flags: u16,
    x: f32,
    y: f32,
    dx: f32,
    dy: f32,
    keycode: u32,
) -> bool {
    catch_unwind(AssertUnwindSafe(|| unsafe {
        runtime_ref(handle)
            .is_some_and(|rt| rt.send_input(kind, pointer_id, flags, x, y, dx, dy, keycode))
    }))
    .unwrap_or(false)
}

/// # Safety
/// `handle` must be a live runtime handle.
#[no_mangle]
#[allow(clippy::too_many_arguments)]
pub unsafe extern "C" fn dm_ohos_rt_send_pen_input(
    handle: *const c_void,
    phase: u8,
    flags: u16,
    x: f32,
    y: f32,
    pressure: f32,
    tilt_x: f32,
    tilt_y: f32,
    twist: f32,
) -> bool {
    catch_unwind(AssertUnwindSafe(|| unsafe {
        runtime_ref(handle).is_some_and(|rt| {
            rt.send_pen_input(phase, flags, x, y, pressure, tilt_x, tilt_y, twist)
        })
    }))
    .unwrap_or(false)
}

/// Returns 0 on success, -1 on invalid/oversized input, -2 when not negotiated or rejected.
///
/// # Safety
/// `handle` must be live and `utf8` valid for `len` bytes.
#[no_mangle]
pub unsafe extern "C" fn dm_ohos_rt_send_text_input(
    handle: *const c_void,
    utf8: *const u8,
    len: usize,
) -> i32 {
    catch_unwind(AssertUnwindSafe(|| unsafe {
        if utf8.is_null() || len == 0 || len > deskmate_protocol::protocol::K_MAX_TEXT_INPUT_BYTES {
            return -1;
        }
        let Ok(text) = std::str::from_utf8(std::slice::from_raw_parts(utf8, len)) else {
            return -1;
        };
        runtime_ref(handle).map_or(-2, |rt| if rt.send_text_input(text) { 0 } else { -2 })
    }))
    .unwrap_or(-2)
}

/// # Safety
/// `handle` must be a live runtime handle.
#[no_mangle]
pub unsafe extern "C" fn dm_ohos_rt_touchbar_subscribe(
    handle: *const c_void,
    feature_mask: u16,
    flags: u8,
    spectrum_hz: u8,
    spectrum_bands: u8,
) -> bool {
    catch_unwind(AssertUnwindSafe(|| unsafe {
        runtime_ref(handle).is_some_and(|rt| {
            rt.touchbar_subscribe(feature_mask, flags, spectrum_hz, spectrum_bands)
        })
    }))
    .unwrap_or(false)
}

/// # Safety
/// `handle` must be live and `payload` valid for `payload_len` bytes.
#[no_mangle]
pub unsafe extern "C" fn dm_ohos_rt_touchbar_action(
    handle: *const c_void,
    action_kind: u8,
    param_i32: i32,
    payload: *const u8,
    payload_len: usize,
) -> bool {
    catch_unwind(AssertUnwindSafe(|| unsafe {
        if payload.is_null() && payload_len > 0 {
            return false;
        }
        let bytes = if payload_len == 0 {
            &[][..]
        } else {
            std::slice::from_raw_parts(payload, payload_len)
        };
        let Ok(text) = std::str::from_utf8(bytes) else {
            return false;
        };
        runtime_ref(handle).is_some_and(|rt| rt.touchbar_action(action_kind, param_i32, text))
    }))
    .unwrap_or(false)
}

/// # Safety
/// `handle` must be live; `out_buf` writable for `out_cap` bytes when non-null.
#[no_mangle]
pub unsafe extern "C" fn dm_ohos_rt_touchbar_state_json(
    handle: *const c_void,
    out_buf: *mut c_char,
    out_cap: usize,
) -> usize {
    catch_unwind(AssertUnwindSafe(|| unsafe {
        write_json(out_buf, out_cap, || {
            runtime_ref(handle).map_or_else(|| "{}".to_owned(), OhosRuntime::touchbar_state_json)
        })
    }))
    .unwrap_or(0)
}

/// # Safety
/// `handle` must be live and `utf8` valid for `len` bytes.
#[no_mangle]
pub unsafe extern "C" fn dm_ohos_rt_send_clipboard_text(
    handle: *const c_void,
    utf8: *const u8,
    len: usize,
) -> i32 {
    catch_unwind(AssertUnwindSafe(|| unsafe {
        if (utf8.is_null() && len > 0)
            || len > deskmate_protocol::protocol::K_CLIPBOARD_MAX_UTF8_BYTES
        {
            return ClipboardSendResult::TooLarge as i32;
        }
        let bytes = if len == 0 {
            &[][..]
        } else {
            std::slice::from_raw_parts(utf8, len)
        };
        let Ok(text) = std::str::from_utf8(bytes) else {
            return ClipboardSendResult::InvalidUtf8 as i32;
        };
        runtime_ref(handle).map_or(ClipboardSendResult::NotNegotiated as i32, |rt| {
            rt.send_clipboard_text(text) as i32
        })
    }))
    .unwrap_or(ClipboardSendResult::InvalidUtf8 as i32)
}

/// # Safety
/// `handle` must be live; `callback` (if non-null) must be safe to invoke from a
/// worker thread with `user_data` until callback unregistration or destroy.
#[no_mangle]
pub unsafe extern "C" fn dm_ohos_rt_set_clipboard_callback(
    handle: *const c_void,
    callback: Option<EngineClipboardCallbackFn>,
    user_data: *mut c_void,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| unsafe {
        let Some(rt) = runtime_ref(handle) else {
            return;
        };
        match callback {
            None => rt.set_clipboard_callback(None),
            Some(cb) => {
                let user_addr = user_data as usize;
                let wrapped: ClipboardCallback = Arc::new(move |text: &str| {
                    cb(user_addr as *mut c_void, text.as_ptr(), text.len());
                });
                rt.set_clipboard_callback(Some(wrapped));
            }
        }
    }));
}

/// # Safety
/// `handle` must be live; `out_buf` writable for `out_cap` bytes when non-null.
#[no_mangle]
pub unsafe extern "C" fn dm_ohos_rt_take_clipboard_text(
    handle: *const c_void,
    out_buf: *mut c_char,
    out_cap: usize,
) -> usize {
    catch_unwind(AssertUnwindSafe(|| unsafe {
        write_json(out_buf, out_cap, || {
            runtime_ref(handle).map_or_else(String::new, OhosRuntime::take_clipboard_text)
        })
    }))
    .unwrap_or(0)
}

/// `aec_override`: -1 uses stored preference, 0 disables AEC/NS, 1 enables AEC/NS.
///
/// # Safety
/// `handle` must be a live runtime handle.
#[no_mangle]
pub unsafe extern "C" fn dm_ohos_rt_start_mic_capture(
    handle: *const c_void,
    expected_session_gen: u64,
    expected_request_gen: u64,
    aec_override: i32,
) -> bool {
    catch_unwind(AssertUnwindSafe(|| unsafe {
        let Some(rt) = runtime_ref(handle) else {
            return false;
        };
        let aec = match aec_override {
            0 => false,
            1 => true,
            _ => rt.is_native_mic_aec_ns_enabled(),
        };
        rt.set_native_mic_aec_enabled(aec);
        let started = rt.start_native_mic(48_000, 1, aec, false);
        if started {
            rt.set_mic_capture_gate(true, expected_session_gen, expected_request_gen);
        } else {
            rt.report_mic_permission_denied();
        }
        started
    }))
    .unwrap_or(false)
}

/// # Safety
/// `handle` must be a live runtime handle.
#[no_mangle]
pub unsafe extern "C" fn dm_ohos_rt_stop_mic_capture(handle: *const c_void) -> bool {
    catch_unwind(AssertUnwindSafe(|| unsafe {
        if let Some(rt) = runtime_ref(handle) {
            rt.stop_native_mic();
            rt.set_mic_capture_gate(false, 0, 0);
            return true;
        }
        false
    }))
    .unwrap_or(false)
}

/// # Safety
/// `handle` must be a live runtime handle.
#[no_mangle]
pub unsafe extern "C" fn dm_ohos_rt_set_mic_aec_enabled(
    handle: *const c_void,
    enabled: bool,
) -> bool {
    catch_unwind(AssertUnwindSafe(|| unsafe {
        let Some(rt) = runtime_ref(handle) else {
            return false;
        };
        let was_running = rt.is_native_mic_running();
        rt.set_native_mic_aec_enabled(enabled);
        if was_running {
            return rt.start_native_mic(48_000, 1, enabled, false);
        }
        true
    }))
    .unwrap_or(false)
}

/// # Safety
/// `handle` must be a live runtime handle.
#[no_mangle]
pub unsafe extern "C" fn dm_ohos_rt_set_mic_local_muted(
    handle: *const c_void,
    muted: bool,
) -> bool {
    catch_unwind(AssertUnwindSafe(|| unsafe {
        if let Some(rt) = runtime_ref(handle) {
            rt.set_native_mic_local_muted(muted);
            rt.set_mic_muted(muted);
            return true;
        }
        false
    }))
    .unwrap_or(false)
}

/// # Safety
/// `handle` must be a live runtime handle.
#[no_mangle]
pub unsafe extern "C" fn dm_ohos_rt_request_mic_hot_standby(
    handle: *const c_void,
    enabled: bool,
) -> bool {
    catch_unwind(AssertUnwindSafe(|| unsafe {
        runtime_ref(handle).is_some_and(|rt| rt.request_mic_hot_standby(enabled))
    }))
    .unwrap_or(false)
}

/// # Safety
/// `handle` must be a live runtime handle.
#[no_mangle]
pub unsafe extern "C" fn dm_ohos_rt_mic_rms_level(handle: *const c_void) -> f32 {
    catch_unwind(AssertUnwindSafe(|| unsafe {
        runtime_ref(handle).map_or(0.0, OhosRuntime::get_native_mic_rms_level)
    }))
    .unwrap_or(0.0)
}

/// # Safety
/// `handle` must be a live runtime handle.
#[no_mangle]
pub unsafe extern "C" fn dm_ohos_rt_report_mic_permission_denied(handle: *const c_void) -> bool {
    catch_unwind(AssertUnwindSafe(|| unsafe {
        if let Some(rt) = runtime_ref(handle) {
            rt.report_mic_permission_denied();
            return true;
        }
        false
    }))
    .unwrap_or(false)
}

/// # Safety
/// `handle` must be live; `out_buf` writable for `out_cap` bytes when non-null.
#[no_mangle]
pub unsafe extern "C" fn dm_ohos_rt_snapshot_json(
    handle: *const c_void,
    out_buf: *mut c_char,
    out_cap: usize,
) -> usize {
    catch_unwind(AssertUnwindSafe(|| unsafe {
        write_json(out_buf, out_cap, || {
            runtime_ref(handle).map_or_else(|| "{}".to_owned(), OhosRuntime::snapshot_json)
        })
    }))
    .unwrap_or(0)
}

/// # Safety
/// `extra_ifaces_json` may be null; `out_buf` writable for `out_cap` bytes.
#[no_mangle]
pub unsafe extern "C" fn dm_ohos_lan_discover_json(
    timeout_ms: u32,
    extra_ifaces_json: *const c_char,
    out_buf: *mut c_char,
    out_cap: usize,
) -> usize {
    unsafe {
        (api().discover_lan_hosts_json)(timeout_ms, extra_ifaces_json, false, out_buf, out_cap)
    }
}

/// # Safety
/// `host_ip` must be a valid C string; `out_buf` writable for `out_cap` bytes.
#[no_mangle]
pub unsafe extern "C" fn dm_ohos_lan_probe_json(
    host_ip: *const c_char,
    tcp_port: u16,
    timeout_ms: u32,
    out_buf: *mut c_char,
    out_cap: usize,
) -> usize {
    unsafe { (api().probe_lan_host_json)(host_ip, tcp_port, timeout_ms, false, out_buf, out_cap) }
}

/// # Safety
/// `trust_store_path` must be a valid C string; `out_buf` writable for `out_cap` bytes.
#[no_mangle]
pub unsafe extern "C" fn dm_ohos_lan_trusted_hosts_json(
    trust_store_path: *const c_char,
    out_buf: *mut c_char,
    out_cap: usize,
) -> usize {
    unsafe { (api().get_lan_trusted_hosts_json)(trust_store_path, out_buf, out_cap) }
}

/// # Safety
/// Both C strings must be valid NUL-terminated strings.
#[no_mangle]
pub unsafe extern "C" fn dm_ohos_lan_forget_host(
    trust_store_path: *const c_char,
    fingerprint: *const c_char,
) -> bool {
    catch_unwind(AssertUnwindSafe(|| unsafe {
        (api().forget_lan_host)(trust_store_path, fingerprint)
    }))
    .unwrap_or(false)
}

/// # Safety
/// `uri` must be a valid C string; `out_buf` writable for `out_cap` bytes.
#[no_mangle]
pub unsafe extern "C" fn dm_ohos_lan_parse_pairing_uri(
    uri: *const c_char,
    out_buf: *mut c_char,
    out_cap: usize,
) -> usize {
    unsafe { (api().parse_lan_pairing_uri)(uri, out_buf, out_cap) }
}

// --- Minimal zero-dependency JSON field reader for `startLan` config objects ---

fn json_field_value_start(json: &str, key: &str) -> Option<usize> {
    let needle = format!("\"{key}\"");
    let mut search_from = 0;
    while let Some(rel) = json[search_from..].find(&needle) {
        let pos = search_from + rel + needle.len();
        let bytes = json.as_bytes();
        let mut i = pos;
        while i < bytes.len() && (bytes[i] as char).is_ascii_whitespace() {
            i += 1;
        }
        if i < bytes.len() && bytes[i] == b':' {
            i += 1;
            while i < bytes.len() && (bytes[i] as char).is_ascii_whitespace() {
                i += 1;
            }
            return Some(i);
        }
        search_from = pos;
    }
    None
}

fn json_string_field(json: &str, key: &str) -> Option<String> {
    let start = json_field_value_start(json, key)?;
    let mut chars = json[start..].chars();
    if chars.next()? != '"' {
        return None;
    }
    let mut out = String::new();
    while let Some(c) = chars.next() {
        match c {
            '"' => return Some(out),
            '\\' => match chars.next()? {
                '"' => out.push('"'),
                '\\' => out.push('\\'),
                '/' => out.push('/'),
                'n' => out.push('\n'),
                'r' => out.push('\r'),
                't' => out.push('\t'),
                other => out.push(other),
            },
            other => out.push(other),
        }
    }
    None
}

fn json_i64_field(json: &str, key: &str, default: i64) -> i64 {
    let Some(start) = json_field_value_start(json, key) else {
        return default;
    };
    let slice = &json[start..];
    let end = slice
        .find(|c: char| !c.is_ascii_digit() && c != '-')
        .unwrap_or(slice.len());
    slice[..end].parse::<i64>().unwrap_or(default)
}

fn json_bool_field(json: &str, key: &str, default: bool) -> bool {
    let Some(start) = json_field_value_start(json, key) else {
        return default;
    };
    let rest = &json[start..];
    if rest.starts_with("true") {
        true
    } else if rest.starts_with("false") {
        false
    } else {
        default
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::ffi::CString;

    #[test]
    fn runtime_api_table_exports_ohos_runtime() {
        assert!(!dm_ohos_runtime_v1().is_null());
        assert_eq!(dm_ohos_runtime_abi_version(), MOBILE_RUNTIME_ABI_VERSION);
        let handle = dm_ohos_runtime_create();
        assert!(!handle.is_null());
        unsafe {
            assert!(!dm_ohos_rt_is_running(handle));
            assert!(!dm_ohos_rt_start_usb(handle, 0));
            dm_ohos_rt_set_preferred_codec(handle, c"hevc".as_ptr());
            dm_ohos_rt_set_dynamic_range_mode(handle, 1);
            let len = dm_ohos_rt_snapshot_json(handle, ptr::null_mut(), 0);
            let mut buf = vec![0i8; len + 1];
            dm_ohos_rt_snapshot_json(handle, buf.as_mut_ptr(), buf.len());
            let json = CStr::from_ptr(buf.as_ptr()).to_str().unwrap();
            assert!(json.contains("\"preferredCodec\":\"hevc\""));
            assert!(json.contains("\"dynamicRangeMode\":1"));
            assert!(dm_ohos_rt_stop_session(handle));
            dm_ohos_runtime_destroy(handle);
        }
    }

    #[test]
    fn stop_lan_and_stop_session_clear_last_lan_user_initiated() {
        let handle = dm_ohos_runtime_create();
        assert!(!handle.is_null());
        unsafe {
            LAST_LAN_USER_INITIATED.store(true, Ordering::Release);
            assert!(dm_ohos_rt_stop_lan(handle));
            assert!(!LAST_LAN_USER_INITIATED.load(Ordering::Acquire));

            LAST_LAN_USER_INITIATED.store(true, Ordering::Release);
            assert!(dm_ohos_rt_stop_session(handle));
            assert!(!LAST_LAN_USER_INITIATED.load(Ordering::Acquire));

            dm_ohos_runtime_destroy(handle);
        }
    }

    #[test]
    fn start_lan_json_rejects_non_private_and_bad_qr() {
        let handle = dm_ohos_runtime_create();
        assert!(!handle.is_null());
        unsafe {
            let public_ip = CString::new("{\"hostIp\":\"8.8.8.8\"}").unwrap();
            assert!(!dm_ohos_rt_start_lan_json(handle, public_ip.as_ptr()));
            let bad_qr = CString::new("{\"qrUri\":\"https://example.com\"}").unwrap();
            assert!(!dm_ohos_rt_start_lan_json(handle, bad_qr.as_ptr()));
            assert!(!dm_ohos_rt_is_lan_running(handle));
            dm_ohos_runtime_destroy(handle);
        }
    }

    #[test]
    fn parse_ohos_lan_connect_options_preserves_qr_non_default_port() {
        let fp = "0123456789abcdef";
        let tok = "00112233445566778899aabbccddeeff";
        let qr =
            format!("deskmate://pair?v=2&ip=192.168.1.42&port=19999&fp={fp}&tok={tok}&name=Mac");

        let omitted_port = format!(r#"{{"qrUri":"{qr}","trustStorePath":"/tmp/trust.json"}}"#);
        let opts = parse_ohos_lan_connect_options(&omitted_port, false).expect("omitted port");
        assert_eq!(opts.host_ip, "192.168.1.42");
        assert_eq!(opts.tcp_port, 19999);

        let defaulted_port = format!(
            r#"{{"qrUri":"{qr}","tcpPort":{K_DEFAULT_LAN_CONTROL_PORT},"trustStorePath":"/tmp/trust.json"}}"#
        );
        let opts = parse_ohos_lan_connect_options(&defaulted_port, false).expect("defaulted port");
        assert_eq!(opts.host_ip, "192.168.1.42");
        assert_eq!(opts.tcp_port, 19999);

        // Non-QR explicit port is preserved verbatim.
        let direct =
            r#"{"hostIp":"192.168.1.50","tcpPort":20123,"trustStorePath":"/tmp/trust.json"}"#;
        let opts = parse_ohos_lan_connect_options(direct, false).expect("direct port");
        assert_eq!(opts.host_ip, "192.168.1.50");
        assert_eq!(opts.tcp_port, 20123);
    }

    #[test]
    fn json_field_reader_handles_escapes_and_defaults() {
        let json = r#"{"hostIp":"192.168.1.20","tcpPort":19821,"clientName":"Pad \"A\"","preferUdpVideo":false,"allowPreemptUsb":true}"#;
        assert_eq!(
            json_string_field(json, "hostIp").as_deref(),
            Some("192.168.1.20")
        );
        assert_eq!(
            json_string_field(json, "clientName").as_deref(),
            Some("Pad \"A\"")
        );
        assert_eq!(json_i64_field(json, "tcpPort", 19820), 19821);
        assert!(!json_bool_field(json, "preferUdpVideo", true));
        assert!(json_bool_field(json, "allowPreemptUsb", false));
        assert_eq!(json_i64_field(json, "missing", 7), 7);
    }

    #[test]
    fn clipboard_callback_and_mic_prefs_sync_via_flat_bridge() {
        unsafe extern "C" fn cb(user_data: *mut c_void, utf8: *const u8, len: usize) {
            let out = unsafe { &mut *(user_data.cast::<String>()) };
            let bytes = unsafe { std::slice::from_raw_parts(utf8, len) };
            *out = String::from_utf8_lossy(bytes).into_owned();
        }
        let handle = dm_ohos_runtime_create();
        assert!(!handle.is_null());
        unsafe {
            assert!(dm_ohos_rt_set_mic_local_muted(handle, true));
            assert!((dm_ohos_rt_mic_rms_level(handle) - 0.0).abs() < f32::EPSILON);
            assert!(dm_ohos_rt_set_mic_aec_enabled(handle, true));
            dm_ohos_rt_set_clipboard_callback(handle, None, ptr::null_mut());
            let _cb_fn: Option<EngineClipboardCallbackFn> = Some(cb);
            dm_ohos_runtime_destroy(handle);
        }
    }
}
