//! Panic-safe, versioned C-ABI table for [`crate::MobileSessionRuntime`] plus
//! stateless update-manifest, artifact-verification, mirror-prefix, and LAN
//! pairing URI helpers backed directly by `deskmate-transport` and
//! `deskmate-protocol`.

use std::ffi::{c_char, c_int, c_void, CStr};
use std::panic::{catch_unwind, AssertUnwindSafe};
use std::sync::Arc;

use deskmate_protocol::lan_crypto::hex_encode;
use deskmate_protocol::lan_policy::{parse_pairing_uri, LanPairingEndpoint, LanPolicyError};
use deskmate_protocol::protocol::{
    CapabilitySet, ClientPlatform, DisplayResolution, PixelFormat, VideoEncoder,
};
use deskmate_protocol::session::{DeviceSessionConfig, SessionLimits};
use deskmate_transport::input_frames::TouchSample;
use deskmate_transport::update_crypto::{hex_encode as transport_hex_encode, sha256_file};
use deskmate_transport::update_manifest::{
    apply_mirror_prefix, is_newer_version, parse_update_manifest, verify_artifact_signature,
    UpdateArtifact, ALLOWED_RELEASES_URL_PREFIX, MAX_UPDATE_ARTIFACT_BYTES, UPDATE_PUBLIC_KEY_HEX,
};

use crate::engine_abi::{write_utf8_to_buf, EngineClipboardCallbackFn, EngineTouchSampleC};
use crate::engine_snapshot::JsonWriter;
use crate::engine_state::ClipboardCallback;
use crate::media::{AudioOutputBackend, VideoDecoderBackend};
use crate::mic_abi::NativeMicCapturer;
use crate::runtime::{ClipboardSendResult, LanConnectOptions, MobileSessionRuntime};
use crate::runtime_lan::{
    discover_lan_hosts_with_ifaces_json, forget_lan_host as runtime_forget_lan_host,
    get_lan_trusted_hosts_json as runtime_get_lan_trusted_hosts_json,
    probe_lan_host_json as runtime_probe_lan_host_json,
};

pub const MOBILE_RUNTIME_ABI_VERSION: u32 = 1;

/// Matches legacy mobile `kAoaHandshakeTimeoutNs` (`session_profile.hpp`).
pub const MOBILE_STAGE_TIMEOUT_NS: u64 = 20_000_000_000;
/// Matches legacy mobile `kAoaInitialIdrTimeoutNs` (`session_profile.hpp`).
pub const MOBILE_INITIAL_IDR_TIMEOUT_NS: u64 = 10_000_000_000;

// --- Stateless Utility Helpers (Update Manifest / Artifact / Mirror / Pairing URI) ---

fn is_hex_string_of_len(s: &str, expected_len: usize) -> bool {
    s.len() == expected_len && s.bytes().all(|b| b.is_ascii_hexdigit())
}

fn has_ctrl_or_ws(s: &str) -> bool {
    s.bytes()
        .any(|b| b < 0x20 || b == 0x7F || b.is_ascii_whitespace())
}

fn is_allowed_artifact_url(url: &str) -> bool {
    if !url.starts_with("https://") || has_ctrl_or_ws(url) || url.contains('\\') {
        return false;
    }
    let rest = &url[8..];
    let (host_raw, path_raw) = match rest.find('/') {
        Some(idx) => (&rest[..idx], Some(&rest[idx..])),
        None => (rest, None),
    };
    let host = host_raw.to_ascii_lowercase();
    if let Some(mut path) = path_raw {
        if let Some(q) = path.find(['?', '#']) {
            path = &path[..q];
        }
        let lower_path = path.to_ascii_lowercase();
        if lower_path.contains("/../")
            || lower_path.contains("%2e%2e")
            || lower_path.ends_with("/..")
        {
            return false;
        }
    }
    if host == "github.com" {
        return url.starts_with(ALLOWED_RELEASES_URL_PREFIX);
    }
    host == "objects.githubusercontent.com" || host == "release-assets.githubusercontent.com"
}

fn make_update_error_json(error_message: &str) -> String {
    let mut w = JsonWriter::with_capacity(error_message.len() + 64);
    w.begin_object();
    w.bool("ok", false);
    w.str("error", error_message);
    w.bool("hasUpdate", false);
    w.bool("hasArtifact", false);
    w.end_object();
    w.finish()
}

/// Parses and Ed25519-verifies an update manifest JSON string matching
/// `jni_bridge.cpp::parseAndVerifyUpdateManifest`.
#[must_use]
pub fn parse_and_verify_update_manifest_json(
    manifest_json: &str,
    current_version: &str,
    platform_key: &str,
) -> String {
    let plat = if platform_key.is_empty() {
        "android"
    } else {
        platform_key
    };
    if manifest_json.is_empty() {
        return make_update_error_json("更新清单内容为空");
    }
    let manifest = match parse_update_manifest(manifest_json, plat) {
        Ok(m) => m,
        Err(err) => {
            let msg = if err.is_empty() {
                "更新清单解析失败"
            } else {
                &err
            };
            return make_update_error_json(msg);
        }
    };
    let has_artifact = manifest.artifact.is_some();
    if let Some(ref art) = manifest.artifact {
        if !is_allowed_artifact_url(&art.url) {
            return make_update_error_json("安装包下载地址不在官方 HTTPS 白名单内");
        }
        if !verify_artifact_signature(&manifest.version, plat, art, UPDATE_PUBLIC_KEY_HEX) {
            return make_update_error_json("更新清单 Ed25519 数字签名校验失败");
        }
    }
    let has_update = is_newer_version(&manifest.version, current_version);

    let mut w = JsonWriter::with_capacity(512 + manifest.notes.len());
    w.begin_object();
    w.bool("ok", true);
    w.str("error", "");
    w.bool("hasUpdate", has_update);
    w.bool("hasArtifact", has_artifact);
    w.str("version", &manifest.version);
    w.str("tag", &manifest.tag);
    w.str("publishedAt", &manifest.published_at);
    w.str("releaseUrl", &manifest.release_url);
    w.str("notes", &manifest.notes);
    if let Some(ref art) = manifest.artifact {
        w.str("url", &art.url);
        w.str("sha256", &art.sha256);
        w.u64("size", art.size);
        w.str("signature", &art.signature);
    } else {
        w.str("url", "");
        w.str("sha256", "");
        w.u64("size", 0);
        w.str("signature", "");
    }
    w.end_object();
    w.finish()
}

/// Verifies a downloaded update artifact's size, SHA-256 digest, and Ed25519
/// signature matching `jni_bridge.cpp::verifyUpdateArtifactFile`.
/// Returns an empty string on success, or a localized error description on failure.
#[must_use]
pub fn verify_update_artifact_file_msg(
    file_path: &str,
    version: &str,
    platform_key: &str,
    expected_sha256: &str,
    expected_size: i64,
    signature_hex: &str,
) -> String {
    let plat = if platform_key.is_empty() {
        "android"
    } else {
        platform_key
    };
    let want_sha = expected_sha256.to_ascii_lowercase();
    let sig_hex = signature_hex.to_ascii_lowercase();

    if file_path.is_empty() || version.is_empty() {
        return "安装包校验参数不完整".to_owned();
    }
    if expected_size <= 0 || (expected_size as u64) > MAX_UPDATE_ARTIFACT_BYTES {
        return "安装包声明大小超出安全限制".to_owned();
    }
    if !is_hex_string_of_len(&want_sha, 64) {
        return "安装包 SHA-256 摘要格式无效".to_owned();
    }
    if !is_hex_string_of_len(&sig_hex, 128) {
        return "安装包 Ed25519 签名格式无效".to_owned();
    }
    let Ok((actual_hash, actual_size)) = sha256_file(file_path) else {
        return "无法读取已下载的安装包文件".to_owned();
    };
    if actual_size != expected_size as u64 {
        return "安装包文件大小与清单不一致，可能下载不完整".to_owned();
    }
    let actual_sha = transport_hex_encode(&actual_hash);
    if actual_sha != want_sha {
        return "安装包 SHA-256 校验失败，文件可能已损坏或被篡改".to_owned();
    }
    let art = UpdateArtifact {
        url: String::new(),
        sha256: want_sha,
        size: expected_size as u64,
        signature: sig_hex,
    };
    if !verify_artifact_signature(version, plat, &art, UPDATE_PUBLIC_KEY_HEX) {
        return "安装包 Ed25519 数字签名校验失败".to_owned();
    }
    String::new()
}

