//! LAN discovery (UDP 19822 `DM_DISCOVER_REQ_V2` / `DM_DISCOVER_RESP_V2`),
//! authenticated `DMBD` UDP bind packets, subnet broadcast computation, and
//! CGNAT/Tailscale connection parameter adaptation.
//!
//! Pure-Rust port of the discovery and binding layer from
//! `apps/common/src/lan_host_service.cpp` and `apps/common/src/lan_client_service.cpp`.

use std::net::{IpAddr, Ipv4Addr, SocketAddr};

use deskmate_protocol::lan_crypto::{constant_time_equal, hmac_sha256, AEAD_KEY_SIZE};
use deskmate_protocol::lan_policy::{
    is_cgnat_lan_ipv4, validate_lan_address, LanPolicyError, ValidatedLanAddress,
    K_DEFAULT_LAN_CONTROL_PORT, K_DEFAULT_LAN_DISCOVERY_UDP_PORT,
};
use deskmate_protocol::lan_video::K_DEFAULT_LAN_SHARD_PAYLOAD;

use crate::lan_socket::UdpSocket;

pub const K_LAN_UDP_BIND_PACKET_SIZE: usize = 24;
pub const K_LAN_DISCOVERY_REQUEST_PREFIX: &str = "DM_DISCOVER_REQ_V2";
pub const K_LAN_DISCOVERY_RESPONSE_PREFIX: &str = "DM_DISCOVER_RESP_V2 ";
pub const K_DEFAULT_LAN_CONNECT_TIMEOUT_MS: i32 = 3000;
pub const K_TAILSCALE_CONNECT_TIMEOUT_MS: i32 = 6000;
pub const K_TAILSCALE_SHARD_PAYLOAD: u16 = 1120;
pub const K_LAN_VIDEO_CONFIG_RETRY_BASE_DELAY_US: u64 = 250_000;
pub const K_LAN_VIDEO_CONFIG_RETRY_MAX_DELAY_US: u64 = 1_000_000;

