//! Pure-Rust LAN transport adapter wiring `deskmate_transport::lan_client_service`
//! into [`crate::MobileSessionRuntime`], plus stateless JSON discovery, probe,
//! and trusted-host helpers matching both Android Java and HarmonyOS ArkTS schemas.

use std::net::Ipv4Addr;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::Arc;
use std::time::{SystemTime, UNIX_EPOCH};

use deskmate_protocol::lan_policy::{
    validate_lan_address, LanPolicyError, K_DEFAULT_LAN_CONTROL_PORT,
    K_DEFAULT_LAN_DISCOVERY_UDP_PORT,
};
use deskmate_protocol::protocol::{decode_refresh_hz, ClientPlatform, LanFecMode};
use deskmate_protocol::session::{SessionFailure, SessionState};
use deskmate_transport::lan_client_service::{
    discover_lan_hosts, discover_lan_hosts_on_port, lan_client_error_name, probe_lan_host,
    DiscoveredLanHost, LanClientError, LanClientSession, LanClientStats, LanClientTrustStore,
    LanConnectRequest, LanDiscoveryClient,
};
use deskmate_transport::lan_discovery::is_usb_lan_ipv4;
use deskmate_transport::lan_socket::{is_tailscale_cgnat_ipv4, LocalIpv4Interface};

use crate::engine::MobileEngine;
use crate::engine_snapshot::JsonWriter;
use crate::engine_state::TransportKind;
use crate::runtime::{
    LanConnectOptions, LanLinkStats, LanMobileEngine, LanRuntimeMedia, LanTransportConnector,
    LanTransportSession,
};

const DEFAULT_TARGET_FRAME_INTERVAL_US: u64 = 16_667;
const MIN_DISCOVER_TIMEOUT_MS: u32 = 150;
const MAX_DISCOVER_TIMEOUT_MS: u32 = 3_000;

fn unix_now_ms() -> i64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map_or(0, |d| d.as_millis().min(i64::MAX as u128) as i64)
}

const fn default_client_platform() -> ClientPlatform {
    if cfg!(target_os = "android") {
        ClientPlatform::Android
    } else if cfg!(target_env = "ohos") {
        ClientPlatform::HarmonyOS
    } else {
        ClientPlatform::Unknown
    }
}

fn fec_mode_from_u8(mode: u8) -> LanFecMode {
    match mode {
        1 => LanFecMode::Off,
        2 => LanFecMode::High,
        _ => LanFecMode::Auto,
    }
}

fn map_client_stats(s: &LanClientStats, tcp_video_bytes_received: u64) -> LanLinkStats {
    LanLinkStats {
        is_usb_ip: s.is_usb_ip,
        ip: s.host_ip.clone(),
        host_name: s.host_name.clone(),
        fingerprint: s.host_fingerprint.clone(),
        rtt_ms: if s.rtt_us > 0 {
            f64::from(s.rtt_us) / 1000.0
        } else {
            -1.0
        },
        loss_pct: f64::from(s.loss_ppm) / 10_000.0,
        fec_recovered: s.fec_recovered_frames,
        unrecoverable: s.unrecoverable_frames,
        bitrate_kbps: s.rx_bitrate_kbps,
        udp_active: s.udp_active,
        udp_bytes_received: s.udp_bytes_received,
        udp_data_bytes_received: s.udp_data_bytes_received,
        udp_fec_bytes_received: s.udp_fec_bytes_received,
        udp_datagrams_received: s.udp_datagrams_received,
        udp_datagrams_accepted: s.udp_datagrams_accepted,
        tcp_bytes_received: s.tcp_total_bytes_received,
        tcp_bytes_sent: s.tcp_total_bytes_sent,
        tcp_video_bytes_received,
        tcp_fallback_frames: s.tcp_fallback_frames,
        tcp_video_frames: s.tcp_video_frames,
        error: if s.last_error == LanClientError::None {
            String::new()
        } else if !s.last_error_detail.is_empty() {
            s.last_error_detail.clone()
        } else {
            lan_client_error_name(s.last_error).to_owned()
        },
    }
}

/// Active LAN session with the same media, input, and microphone engine as USB.
pub struct TransportLanSession {
    lan_client: LanClientSession,
    engine: LanMobileEngine,
    prefer_udp_video: bool,
    interrupted: Arc<AtomicBool>,
    tcp_video_bytes_received: u64,
}

