//! Pure-Rust `MobileSessionRuntime` bindings for the HarmonyOS NAPI thin bridge.
//!
//! Exposes `dm_ohos_runtime_v1()` (the versioned `MobileRuntimeApi` table) plus a
//! flat, pointer-simple `dm_ohos_rt_*` C surface so the C++ NAPI bridge never
//! mirrors large Rust structs. Session start helpers build `DeviceSessionConfig`
//! via `MobileSessionRuntime::build_session_config` so mirrored preferences
//! (`preferred_codec`, dynamic range, display metrics, timeouts) apply to both
//! USB and LAN sessions.

use std::ffi::{c_char, c_int, c_void, CStr};
use std::mem::ManuallyDrop;
use std::panic::{catch_unwind, AssertUnwindSafe};
use std::ptr;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::Arc;

use deskmate_mobile_engine::engine_abi::write_utf8_to_buf;
use deskmate_mobile_engine::engine_abi::EngineClipboardCallbackFn;
use deskmate_mobile_engine::runtime_abi::{
    MobileRuntimeApi, RuntimeDeviceConfigC, MOBILE_RUNTIME_ABI_VERSION,
};
use deskmate_mobile_engine::{
    discover_lan_hosts_with_ifaces_json, get_lan_trusted_hosts_json, parse_lan_pairing_uri_json,
    probe_lan_host_json, ClipboardCallback, ClipboardSendResult, MobileSessionRuntime,
    NativeMicStartOutcome,
};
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

/// Rust-owned UTF-8 buffer returned by single-call `*_owned` FFI helpers.
///
/// Always release non-empty values via [`dm_ohos_string_free`].
#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct DmOhosOwnedString {
    pub ptr: *mut c_char,
    pub len: usize,
    pub cap: usize,
}

impl DmOhosOwnedString {
    #[must_use]
    pub const fn empty() -> Self {
        Self {
            ptr: ptr::null_mut(),
            len: 0,
            cap: 0,
        }
    }

    fn from_string(text: String) -> Self {
        let bytes = text.into_bytes();
        if bytes.is_empty() {
            return Self::empty();
        }
        let mut bytes = ManuallyDrop::new(bytes);
        Self {
            ptr: bytes.as_mut_ptr().cast::<c_char>(),
            len: bytes.len(),
            cap: bytes.capacity(),
        }
    }
}

/// Releases a [`DmOhosOwnedString`] allocated by a `dm_ohos_*_owned` helper.
///
/// # Safety
/// `value` must be empty (`ptr == null` or `cap == 0`) or an unfreed value
/// returned by a `dm_ohos_*_owned` function.
#[no_mangle]
pub unsafe extern "C" fn dm_ohos_string_free(value: DmOhosOwnedString) {
    if value.ptr.is_null() || value.cap == 0 {
        return;
    }
    let _ = catch_unwind(AssertUnwindSafe(|| unsafe {
        drop(Vec::from_raw_parts(
            value.ptr.cast::<u8>(),
            value.len,
            value.cap,
        ));
    }));
}

unsafe fn write_json<F>(out_buf: *mut c_char, out_cap: usize, make: F) -> usize
where
    F: FnOnce() -> String,
{
    let text = make();
    unsafe { write_utf8_to_buf(&text, out_buf, out_cap) }
}