/// Computes bounded exponential backoff for `0x1B LanVideoConfig` ACK retries:
/// retry 1 -> 250 ms, retry 2 -> 500 ms, retry >= 3 -> 1000 ms (capped).
#[must_use]
pub const fn lan_video_config_retry_delay_us(retry_index: u8) -> u64 {
    if retry_index <= 1 {
        K_LAN_VIDEO_CONFIG_RETRY_BASE_DELAY_US
    } else if retry_index == 2 {
        K_LAN_VIDEO_CONFIG_RETRY_BASE_DELAY_US * 2
    } else {
        K_LAN_VIDEO_CONFIG_RETRY_MAX_DELAY_US
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct ResolvedLanConnectParams {
    pub connect_timeout_ms: i32,
    pub max_shard_payload: u16,
}

/// Adapts default TCP connect timeout and UDP shard payload for CGNAT/Tailscale
/// (`100.64.0.0/10`) while keeping RFC 1918 / link-local defaults untouched and
/// respecting explicit caller overrides.
#[must_use]
pub fn resolve_lan_connect_params(
    target_ip: &str,
    requested_timeout_ms: i32,
    requested_max_shard_payload: u16,
) -> ResolvedLanConnectParams {
    let is_cgnat = is_cgnat_lan_ipv4(target_ip);
    let connect_timeout_ms = if requested_timeout_ms <= 0
        || (is_cgnat && requested_timeout_ms == K_DEFAULT_LAN_CONNECT_TIMEOUT_MS)
    {
        if is_cgnat {
            K_TAILSCALE_CONNECT_TIMEOUT_MS
        } else {
            K_DEFAULT_LAN_CONNECT_TIMEOUT_MS
        }
    } else {
        requested_timeout_ms
    };
    let default_shard = K_DEFAULT_LAN_SHARD_PAYLOAD as u16;
    let max_shard_payload = if requested_max_shard_payload == 0
        || (is_cgnat && requested_max_shard_payload == default_shard)
    {
        if is_cgnat {
            K_TAILSCALE_SHARD_PAYLOAD
        } else {
            default_shard
        }
    } else {
        requested_max_shard_payload
    };
    ResolvedLanConnectParams {
        connect_timeout_ms,
        max_shard_payload,
    }
}

/// Returns true when `ip` belongs to the DeskMate USB RNDIS/CDC-ECM subnet
/// (`172.31.198.0/24`) or Android USB tethering (`192.168.42.0/24`).
#[must_use]
pub fn is_usb_lan_ipv4(ip: &str) -> bool {
    let Ok(addr) = ip.trim().parse::<Ipv4Addr>() else {
        return false;
    };
    let [a, b, c, _] = addr.octets();
    (a == 172 && b == 31 && c == 198) || (a == 192 && b == 168 && c == 42)
}

/// Computes the directed IPv4 subnet broadcast address for `ipv4` using `mask`
/// (dotted-quad; falls back to `/24` when empty or invalid). Returns `None` if
/// `ipv4` is invalid or represents a `/32` host route.
#[must_use]
pub fn compute_subnet_broadcast_ipv4(ipv4: &str, mask: &str) -> Option<String> {
    let ip: Ipv4Addr = ipv4.trim().parse().ok()?;
    let mask_u32 = mask
        .trim()
        .parse::<Ipv4Addr>()
        .ok()
        .map(u32::from)
        .filter(|&m| m != 0)
        .unwrap_or(0xFFFF_FF00);
    if mask_u32 == 0xFFFF_FFFF {
        return None;
    }
    let bcast = u32::from(ip) | !mask_u32;
    Some(Ipv4Addr::from(bcast).to_string())
}

/// Builds a 24-byte authenticated UDP binding packet:
/// `[4B "DMBD"][4B session_nonce LE][16B HMAC-SHA256(k_udp_video, "DMBD"||nonce)[0..16]]`
#[must_use]
pub fn build_udp_bind_packet(
    udp_video_key: &[u8; AEAD_KEY_SIZE],
    session_nonce: u32,
) -> [u8; K_LAN_UDP_BIND_PACKET_SIZE] {
    let mut out = [0u8; K_LAN_UDP_BIND_PACKET_SIZE];
    out[0..4].copy_from_slice(b"DMBD");
    out[4..8].copy_from_slice(&session_nonce.to_le_bytes());
    let mac = hmac_sha256(udp_video_key, &out[0..8]);
    out[8..24].copy_from_slice(&mac[0..16]);
    out
}

/// Verifies a 24-byte authenticated `DMBD` UDP binding packet in constant time.
#[must_use]
pub fn verify_udp_bind_packet(
    udp_video_key: &[u8; AEAD_KEY_SIZE],
    session_nonce: u32,
    datagram: &[u8],
) -> bool {
    if datagram.len() != K_LAN_UDP_BIND_PACKET_SIZE {
        return false;
    }
    let expected = build_udp_bind_packet(udp_video_key, session_nonce);
    constant_time_equal(datagram, &expected)
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct DiscoveredLanHost {
    pub ip: String,
    pub tcp_port: u16,
    pub host_name: String,
    pub os_tag: String,
    pub fingerprint: String,
    pub last_seen_ms: i64,
    pub is_usb_ip: bool,
    pub advertised_usb_ips: Vec<String>,
}

fn json_escape(input: &str) -> String {
    let mut out = String::with_capacity(input.len());
    for ch in input.chars() {
        match ch {
            '"' => out.push_str("\\\""),
            '\\' => out.push_str("\\\\"),
            '\n' => out.push_str("\\n"),
            '\r' => out.push_str("\\r"),
            '\t' => out.push_str("\\t"),
            c if (c as u32) < 0x20 => {}
            c => out.push(c),
        }
    }
    out
}

fn extract_json_string(json: &str, key: &str) -> Option<String> {
    let pattern = format!("\"{key}\":\"");
    let start = json.find(&pattern)? + pattern.len();
    let mut out = String::new();
    let mut chars = json[start..].chars();
    while let Some(ch) = chars.next() {
        match ch {
            '"' => return Some(out),
            '\\' => {
                let esc = chars.next()?;
                match esc {
                    '"' => out.push('"'),
                    '\\' => out.push('\\'),
                    'n' => out.push('\n'),
                    'r' => out.push('\r'),
                    't' => out.push('\t'),
                    other => out.push(other),
                }
            }
            other => out.push(other),
        }
    }
    None
}

fn extract_json_u32(json: &str, key: &str) -> Option<u32> {
    let pattern = format!("\"{key}\":");
    let start = json.find(&pattern)? + pattern.len();
    let rest = json[start..].trim_start();
    let digits: String = rest.chars().take_while(|c| c.is_ascii_digit()).collect();
    if digits.is_empty() {
        return None;
    }
    digits.parse().ok()
}

fn extract_json_string_array(json: &str, key: &str) -> Vec<String> {
    let pattern = format!("\"{key}\":[");
    let Some(pos) = json.find(&pattern) else {
        return Vec::new();
    };
    let rest = &json[pos + pattern.len()..];
    let Some(end) = rest.find(']') else {
        return Vec::new();
    };
    let inner = &rest[..end];
    let mut items = Vec::new();
    let mut chars = inner.chars();
    while let Some(ch) = chars.next() {
        if ch == '"' {
            let mut val = String::new();
            while let Some(c) = chars.next() {
                if c == '"' {
                    break;
                }
                if c == '\\' {
                    if let Some(esc) = chars.next() {
                        val.push(esc);
                    }
                } else {
                    val.push(c);
                }
            }
            if !val.is_empty() {
                items.push(val);
            }
        }
    }
    items
}

/// Parses a `DM_DISCOVER_RESP_V2 {...}` payload from a validated private LAN peer.
#[must_use]
pub fn parse_discovery_response(
    payload: &str,
    source_ip: &str,
    allow_loopback: bool,
) -> Option<DiscoveredLanHost> {
    if !payload.starts_with(K_LAN_DISCOVERY_RESPONSE_PREFIX) {
        return None;
    }
    let mut validated = ValidatedLanAddress::default();
    if validate_lan_address(source_ip, allow_loopback, Some(&mut validated)) != LanPolicyError::Ok {
        return None;
    }
    let json = &payload[K_LAN_DISCOVERY_RESPONSE_PREFIX.len()..];
    let version = extract_json_u32(json, "v")?;
    if version != 2 {
        return None;
    }
    let port_u32 = extract_json_u32(json, "port").unwrap_or(u32::from(K_DEFAULT_LAN_CONTROL_PORT));
    let tcp_port = u16::try_from(port_u32).ok().filter(|&p| p > 0)?;
    let host_name = extract_json_string(json, "name").unwrap_or_default();
    let os_tag = extract_json_string(json, "os").unwrap_or_default();
    let fingerprint = extract_json_string(json, "fp").unwrap_or_default();
    let advertised_usb_ips = {
        let mut raw = extract_json_string_array(json, "usbIps");
        if raw.is_empty() {
            raw = extract_json_string_array(json, "usb_ips");
        }
        let mut filtered = Vec::new();
        for item in raw {
            let mut v = ValidatedLanAddress::default();
            if validate_lan_address(&item, allow_loopback, Some(&mut v)) == LanPolicyError::Ok
                && !filtered.contains(&v.address)
            {
                filtered.push(v.address);
            }
        }
        filtered
    };
    let ip = validated.address;
    let is_usb_ip = is_usb_lan_ipv4(&ip) || advertised_usb_ips.contains(&ip);
    let last_seen_ms = std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .map_or(0, |d| d.as_millis() as i64);

    Some(DiscoveredLanHost {
        ip,
        tcp_port,
        host_name,
        os_tag,
        fingerprint,
        last_seen_ms,
        is_usb_ip,
        advertised_usb_ips,
    })
}

/// Deduplicates and merges a newly discovered host candidate, preferring USB IP
/// or matching fingerprint/endpoint.
pub fn merge_discovered_host(hosts: &mut Vec<DiscoveredLanHost>, candidate: DiscoveredLanHost) {
    if let Some(existing) = hosts.iter_mut().find(|h| {
        (!candidate.fingerprint.is_empty() && h.fingerprint == candidate.fingerprint)
            || (h.ip == candidate.ip && h.tcp_port == candidate.tcp_port)
    }) {
        if candidate.is_usb_ip && !existing.is_usb_ip {
            *existing = candidate;
        } else {
            if !candidate.host_name.is_empty() {
                existing.host_name = candidate.host_name;
            }
            if !candidate.os_tag.is_empty() {
                existing.os_tag = candidate.os_tag;
            }
            if !candidate.advertised_usb_ips.is_empty() {
                existing.advertised_usb_ips = candidate.advertised_usb_ips;
            }
            existing.last_seen_ms = candidate.last_seen_ms;
        }
        return;
    }
    hosts.push(candidate);
}

/// UDP 19822 LAN discovery responder (`DM_DISCOVER_REQ_V2` -> `DM_DISCOVER_RESP_V2 {...}`).
pub struct LanDiscoveryResponder {
    udp: Option<UdpSocket>,
    host_name: String,
    fingerprint: String,
    os_tag: String,
    tcp_port: u16,
    allow_loopback: bool,
    usb_ips: Vec<String>,
}

impl Default for LanDiscoveryResponder {
    fn default() -> Self {
        Self::new()
    }
}

impl LanDiscoveryResponder {
    #[must_use]
    pub fn new() -> Self {
        Self {
            udp: None,
            host_name: String::new(),
            fingerprint: String::new(),
            os_tag: String::new(),
            tcp_port: K_DEFAULT_LAN_CONTROL_PORT,
            allow_loopback: false,
            usb_ips: Vec::new(),
        }
    }

    #[allow(clippy::too_many_arguments)]
    pub fn start(
        &mut self,
        udp_port: u16,
        host_name: String,
        fingerprint: String,
        os_tag: String,
        tcp_port: u16,
        allow_loopback: bool,
        bind_ip: &str,
    ) -> Result<(), String> {
        let ip: IpAddr = if bind_ip.trim().is_empty() {
            IpAddr::V4(Ipv4Addr::UNSPECIFIED)
        } else {
            bind_ip
                .trim()
                .parse()
                .map_err(|_| format!("invalid bind IP: {bind_ip}"))?
        };
        let sock = UdpSocket::bind_with_options(
            SocketAddr::new(ip, udp_port),
            false,
            allow_loopback,
            false,
        )
        .map_err(|e| format!("failed to bind discovery UDP socket: {e}"))?;
        self.udp = Some(sock);
        self.host_name = host_name;
        self.fingerprint = fingerprint;
        self.os_tag = os_tag;
        self.tcp_port = if tcp_port == 0 {
            K_DEFAULT_LAN_CONTROL_PORT
        } else {
            tcp_port
        };
        self.allow_loopback = allow_loopback;
        Ok(())
    }

    pub fn stop(&mut self) {
        self.udp = None;
    }

    pub fn update_advertisement(&mut self, host_name: String, fingerprint: String, tcp_port: u16) {
        self.host_name = host_name;
        self.fingerprint = fingerprint;
        if tcp_port > 0 {
            self.tcp_port = tcp_port;
        }
    }

    pub fn set_usb_ips(&mut self, usb_ips: Vec<String>) {
        self.usb_ips.clear();
        for ip in usb_ips {
            let trimmed = ip.trim();
            if validate_lan_address(trimmed, false, None) == LanPolicyError::Ok
                && !self.usb_ips.iter().any(|existing| existing == trimmed)
            {
                self.usb_ips.push(trimmed.to_string());
            }
        }
    }

    #[must_use]
    pub fn is_running(&self) -> bool {
        self.udp.is_some()
    }

    #[must_use]
    pub fn local_port(&self) -> u16 {
        self.udp
            .as_ref()
            .and_then(|s| s.local_addr().ok())
            .map_or(0, |a| a.port())
    }

    #[must_use]
    pub fn build_response_payload(&self) -> String {
        let mut out = format!(
            "{}{{\"v\":2,\"os\":\"{}\",\"name\":\"{}\",\"fp\":\"{}\",\"port\":{}",
            K_LAN_DISCOVERY_RESPONSE_PREFIX,
            json_escape(&self.os_tag),
            json_escape(&self.host_name),
            json_escape(&self.fingerprint),
            self.tcp_port
        );
        if !self.usb_ips.is_empty() {
            out.push_str(",\"usbIps\":[");
            for (idx, ip) in self.usb_ips.iter().enumerate() {
                if idx > 0 {
                    out.push(',');
                }
                out.push('"');
                out.push_str(&json_escape(ip));
                out.push('"');
            }
            out.push(']');
        }
        out.push('}');
        out
    }

    /// Processes all pending discovery requests without blocking.
    /// Returns the number of unicast responses sent.
    pub fn pump(&mut self) -> usize {
        let payload = self.build_response_payload();
        let Some(sock) = self.udp.as_ref() else {
            return 0;
        };
        let mut buf = [0u8; 512];
        let mut responded = 0usize;
        for _ in 0..64 {
            let Ok(Some((len, peer_addr))) = sock.recv_from(&mut buf) else {
                break;
            };
            let Ok(text) = std::str::from_utf8(&buf[..len]) else {
                continue;
            };
            if !text.starts_with(K_LAN_DISCOVERY_REQUEST_PREFIX) {
                continue;
            }
            let peer_ip = peer_addr.ip().to_string();
            if validate_lan_address(&peer_ip, self.allow_loopback, None) != LanPolicyError::Ok {
                continue;
            }
            if sock.send_to(payload.as_bytes(), peer_addr).is_ok() {
                responded += 1;
            }
        }
        responded
    }
}

/// Default discovery UDP port helper.
#[must_use]
pub const fn default_discovery_udp_port() -> u16 {
    K_DEFAULT_LAN_DISCOVERY_UDP_PORT
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn udp_bind_packet_roundtrip_and_tamper_rejection() {
        let key = [0x5Au8; AEAD_KEY_SIZE];
        let pkt = build_udp_bind_packet(&key, 0x1234_5678);
        assert_eq!(&pkt[0..4], b"DMBD");
        assert!(verify_udp_bind_packet(&key, 0x1234_5678, &pkt));
        assert!(!verify_udp_bind_packet(&key, 0x1234_5679, &pkt));
        let mut tampered = pkt;
        tampered[23] ^= 1;
        assert!(!verify_udp_bind_packet(&key, 0x1234_5678, &tampered));
        assert!(!verify_udp_bind_packet(&key, 0x1234_5678, &pkt[..23]));
    }

    #[test]
    fn discovery_response_encode_parse_and_merge() {
        let mut responder = LanDiscoveryResponder::new();
        responder.os_tag = "macos".to_string();
        responder.host_name = "Mac mini".to_string();
        responder.fingerprint = "AA:BB:CC:DD".to_string();
        responder.tcp_port = 19820;
        responder.set_usb_ips(vec!["172.31.198.1".to_string()]);

        let payload = responder.build_response_payload();
        let host = parse_discovery_response(&payload, "192.168.1.10", false).unwrap();
        assert_eq!(host.ip, "192.168.1.10");
        assert_eq!(host.tcp_port, 19820);
        assert_eq!(host.host_name, "Mac mini");
        assert_eq!(host.os_tag, "macos");
        assert_eq!(host.fingerprint, "AA:BB:CC:DD");
        assert!(!host.is_usb_ip);
        assert_eq!(host.advertised_usb_ips, vec!["172.31.198.1"]);

        // Public IP must be rejected.
        assert!(parse_discovery_response(&payload, "8.8.8.8", false).is_none());

        // USB IP overrides Wi-Fi IP for same fingerprint.
        let usb_host = parse_discovery_response(&payload, "172.31.198.1", false).unwrap();
        assert!(usb_host.is_usb_ip);
        let mut hosts = vec![host];
        merge_discovered_host(&mut hosts, usb_host);
        assert_eq!(hosts.len(), 1);
        assert!(hosts[0].is_usb_ip);
        assert_eq!(hosts[0].ip, "172.31.198.1");
    }

    #[test]
    fn subnet_broadcast_and_cgnat_params() {
        assert_eq!(
            compute_subnet_broadcast_ipv4("192.168.1.42", "255.255.255.0").as_deref(),
            Some("192.168.1.255")
        );
        assert_eq!(
            compute_subnet_broadcast_ipv4("10.0.1.5", "").as_deref(),
            Some("10.0.1.255")
        );
        assert!(compute_subnet_broadcast_ipv4("10.0.1.5", "255.255.255.255").is_none());

        let default_shard = K_DEFAULT_LAN_SHARD_PAYLOAD as u16;
        let lan = resolve_lan_connect_params("192.168.1.10", 3000, default_shard);
        assert_eq!(lan.connect_timeout_ms, 3000);
        assert_eq!(lan.max_shard_payload, default_shard);

        let ts = resolve_lan_connect_params("100.64.1.2", 3000, default_shard);
        assert_eq!(ts.connect_timeout_ms, K_TAILSCALE_CONNECT_TIMEOUT_MS);
        assert_eq!(ts.max_shard_payload, K_TAILSCALE_SHARD_PAYLOAD);

        assert_eq!(lan_video_config_retry_delay_us(1), 250_000);
        assert_eq!(lan_video_config_retry_delay_us(2), 500_000);
        assert_eq!(lan_video_config_retry_delay_us(3), 1_000_000);
        assert_eq!(lan_video_config_retry_delay_us(6), 1_000_000);
    }
}