impl Drop for TransportLanSession {
    fn drop(&mut self) {
        self.engine.stop();
        self.lan_client.disconnect();
    }
}

impl LanTransportSession for TransportLanSession {
    fn pump(&mut self) -> bool {
        if self.interrupted.load(Ordering::Acquire) {
            return false;
        }
        let _ = self.engine.session_mut().io_mut().flush_tx();
        let sent = self.engine.pump();
        self.tcp_video_bytes_received = self
            .tcp_video_bytes_received
            .saturating_add(sent.video_bytes);
        for _ in 0..sent.video_frames {
            self.lan_client.note_tcp_fallback_frame();
        }
        if self.engine.session().is_terminal() {
            return false;
        }

        let now_us = self.engine.now_us();
        let session = self.engine.session_mut();
        let rtt_us = session.clock_estimate().map_or(0, |est| {
            (est.rtt_ns / 1_000).min(u64::from(u32::MAX)) as u32
        });
        let interval_us =
            session
                .negotiated_stream()
                .map_or(DEFAULT_TARGET_FRAME_INTERVAL_US, |stream| {
                    (1_000_000.0 / decode_refresh_hz(stream.profile.resolution.refresh_hz).max(1.0))
                        as u64
                });
        if session.state() == SessionState::Streaming && self.prefer_udp_video {
            let stream_id = session.video_stream_id();
            if stream_id > 0 {
                let _ = self
                    .lan_client
                    .ensure_video_config(session, stream_id, 0, now_us);
            }
        }
        let media = self
            .lan_client
            .pump_media(session, now_us, interval_us, rtt_us);
        for frame in media.udp_frames {
            self.engine.ingest_video_frame(
                frame.video_stream_id,
                &frame.payload,
                frame.timestamp_us.min(i64::MAX as u64) as i64,
                frame.is_keyframe || frame.is_recovery_idr,
            );
        }
        for audio in self.lan_client.take_udp_audio_frames() {
            self.engine.ingest_audio_frame(&audio.frame);
        }
        self.engine.pump_decoder();
        self.engine.report_readiness();
        true
    }

    fn interrupt(&self) {
        self.interrupted.store(true, Ordering::Release);
        self.lan_client.interrupt();
    }

    fn stats(&self) -> LanLinkStats {
        map_client_stats(&self.lan_client.stats(), self.tcp_video_bytes_received)
    }

    fn is_streaming(&self) -> bool {
        self.engine.session().state() == SessionState::Streaming
    }

    fn tcp_port(&self) -> u16 {
        self.lan_client.stats().tcp_port
    }

    fn terminal_failure(&self) -> Option<SessionFailure> {
        self.engine.session().failure()
    }

    #[cfg(unix)]
    fn tcp_poll_fd(&self) -> Option<std::ffi::c_int> {
        let fd = self.engine.session().io().inner().raw_handle();
        (fd >= 0).then_some(fd)
    }

    fn has_pending_tx(&self) -> bool {
        self.engine.session().io().has_pending_tx()
    }

    fn mobile_engine(&mut self) -> Option<&mut LanMobileEngine> {
        Some(&mut self.engine)
    }
}

/// Default pure-Rust [`LanTransportConnector`] backed by [`LanClientSession`]
/// and [`LanClientTrustStore`].
#[derive(Debug, Clone)]
pub struct TransportLanConnector {
    allow_loopback: bool,
    client_platform: ClientPlatform,
}

impl Default for TransportLanConnector {
    fn default() -> Self {
        Self::new()
    }
}

impl TransportLanConnector {
    #[must_use]
    pub const fn new() -> Self {
        Self {
            allow_loopback: false,
            client_platform: default_client_platform(),
        }
    }

    #[must_use]
    pub const fn with_allow_loopback(allow_loopback: bool) -> Self {
        Self {
            allow_loopback,
            client_platform: default_client_platform(),
        }
    }

    #[must_use]
    pub const fn with_client_platform(mut self, client_platform: ClientPlatform) -> Self {
        self.client_platform = client_platform;
        self
    }
}