fn owned_json<F>(fallback: &'static str, make: F) -> DmOhosOwnedString
where
    F: FnOnce() -> String,
{
    catch_unwind(AssertUnwindSafe(make))
        .map(DmOhosOwnedString::from_string)
        .unwrap_or_else(|_| DmOhosOwnedString::from_string(fallback.to_owned()))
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
    if handle.is_null() {
        return;
    }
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
    let auto_reconnect = json_bool_field(json, "autoReconnect", true);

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
        auto_reconnect,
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

macro_rules! rt_ref_bool_fn {
    ($( $name:ident ( $($arg:ident : $ty:ty),* $(,)? ) => |$rt:ident| $expr:expr );* $(;)?) => {
        $(
            /// # Safety
            /// `handle` must be a live runtime handle.
            #[no_mangle]
            #[allow(clippy::too_many_arguments)]
            pub unsafe extern "C" fn $name(handle: *const c_void, $($arg: $ty),*) -> bool {
                catch_unwind(AssertUnwindSafe(|| unsafe {
                    runtime_ref(handle).is_some_and(|$rt| $expr)
                }))
                .unwrap_or(false)
            }
        )*
    };
}

macro_rules! rt_mut_unit_bool_fn {
    ($( $name:ident ( $($arg:ident : $ty:ty),* $(,)? ) => |$rt:ident| $body:block );* $(;)?) => {
        $(
            /// # Safety
            /// `handle` must be a live runtime handle.
            #[no_mangle]
            pub unsafe extern "C" fn $name(handle: *const c_void, $($arg: $ty),*) -> bool {
                catch_unwind(AssertUnwindSafe(|| unsafe {
                    if let Some($rt) = runtime_ref(handle) {
                        $body
                        true
                    } else {
                        false
                    }
                }))
                .unwrap_or(false)
            }
        )*
    };
}

macro_rules! rt_ref_void_fn {
    ($( $name:ident ( $($arg:ident : $ty:ty),* $(,)? ) => |$rt:ident| $expr:expr );* $(;)?) => {
        $(
            /// # Safety
            /// `handle` must be a live runtime handle.
            #[no_mangle]
            pub unsafe extern "C" fn $name(handle: *const c_void, $($arg: $ty),*) {
                let _ = catch_unwind(AssertUnwindSafe(|| unsafe {
                    if let Some($rt) = runtime_ref(handle) {
                        $expr;
                    }
                }));
            }
        )*
    };
}

macro_rules! rt_buf_json_fn {
    ($( $name:ident, $empty:expr, $method:ident );* $(;)?) => {
        $(
            /// # Safety
            /// `handle` must be live; `out_buf` writable for `out_cap` bytes when non-null.
            #[no_mangle]
            pub unsafe extern "C" fn $name(
                handle: *const c_void,
                out_buf: *mut c_char,
                out_cap: usize,
            ) -> usize {
                catch_unwind(AssertUnwindSafe(|| unsafe {
                    write_json(out_buf, out_cap, || {
                        runtime_ref(handle).map_or_else(|| $empty, OhosRuntime::$method)
                    })
                }))
                .unwrap_or(0)
            }
        )*
    };
}

macro_rules! rt_owned_json_fn {
    ($( $name:ident, $empty:expr, $method:ident );* $(;)?) => {
        $(
            /// Single-call owned UTF-8 variant; free the result with `dm_ohos_string_free`.
            ///
            /// # Safety
            /// `handle` must be a live runtime handle (or null).
            #[no_mangle]
            pub unsafe extern "C" fn $name(handle: *const c_void) -> DmOhosOwnedString {
                owned_json($empty, || unsafe {
                    runtime_ref(handle).map_or_else(|| $empty.to_owned(), OhosRuntime::$method)
                })
            }
        )*
    };
}

simple_bool_fn!(dm_ohos_rt_is_running, is_running);
simple_bool_fn!(dm_ohos_rt_is_lan_running, is_lan_running);

rt_ref_bool_fn!(
    dm_ohos_rt_reconnect_session() => |rt| rt.reconnect_session()
);

rt_mut_unit_bool_fn!(
    dm_ohos_rt_request_stop() => |rt| {
        rt.request_stop();
    }
);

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

rt_ref_void_fn!(
    dm_ohos_rt_set_viewport(width: u32, height: u32) => |rt| rt.set_viewport(width, height)
);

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

rt_mut_unit_bool_fn!(
    dm_ohos_rt_set_preferred_resolution(width: u32, height: u32) => |rt| {
        rt.set_preferred_resolution(width, height);
    }
);

rt_mut_unit_bool_fn!(
    dm_ohos_rt_set_touch_enabled(enabled: bool) => |rt| {
        { rt.set_touch_enabled(enabled);
        };
    }
);
rt_mut_unit_bool_fn!(
    dm_ohos_rt_set_display_gesture_gate(enabled: bool) => |rt| {
        { rt.set_display_gesture_gate(enabled);
        };
    }
);

rt_mut_unit_bool_fn!(
    dm_ohos_rt_set_display_multi_finger_config(
        three_enabled: bool,
        four_enabled: bool,
    ) => |rt| {
        rt.set_display_multi_finger_config(three_enabled, four_enabled);
    }
);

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
/// # Safety
/// `handle` must be a live runtime handle.
#[no_mangle]
pub unsafe extern "C" fn dm_ohos_rt_set_auto_reconnect(handle: *mut c_void, enabled: bool) {
    let _ = catch_unwind(AssertUnwindSafe(|| unsafe {
        if let Some(rt) = runtime_mut(handle) {
            rt.set_auto_reconnect(enabled);
        }
    }));
}

rt_mut_unit_bool_fn!(
    dm_ohos_rt_set_audio_playback_enabled(enabled: bool) => |rt| {
        rt.set_audio_playback_enabled(enabled);
    }
);

rt_ref_bool_fn!(
    dm_ohos_rt_set_work_mode(mode: u8) => |rt| rt.set_work_mode(mode)
);

rt_ref_bool_fn!(
    dm_ohos_rt_set_stream_quality(
        preset: u8,
        max_bitrate_mbps: u16,
    ) => |rt| rt.set_stream_quality(preset, max_bitrate_mbps)
);

rt_ref_bool_fn!(
    dm_ohos_rt_set_color_profile(mode: u8) => |rt| rt.set_color_profile(mode)
);

rt_ref_bool_fn!(
    dm_ohos_rt_set_dynamic_range_mode(mode: u8) => |rt| rt.set_dynamic_range_mode(mode)
);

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

rt_ref_bool_fn!(
    dm_ohos_rt_send_input(
        kind: u8,
        pointer_id: u8,
        flags: u16,
        x: f32,
        y: f32,
        dx: f32,
        dy: f32,
        keycode: u32,
    ) => |rt| rt.send_input(kind, pointer_id, flags, x, y, dx, dy, keycode);
);

rt_ref_bool_fn!(
    dm_ohos_rt_send_pen_input(
        phase: u8,
        flags: u16,
        x: f32,
        y: f32,
        pressure: f32,
        tilt_x: f32,
        tilt_y: f32,
        twist: f32,
    ) => |rt| rt.send_pen_input(phase, flags, x, y, pressure, tilt_x, tilt_y, twist);
);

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

rt_ref_bool_fn!(
    dm_ohos_rt_touchbar_subscribe(
        feature_mask: u16,
        flags: u8,
        spectrum_hz: u8,
        spectrum_bands: u8,
    ) => |rt| rt.touchbar_subscribe(feature_mask, flags, spectrum_hz, spectrum_bands)
);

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

rt_buf_json_fn!(
    dm_ohos_rt_touchbar_state_json,
    "{}".to_owned(),
    touchbar_state_json
);
rt_owned_json_fn!(
    dm_ohos_rt_touchbar_state_json_owned,
    "{}",
    touchbar_state_json
);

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

/// Legacy buffer-fill clipboard dequeue helper.
///
/// Does NOT dequeue when `out_buf` is null or `out_cap == 0`; returns the front
/// item's UTF-8 byte length instead. Prefer [`dm_ohos_rt_take_clipboard_text_owned`]
/// for atomic single-call dequeue.
///
/// # Safety
/// `handle` must be live; `out_buf` writable for `out_cap` bytes when non-null.
#[no_mangle]
pub unsafe extern "C" fn dm_ohos_rt_take_clipboard_text(
    handle: *const c_void,
    out_buf: *mut c_char,
    out_cap: usize,
) -> usize {
    catch_unwind(AssertUnwindSafe(|| unsafe {
        let Some(rt) = runtime_ref(handle) else {
            return 0;
        };
        if out_buf.is_null() || out_cap == 0 {
            return rt.peek_clipboard_text_len();
        }
        let text = rt.take_clipboard_text();
        write_utf8_to_buf(&text, out_buf, out_cap)
    }))
    .unwrap_or(0)
}

rt_owned_json_fn!(
    dm_ohos_rt_take_clipboard_text_owned,
    "",
    take_clipboard_text
);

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
        let is_hot_standby = expected_session_gen == 0
            && expected_request_gen == 0
            && rt.is_mic_hot_standby_requested();
        match rt.start_native_mic_detailed(48_000, 1, aec, is_hot_standby) {
            NativeMicStartOutcome::Started => {
                if !is_hot_standby
                    && !rt.set_mic_capture_gate(true, expected_session_gen, expected_request_gen)
                {
                    rt.stop_native_mic();
                    return false;
                }
                true
            }
            NativeMicStartOutcome::Invalidated => false,
            NativeMicStartOutcome::Failed => {
                if !is_hot_standby {
                    let _ = rt.report_mic_permission_denied_for_request(
                        expected_session_gen,
                        expected_request_gen,
                    );
                }
                false
            }
        }
    }))
    .unwrap_or(false)
}