/// Applies a validated HTTPS GitHub mirror prefix matching
/// `jni_bridge.cpp::applyUpdateMirrorPrefix`.
#[must_use]
pub fn apply_update_mirror_prefix(url: &str, mirror_prefix: &str) -> String {
    apply_mirror_prefix(url, mirror_prefix)
}

/// Parses a `deskmate://pair?...` URI and returns JSON containing BOTH Android
/// (`ip`, `port`) and HarmonyOS (`version`, `hostIp`, `tcpPort`) field names.
#[must_use]
pub fn parse_lan_pairing_uri_json(uri: &str) -> String {
    let mut parsed = LanPairingEndpoint::default();
    if parse_pairing_uri(uri, &mut parsed, false) != LanPolicyError::Ok {
        return "{\"valid\":false,\"error\":\"invalid_or_non_private_uri\"}".to_owned();
    }
    let mut w = JsonWriter::with_capacity(256);
    w.begin_object();
    w.bool("valid", true);
    w.u64("version", 2);
    w.str("ip", &parsed.ip);
    w.str("hostIp", &parsed.ip);
    w.u64("port", u64::from(parsed.port));
    w.u64("tcpPort", u64::from(parsed.port));
    w.str("fingerprint", &parsed.fingerprint_hex);
    w.str("token", &hex_encode(&parsed.token));
    w.str("name", &parsed.name);
    w.end_object();
    w.finish()
}

// --- C-ABI Config Structs ---

#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct RuntimeDeviceConfigC {
    pub width: u16,
    pub height: u16,
    pub refresh_hz: u16,
    pub client_platform: u8,
    pub supports_hevc: bool,
    pub supports_p010: bool,
    pub supports_clipboard_sync: bool,
    pub supports_readiness_feedback: bool,
    pub supports_input_share: bool,
}

impl RuntimeDeviceConfigC {
    #[must_use]
    pub fn into_session_config(self) -> DeviceSessionConfig {
        let mut encoders = vec![VideoEncoder::H264];
        if self.supports_hevc {
            encoders.insert(0, VideoEncoder::Hevc);
        }
        let mut pixel_formats = vec![PixelFormat::Nv12];
        if self.supports_p010 {
            pixel_formats.push(PixelFormat::P010);
        }
        let width = if self.width > 0 { self.width } else { 1920 };
        let height = if self.height > 0 { self.height } else { 1200 };
        let refresh_hz = if self.refresh_hz > 0 {
            self.refresh_hz
        } else {
            60
        };
        DeviceSessionConfig {
            session_nonce: next_session_nonce(),
            capabilities: CapabilitySet {
                encoders,
                pixel_formats,
                resolutions: vec![DisplayResolution {
                    width,
                    height,
                    refresh_hz,
                }],
            },
            client_platform: ClientPlatform::from_u8(self.client_platform),
            supports_clipboard_sync: self.supports_clipboard_sync,
            supports_readiness_feedback: self.supports_readiness_feedback,
            supports_input_share: self.supports_input_share,
            limits: SessionLimits {
                stage_timeout_ns: MOBILE_STAGE_TIMEOUT_NS,
                initial_idr_timeout_ns: MOBILE_INITIAL_IDR_TIMEOUT_NS,
                ..SessionLimits::default()
            },
            ..DeviceSessionConfig::default()
        }
    }
}

pub(crate) fn next_session_nonce() -> u32 {
    use std::sync::atomic::{AtomicU32, Ordering};
    use std::time::{SystemTime, UNIX_EPOCH};
    static COUNTER: AtomicU32 = AtomicU32::new(1);
    let ts = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map_or(0x5A5A_A5A5u32, |d| d.subsec_nanos());
    let seq = COUNTER.fetch_add(1, Ordering::Relaxed);
    let mixed = ts ^ seq.wrapping_mul(0x9E37_79B1);
    if mixed == 0 {
        1
    } else {
        mixed
    }
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct RuntimeLanConnectOptionsC {
    pub host_ip: *const c_char,
    pub tcp_port: u16,
    pub pin: *const c_char,
    pub qr_uri: *const c_char,
    pub expected_fingerprint: *const c_char,
    pub trust_store_path: *const c_char,
    pub device_name: *const c_char,
    pub fec_mode: u8,
    pub prefer_udp_video: bool,
    pub allow_preempt_usb: bool,
    pub target_is_usb_ip_hint: bool,
}

unsafe fn cstr_to_string(ptr: *const c_char) -> String {
    if ptr.is_null() {
        return String::new();
    }
    unsafe { CStr::from_ptr(ptr) }
        .to_str()
        .unwrap_or("")
        .to_owned()
}

unsafe fn utf8_from_raw<'a>(ptr: *const u8, len: usize) -> Option<&'a str> {
    if len == 0 {
        return Some("");
    }
    if ptr.is_null() || len > isize::MAX as usize {
        return None;
    }
    let slice = unsafe { std::slice::from_raw_parts(ptr, len) };
    std::str::from_utf8(slice).ok()
}

// --- MobileRuntimeHandle Trait ---

pub trait MobileRuntimeHandle: Send + 'static {
    fn start_usb(&mut self, fd: c_int, config: DeviceSessionConfig) -> bool;
    fn start_lan(&mut self, options: LanConnectOptions) -> bool;
    fn stop_lan(&mut self);
    fn reconnect_session(&self) -> bool;
    fn request_stop(&self);
    fn stop(&mut self);
    fn is_running(&self) -> bool;
    fn is_lan_running(&self) -> bool;
    /// # Safety
    /// A non-null window must remain valid until detached or stopped.
    unsafe fn set_surface(&self, window: *mut c_void);
    fn set_viewport(&self, width: u32, height: u32);
    fn set_display_metrics(&self, width: u32, height: u32, density: f32, refresh_hz: u32);
    fn set_preferred_codec(&self, codec: &str);
    fn set_preferred_refresh_hz(&self, refresh_hz: u32);
    fn set_preferred_resolution(&self, width: u32, height: u32);
    fn set_touch_enabled(&self, enabled: bool);
    fn set_audio_playback_enabled(&self, enabled: bool);
    fn set_display_trackpad_tuning(&self, pointer_speed: f32, scroll_speed: f32) -> u32;
    fn set_display_gesture_gate(&self, gated: bool);
    fn set_display_multi_finger_config(&self, three_enabled: bool, four_enabled: bool);
    fn set_work_mode(&self, mode: u8) -> bool;
    fn set_stream_quality(&self, preset: u8, max_bitrate_mbps: u16) -> bool;
    fn set_color_profile(&self, color_mode: u8) -> bool;
    fn set_dynamic_range_mode(&self, mode: u8) -> bool;
    fn set_client_hdr_capabilities(
        &self,
        supports_hevc_main10: bool,
        supports_hdr10_display: bool,
        hevc_hw_codec_name: &str,
    );
    fn set_client_hevc444_support(&self, supported: bool);
    fn note_lifecycle(&self, event: &str);
    #[allow(clippy::too_many_arguments)]
    fn send_input(
        &self,
        kind: u8,
        pointer_id: u8,
        flags: u16,
        x: f32,
        y: f32,
        dx: f32,
        dy: f32,
        keycode: u32,
    ) -> bool;
    #[allow(clippy::too_many_arguments)]
    fn send_pen_input(
        &self,
        phase: u8,
        flags: u16,
        x: f32,
        y: f32,
        pressure: f32,
        tilt_x: f32,
        tilt_y: f32,
        twist: f32,
    ) -> bool;
    fn send_text_input(&self, utf8: &str) -> bool;
    fn touch_single(&self, action: i32, pointer_id: i32, x: f32, y: f32) -> usize;
    fn touch_frame(&self, samples: &[TouchSample], cancel: bool, canvas_touch: bool) -> usize;
    fn touchbar_subscribe(
        &self,
        feature_mask: u16,
        flags: u8,
        spectrum_hz: u8,
        spectrum_bands: u8,
    ) -> bool;
    fn touchbar_action(&self, action_kind: u8, param_i32: i32, payload: &str) -> bool;
    fn touchbar_state_json(&self) -> String;
    fn send_clipboard_text(&self, utf8: &str) -> i32;
    fn set_clipboard_callback(&self, callback: Option<ClipboardCallback>);
    fn take_clipboard_text(&self) -> String;
    fn set_mic_capture_gate(&self, active: bool, session_gen: u64, request_gen: u64) -> bool;
    fn request_mic_hot_standby(&self, enabled: bool) -> bool;
    fn set_mic_muted(&self, muted: bool) -> bool;
    fn send_uplink_mic_pcm(
        &self,
        pcm: &[u8],
        sample_rate_hz: u32,
        channels: u8,
        flags: u16,
    ) -> bool;
    fn send_mic_control(&self, command: u8, flags: u8, sample_rate_hz: u32, channels: u8) -> bool;
    fn start_native_mic(
        &self,
        sample_rate_hz: u32,
        channels: u8,
        aec_ns_enabled: bool,
        start_muted: bool,
    ) -> bool;
    fn stop_native_mic(&self);
    fn set_native_mic_local_muted(&self, muted: bool);
    fn set_native_mic_aec_enabled(&self, enabled: bool) -> bool;
    fn get_native_mic_rms_level(&self) -> f32;
    fn is_native_mic_running(&self) -> bool;
    fn is_native_mic_aec_ns_enabled(&self) -> bool;
    fn native_mic_needs_reopen(&self) -> bool;
    fn report_mic_permission_denied(&self);
    fn request_idr(&self) -> bool;
    fn snapshot_json(&self) -> String;
}