impl LanTransportConnector for TransportLanConnector {
    fn connect(
        &self,
        options: &LanConnectOptions,
        cancel: &AtomicBool,
        mut media: LanRuntimeMedia,
    ) -> Result<Box<dyn LanTransportSession>, String> {
        let mut store = LanClientTrustStore::new();
        if options.trust_store_path.is_empty() {
            return Err("identity_store_path_empty".to_owned());
        }
        store
            .load_or_create(&options.trust_store_path)
            .map_err(|e| format!("identity_store_error: {e}"))?;

        let tcp_port = if options.tcp_port > 0 {
            options.tcp_port
        } else {
            K_DEFAULT_LAN_CONTROL_PORT
        };
        let req = LanConnectRequest {
            host_ip: options.host_ip.clone(),
            tcp_port,
            pin: options.pin.clone(),
            qr_uri: options.qr_uri.clone(),
            expected_fingerprint: options.expected_fingerprint.clone(),
            device_name: options.device_name.clone(),
            client_platform: self.client_platform,
            fec_mode: fec_mode_from_u8(options.fec_mode),
            allow_loopback: self.allow_loopback,
            ..LanConnectRequest::default()
        };

        let mut lan_client = LanClientSession::new();
        let err = lan_client.connect(store.inner_mut(), &req, Some(cancel));
        if err != LanClientError::None {
            let detail = lan_client.stats().last_error_detail;
            let name = lan_client_error_name(err);
            return Err(if detail.is_empty() || detail == name {
                name.to_owned()
            } else {
                format!("{name}: {detail}")
            });
        }

        let Some(enc_io) = lan_client.take_encrypted_io() else {
            lan_client.disconnect();
            return Err("io_error: missing encrypted transport".to_owned());
        };

        let interrupted = lan_client.interrupt_flag();
        media.config.session_nonce = lan_client.session_nonce();
        let mut engine = MobileEngine::new(
            enc_io,
            media.clock,
            media.config,
            media.decoder,
            media.audio,
            None,
        );
        let is_usb_ip = options.target_is_usb_ip_hint || lan_client.stats().is_usb_ip;
        engine.set_transport_kind(if is_usb_ip {
            TransportKind::LanUsbIp
        } else {
            TransportKind::Lan
        });
        if options.prefer_udp_video {
            lan_client.start_udp_rx_thread(None, media.wake_fn);
        }

        Ok(Box::new(TransportLanSession {
            lan_client,
            engine,
            prefer_udp_video: options.prefer_udp_video,
            interrupted,
            tcp_video_bytes_received: 0,
        }))
    }
}

// --- Stateless JSON helpers matching Android Java & HarmonyOS ArkTS ---

fn format_discovered_hosts_json(hosts: &[DiscoveredLanHost]) -> String {
    let mut w = JsonWriter::with_capacity(hosts.len().saturating_mul(160).max(2));
    w.begin_array();
    for h in hosts {
        w.begin_object();
        w.str("ip", &h.ip);
        w.u64("tcpPort", u64::from(h.tcp_port));
        w.str("hostName", &h.host_name);
        w.str("osTag", &h.os_tag);
        w.str("fingerprint", &h.fingerprint);
        w.i64("lastSeenMs", h.last_seen_ms);
        w.bool("isUsbIp", h.is_usb_ip);
        w.str_array("usbIps", &h.advertised_usb_ips);
        w.end_object();
    }
    w.end_array();
    w.finish()
}

fn extract_json_string_field(obj: &str, key: &str) -> String {
    let needle = format!("\"{key}\"");
    let Some(pos) = obj.find(&needle) else {
        return String::new();
    };
    let rest = &obj[pos + needle.len()..];
    let Some(colon) = rest.find(':') else {
        return String::new();
    };
    let after = rest[colon + 1..].trim_start();
    let Some(stripped) = after.strip_prefix('"') else {
        return String::new();
    };
    let mut out = String::new();
    let mut chars = stripped.chars();
    while let Some(ch) = chars.next() {
        match ch {
            '"' => return out,
            '\\' => {
                if let Some(esc) = chars.next() {
                    match esc {
                        '"' => out.push('"'),
                        '\\' => out.push('\\'),
                        'n' => out.push('\n'),
                        'r' => out.push('\r'),
                        't' => out.push('\t'),
                        other => out.push(other),
                    }
                }
            }
            other => out.push(other),
        }
    }
    out
}