rt_mut_unit_bool_fn!(
    dm_ohos_rt_stop_mic_capture() => |rt| {
        rt.stop_native_mic();
        rt.set_mic_capture_gate(false, 0, 0);
    }
);

/// # Safety
/// `handle` must be a live runtime handle.
#[no_mangle]
pub unsafe extern "C" fn dm_ohos_rt_set_mic_aec_enabled(
    handle: *const c_void,
    enabled: bool,
) -> bool {
    catch_unwind(AssertUnwindSafe(|| unsafe {
        runtime_ref(handle).is_some_and(|rt| rt.set_native_mic_aec_enabled(enabled))
    }))
    .unwrap_or(false)
}

rt_mut_unit_bool_fn!(
    dm_ohos_rt_set_mic_local_muted(muted: bool) => |rt| {
        rt.set_native_mic_local_muted(muted);
        rt.set_mic_muted(muted);
    }
);

rt_ref_bool_fn!(
    dm_ohos_rt_request_mic_hot_standby(enabled: bool) => |rt| rt.request_mic_hot_standby(enabled)
);

/// # Safety
/// `handle` must be a live runtime handle.
#[no_mangle]
pub unsafe extern "C" fn dm_ohos_rt_mic_rms_level(handle: *const c_void) -> f32 {
    catch_unwind(AssertUnwindSafe(|| unsafe {
        runtime_ref(handle).map_or(0.0, OhosRuntime::get_native_mic_rms_level)
    }))
    .unwrap_or(0.0)
}

rt_mut_unit_bool_fn!(
    dm_ohos_rt_report_mic_permission_denied() => |rt| {
        rt.report_mic_permission_denied();
    }
);

/// # Safety
/// `handle` must be a live runtime handle.
#[no_mangle]
pub unsafe extern "C" fn dm_ohos_rt_report_mic_permission_denied_for_request(
    handle: *const c_void,
    expected_session_gen: u64,
    expected_request_gen: u64,
) -> bool {
    catch_unwind(AssertUnwindSafe(|| unsafe {
        runtime_ref(handle).is_some_and(|rt| {
            rt.report_mic_permission_denied_for_request(expected_session_gen, expected_request_gen)
        })
    }))
    .unwrap_or(false)
}

rt_buf_json_fn!(dm_ohos_rt_snapshot_json, "{}".to_owned(), snapshot_json);
rt_owned_json_fn!(dm_ohos_rt_snapshot_json_owned, "{}", snapshot_json);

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