impl<V, A, M> MobileRuntimeHandle for MobileSessionRuntime<V, A, M>
where
    V: VideoDecoderBackend + Send + 'static,
    A: AudioOutputBackend + Send + 'static,
    M: NativeMicCapturer + Send + 'static,
{
    fn start_usb(&mut self, fd: c_int, config: DeviceSessionConfig) -> bool {
        #[cfg(unix)]
        {
            MobileSessionRuntime::start_usb(self, fd, config).is_ok()
        }
        #[cfg(not(unix))]
        {
            let _ = (fd, config);
            false
        }
    }

    fn start_lan(&mut self, options: LanConnectOptions) -> bool {
        MobileSessionRuntime::start_lan(self, options).is_ok()
    }

    fn stop_lan(&mut self) {
        MobileSessionRuntime::stop_lan(self);
    }

    fn reconnect_session(&self) -> bool {
        MobileSessionRuntime::reconnect_session(self)
    }

    fn request_stop(&self) {
        MobileSessionRuntime::request_stop(self);
    }

    fn stop(&mut self) {
        MobileSessionRuntime::stop(self);
    }

    fn is_running(&self) -> bool {
        MobileSessionRuntime::is_running(self)
    }

    fn is_lan_running(&self) -> bool {
        MobileSessionRuntime::is_lan_running(self)
    }

    unsafe fn set_surface(&self, window: *mut c_void) {
        unsafe { MobileSessionRuntime::set_surface(self, window) };
    }

    fn set_viewport(&self, width: u32, height: u32) {
        MobileSessionRuntime::set_viewport(self, width, height);
    }

    fn set_display_metrics(&self, width: u32, height: u32, density: f32, refresh_hz: u32) {
        MobileSessionRuntime::set_display_metrics(self, width, height, density, refresh_hz);
    }

    fn set_preferred_codec(&self, codec: &str) {
        MobileSessionRuntime::set_preferred_codec(self, codec);
    }

    fn set_preferred_refresh_hz(&self, refresh_hz: u32) {
        MobileSessionRuntime::set_preferred_refresh_hz(self, refresh_hz);
    }

    fn set_preferred_resolution(&self, width: u32, height: u32) {
        MobileSessionRuntime::set_preferred_resolution(self, width, height);
    }

    fn set_touch_enabled(&self, enabled: bool) {
        MobileSessionRuntime::set_touch_enabled(self, enabled);
    }

    fn set_audio_playback_enabled(&self, enabled: bool) {
        MobileSessionRuntime::set_audio_playback_enabled(self, enabled);
    }

    fn set_display_trackpad_tuning(&self, pointer_speed: f32, scroll_speed: f32) -> u32 {
        MobileSessionRuntime::set_display_trackpad_tuning(self, pointer_speed, scroll_speed)
    }

    fn set_display_gesture_gate(&self, gated: bool) {
        MobileSessionRuntime::set_display_gesture_gate(self, gated);
    }

    fn set_display_multi_finger_config(&self, three_enabled: bool, four_enabled: bool) {
        MobileSessionRuntime::set_display_multi_finger_config(self, three_enabled, four_enabled);
    }

    fn set_work_mode(&self, mode: u8) -> bool {
        MobileSessionRuntime::set_work_mode(self, mode)
    }

    fn set_stream_quality(&self, preset: u8, max_bitrate_mbps: u16) -> bool {
        MobileSessionRuntime::set_stream_quality(self, preset, max_bitrate_mbps)
    }

    fn set_color_profile(&self, color_mode: u8) -> bool {
        MobileSessionRuntime::set_color_profile(self, color_mode)
    }

    fn set_dynamic_range_mode(&self, mode: u8) -> bool {
        MobileSessionRuntime::set_dynamic_range_mode(self, mode)
    }

    fn set_client_hdr_capabilities(
        &self,
        supports_hevc_main10: bool,
        supports_hdr10_display: bool,
        hevc_hw_codec_name: &str,
    ) {
        MobileSessionRuntime::set_client_hdr_capabilities(
            self,
            supports_hevc_main10,
            supports_hdr10_display,
            hevc_hw_codec_name,
        );
    }

    fn set_client_hevc444_support(&self, supported: bool) {
        MobileSessionRuntime::set_client_hevc444_support(self, supported);
    }

    fn note_lifecycle(&self, event: &str) {
        MobileSessionRuntime::note_lifecycle(self, event);
    }

    fn send_input(
        &self,
        kind: u8,
        pointer_id: u8,
        flags: u16,
        x: f32,
        y: f32,
        dx: f32,
        dy: f32,
        keycode: u32,
    ) -> bool {
        MobileSessionRuntime::send_input(self, kind, pointer_id, flags, x, y, dx, dy, keycode)
    }

    fn send_pen_input(
        &self,
        phase: u8,
        flags: u16,
        x: f32,
        y: f32,
        pressure: f32,
        tilt_x: f32,
        tilt_y: f32,
        twist: f32,
    ) -> bool {
        MobileSessionRuntime::send_pen_input(
            self, phase, flags, x, y, pressure, tilt_x, tilt_y, twist,
        )
    }

    fn send_text_input(&self, utf8: &str) -> bool {
        MobileSessionRuntime::send_text_input(self, utf8)
    }

    fn touch_single(&self, action: i32, pointer_id: i32, x: f32, y: f32) -> usize {
        MobileSessionRuntime::touch_single(self, action, pointer_id, x, y)
    }

    fn touch_frame(&self, samples: &[TouchSample], cancel: bool, canvas_touch: bool) -> usize {
        MobileSessionRuntime::touch_frame_with_options(self, samples, cancel, canvas_touch)
    }

    fn touchbar_subscribe(
        &self,
        feature_mask: u16,
        flags: u8,
        spectrum_hz: u8,
        spectrum_bands: u8,
    ) -> bool {
        MobileSessionRuntime::touchbar_subscribe(
            self,
            feature_mask,
            flags,
            spectrum_hz,
            spectrum_bands,
        )
    }

    fn touchbar_action(&self, action_kind: u8, param_i32: i32, payload: &str) -> bool {
        MobileSessionRuntime::touchbar_action(self, action_kind, param_i32, payload)
    }

    fn touchbar_state_json(&self) -> String {
        MobileSessionRuntime::touchbar_state_json(self)
    }

    fn send_clipboard_text(&self, utf8: &str) -> i32 {
        MobileSessionRuntime::send_clipboard_text(self, utf8) as i32
    }

    fn set_clipboard_callback(&self, callback: Option<ClipboardCallback>) {
        MobileSessionRuntime::set_clipboard_callback(self, callback);
    }

    fn take_clipboard_text(&self) -> String {
        MobileSessionRuntime::take_clipboard_text(self)
    }

    fn set_mic_capture_gate(&self, active: bool, session_gen: u64, request_gen: u64) -> bool {
        MobileSessionRuntime::set_mic_capture_gate(self, active, session_gen, request_gen)
    }

    fn request_mic_hot_standby(&self, enabled: bool) -> bool {
        MobileSessionRuntime::request_mic_hot_standby(self, enabled)
    }

    fn set_mic_muted(&self, muted: bool) -> bool {
        MobileSessionRuntime::set_mic_muted(self, muted)
    }

    fn send_uplink_mic_pcm(
        &self,
        pcm: &[u8],
        sample_rate_hz: u32,
        channels: u8,
        flags: u16,
    ) -> bool {
        MobileSessionRuntime::send_uplink_mic_pcm(self, pcm, sample_rate_hz, channels, flags)
    }

    fn send_mic_control(&self, command: u8, flags: u8, sample_rate_hz: u32, channels: u8) -> bool {
        MobileSessionRuntime::send_mic_control(self, command, flags, sample_rate_hz, channels)
    }

    fn start_native_mic(
        &self,
        sample_rate_hz: u32,
        channels: u8,
        aec_ns_enabled: bool,
        start_muted: bool,
    ) -> bool {
        MobileSessionRuntime::start_native_mic(
            self,
            sample_rate_hz,
            channels,
            aec_ns_enabled,
            start_muted,
        )
    }

    fn stop_native_mic(&self) {
        MobileSessionRuntime::stop_native_mic(self);
    }

    fn set_native_mic_local_muted(&self, muted: bool) {
        MobileSessionRuntime::set_native_mic_local_muted(self, muted);
    }

    fn set_native_mic_aec_enabled(&self, enabled: bool) -> bool {
        MobileSessionRuntime::set_native_mic_aec_enabled(self, enabled)
    }

    fn get_native_mic_rms_level(&self) -> f32 {
        MobileSessionRuntime::get_native_mic_rms_level(self)
    }

    fn is_native_mic_running(&self) -> bool {
        MobileSessionRuntime::is_native_mic_running(self)
    }

    fn is_native_mic_aec_ns_enabled(&self) -> bool {
        MobileSessionRuntime::is_native_mic_aec_ns_enabled(self)
    }

    fn native_mic_needs_reopen(&self) -> bool {
        MobileSessionRuntime::native_mic_needs_reopen(self)
    }

    fn report_mic_permission_denied(&self) {
        MobileSessionRuntime::report_mic_permission_denied(self);
    }

    fn request_idr(&self) -> bool {
        MobileSessionRuntime::request_idr(self)
    }

    fn snapshot_json(&self) -> String {
        MobileSessionRuntime::snapshot_json(self)
    }
}