fn parse_extra_targets_json(
    raw: &str,
    allow_loopback: bool,
) -> (Vec<LocalIpv4Interface>, Vec<String>) {
    let mut ifaces = Vec::new();
    let mut broadcasts = Vec::new();
    let trimmed = raw.trim();
    if trimmed.is_empty() || trimmed == "[]" {
        return (ifaces, broadcasts);
    }

    // Object array format used by Android & HarmonyOS:
    // [{"name":"wlan0","ip":"192.168.1.5","mask":"255.255.255.0"}]
    if trimmed.contains('{') {
        let mut idx = 0usize;
        let bytes = trimmed.as_bytes();
        while let Some(rel_start) = trimmed[idx..].find('{') {
            let start = idx + rel_start;
            let mut depth = 0usize;
            let mut in_str = false;
            let mut escaped = false;
            let mut end = None;
            for (offset, &b) in bytes[start..].iter().enumerate() {
                if in_str {
                    if escaped {
                        escaped = false;
                    } else if b == b'\\' {
                        escaped = true;
                    } else if b == b'"' {
                        in_str = false;
                    }
                    continue;
                }
                match b {
                    b'"' => in_str = true,
                    b'{' => depth += 1,
                    b'}' => {
                        depth = depth.saturating_sub(1);
                        if depth == 0 {
                            end = Some(start + offset);
                            break;
                        }
                    }
                    _ => {}
                }
            }
            let Some(obj_end) = end else {
                break;
            };
            let obj = &trimmed[start..=obj_end];
            idx = obj_end + 1;

            let name = extract_json_string_field(obj, "name");
            let ip_str = extract_json_string_field(obj, "ip");
            let mask_str = extract_json_string_field(obj, "mask");
            if ip_str.is_empty()
                || validate_lan_address(&ip_str, allow_loopback, None) != LanPolicyError::Ok
            {
                continue;
            }
            let Ok(ip) = ip_str.parse::<Ipv4Addr>() else {
                continue;
            };
            let netmask = mask_str.parse::<Ipv4Addr>().ok();
            let broadcast = netmask.and_then(|m| {
                let mu = u32::from(m);
                if mu == 0 || mu == u32::MAX {
                    None
                } else {
                    Some(Ipv4Addr::from(u32::from(ip) | !mu))
                }
            });
            let is_usb_lan = is_usb_lan_ipv4(&ip_str)
                || name.to_ascii_lowercase().contains("rndis")
                || name.to_ascii_lowercase().contains("ncm");
            let is_tailscale_cgnat = is_tailscale_cgnat_ipv4(ip);
            let is_loopback = ip.is_loopback();
            let priority = if is_usb_lan { 250 } else { 100 };
            ifaces.push(LocalIpv4Interface {
                name,
                ip,
                broadcast,
                netmask,
                is_usb_lan,
                is_tailscale_cgnat,
                is_loopback,
                priority,
            });
        }
        return (ifaces, broadcasts);
    }

    // String array or comma-separated broadcast/target IP list.
    for token in trimmed
        .trim_start_matches('[')
        .trim_end_matches(']')
        .split(',')
    {
        let ip = token.trim().trim_matches('"').trim();
        if !ip.is_empty() && ip.parse::<Ipv4Addr>().is_ok() {
            broadcasts.push(ip.to_owned());
        }
    }
    (ifaces, broadcasts)
}

/// Discovers LAN hosts on UDP port 19822 and emits JSON compatible with both
/// Android Java and HarmonyOS ArkTS.
#[must_use]
pub fn discover_lan_hosts_json(
    timeout_ms: u32,
    extra_broadcast_ips: &[String],
    allow_loopback: bool,
) -> String {
    let clamped = timeout_ms.clamp(MIN_DISCOVER_TIMEOUT_MS, MAX_DISCOVER_TIMEOUT_MS);
    let hosts = discover_lan_hosts(clamped, extra_broadcast_ips, allow_loopback);
    format_discovered_hosts_json(&hosts)
}

/// Discovers LAN hosts accepting either Android/HarmonyOS `extra_ifaces_json`
/// (`[{"name","ip","mask"}]`) or a JSON/CSV list of broadcast IPs.
#[must_use]
pub fn discover_lan_hosts_with_ifaces_json(
    timeout_ms: u32,
    extra_ifaces_json: &str,
    allow_loopback: bool,
) -> String {
    let clamped = timeout_ms.clamp(MIN_DISCOVER_TIMEOUT_MS, MAX_DISCOVER_TIMEOUT_MS);
    let (extra_ifaces, extra_bcasts) = parse_extra_targets_json(extra_ifaces_json, allow_loopback);
    let hosts = LanDiscoveryClient::new().discover_with_extra_targets(
        clamped,
        K_DEFAULT_LAN_DISCOVERY_UDP_PORT,
        allow_loopback,
        None,
        &extra_bcasts,
        &extra_ifaces,
    );
    format_discovered_hosts_json(&hosts)
}