/// Single-call owned UTF-8 LAN discovery; executes discovery exactly once.
///
/// # Safety
/// `extra_ifaces_json` may be null or a valid C string.
#[no_mangle]
pub unsafe extern "C" fn dm_ohos_lan_discover_json_owned(
    timeout_ms: u32,
    extra_ifaces_json: *const c_char,
) -> DmOhosOwnedString {
    owned_json("[]", || {
        let extra = unsafe { cstr_string(extra_ifaces_json) };
        discover_lan_hosts_with_ifaces_json(timeout_ms, &extra, false)
    })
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

/// Single-call owned UTF-8 LAN host probe; executes probe exactly once.
///
/// # Safety
/// `host_ip` may be null or a valid C string.
#[no_mangle]
pub unsafe extern "C" fn dm_ohos_lan_probe_json_owned(
    host_ip: *const c_char,
    tcp_port: u16,
    timeout_ms: u32,
) -> DmOhosOwnedString {
    owned_json("[]", || {
        let ip = unsafe { cstr_string(host_ip) };
        probe_lan_host_json(&ip, tcp_port, timeout_ms, false)
    })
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

/// Single-call owned UTF-8 trusted host listing.
///
/// # Safety
/// `trust_store_path` may be null or a valid C string.
#[no_mangle]
pub unsafe extern "C" fn dm_ohos_lan_trusted_hosts_json_owned(
    trust_store_path: *const c_char,
) -> DmOhosOwnedString {
    owned_json("[]", || {
        let path = unsafe { cstr_string(trust_store_path) };
        get_lan_trusted_hosts_json(&path)
    })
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

/// Single-call owned UTF-8 pairing URI parser.
///
/// # Safety
/// `uri` may be null or a valid C string.
#[no_mangle]
pub unsafe extern "C" fn dm_ohos_lan_parse_pairing_uri_owned(
    uri: *const c_char,
) -> DmOhosOwnedString {
    owned_json(r#"{"valid":false,"error":"invalid_arg"}"#, || {
        let u = unsafe { cstr_string(uri) };
        parse_lan_pairing_uri_json(&u)
    })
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

    #[test]
    fn parse_ohos_lan_connect_options_parses_auto_reconnect() {
        let omitted = r#"{"hostIp":"192.168.1.50","trustStorePath":"/tmp/trust.json"}"#;
        let opts = parse_ohos_lan_connect_options(omitted, false).expect("omitted autoReconnect");
        assert!(opts.auto_reconnect);

        let disabled =
            r#"{"hostIp":"192.168.1.50","autoReconnect":false,"trustStorePath":"/tmp/trust.json"}"#;
        let opts = parse_ohos_lan_connect_options(disabled, false).expect("false autoReconnect");
        assert!(!opts.auto_reconnect);

        let enabled =
            r#"{"hostIp":"192.168.1.50","autoReconnect":true,"trustStorePath":"/tmp/trust.json"}"#;
        let opts = parse_ohos_lan_connect_options(enabled, false).expect("true autoReconnect");
        assert!(opts.auto_reconnect);
    }

    #[test]
    fn runtime_set_auto_reconnect_accepts_live_and_null_handle() {
        let handle = dm_ohos_runtime_create();
        assert!(!handle.is_null());
        unsafe {
            dm_ohos_rt_set_auto_reconnect(ptr::null_mut(), false);
            dm_ohos_rt_set_auto_reconnect(handle, false);
            dm_ohos_rt_set_auto_reconnect(handle, true);
            dm_ohos_runtime_destroy(handle);
        }
    }

    #[test]
    fn runtime_destroy_null_handle_is_noop() {
        unsafe {
            dm_ohos_runtime_destroy(ptr::null_mut());
        }
    }

    #[test]
    fn toggling_mic_aec_preserves_muted_state() {
        let handle = dm_ohos_runtime_create();
        assert!(!handle.is_null());
        unsafe {
            assert!(dm_ohos_rt_start_mic_capture(handle, 1, 1, 0));
            assert!(dm_ohos_rt_set_mic_local_muted(handle, true));
            assert!(dm_ohos_rt_set_mic_aec_enabled(handle, true));
            let rt = runtime_ref(handle).expect("live runtime");
            assert!(
                rt.is_native_mic_local_muted(),
                "local mute state must be preserved when toggling AEC/NS"
            );
            assert!(
                rt.snapshot_json().contains("\"mic_muted\":true")
                    || rt.snapshot_json().contains("\"micMuted\":true"),
                "snapshot must keep mic muted after toggling AEC/NS: {}",
                rt.snapshot_json()
            );
            assert!(dm_ohos_rt_stop_mic_capture(handle));
            dm_ohos_runtime_destroy(handle);
        }
    }

    #[test]
    fn hot_standby_start_mic_capture_starts_muted_and_aec_noop_preserves_running() {
        let handle = dm_ohos_runtime_create();
        assert!(!handle.is_null());
        unsafe {
            assert!(!dm_ohos_rt_set_mic_aec_enabled(ptr::null(), true));

            assert!(dm_ohos_rt_request_mic_hot_standby(handle, true));
            assert!(dm_ohos_rt_start_mic_capture(handle, 0, 0, 1));
            let rt = runtime_ref(handle).expect("live runtime");
            assert!(rt.is_native_mic_running());
            assert!(
                rt.is_native_mic_local_muted(),
                "hot-standby capture must start locally muted"
            );
            assert!(rt.is_native_mic_aec_ns_enabled());

            // No-op AEC toggle returns true without stopping/unmuting.
            assert!(dm_ohos_rt_set_mic_aec_enabled(handle, true));
            assert!(rt.is_native_mic_running());
            assert!(rt.is_native_mic_local_muted());

            assert!(dm_ohos_rt_request_mic_hot_standby(handle, false));
            assert!(!rt.is_mic_hot_standby_requested());
            assert!(dm_ohos_rt_stop_mic_capture(handle));
            assert!(!rt.is_native_mic_running());
            dm_ohos_runtime_destroy(handle);
        }
    }

    #[cfg(unix)]
    #[test]
    fn owned_string_clipboard_and_legacy_probe_do_not_lose_items() {
        use deskmate_mobile_engine::SystemMonotonicClock;
        use deskmate_protocol::host_session::HostSession;
        use deskmate_protocol::io::{ByteIo, IoResult};
        use deskmate_protocol::protocol::{
            CapabilitySet, DisplayResolution, HostCapabilities, PixelFormat, VideoEncoder,
            K_INPUT_CAP_CLIPBOARD_SYNC,
        };
        use deskmate_protocol::session::{HostSessionConfig, NoopHostBoundary, SessionState};
        use std::thread;
        use std::time::{Duration, Instant};

        const AF_UNIX: c_int = 1;
        const SOCK_STREAM: c_int = 1;
        const F_GETFL: c_int = 3;
        const F_SETFL: c_int = 4;
        #[cfg(any(target_os = "linux", target_os = "android", target_env = "ohos"))]
        const O_NONBLOCK: c_int = 0x800;
        #[cfg(not(any(target_os = "linux", target_os = "android", target_env = "ohos")))]
        const O_NONBLOCK: c_int = 0x0004;
        #[cfg(any(target_os = "linux", target_os = "android", target_env = "ohos"))]
        const EAGAIN: i32 = 11;
        #[cfg(not(any(target_os = "linux", target_os = "android", target_env = "ohos")))]
        const EAGAIN: i32 = 35;

        extern "C" {
            fn socketpair(
                domain: c_int,
                sock_type: c_int,
                protocol: c_int,
                sv: *mut c_int,
            ) -> c_int;
            fn read(fd: c_int, buf: *mut c_void, count: usize) -> isize;
            fn write(fd: c_int, buf: *const c_void, count: usize) -> isize;
            fn fcntl(fd: c_int, cmd: c_int, ...) -> c_int;
            fn close(fd: c_int) -> c_int;
        }

        struct NonBlockFd(c_int);
        impl ByteIo for NonBlockFd {
            fn read(&mut self, dst: &mut [u8]) -> IoResult {
                let n = unsafe { read(self.0, dst.as_mut_ptr().cast(), dst.len()) };
                if n > 0 {
                    IoResult::ok(n as usize)
                } else if n == 0 {
                    IoResult::closed()
                } else if std::io::Error::last_os_error().raw_os_error() == Some(EAGAIN) {
                    IoResult::would_block()
                } else {
                    IoResult::error()
                }
            }
            fn write(&mut self, src: &[u8]) -> IoResult {
                let n = unsafe { write(self.0, src.as_ptr().cast(), src.len()) };
                if n >= 0 {
                    IoResult::ok(n as usize)
                } else if std::io::Error::last_os_error().raw_os_error() == Some(EAGAIN) {
                    IoResult::would_block()
                } else {
                    IoResult::error()
                }
            }
        }

        let mut fds = [-1 as c_int; 2];
        assert_eq!(
            unsafe { socketpair(AF_UNIX, SOCK_STREAM, 0, fds.as_mut_ptr()) },
            0
        );
        for &fd in &fds {
            unsafe {
                let flags = fcntl(fd, F_GETFL, 0 as c_int);
                if flags >= 0 {
                    let _ = fcntl(fd, F_SETFL, flags | O_NONBLOCK);
                }
            }
        }
        let (host_fd, device_fd) = (fds[0], fds[1]);

        let handle = dm_ohos_runtime_create();
        assert!(!handle.is_null());

        let msg1 = "DeskMate 剪贴板第一条";
        let msg2 = "Second clipboard entry";
        let stop_host = Arc::new(AtomicBool::new(false));
        let stop_host_bg = Arc::clone(&stop_host);
        let sent_flag = Arc::new(AtomicBool::new(false));
        let sent_flag_bg = Arc::clone(&sent_flag);

        let host_thread = thread::spawn(move || {
            let mut host = HostSession::new(
                NonBlockFd(host_fd),
                SystemMonotonicClock::new(),
                HostSessionConfig {
                    capabilities: CapabilitySet {
                        encoders: vec![VideoEncoder::H264],
                        pixel_formats: vec![PixelFormat::Nv12],
                        resolutions: vec![DisplayResolution {
                            width: 1920,
                            height: 1200,
                            refresh_hz: 60,
                        }],
                    },
                    video_stream_id: 0x2233_4455,
                    host_capabilities: HostCapabilities {
                        input_capabilities: K_INPUT_CAP_CLIPBOARD_SYNC,
                        ..HostCapabilities::default()
                    },
                    ..HostSessionConfig::default()
                },
                NoopHostBoundary,
            );
            host.start();
            let mut sent = false;
            while !stop_host_bg.load(Ordering::Acquire) {
                host.pump();
                if host.state() == SessionState::Streaming && !sent {
                    let _ = host.send_video_frame(&[0xde, 0xad, 0xbe, 0xef], 1_234, true);
                    let _ = host.send_clipboard_text(msg1);
                    let _ = host.send_clipboard_text(msg2);
                    sent = true;
                    sent_flag_bg.store(true, Ordering::Release);
                }
                thread::sleep(Duration::from_millis(5));
            }
            unsafe {
                let _ = close(host_fd);
            }
        });

        unsafe {
            // Freeing empty/null owned strings is a safe no-op.
            dm_ohos_string_free(DmOhosOwnedString::empty());
            dm_ohos_string_free(DmOhosOwnedString {
                ptr: ptr::null_mut(),
                len: 12,
                cap: 12,
            });

            let seen_count = Arc::new(std::sync::atomic::AtomicUsize::new(0));
            let seen_ptr = Arc::as_ptr(&seen_count) as *mut c_void;
            unsafe extern "C" fn count_cb(user_data: *mut c_void, _utf8: *const u8, _len: usize) {
                let counter = unsafe { &*(user_data.cast::<std::sync::atomic::AtomicUsize>()) };
                counter.fetch_add(1, Ordering::AcqRel);
            }
            dm_ohos_rt_set_clipboard_callback(handle, Some(count_cb), seen_ptr);
            assert!(dm_ohos_rt_start_usb(handle, device_fd));

            let deadline = Instant::now() + Duration::from_secs(5);
            while seen_count.load(Ordering::Acquire) < 2 && Instant::now() < deadline {
                thread::sleep(Duration::from_millis(10));
            }
            assert!(sent_flag.load(Ordering::Acquire));
            assert_eq!(seen_count.load(Ordering::Acquire), 2);

            // Legacy null/0 probe MUST NOT dequeue msg1 (repeated calls return exact same length).
            assert_eq!(
                dm_ohos_rt_take_clipboard_text(handle, ptr::null_mut(), 0),
                msg1.len()
            );
            assert_eq!(
                dm_ohos_rt_take_clipboard_text(handle, ptr::null_mut(), 0),
                msg1.len()
            );

            // Single-call owned dequeue returns msg1 intact without losing it.
            let owned1 = dm_ohos_rt_take_clipboard_text_owned(handle);
            assert!(!owned1.ptr.is_null());
            let got1 = std::str::from_utf8(std::slice::from_raw_parts(
                owned1.ptr.cast::<u8>(),
                owned1.len,
            ))
            .unwrap()
            .to_owned();
            dm_ohos_string_free(owned1);
            assert_eq!(got1, msg1);

            // Legacy two-step probe + fill now sees msg2 and returns it intact.
            let len2 = dm_ohos_rt_take_clipboard_text(handle, ptr::null_mut(), 0);
            assert_eq!(len2, msg2.len());
            let mut buf = vec![0 as c_char; len2 + 1];
            let written2 = dm_ohos_rt_take_clipboard_text(handle, buf.as_mut_ptr(), buf.len());
            assert_eq!(written2, msg2.len());
            assert_eq!(CStr::from_ptr(buf.as_ptr()).to_str().unwrap(), msg2);

            // Queue is now empty.
            let empty_owned = dm_ohos_rt_take_clipboard_text_owned(handle);
            assert!(empty_owned.ptr.is_null());
            assert_eq!(empty_owned.len, 0);
            dm_ohos_string_free(empty_owned);

            dm_ohos_rt_set_clipboard_callback(handle, None, ptr::null_mut());
            stop_host.store(true, Ordering::Release);
            let _ = dm_ohos_rt_stop_session(handle);
            dm_ohos_runtime_destroy(handle);
        }
        let _ = host_thread.join();
    }

    #[test]
    fn owned_string_json_helpers_return_complete_utf8_and_handle_nulls() {
        let handle = dm_ohos_runtime_create();
        assert!(!handle.is_null());
        unsafe {
            let take_str = |s: DmOhosOwnedString| -> String {
                if s.ptr.is_null() {
                    dm_ohos_string_free(s);
                    return String::new();
                }
                let out =
                    std::str::from_utf8(std::slice::from_raw_parts(s.ptr.cast::<u8>(), s.len))
                        .expect("valid utf8")
                        .to_owned();
                dm_ohos_string_free(s);
                out
            };

            dm_ohos_rt_set_preferred_codec(handle, c"hevc".as_ptr());
            let snap = take_str(dm_ohos_rt_snapshot_json_owned(handle));
            assert!(snap.starts_with('{') && snap.ends_with('}'));
            assert!(snap.contains("\"preferredCodec\":\"hevc\""));

            let null_snap = take_str(dm_ohos_rt_snapshot_json_owned(ptr::null()));
            assert_eq!(null_snap, "{}");

            let tb = take_str(dm_ohos_rt_touchbar_state_json_owned(handle));
            assert!(tb.starts_with('{') && tb.ends_with('}'));
            let null_tb = take_str(dm_ohos_rt_touchbar_state_json_owned(ptr::null()));
            assert_eq!(null_tb, "{}");

            let discover = take_str(dm_ohos_lan_discover_json_owned(1, ptr::null()));
            assert!(discover.starts_with('[') && discover.ends_with(']'));

            let probe = take_str(dm_ohos_lan_probe_json_owned(
                c"8.8.8.8".as_ptr(),
                19820,
                150,
            ));
            assert_eq!(probe, "[]");

            let trusted = take_str(dm_ohos_lan_trusted_hosts_json_owned(ptr::null()));
            assert_eq!(trusted, "[]");

            let fp = "0123456789abcdef";
            let tok = "00112233445566778899aabbccddeeff";
            let uri = CString::new(format!(
                "deskmate://pair?v=2&ip=192.168.1.42&port=19999&fp={fp}&tok={tok}&name=DeskMate%20Mac"
            ))
            .unwrap();
            let parsed = take_str(dm_ohos_lan_parse_pairing_uri_owned(uri.as_ptr()));
            assert!(parsed.contains("\"valid\":true"));
            assert!(parsed.contains("\"hostIp\":\"192.168.1.42\""));
            assert!(parsed.contains("\"tcpPort\":19999"));

            let invalid_uri = take_str(dm_ohos_lan_parse_pairing_uri_owned(ptr::null()));
            assert!(invalid_uri.contains("\"valid\":false"));

            dm_ohos_runtime_destroy(handle);
        }
    }

    #[cfg(unix)]
    #[test]
    fn start_mic_capture_closes_native_mic_when_capture_gate_rejects_stale_gen() {
        use deskmate_mobile_engine::SystemMonotonicClock;
        use deskmate_protocol::host_session::HostSession;
        use deskmate_protocol::io::{ByteIo, IoResult};
        use deskmate_protocol::protocol::{
            CapabilitySet, DisplayResolution, HostCapabilities, MicControlCommand,
            MicControlMessage, PixelFormat, VideoEncoder, K_INPUT_CAP_MIC_UPLINK,
        };
        use deskmate_protocol::session::{
            HostSessionConfig, NoopHostBoundary, SessionCommandStatus, SessionState,
        };
        use std::thread;
        use std::time::{Duration, Instant};

        const AF_UNIX: c_int = 1;
        const SOCK_STREAM: c_int = 1;
        const F_GETFL: c_int = 3;
        const F_SETFL: c_int = 4;
        #[cfg(any(target_os = "linux", target_os = "android", target_env = "ohos"))]
        const O_NONBLOCK: c_int = 0x800;
        #[cfg(not(any(target_os = "linux", target_os = "android", target_env = "ohos")))]
        const O_NONBLOCK: c_int = 0x0004;
        #[cfg(any(target_os = "linux", target_os = "android", target_env = "ohos"))]
        const EAGAIN: i32 = 11;
        #[cfg(not(any(target_os = "linux", target_os = "android", target_env = "ohos")))]
        const EAGAIN: i32 = 35;

        extern "C" {
            fn socketpair(
                domain: c_int,
                sock_type: c_int,
                protocol: c_int,
                sv: *mut c_int,
            ) -> c_int;
            fn read(fd: c_int, buf: *mut c_void, count: usize) -> isize;
            fn write(fd: c_int, buf: *const c_void, count: usize) -> isize;
            fn fcntl(fd: c_int, cmd: c_int, ...) -> c_int;
            fn close(fd: c_int) -> c_int;
        }

        struct NonBlockFd(c_int);
        impl ByteIo for NonBlockFd {
            fn read(&mut self, dst: &mut [u8]) -> IoResult {
                let n = unsafe { read(self.0, dst.as_mut_ptr().cast(), dst.len()) };
                if n > 0 {
                    IoResult::ok(n as usize)
                } else if n == 0 {
                    IoResult::closed()
                } else if std::io::Error::last_os_error().raw_os_error() == Some(EAGAIN) {
                    IoResult::would_block()
                } else {
                    IoResult::error()
                }
            }
            fn write(&mut self, src: &[u8]) -> IoResult {
                let n = unsafe { write(self.0, src.as_ptr().cast(), src.len()) };
                if n >= 0 {
                    IoResult::ok(n as usize)
                } else if std::io::Error::last_os_error().raw_os_error() == Some(EAGAIN) {
                    IoResult::would_block()
                } else {
                    IoResult::error()
                }
            }
        }

        let mut fds = [-1 as c_int; 2];
        assert_eq!(
            unsafe { socketpair(AF_UNIX, SOCK_STREAM, 0, fds.as_mut_ptr()) },
            0
        );
        for &fd in &fds {
            unsafe {
                let flags = fcntl(fd, F_GETFL, 0 as c_int);
                if flags >= 0 {
                    let _ = fcntl(fd, F_SETFL, flags | O_NONBLOCK);
                }
            }
        }
        let (host_fd, device_fd) = (fds[0], fds[1]);

        let handle = dm_ohos_runtime_create();
        assert!(!handle.is_null());

        let stop_host = Arc::new(AtomicBool::new(false));
        let stop_host_bg = Arc::clone(&stop_host);
        let send_start = Arc::new(AtomicBool::new(false));
        let send_start_bg = Arc::clone(&send_start);
        let send_stop = Arc::new(AtomicBool::new(false));
        let send_stop_bg = Arc::clone(&send_stop);

        let host_thread = thread::spawn(move || {
            let mut host = HostSession::new(
                NonBlockFd(host_fd),
                SystemMonotonicClock::new(),
                HostSessionConfig {
                    capabilities: CapabilitySet {
                        encoders: vec![VideoEncoder::H264],
                        pixel_formats: vec![PixelFormat::Nv12],
                        resolutions: vec![DisplayResolution {
                            width: 1920,
                            height: 1200,
                            refresh_hz: 60,
                        }],
                    },
                    video_stream_id: 0x3344_5566,
                    host_capabilities: HostCapabilities {
                        input_capabilities: K_INPUT_CAP_MIC_UPLINK,
                        ..HostCapabilities::default()
                    },
                    ..HostSessionConfig::default()
                },
                NoopHostBoundary,
            );
            host.start();
            let mut sent_video = false;
            let mut sent_start = false;
            let mut sent_stop = false;
            let deadline = Instant::now() + Duration::from_secs(5);
            while !stop_host_bg.load(Ordering::Acquire) && Instant::now() < deadline {
                host.pump();
                if host.state() == SessionState::Streaming && !sent_video {
                    let _ = host.send_video_frame(&[0xde, 0xad, 0xbe, 0xef], 1_234, true);
                    sent_video = true;
                }
                if sent_video && !sent_start && send_start_bg.load(Ordering::Acquire) {
                    let status = host.send_mic_control(&MicControlMessage {
                        command: MicControlCommand::Start,
                        flags: 0,
                        sample_rate_hz: 48_000,
                        channels: 1,
                    });
                    if status == SessionCommandStatus::Ok {
                        sent_start = true;
                    }
                }
                if sent_start && !sent_stop && send_stop_bg.load(Ordering::Acquire) {
                    let status = host.send_mic_control(&MicControlMessage {
                        command: MicControlCommand::Stop,
                        flags: 0,
                        sample_rate_hz: 48_000,
                        channels: 1,
                    });
                    if status == SessionCommandStatus::Ok {
                        sent_stop = true;
                    }
                }
                thread::sleep(Duration::from_millis(5));
            }
            unsafe {
                let _ = close(host_fd);
            }
        });

        unsafe {
            assert!(dm_ohos_rt_start_usb(handle, device_fd));
            let rt = runtime_ref(handle).expect("live runtime");

            // Wait for device to enter streaming before host sends Mic Start.
            let deadline = Instant::now() + Duration::from_secs(3);
            while Instant::now() < deadline {
                if json_string_field(&rt.snapshot_json(), "state").as_deref() == Some("streaming") {
                    break;
                }
                thread::sleep(Duration::from_millis(5));
            }
            send_start.store(true, Ordering::Release);

            // Wait for Start to be mirrored into snapshot.
            let deadline = Instant::now() + Duration::from_secs(3);
            let mut session_gen = 0u64;
            let mut req1 = 0u64;
            while Instant::now() < deadline {
                let snap = rt.snapshot_json();
                if json_bool_field(&snap, "micRequested", false) {
                    session_gen = json_i64_field(&snap, "micSessionGen", 0).max(0) as u64;
                    req1 = json_i64_field(&snap, "micRequestGen", 0).max(0) as u64;
                    if session_gen > 0 && req1 > 0 {
                        break;
                    }
                }
                thread::sleep(Duration::from_millis(5));
            }
            assert!(
                session_gen > 0 && req1 > 0,
                "did not observe host Mic Start in snapshot: {}",
                rt.snapshot_json()
            );

            // Tell host to Stop and wait until snapshot advances past req1.
            send_stop.store(true, Ordering::Release);
            let deadline = Instant::now() + Duration::from_secs(3);
            let mut saw_stop = false;
            while Instant::now() < deadline {
                let snap = rt.snapshot_json();
                let req_now = json_i64_field(&snap, "micRequestGen", 0).max(0) as u64;
                if !json_bool_field(&snap, "micRequested", true) && req_now > req1 {
                    saw_stop = true;
                    break;
                }
                thread::sleep(Duration::from_millis(5));
            }
            assert!(
                saw_stop,
                "did not observe host Mic Stop in snapshot: {}",
                rt.snapshot_json()
            );

            // Attempting to start capture with the stale req1 MUST fail and leave mic stopped.
            assert!(
                !dm_ohos_rt_start_mic_capture(handle, session_gen, req1, 0),
                "stale (session_gen, request_gen) must be rejected and return false"
            );
            assert!(
                !rt.is_native_mic_running(),
                "native mic must be closed when capture gate rejects stale generation"
            );
            let snap_after = rt.snapshot_json();
            assert!(
                !json_bool_field(&snap_after, "micActive", true),
                "snapshot must report micActive=false after stale gate rejection: {snap_after}"
            );

            // Also verify that when a newer Start (req3) is active, calling
            // `dm_ohos_rt_start_mic_capture` with stale `req1` returns false AND
            // does NOT clear the newer Start request (`micRequested` stays true).
            stop_host.store(true, Ordering::Release);
            let _ = dm_ohos_rt_stop_session(handle);
            dm_ohos_runtime_destroy(handle);
        }
        let _ = host_thread.join();
    }

    #[test]
    fn start_mic_capture_stale_gen_rejection_preserves_newer_start_request() {
        use deskmate_mobile_engine::SystemMonotonicClock;
        use deskmate_protocol::host_session::HostSession;
        use deskmate_protocol::io::{ByteIo, IoResult};
        use deskmate_protocol::protocol::{
            CapabilitySet, DisplayResolution, HostCapabilities, MicControlCommand,
            MicControlMessage, PixelFormat, VideoEncoder, K_INPUT_CAP_MIC_UPLINK,
        };
        use deskmate_protocol::session::{
            HostSessionConfig, NoopHostBoundary, SessionCommandStatus, SessionState,
        };
        use std::sync::atomic::AtomicUsize;
        use std::thread;
        use std::time::{Duration, Instant};

        const AF_UNIX: c_int = 1;
        const SOCK_STREAM: c_int = 1;
        const F_GETFL: c_int = 3;
        const F_SETFL: c_int = 4;
        #[cfg(any(target_os = "linux", target_os = "android", target_env = "ohos"))]
        const O_NONBLOCK: c_int = 0x800;
        #[cfg(not(any(target_os = "linux", target_os = "android", target_env = "ohos")))]
        const O_NONBLOCK: c_int = 0x0004;
        #[cfg(any(target_os = "linux", target_os = "android", target_env = "ohos"))]
        const EAGAIN: i32 = 11;
        #[cfg(not(any(target_os = "linux", target_os = "android", target_env = "ohos")))]
        const EAGAIN: i32 = 35;

        extern "C" {
            fn socketpair(
                domain: c_int,
                sock_type: c_int,
                protocol: c_int,
                sv: *mut c_int,
            ) -> c_int;
            fn read(fd: c_int, buf: *mut c_void, count: usize) -> isize;
            fn write(fd: c_int, buf: *const c_void, count: usize) -> isize;
            fn fcntl(fd: c_int, cmd: c_int, ...) -> c_int;
            fn close(fd: c_int) -> c_int;
        }

        struct NonBlockFd(c_int);
        impl ByteIo for NonBlockFd {
            fn read(&mut self, dst: &mut [u8]) -> IoResult {
                let n = unsafe { read(self.0, dst.as_mut_ptr().cast(), dst.len()) };
                if n > 0 {
                    IoResult::ok(n as usize)
                } else if n == 0 {
                    IoResult::closed()
                } else if std::io::Error::last_os_error().raw_os_error() == Some(EAGAIN) {
                    IoResult::would_block()
                } else {
                    IoResult::error()
                }
            }
            fn write(&mut self, src: &[u8]) -> IoResult {
                let n = unsafe { write(self.0, src.as_ptr().cast(), src.len()) };
                if n >= 0 {
                    IoResult::ok(n as usize)
                } else if std::io::Error::last_os_error().raw_os_error() == Some(EAGAIN) {
                    IoResult::would_block()
                } else {
                    IoResult::error()
                }
            }
        }

        let mut fds = [-1 as c_int; 2];
        assert_eq!(
            unsafe { socketpair(AF_UNIX, SOCK_STREAM, 0, fds.as_mut_ptr()) },
            0
        );
        for &fd in &fds {
            unsafe {
                let flags = fcntl(fd, F_GETFL, 0 as c_int);
                if flags >= 0 {
                    let _ = fcntl(fd, F_SETFL, flags | O_NONBLOCK);
                }
            }
        }
        let (host_fd, device_fd) = (fds[0], fds[1]);

        let handle = dm_ohos_runtime_create();
        assert!(!handle.is_null());

        let stop_host = Arc::new(AtomicBool::new(false));
        let step = Arc::new(AtomicUsize::new(0));
        let stop_host_bg = Arc::clone(&stop_host);
        let step_bg = Arc::clone(&step);

        let host_thread = thread::spawn(move || {
            let mut host = HostSession::new(
                NonBlockFd(host_fd),
                SystemMonotonicClock::new(),
                HostSessionConfig {
                    capabilities: CapabilitySet {
                        encoders: vec![VideoEncoder::H264],
                        pixel_formats: vec![PixelFormat::Nv12],
                        resolutions: vec![DisplayResolution {
                            width: 1920,
                            height: 1200,
                            refresh_hz: 60,
                        }],
                    },
                    video_stream_id: 0x3344_5577,
                    host_capabilities: HostCapabilities {
                        input_capabilities: K_INPUT_CAP_MIC_UPLINK,
                        ..HostCapabilities::default()
                    },
                    ..HostSessionConfig::default()
                },
                NoopHostBoundary,
            );
            host.start();
            let mut sent_video = false;
            let mut last_step = 0usize;
            let deadline = Instant::now() + Duration::from_secs(5);
            while !stop_host_bg.load(Ordering::Acquire) && Instant::now() < deadline {
                host.pump();
                if host.state() == SessionState::Streaming && !sent_video {
                    let _ = host.send_video_frame(&[0xde, 0xad, 0xbe, 0xef], 1_234, true);
                    sent_video = true;
                }
                let want = step_bg.load(Ordering::Acquire);
                if sent_video && want > last_step {
                    if last_step == 0 && want >= 1 {
                        if host.send_mic_control(&MicControlMessage {
                            command: MicControlCommand::Start,
                            flags: 0,
                            sample_rate_hz: 48_000,
                            channels: 1,
                        }) == SessionCommandStatus::Ok
                        {
                            last_step = 1;
                        }
                    } else if last_step == 1 && want >= 2 {
                        let s1 = host.send_mic_control(&MicControlMessage {
                            command: MicControlCommand::Stop,
                            flags: 0,
                            sample_rate_hz: 48_000,
                            channels: 1,
                        });
                        let s2 = host.send_mic_control(&MicControlMessage {
                            command: MicControlCommand::Start,
                            flags: 0,
                            sample_rate_hz: 48_000,
                            channels: 1,
                        });
                        if s1 == SessionCommandStatus::Ok && s2 == SessionCommandStatus::Ok {
                            last_step = 2;
                        }
                    }
                }
                thread::sleep(Duration::from_millis(5));
            }
            unsafe {
                let _ = close(host_fd);
            }
        });

        unsafe {
            assert!(dm_ohos_rt_start_usb(handle, device_fd));
            let rt = runtime_ref(handle).expect("live runtime");

            let deadline = Instant::now() + Duration::from_secs(3);
            while Instant::now() < deadline {
                if json_string_field(&rt.snapshot_json(), "state").as_deref() == Some("streaming") {
                    break;
                }
                thread::sleep(Duration::from_millis(5));
            }

            // Step 1: initial Start (req1).
            step.store(1, Ordering::Release);
            let deadline = Instant::now() + Duration::from_secs(3);
            let mut session_gen = 0u64;
            let mut req1 = 0u64;
            while Instant::now() < deadline {
                let snap = rt.snapshot_json();
                if json_bool_field(&snap, "micRequested", false) {
                    session_gen = json_i64_field(&snap, "micSessionGen", 0).max(0) as u64;
                    req1 = json_i64_field(&snap, "micRequestGen", 0).max(0) as u64;
                    if session_gen > 0 && req1 > 0 {
                        break;
                    }
                }
                thread::sleep(Duration::from_millis(5));
            }
            assert!(session_gen > 0 && req1 > 0);

            // Step 2: Stop (req2) + fresh Start (req3).
            step.store(2, Ordering::Release);
            let deadline = Instant::now() + Duration::from_secs(3);
            let mut req3 = 0u64;
            while Instant::now() < deadline {
                let snap = rt.snapshot_json();
                let req_now = json_i64_field(&snap, "micRequestGen", 0).max(0) as u64;
                if json_bool_field(&snap, "micRequested", false) && req_now >= req1 + 2 {
                    req3 = req_now;
                    break;
                }
                thread::sleep(Duration::from_millis(5));
            }
            assert!(
                req3 >= req1 + 2,
                "did not observe req3 Start: {}",
                rt.snapshot_json()
            );

            // Stale req1 start call AND stale req1 permission-denied report must fail
            // WITHOUT clearing newer req3!
            assert!(!dm_ohos_rt_start_mic_capture(handle, session_gen, req1, 0));
            assert!(!dm_ohos_rt_report_mic_permission_denied_for_request(
                handle,
                session_gen,
                req1
            ));
            thread::sleep(Duration::from_millis(60));
            let snap_after = rt.snapshot_json();
            assert!(
                json_bool_field(&snap_after, "micRequested", false),
                "stale req1 start/permission failure must NOT clear newer req3 Start: {snap_after}"
            );
            assert_eq!(
                json_i64_field(&snap_after, "micRequestGen", 0).max(0) as u64,
                req3,
                "stale req1 start/permission failure must NOT bump micRequestGen past req3: {snap_after}"
            );

            stop_host.store(true, Ordering::Release);
            let _ = dm_ohos_rt_stop_session(handle);
            dm_ohos_runtime_destroy(handle);
        }
        let _ = host_thread.join();
    }
}