// --- Versioned Panic-Safe C-ABI Table ---

#[repr(C)]
pub struct MobileRuntimeApi {
    pub struct_size: u32,
    pub abi_version: u32,
    pub destroy: unsafe extern "C" fn(*mut c_void),
    pub start_usb: unsafe extern "C" fn(*mut c_void, c_int, *const RuntimeDeviceConfigC) -> bool,
    pub start_lan: unsafe extern "C" fn(*mut c_void, *const RuntimeLanConnectOptionsC) -> bool,
    pub stop_lan: unsafe extern "C" fn(*mut c_void),
    pub reconnect_session: unsafe extern "C" fn(*const c_void) -> bool,
    pub request_stop: unsafe extern "C" fn(*const c_void),
    pub stop: unsafe extern "C" fn(*mut c_void),
    pub is_running: unsafe extern "C" fn(*const c_void) -> bool,
    pub is_lan_running: unsafe extern "C" fn(*const c_void) -> bool,
    pub set_surface: unsafe extern "C" fn(*const c_void, *mut c_void),
    pub set_viewport: unsafe extern "C" fn(*const c_void, u32, u32),
    pub set_display_metrics: unsafe extern "C" fn(*const c_void, u32, u32, f32, u32),
    pub set_preferred_codec: unsafe extern "C" fn(*const c_void, *const c_char),
    pub set_preferred_refresh_hz: unsafe extern "C" fn(*const c_void, u32),
    pub set_preferred_resolution: unsafe extern "C" fn(*const c_void, u32, u32),
    pub set_touch_enabled: unsafe extern "C" fn(*const c_void, bool),
    pub set_audio_playback_enabled: unsafe extern "C" fn(*const c_void, bool),
    pub set_display_trackpad_tuning: unsafe extern "C" fn(*const c_void, f32, f32) -> u32,
    pub set_display_gesture_gate: unsafe extern "C" fn(*const c_void, bool),
    pub set_display_multi_finger_config: unsafe extern "C" fn(*const c_void, bool, bool),
    pub set_work_mode: unsafe extern "C" fn(*const c_void, u8) -> bool,
    pub set_stream_quality: unsafe extern "C" fn(*const c_void, u8, u16) -> bool,
    pub set_color_profile: unsafe extern "C" fn(*const c_void, u8) -> bool,
    pub set_dynamic_range_mode: unsafe extern "C" fn(*const c_void, u8) -> bool,
    pub set_client_hdr_capabilities: unsafe extern "C" fn(*const c_void, bool, bool, *const c_char),
    pub set_client_hevc444_support: unsafe extern "C" fn(*const c_void, bool),
    pub note_lifecycle: unsafe extern "C" fn(*const c_void, *const c_char),
    pub send_input:
        unsafe extern "C" fn(*const c_void, u8, u8, u16, f32, f32, f32, f32, u32) -> bool,
    pub send_pen_input:
        unsafe extern "C" fn(*const c_void, u8, u16, f32, f32, f32, f32, f32, f32) -> bool,
    pub send_text_input: unsafe extern "C" fn(*const c_void, *const u8, usize) -> bool,
    pub touch_single: unsafe extern "C" fn(*const c_void, i32, i32, f32, f32) -> usize,
    pub touch_frame:
        unsafe extern "C" fn(*const c_void, *const EngineTouchSampleC, usize, bool, bool) -> usize,
    pub touchbar_subscribe: unsafe extern "C" fn(*const c_void, u16, u8, u8, u8) -> bool,
    pub touchbar_action: unsafe extern "C" fn(*const c_void, u8, i32, *const u8, usize) -> bool,
    pub touchbar_state_json: unsafe extern "C" fn(*const c_void, *mut c_char, usize) -> usize,
    pub send_clipboard_text: unsafe extern "C" fn(*const c_void, *const u8, usize) -> i32,
    pub set_clipboard_callback:
        unsafe extern "C" fn(*const c_void, Option<EngineClipboardCallbackFn>, *mut c_void),
    pub take_clipboard_text: unsafe extern "C" fn(*const c_void, *mut c_char, usize) -> usize,
    pub set_mic_capture_gate: unsafe extern "C" fn(*const c_void, bool, u64, u64) -> bool,
    pub request_mic_hot_standby: unsafe extern "C" fn(*const c_void, bool) -> bool,
    pub set_mic_muted: unsafe extern "C" fn(*const c_void, bool) -> bool,
    pub send_uplink_mic_pcm:
        unsafe extern "C" fn(*const c_void, *const u8, usize, u32, u8, u16) -> bool,
    pub send_mic_control: unsafe extern "C" fn(*const c_void, u8, u8, u32, u8) -> bool,
    pub start_native_mic: unsafe extern "C" fn(*const c_void, u32, u8, bool, bool) -> bool,
    pub stop_native_mic: unsafe extern "C" fn(*const c_void),
    pub set_native_mic_local_muted: unsafe extern "C" fn(*const c_void, bool),
    pub set_native_mic_aec_enabled: unsafe extern "C" fn(*const c_void, bool) -> bool,
    pub get_native_mic_rms_level: unsafe extern "C" fn(*const c_void) -> f32,
    pub is_native_mic_running: unsafe extern "C" fn(*const c_void) -> bool,
    pub is_native_mic_aec_ns_enabled: unsafe extern "C" fn(*const c_void) -> bool,
    pub native_mic_needs_reopen: unsafe extern "C" fn(*const c_void) -> bool,
    pub report_mic_permission_denied: unsafe extern "C" fn(*const c_void),
    pub request_idr: unsafe extern "C" fn(*const c_void) -> bool,
    pub snapshot_json: unsafe extern "C" fn(*const c_void, *mut c_char, usize) -> usize,
    // Stateless helpers
    pub parse_and_verify_update_manifest: unsafe extern "C" fn(
        *const c_char,
        *const c_char,
        *const c_char,
        *mut c_char,
        usize,
    ) -> usize,
    pub verify_update_artifact_file: unsafe extern "C" fn(
        *const c_char,
        *const c_char,
        *const c_char,
        *const c_char,
        i64,
        *const c_char,
        *mut c_char,
        usize,
    ) -> usize,
    pub apply_update_mirror_prefix:
        unsafe extern "C" fn(*const c_char, *const c_char, *mut c_char, usize) -> usize,
    pub parse_lan_pairing_uri: unsafe extern "C" fn(*const c_char, *mut c_char, usize) -> usize,
    pub discover_lan_hosts_json:
        unsafe extern "C" fn(u32, *const c_char, bool, *mut c_char, usize) -> usize,
    pub probe_lan_host_json:
        unsafe extern "C" fn(*const c_char, u16, u32, bool, *mut c_char, usize) -> usize,
    pub get_lan_trusted_hosts_json:
        unsafe extern "C" fn(*const c_char, *mut c_char, usize) -> usize,
    pub forget_lan_host: unsafe extern "C" fn(*const c_char, *const c_char) -> bool,
}