/// Discovers LAN hosts on an explicit UDP discovery port (primarily for E2E tests).
#[must_use]
pub fn discover_lan_hosts_on_port_json(
    timeout_ms: u32,
    discovery_udp_port: u16,
    allow_loopback: bool,
    explicit_target_ip: Option<&str>,
    extra_broadcast_ips: &[String],
) -> String {
    let clamped = timeout_ms.clamp(MIN_DISCOVER_TIMEOUT_MS, MAX_DISCOVER_TIMEOUT_MS);
    let hosts = discover_lan_hosts_on_port(
        clamped,
        discovery_udp_port,
        allow_loopback,
        explicit_target_ip,
        extra_broadcast_ips,
    );
    format_discovered_hosts_json(&hosts)
}

/// Probes a specific LAN host by directed UDP discovery (when targeting the
/// default control port) with TCP reachability probe fallback, returning JSON
/// compatible with both Android Java and HarmonyOS ArkTS.
#[must_use]
pub fn probe_lan_host_json(
    host_ip: &str,
    tcp_port: u16,
    timeout_ms: u32,
    allow_loopback: bool,
) -> String {
    let trimmed = host_ip.trim();
    if validate_lan_address(trimmed, allow_loopback, None) != LanPolicyError::Ok {
        return "[]".to_owned();
    }
    let clamped = timeout_ms.clamp(MIN_DISCOVER_TIMEOUT_MS, MAX_DISCOVER_TIMEOUT_MS);

    if tcp_port == 0 || tcp_port == K_DEFAULT_LAN_CONTROL_PORT {
        let hosts = LanDiscoveryClient::new().discover(
            clamped,
            K_DEFAULT_LAN_DISCOVERY_UDP_PORT,
            allow_loopback,
            Some(trimmed),
            &[],
        );
        if !hosts.is_empty() {
            return format_discovered_hosts_json(&hosts);
        }
    }

    let probe_port = if tcp_port > 0 {
        tcp_port
    } else {
        K_DEFAULT_LAN_CONTROL_PORT
    };
    let Ok(probed) = probe_lan_host(trimmed, probe_port, clamped as i32, allow_loopback) else {
        return "[]".to_owned();
    };
    let empty_usb: [String; 0] = [];
    let mut w = JsonWriter::with_capacity(192);
    w.begin_array();
    w.begin_object();
    w.str("ip", &probed.ip);
    w.u64("tcpPort", u64::from(probed.tcp_port));
    w.str("hostName", "");
    w.str("osTag", "desktop");
    w.str("fingerprint", "");
    w.i64("lastSeenMs", unix_now_ms());
    w.bool("isUsbIp", probed.is_usb_ip);
    w.str_array("usbIps", &empty_usb);
    w.u64("rttMs", u64::from(probed.rtt_ms));
    w.end_object();
    w.end_array();
    w.finish()
}

/// Returns trusted LAN hosts stored at `trust_store_path` as JSON array
/// `[{"fingerprint":"...","name":"...","lastSeenMs":...}]`.
#[must_use]
pub fn get_lan_trusted_hosts_json(trust_store_path: &str) -> String {
    if trust_store_path.is_empty() {
        return "[]".to_owned();
    }
    let mut store = LanClientTrustStore::new();
    if store.load_or_create(trust_store_path).is_err() {
        return "[]".to_owned();
    }
    let peers = store.trusted_hosts();
    let mut w = JsonWriter::with_capacity(peers.len().saturating_mul(128).max(2));
    w.begin_array();
    for p in peers {
        w.begin_object();
        w.str("fingerprint", &p.fingerprint);
        w.str("name", &p.device_name);
        w.i64("lastSeenMs", p.last_seen_epoch_s.saturating_mul(1_000));
        w.end_object();
    }
    w.end_array();
    w.finish()
}

/// Removes a trusted LAN host fingerprint from `trust_store_path` (case-insensitive).
#[must_use]
pub fn forget_lan_host(trust_store_path: &str, fingerprint: &str) -> bool {
    if trust_store_path.is_empty() || fingerprint.is_empty() {
        return false;
    }
    let mut store = LanClientTrustStore::new();
    if store.load_or_create(trust_store_path).is_err() {
        return false;
    }
    let Some(canonical) = store
        .find_by_fingerprint(fingerprint)
        .map(|d| d.fingerprint.clone())
    else {
        return false;
    };
    store.forget_host(&canonical).unwrap_or(false)
}