impl MobileRuntimeApi {
    #[must_use]
    pub const fn for_runtime<T: MobileRuntimeHandle>() -> Self {
        Self {
            struct_size: std::mem::size_of::<Self>() as u32,
            abi_version: MOBILE_RUNTIME_ABI_VERSION,
            destroy: destroy::<T>,
            start_usb: start_usb::<T>,
            start_lan: start_lan::<T>,
            stop_lan: stop_lan::<T>,
            reconnect_session: reconnect_session::<T>,
            request_stop: request_stop::<T>,
            stop: stop::<T>,
            is_running: is_running::<T>,
            is_lan_running: is_lan_running::<T>,
            set_surface: set_surface::<T>,
            set_viewport: set_viewport::<T>,
            set_display_metrics: set_display_metrics::<T>,
            set_preferred_codec: set_preferred_codec::<T>,
            set_preferred_refresh_hz: set_preferred_refresh_hz::<T>,
            set_preferred_resolution: set_preferred_resolution::<T>,
            set_touch_enabled: set_touch_enabled::<T>,
            set_audio_playback_enabled: set_audio_playback_enabled::<T>,
            set_display_trackpad_tuning: set_display_trackpad_tuning::<T>,
            set_display_gesture_gate: set_display_gesture_gate::<T>,
            set_display_multi_finger_config: set_display_multi_finger_config::<T>,
            set_work_mode: set_work_mode::<T>,
            set_stream_quality: set_stream_quality::<T>,
            set_color_profile: set_color_profile::<T>,
            set_dynamic_range_mode: set_dynamic_range_mode::<T>,
            set_client_hdr_capabilities: set_client_hdr_capabilities::<T>,
            set_client_hevc444_support: set_client_hevc444_support::<T>,
            note_lifecycle: note_lifecycle::<T>,
            send_input: send_input::<T>,
            send_pen_input: send_pen_input::<T>,
            send_text_input: send_text_input::<T>,
            touch_single: touch_single::<T>,
            touch_frame: touch_frame::<T>,
            touchbar_subscribe: touchbar_subscribe::<T>,
            touchbar_action: touchbar_action::<T>,
            touchbar_state_json: touchbar_state_json::<T>,
            send_clipboard_text: send_clipboard_text::<T>,
            set_clipboard_callback: set_clipboard_callback::<T>,
            take_clipboard_text: take_clipboard_text::<T>,
            set_mic_capture_gate: set_mic_capture_gate::<T>,
            request_mic_hot_standby: request_mic_hot_standby::<T>,
            set_mic_muted: set_mic_muted::<T>,
            send_uplink_mic_pcm: send_uplink_mic_pcm::<T>,
            send_mic_control: send_mic_control::<T>,
            start_native_mic: start_native_mic::<T>,
            stop_native_mic: stop_native_mic::<T>,
            set_native_mic_local_muted: set_native_mic_local_muted::<T>,
            set_native_mic_aec_enabled: set_native_mic_aec_enabled::<T>,
            get_native_mic_rms_level: get_native_mic_rms_level::<T>,
            is_native_mic_running: is_native_mic_running::<T>,
            is_native_mic_aec_ns_enabled: is_native_mic_aec_ns_enabled::<T>,
            native_mic_needs_reopen: native_mic_needs_reopen::<T>,
            report_mic_permission_denied: report_mic_permission_denied::<T>,
            request_idr: request_idr::<T>,
            snapshot_json: snapshot_json::<T>,
            parse_and_verify_update_manifest: c_parse_and_verify_update_manifest,
            verify_update_artifact_file: c_verify_update_artifact_file,
            apply_update_mirror_prefix: c_apply_update_mirror_prefix,
            parse_lan_pairing_uri: c_parse_lan_pairing_uri,
            discover_lan_hosts_json: c_discover_lan_hosts_json,
            probe_lan_host_json: c_probe_lan_host_json,
            get_lan_trusted_hosts_json: c_get_lan_trusted_hosts_json,
            forget_lan_host: c_forget_lan_host,
        }
    }

    #[must_use]
    pub fn box_runtime<T: MobileRuntimeHandle>(runtime: T) -> *mut c_void {
        Box::into_raw(Box::new(runtime)).cast()
    }
}

// --- C-ABI Trampolines ---

unsafe extern "C" fn destroy<T: MobileRuntimeHandle>(handle: *mut c_void) {
    if !handle.is_null() {
        let _ = catch_unwind(AssertUnwindSafe(|| {
            drop(unsafe { Box::from_raw(handle.cast::<T>()) });
        }));
    }
}

unsafe extern "C" fn start_usb<T: MobileRuntimeHandle>(
    handle: *mut c_void,
    fd: c_int,
    cfg: *const RuntimeDeviceConfigC,
) -> bool {
    catch_unwind(AssertUnwindSafe(|| {
        let Some(rt) = (unsafe { handle.cast::<T>().as_mut() }) else {
            return false;
        };
        let session_cfg = if cfg.is_null() {
            RuntimeDeviceConfigC::default().into_session_config()
        } else {
            unsafe { *cfg }.into_session_config()
        };
        rt.start_usb(fd, session_cfg)
    }))
    .unwrap_or(false)
}

unsafe extern "C" fn start_lan<T: MobileRuntimeHandle>(
    handle: *mut c_void,
    opts: *const RuntimeLanConnectOptionsC,
) -> bool {
    catch_unwind(AssertUnwindSafe(|| {
        let (Some(rt), false) = (unsafe { handle.cast::<T>().as_mut() }, opts.is_null()) else {
            return false;
        };
        let raw = unsafe { *opts };
        let options = LanConnectOptions {
            host_ip: unsafe { cstr_to_string(raw.host_ip) },
            tcp_port: if raw.tcp_port > 0 {
                raw.tcp_port
            } else {
                deskmate_protocol::lan_policy::K_DEFAULT_LAN_CONTROL_PORT
            },
            pin: unsafe { cstr_to_string(raw.pin) },
            qr_uri: unsafe { cstr_to_string(raw.qr_uri) },
            expected_fingerprint: unsafe { cstr_to_string(raw.expected_fingerprint) },
            trust_store_path: unsafe { cstr_to_string(raw.trust_store_path) },
            device_name: unsafe { cstr_to_string(raw.device_name) },
            fec_mode: raw.fec_mode,
            prefer_udp_video: raw.prefer_udp_video,
            allow_preempt_usb: raw.allow_preempt_usb,
            target_is_usb_ip_hint: raw.target_is_usb_ip_hint,
        };
        rt.start_lan(options)
    }))
    .unwrap_or(false)
}

unsafe extern "C" fn stop_lan<T: MobileRuntimeHandle>(handle: *mut c_void) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if let Some(rt) = unsafe { handle.cast::<T>().as_mut() } {
            rt.stop_lan();
        }
    }));
}

unsafe extern "C" fn reconnect_session<T: MobileRuntimeHandle>(handle: *const c_void) -> bool {
    catch_unwind(AssertUnwindSafe(|| {
        unsafe { handle.cast::<T>().as_ref() }.is_some_and(MobileRuntimeHandle::reconnect_session)
    }))
    .unwrap_or(false)
}

unsafe extern "C" fn request_stop<T: MobileRuntimeHandle>(handle: *const c_void) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if let Some(rt) = unsafe { handle.cast::<T>().as_ref() } {
            rt.request_stop();
        }
    }));
}

unsafe extern "C" fn stop<T: MobileRuntimeHandle>(handle: *mut c_void) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if let Some(rt) = unsafe { handle.cast::<T>().as_mut() } {
            rt.stop();
        }
    }));
}

unsafe extern "C" fn is_running<T: MobileRuntimeHandle>(handle: *const c_void) -> bool {
    catch_unwind(AssertUnwindSafe(|| {
        unsafe { handle.cast::<T>().as_ref() }.is_some_and(MobileRuntimeHandle::is_running)
    }))
    .unwrap_or(false)
}

unsafe extern "C" fn is_lan_running<T: MobileRuntimeHandle>(handle: *const c_void) -> bool {
    catch_unwind(AssertUnwindSafe(|| {
        unsafe { handle.cast::<T>().as_ref() }.is_some_and(MobileRuntimeHandle::is_lan_running)
    }))
    .unwrap_or(false)
}

unsafe extern "C" fn set_surface<T: MobileRuntimeHandle>(
    handle: *const c_void,
    window: *mut c_void,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if let Some(rt) = unsafe { handle.cast::<T>().as_ref() } {
            unsafe { rt.set_surface(window) };
        }
    }));
}

unsafe extern "C" fn set_viewport<T: MobileRuntimeHandle>(
    handle: *const c_void,
    width: u32,
    height: u32,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if let Some(rt) = unsafe { handle.cast::<T>().as_ref() } {
            rt.set_viewport(width, height);
        }
    }));
}

unsafe extern "C" fn set_display_metrics<T: MobileRuntimeHandle>(
    handle: *const c_void,
    width: u32,
    height: u32,
    density: f32,
    refresh_hz: u32,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if let Some(rt) = unsafe { handle.cast::<T>().as_ref() } {
            rt.set_display_metrics(width, height, density, refresh_hz);
        }
    }));
}

unsafe extern "C" fn set_preferred_codec<T: MobileRuntimeHandle>(
    handle: *const c_void,
    codec: *const c_char,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if let Some(rt) = unsafe { handle.cast::<T>().as_ref() } {
            rt.set_preferred_codec(&unsafe { cstr_to_string(codec) });
        }
    }));
}

unsafe extern "C" fn set_preferred_refresh_hz<T: MobileRuntimeHandle>(
    handle: *const c_void,
    refresh_hz: u32,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if let Some(rt) = unsafe { handle.cast::<T>().as_ref() } {
            rt.set_preferred_refresh_hz(refresh_hz);
        }
    }));
}

unsafe extern "C" fn set_preferred_resolution<T: MobileRuntimeHandle>(
    handle: *const c_void,
    width: u32,
    height: u32,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if let Some(rt) = unsafe { handle.cast::<T>().as_ref() } {
            rt.set_preferred_resolution(width, height);
        }
    }));
}

unsafe extern "C" fn set_touch_enabled<T: MobileRuntimeHandle>(
    handle: *const c_void,
    enabled: bool,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if let Some(rt) = unsafe { handle.cast::<T>().as_ref() } {
            rt.set_touch_enabled(enabled);
        }
    }));
}

unsafe extern "C" fn set_audio_playback_enabled<T: MobileRuntimeHandle>(
    handle: *const c_void,
    enabled: bool,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if let Some(rt) = unsafe { handle.cast::<T>().as_ref() } {
            rt.set_audio_playback_enabled(enabled);
        }
    }));
}

unsafe extern "C" fn set_display_trackpad_tuning<T: MobileRuntimeHandle>(
    handle: *const c_void,
    pointer_speed: f32,
    scroll_speed: f32,
) -> u32 {
    catch_unwind(AssertUnwindSafe(|| {
        unsafe { handle.cast::<T>().as_ref() }.map_or(0, |rt| {
            rt.set_display_trackpad_tuning(pointer_speed, scroll_speed)
        })
    }))
    .unwrap_or(0)
}

unsafe extern "C" fn set_display_gesture_gate<T: MobileRuntimeHandle>(
    handle: *const c_void,
    gated: bool,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if let Some(rt) = unsafe { handle.cast::<T>().as_ref() } {
            rt.set_display_gesture_gate(gated);
        }
    }));
}

unsafe extern "C" fn set_display_multi_finger_config<T: MobileRuntimeHandle>(
    handle: *const c_void,
    three_enabled: bool,
    four_enabled: bool,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if let Some(rt) = unsafe { handle.cast::<T>().as_ref() } {
            rt.set_display_multi_finger_config(three_enabled, four_enabled);
        }
    }));
}

unsafe extern "C" fn set_work_mode<T: MobileRuntimeHandle>(
    handle: *const c_void,
    mode: u8,
) -> bool {
    catch_unwind(AssertUnwindSafe(|| {
        unsafe { handle.cast::<T>().as_ref() }.is_some_and(|rt| rt.set_work_mode(mode))
    }))
    .unwrap_or(false)
}

unsafe extern "C" fn set_stream_quality<T: MobileRuntimeHandle>(
    handle: *const c_void,
    preset: u8,
    max_bitrate_mbps: u16,
) -> bool {
    catch_unwind(AssertUnwindSafe(|| {
        unsafe { handle.cast::<T>().as_ref() }
            .is_some_and(|rt| rt.set_stream_quality(preset, max_bitrate_mbps))
    }))
    .unwrap_or(false)
}

unsafe extern "C" fn set_color_profile<T: MobileRuntimeHandle>(
    handle: *const c_void,
    mode: u8,
) -> bool {
    catch_unwind(AssertUnwindSafe(|| {
        unsafe { handle.cast::<T>().as_ref() }.is_some_and(|rt| rt.set_color_profile(mode))
    }))
    .unwrap_or(false)
}

unsafe extern "C" fn set_dynamic_range_mode<T: MobileRuntimeHandle>(
    handle: *const c_void,
    mode: u8,
) -> bool {
    catch_unwind(AssertUnwindSafe(|| {
        unsafe { handle.cast::<T>().as_ref() }.is_some_and(|rt| rt.set_dynamic_range_mode(mode))
    }))
    .unwrap_or(false)
}

unsafe extern "C" fn set_client_hdr_capabilities<T: MobileRuntimeHandle>(
    handle: *const c_void,
    supports_hevc_main10: bool,
    supports_hdr10_display: bool,
    codec_name: *const c_char,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if let Some(rt) = unsafe { handle.cast::<T>().as_ref() } {
            let name = unsafe { cstr_to_string(codec_name) };
            rt.set_client_hdr_capabilities(supports_hevc_main10, supports_hdr10_display, &name);
        }
    }));
}

unsafe extern "C" fn set_client_hevc444_support<T: MobileRuntimeHandle>(
    handle: *const c_void,
    supported: bool,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if let Some(rt) = unsafe { handle.cast::<T>().as_ref() } {
            rt.set_client_hevc444_support(supported);
        }
    }));
}

unsafe extern "C" fn note_lifecycle<T: MobileRuntimeHandle>(
    handle: *const c_void,
    event: *const c_char,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if let Some(rt) = unsafe { handle.cast::<T>().as_ref() } {
            rt.note_lifecycle(&unsafe { cstr_to_string(event) });
        }
    }));
}

unsafe extern "C" fn send_input<T: MobileRuntimeHandle>(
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
    catch_unwind(AssertUnwindSafe(|| {
        unsafe { handle.cast::<T>().as_ref() }
            .is_some_and(|rt| rt.send_input(kind, pointer_id, flags, x, y, dx, dy, keycode))
    }))
    .unwrap_or(false)
}

unsafe extern "C" fn send_pen_input<T: MobileRuntimeHandle>(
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
    catch_unwind(AssertUnwindSafe(|| {
        unsafe { handle.cast::<T>().as_ref() }.is_some_and(|rt| {
            rt.send_pen_input(phase, flags, x, y, pressure, tilt_x, tilt_y, twist)
        })
    }))
    .unwrap_or(false)
}

unsafe extern "C" fn send_text_input<T: MobileRuntimeHandle>(
    handle: *const c_void,
    utf8: *const u8,
    len: usize,
) -> bool {
    catch_unwind(AssertUnwindSafe(|| {
        let Some(text) = (unsafe { utf8_from_raw(utf8, len) }) else {
            return false;
        };
        unsafe { handle.cast::<T>().as_ref() }.is_some_and(|rt| rt.send_text_input(text))
    }))
    .unwrap_or(false)
}

unsafe extern "C" fn touch_single<T: MobileRuntimeHandle>(
    handle: *const c_void,
    action: i32,
    pointer_id: i32,
    x: f32,
    y: f32,
) -> usize {
    catch_unwind(AssertUnwindSafe(|| {
        unsafe { handle.cast::<T>().as_ref() }
            .map_or(0, |rt| rt.touch_single(action, pointer_id, x, y))
    }))
    .unwrap_or(0)
}

unsafe extern "C" fn touch_frame<T: MobileRuntimeHandle>(
    handle: *const c_void,
    samples_ptr: *const EngineTouchSampleC,
    count: usize,
    cancel: bool,
    canvas_touch: bool,
) -> usize {
    catch_unwind(AssertUnwindSafe(|| {
        let Some(rt) = (unsafe { handle.cast::<T>().as_ref() }) else {
            return 0;
        };
        if count == 0 || samples_ptr.is_null() {
            return rt.touch_frame(&[], cancel, canvas_touch);
        }
        if count > 64 {
            return 0;
        }
        let raw = unsafe { std::slice::from_raw_parts(samples_ptr, count) };
        let samples: Vec<TouchSample> = raw
            .iter()
            .map(|s| TouchSample {
                pointer_id: s.pointer_id,
                x: s.x,
                y: s.y,
                pressed: s.pressed,
            })
            .collect();
        rt.touch_frame(&samples, cancel, canvas_touch)
    }))
    .unwrap_or(0)
}

unsafe extern "C" fn touchbar_subscribe<T: MobileRuntimeHandle>(
    handle: *const c_void,
    feature_mask: u16,
    flags: u8,
    spectrum_hz: u8,
    spectrum_bands: u8,
) -> bool {
    catch_unwind(AssertUnwindSafe(|| {
        unsafe { handle.cast::<T>().as_ref() }.is_some_and(|rt| {
            rt.touchbar_subscribe(feature_mask, flags, spectrum_hz, spectrum_bands)
        })
    }))
    .unwrap_or(false)
}

unsafe extern "C" fn touchbar_action<T: MobileRuntimeHandle>(
    handle: *const c_void,
    action_kind: u8,
    param_i32: i32,
    payload: *const u8,
    payload_len: usize,
) -> bool {
    catch_unwind(AssertUnwindSafe(|| {
        let Some(text) = (unsafe { utf8_from_raw(payload, payload_len) }) else {
            return false;
        };
        unsafe { handle.cast::<T>().as_ref() }
            .is_some_and(|rt| rt.touchbar_action(action_kind, param_i32, text))
    }))
    .unwrap_or(false)
}

unsafe extern "C" fn touchbar_state_json<T: MobileRuntimeHandle>(
    handle: *const c_void,
    out_buf: *mut c_char,
    out_cap: usize,
) -> usize {
    catch_unwind(AssertUnwindSafe(|| {
        let Some(rt) = (unsafe { handle.cast::<T>().as_ref() }) else {
            return unsafe { write_utf8_to_buf("{}", out_buf, out_cap) };
        };
        let json = rt.touchbar_state_json();
        unsafe { write_utf8_to_buf(&json, out_buf, out_cap) }
    }))
    .unwrap_or(0)
}

unsafe extern "C" fn send_clipboard_text<T: MobileRuntimeHandle>(
    handle: *const c_void,
    utf8: *const u8,
    len: usize,
) -> i32 {
    catch_unwind(AssertUnwindSafe(|| {
        let Some(text) = (unsafe { utf8_from_raw(utf8, len) }) else {
            return ClipboardSendResult::InvalidUtf8 as i32;
        };
        unsafe { handle.cast::<T>().as_ref() }
            .map_or(ClipboardSendResult::NotNegotiated as i32, |rt| {
                rt.send_clipboard_text(text)
            })
    }))
    .unwrap_or(ClipboardSendResult::InvalidUtf8 as i32)
}

unsafe extern "C" fn set_clipboard_callback<T: MobileRuntimeHandle>(
    handle: *const c_void,
    callback: Option<EngineClipboardCallbackFn>,
    user_data: *mut c_void,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        let Some(rt) = (unsafe { handle.cast::<T>().as_ref() }) else {
            return;
        };
        let Some(cb_fn) = callback else {
            rt.set_clipboard_callback(None);
            return;
        };
        let user_addr = user_data as usize;
        let wrapped: ClipboardCallback = Arc::new(move |text: &str| unsafe {
            cb_fn(user_addr as *mut c_void, text.as_ptr(), text.len());
        });
        rt.set_clipboard_callback(Some(wrapped));
    }));
}

unsafe extern "C" fn take_clipboard_text<T: MobileRuntimeHandle>(
    handle: *const c_void,
    out_buf: *mut c_char,
    out_cap: usize,
) -> usize {
    catch_unwind(AssertUnwindSafe(|| {
        let Some(rt) = (unsafe { handle.cast::<T>().as_ref() }) else {
            return unsafe { write_utf8_to_buf("", out_buf, out_cap) };
        };
        let text = rt.take_clipboard_text();
        unsafe { write_utf8_to_buf(&text, out_buf, out_cap) }
    }))
    .unwrap_or(0)
}

unsafe extern "C" fn set_mic_capture_gate<T: MobileRuntimeHandle>(
    handle: *const c_void,
    active: bool,
    session_gen: u64,
    request_gen: u64,
) -> bool {
    catch_unwind(AssertUnwindSafe(|| {
        unsafe { handle.cast::<T>().as_ref() }
            .is_some_and(|rt| rt.set_mic_capture_gate(active, session_gen, request_gen))
    }))
    .unwrap_or(false)
}

unsafe extern "C" fn request_mic_hot_standby<T: MobileRuntimeHandle>(
    handle: *const c_void,
    enabled: bool,
) -> bool {
    catch_unwind(AssertUnwindSafe(|| {
        unsafe { handle.cast::<T>().as_ref() }.is_some_and(|rt| rt.request_mic_hot_standby(enabled))
    }))
    .unwrap_or(false)
}

unsafe extern "C" fn set_mic_muted<T: MobileRuntimeHandle>(
    handle: *const c_void,
    muted: bool,
) -> bool {
    catch_unwind(AssertUnwindSafe(|| {
        unsafe { handle.cast::<T>().as_ref() }.is_some_and(|rt| rt.set_mic_muted(muted))
    }))
    .unwrap_or(false)
}

unsafe extern "C" fn send_uplink_mic_pcm<T: MobileRuntimeHandle>(
    handle: *const c_void,
    pcm: *const u8,
    len: usize,
    sample_rate_hz: u32,
    channels: u8,
    flags: u16,
) -> bool {
    catch_unwind(AssertUnwindSafe(|| {
        if pcm.is_null() || len == 0 || len > isize::MAX as usize {
            return false;
        }
        let bytes = unsafe { std::slice::from_raw_parts(pcm, len) };
        unsafe { handle.cast::<T>().as_ref() }
            .is_some_and(|rt| rt.send_uplink_mic_pcm(bytes, sample_rate_hz, channels, flags))
    }))
    .unwrap_or(false)
}

unsafe extern "C" fn send_mic_control<T: MobileRuntimeHandle>(
    handle: *const c_void,
    command: u8,
    flags: u8,
    sample_rate_hz: u32,
    channels: u8,
) -> bool {
    catch_unwind(AssertUnwindSafe(|| {
        unsafe { handle.cast::<T>().as_ref() }
            .is_some_and(|rt| rt.send_mic_control(command, flags, sample_rate_hz, channels))
    }))
    .unwrap_or(false)
}

unsafe extern "C" fn start_native_mic<T: MobileRuntimeHandle>(
    handle: *const c_void,
    sample_rate_hz: u32,
    channels: u8,
    aec_ns_enabled: bool,
    start_muted: bool,
) -> bool {
    catch_unwind(AssertUnwindSafe(|| {
        unsafe { handle.cast::<T>().as_ref() }.is_some_and(|rt| {
            rt.start_native_mic(sample_rate_hz, channels, aec_ns_enabled, start_muted)
        })
    }))
    .unwrap_or(false)
}

unsafe extern "C" fn stop_native_mic<T: MobileRuntimeHandle>(handle: *const c_void) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if let Some(rt) = unsafe { handle.cast::<T>().as_ref() } {
            rt.stop_native_mic();
        }
    }));
}

unsafe extern "C" fn set_native_mic_local_muted<T: MobileRuntimeHandle>(
    handle: *const c_void,
    muted: bool,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if let Some(rt) = unsafe { handle.cast::<T>().as_ref() } {
            rt.set_native_mic_local_muted(muted);
        }
    }));
}

unsafe extern "C" fn set_native_mic_aec_enabled<T: MobileRuntimeHandle>(
    handle: *const c_void,
    enabled: bool,
) -> bool {
    catch_unwind(AssertUnwindSafe(|| {
        unsafe { handle.cast::<T>().as_ref() }
            .is_some_and(|rt| rt.set_native_mic_aec_enabled(enabled))
    }))
    .unwrap_or(false)
}

unsafe extern "C" fn get_native_mic_rms_level<T: MobileRuntimeHandle>(
    handle: *const c_void,
) -> f32 {
    catch_unwind(AssertUnwindSafe(|| {
        unsafe { handle.cast::<T>().as_ref() }
            .map_or(0.0, MobileRuntimeHandle::get_native_mic_rms_level)
    }))
    .unwrap_or(0.0)
}

unsafe extern "C" fn is_native_mic_running<T: MobileRuntimeHandle>(handle: *const c_void) -> bool {
    catch_unwind(AssertUnwindSafe(|| {
        unsafe { handle.cast::<T>().as_ref() }
            .is_some_and(MobileRuntimeHandle::is_native_mic_running)
    }))
    .unwrap_or(false)
}

unsafe extern "C" fn is_native_mic_aec_ns_enabled<T: MobileRuntimeHandle>(
    handle: *const c_void,
) -> bool {
    catch_unwind(AssertUnwindSafe(|| {
        unsafe { handle.cast::<T>().as_ref() }
            .is_some_and(MobileRuntimeHandle::is_native_mic_aec_ns_enabled)
    }))
    .unwrap_or(false)
}

unsafe extern "C" fn native_mic_needs_reopen<T: MobileRuntimeHandle>(
    handle: *const c_void,
) -> bool {
    catch_unwind(AssertUnwindSafe(|| {
        unsafe { handle.cast::<T>().as_ref() }
            .is_some_and(MobileRuntimeHandle::native_mic_needs_reopen)
    }))
    .unwrap_or(false)
}

unsafe extern "C" fn report_mic_permission_denied<T: MobileRuntimeHandle>(handle: *const c_void) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if let Some(rt) = unsafe { handle.cast::<T>().as_ref() } {
            rt.report_mic_permission_denied();
        }
    }));
}

unsafe extern "C" fn request_idr<T: MobileRuntimeHandle>(handle: *const c_void) -> bool {
    catch_unwind(AssertUnwindSafe(|| {
        unsafe { handle.cast::<T>().as_ref() }.is_some_and(MobileRuntimeHandle::request_idr)
    }))
    .unwrap_or(false)
}

unsafe extern "C" fn snapshot_json<T: MobileRuntimeHandle>(
    handle: *const c_void,
    out_buf: *mut c_char,
    out_cap: usize,
) -> usize {
    catch_unwind(AssertUnwindSafe(|| {
        let Some(rt) = (unsafe { handle.cast::<T>().as_ref() }) else {
            return unsafe { write_utf8_to_buf("{}", out_buf, out_cap) };
        };
        let json = rt.snapshot_json();
        unsafe { write_utf8_to_buf(&json, out_buf, out_cap) }
    }))
    .unwrap_or(0)
}

unsafe extern "C" fn c_parse_and_verify_update_manifest(
    manifest_json: *const c_char,
    current_version: *const c_char,
    platform_key: *const c_char,
    out_buf: *mut c_char,
    out_cap: usize,
) -> usize {
    catch_unwind(AssertUnwindSafe(|| {
        let json = unsafe { cstr_to_string(manifest_json) };
        let cur = unsafe { cstr_to_string(current_version) };
        let plat = unsafe { cstr_to_string(platform_key) };
        let result = parse_and_verify_update_manifest_json(&json, &cur, &plat);
        unsafe { write_utf8_to_buf(&result, out_buf, out_cap) }
    }))
    .unwrap_or(0)
}

#[allow(clippy::too_many_arguments)]
unsafe extern "C" fn c_verify_update_artifact_file(
    file_path: *const c_char,
    version: *const c_char,
    platform_key: *const c_char,
    expected_sha256: *const c_char,
    expected_size: i64,
    signature_hex: *const c_char,
    out_buf: *mut c_char,
    out_cap: usize,
) -> usize {
    catch_unwind(AssertUnwindSafe(|| {
        let path = unsafe { cstr_to_string(file_path) };
        let ver = unsafe { cstr_to_string(version) };
        let plat = unsafe { cstr_to_string(platform_key) };
        let sha = unsafe { cstr_to_string(expected_sha256) };
        let sig = unsafe { cstr_to_string(signature_hex) };
        let result = verify_update_artifact_file_msg(&path, &ver, &plat, &sha, expected_size, &sig);
        unsafe { write_utf8_to_buf(&result, out_buf, out_cap) }
    }))
    .unwrap_or(0)
}

unsafe extern "C" fn c_apply_update_mirror_prefix(
    url: *const c_char,
    mirror_prefix: *const c_char,
    out_buf: *mut c_char,
    out_cap: usize,
) -> usize {
    catch_unwind(AssertUnwindSafe(|| {
        let u = unsafe { cstr_to_string(url) };
        let p = unsafe { cstr_to_string(mirror_prefix) };
        let result = apply_update_mirror_prefix(&u, &p);
        unsafe { write_utf8_to_buf(&result, out_buf, out_cap) }
    }))
    .unwrap_or(0)
}

unsafe extern "C" fn c_parse_lan_pairing_uri(
    uri: *const c_char,
    out_buf: *mut c_char,
    out_cap: usize,
) -> usize {
    catch_unwind(AssertUnwindSafe(|| {
        let u = unsafe { cstr_to_string(uri) };
        let result = parse_lan_pairing_uri_json(&u);
        unsafe { write_utf8_to_buf(&result, out_buf, out_cap) }
    }))
    .unwrap_or(0)
}

unsafe extern "C" fn c_discover_lan_hosts_json(
    timeout_ms: u32,
    extra_ifaces_json: *const c_char,
    allow_loopback: bool,
    out_buf: *mut c_char,
    out_cap: usize,
) -> usize {
    catch_unwind(AssertUnwindSafe(|| {
        let extra = unsafe { cstr_to_string(extra_ifaces_json) };
        let result = discover_lan_hosts_with_ifaces_json(timeout_ms, &extra, allow_loopback);
        unsafe { write_utf8_to_buf(&result, out_buf, out_cap) }
    }))
    .unwrap_or(0)
}

unsafe extern "C" fn c_probe_lan_host_json(
    host_ip: *const c_char,
    tcp_port: u16,
    timeout_ms: u32,
    allow_loopback: bool,
    out_buf: *mut c_char,
    out_cap: usize,
) -> usize {
    catch_unwind(AssertUnwindSafe(|| {
        let ip = unsafe { cstr_to_string(host_ip) };
        let result = runtime_probe_lan_host_json(&ip, tcp_port, timeout_ms, allow_loopback);
        unsafe { write_utf8_to_buf(&result, out_buf, out_cap) }
    }))
    .unwrap_or(0)
}

unsafe extern "C" fn c_get_lan_trusted_hosts_json(
    trust_store_path: *const c_char,
    out_buf: *mut c_char,
    out_cap: usize,
) -> usize {
    catch_unwind(AssertUnwindSafe(|| {
        let path = unsafe { cstr_to_string(trust_store_path) };
        let result = runtime_get_lan_trusted_hosts_json(&path);
        unsafe { write_utf8_to_buf(&result, out_buf, out_cap) }
    }))
    .unwrap_or(0)
}

unsafe extern "C" fn c_forget_lan_host(
    trust_store_path: *const c_char,
    fingerprint: *const c_char,
) -> bool {
    catch_unwind(AssertUnwindSafe(|| {
        let path = unsafe { cstr_to_string(trust_store_path) };
        let fp = unsafe { cstr_to_string(fingerprint) };
        runtime_forget_lan_host(&path, &fp)
    }))
    .unwrap_or(false)
}
