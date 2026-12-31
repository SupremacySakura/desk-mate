//! Pure-Rust `LanClientService`, `LanClientSession`, `LanClientTrustStore`,
//! `LanDiscoveryClient`, and host probing / pairing URI helpers.
//!
//! Full behavioral and wire-compatible port of
//! `apps/common/include/deskmate/platform/lan_client_service.hpp` and
//! `apps/common/src/lan_client_service.cpp`.

use std::collections::{BTreeSet, VecDeque};
use std::net::{IpAddr, Ipv4Addr, Ipv6Addr, Shutdown, SocketAddr, TcpStream};
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::{Arc, Mutex};
use std::thread::{self, JoinHandle};
use std::time::{Duration, Instant};

use deskmate_protocol::device_session::DeviceSession;
use deskmate_protocol::io::{ByteIo, IoStatus, MonotonicClock, SteadyClock};
use deskmate_protocol::lan_crypto::{compute_device_fingerprint, secure_zero, AEAD_KEY_SIZE};
use deskmate_protocol::lan_policy::{
    parse_pairing_uri, validate_lan_address, LanPairingEndpoint, LanPolicyError,
    ValidatedLanAddress, K_DEFAULT_LAN_CONTROL_PORT, K_DEFAULT_LAN_DISCOVERY_UDP_PORT,
};
use deskmate_protocol::lan_transport::{
    EncryptedByteIo, LanHandshake, LanHandshakeConfig, LanHandshakeError, LanHandshakeMode,
    LanHandshakeRole, LanHandshakeState, LanPeerIdentity, K_DEFAULT_PIN_PBKDF2_ITERATIONS,
};
use deskmate_protocol::lan_video::{
    is_lan_udp_audio_datagram, LanReassembleStatus, LanReassembledFrame, LanUdpAudioReceiver,
    LanVideoReassembler, K_DEFAULT_LAN_REORDER_GRACE_US, K_DEFAULT_LAN_SHARD_PAYLOAD,
};
use deskmate_protocol::protocol::{
    ClientPlatform, LanFecMode, LanTransportFeedbackMessage, LanVideoConfigMessage,
    K_LAN_MAX_SHARD_PAYLOAD, K_LAN_MIN_SHARD_PAYLOAD, K_LAN_VIDEO_CONFIG_ENCODING_VERSION,
    K_LAN_VIDEO_CONFIG_FLAG_ACK, K_LAN_VIDEO_CONFIG_FLAG_FALLBACK_TCP,
    K_LAN_VIDEO_CONFIG_FLAG_MULTI_BLOCK_UDP, K_LAN_VIDEO_CONFIG_FLAG_UDP_AUDIO,
};
use deskmate_protocol::session::{
    DeviceBoundary, ReceivedAudioFrame, SessionCommandStatus, SessionState,
};

pub use crate::lan_discovery::{
    build_udp_bind_packet, compute_subnet_broadcast_ipv4, lan_video_config_retry_delay_us,
    merge_discovered_host, parse_discovery_response, resolve_lan_connect_params, DiscoveredLanHost,
    ResolvedLanConnectParams, K_DEFAULT_LAN_CONNECT_TIMEOUT_MS, K_LAN_DISCOVERY_REQUEST_PREFIX,
    K_LAN_DISCOVERY_RESPONSE_PREFIX, K_LAN_VIDEO_CONFIG_RETRY_BASE_DELAY_US,
    K_LAN_VIDEO_CONFIG_RETRY_MAX_DELAY_US, K_TAILSCALE_CONNECT_TIMEOUT_MS,
    K_TAILSCALE_SHARD_PAYLOAD,
};
use crate::lan_service::{LanIdentityStore, TrustedLanDevice};
use crate::lan_socket::{
    enumerate_active_usb_arp_peers, enumerate_local_lan_ipv4, fill_os_random,
    format_tcp_connect_error, is_peer_on_usb_network, wait_readable, LocalIpv4Interface,
    RawSocketHandle, TcpByteIo, UdpSocket, INVALID_RAW_SOCKET,
};

pub const K_LAN_FEEDBACK_INTERVAL_US: u64 = 250_000;
pub const K_LAN_UDP_BIND_RETRY_DELAY_US: u64 = 300_000;
pub const K_LAN_UDP_BIND_MAX_RETRIES: u8 = 3;
pub const K_LAN_UDP_STALL_FEEDBACK_DELAY_US: u64 = 600_000;
pub const K_LAN_UDP_STALL_BIND_PROBE_INTERVAL_US: u64 = 600_000;
pub const K_LAN_UDP_RENEGOTIATE_MAX_ATTEMPTS: u8 = 2;
pub const K_LAN_UDP_RENEGOTIATE_BASE_DELAY_US: u64 = 600_000;
pub const K_LAN_VIDEO_CONFIG_MAX_RETRIES: u8 = 6;

const K_MAX_QUEUED_UDP_AUDIO_FRAMES: usize = 32;
const K_MAX_ASYNC_READY_FRAMES: usize = 32;

fn push_async_ready_frames(
    queue: &mut VecDeque<LanReassembledFrame>,
    frames: impl IntoIterator<Item = LanReassembledFrame>,
    async_idr_needed: &AtomicBool,
) -> bool {
    let mut dropped = false;
    for frame in frames {
        while queue.len() >= K_MAX_ASYNC_READY_FRAMES {
            let _ = queue.pop_front();
            dropped = true;
        }
        queue.push_back(frame);
    }
    if dropped {
        async_idr_needed.store(true, Ordering::Release);
    }
    dropped
}

/// Parsed `deskmate://pair?...` URI.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct LanPairingUri {
    pub ip: String,
    pub port: u16,
    pub fingerprint_hex: String,
    pub token: [u8; 16],
    pub name: String,
}

impl From<LanPairingEndpoint> for LanPairingUri {
    fn from(ep: LanPairingEndpoint) -> Self {
        Self {
            ip: ep.ip,
            port: ep.port,
            fingerprint_hex: ep.fingerprint_hex,
            token: ep.token,
            name: ep.name,
        }
    }
}

/// Parses and validates a `deskmate://pair?...` URI enforcing LAN address policy.
pub fn parse_lan_pairing_uri(uri: &str, allow_loopback: bool) -> Result<LanPairingUri, String> {
    let mut endpoint = LanPairingEndpoint::default();
    let err = parse_pairing_uri(uri, &mut endpoint, allow_loopback);
    if err != LanPolicyError::Ok {
        return Err(format!("invalid pairing URI: {err:?}"));
    }
    Ok(endpoint.into())
}

/// Reachability probe result for a LAN host TCP control port.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct ProbedLanHost {
    pub ip: String,
    pub tcp_port: u16,
    pub rtt_ms: u32,
    pub is_usb_ip: bool,
}

/// Probes TCP reachability of a validated private LAN host endpoint.
pub fn probe_lan_host(
    host_ip: &str,
    tcp_port: u16,
    timeout_ms: i32,
    allow_loopback: bool,
) -> Result<ProbedLanHost, String> {
    let err = validate_lan_address(host_ip, allow_loopback, None);
    if err != LanPolicyError::Ok {
        return Err(format!("address rejected by LAN policy: {err:?}"));
    }
    if tcp_port == 0 {
        return Err("invalid_port".to_string());
    }
    let ip: IpAddr = host_ip
        .trim()
        .parse()
        .map_err(|_| "invalid_address".to_string())?;
    let addr = SocketAddr::new(ip, tcp_port);
    let params = resolve_lan_connect_params(host_ip, timeout_ms, 0);
    let start = Instant::now();
    let mut tcp = TcpByteIo::connect_interruptible(
        addr,
        allow_loopback,
        Duration::from_millis(params.connect_timeout_ms.max(1) as u64),
        None,
        None,
    )
    .map_err(|e| format_tcp_connect_error(&e))?;
    let rtt_ms = start.elapsed().as_millis() as u32;
    tcp.cancel();
    let is_usb_ip = is_peer_on_usb_network(host_ip, &enumerate_local_lan_ipv4());
    Ok(ProbedLanHost {
        ip: host_ip.trim().to_string(),
        tcp_port,
        rtt_ms,
        is_usb_ip,
    })
}

/// Convenience free function for UDP LAN host discovery across default port 19822.
#[must_use]
pub fn discover_lan_hosts(
    timeout_ms: u32,
    extra_broadcast_ips: &[String],
    allow_loopback: bool,
) -> Vec<DiscoveredLanHost> {
    LanDiscoveryClient::new().discover_with_extra_targets(
        timeout_ms,
        K_DEFAULT_LAN_DISCOVERY_UDP_PORT,
        allow_loopback,
        None,
        extra_broadcast_ips,
        &[],
    )
}

/// Convenience free function targeting an explicit discovery UDP port.
#[must_use]
pub fn discover_lan_hosts_on_port(
    timeout_ms: u32,
    discovery_udp_port: u16,
    allow_loopback: bool,
    explicit_target_ip: Option<&str>,
    extra_broadcast_ips: &[String],
) -> Vec<DiscoveredLanHost> {
    LanDiscoveryClient::new().discover_with_extra_targets(
        timeout_ms,
        discovery_udp_port,
        allow_loopback,
        explicit_target_ip,
        extra_broadcast_ips,
        &[],
    )
}

/// Active UDP 19822 LAN discovery client.
#[derive(Debug, Default)]
pub struct LanDiscoveryClient;

impl LanDiscoveryClient {
    #[must_use]
    pub const fn new() -> Self {
        Self
    }

    #[must_use]
    pub fn discover(
        &self,
        timeout_ms: u32,
        discovery_udp_port: u16,
        allow_loopback: bool,
        explicit_target_ip: Option<&str>,
        extra_local_ifaces: &[LocalIpv4Interface],
    ) -> Vec<DiscoveredLanHost> {
        self.discover_with_extra_targets(
            timeout_ms,
            discovery_udp_port,
            allow_loopback,
            explicit_target_ip,
            &[],
            extra_local_ifaces,
        )
    }

    #[must_use]
    pub fn discover_with_extra_targets(
        &self,
        timeout_ms: u32,
        discovery_udp_port: u16,
        allow_loopback: bool,
        explicit_target_ip: Option<&str>,
        extra_broadcast_ips: &[String],
        extra_local_ifaces: &[LocalIpv4Interface],
    ) -> Vec<DiscoveredLanHost> {
        if discovery_udp_port == 0 {
            return Vec::new();
        }
        let Ok(udp) = UdpSocket::bind_with_options(
            SocketAddr::new(IpAddr::V4(Ipv4Addr::UNSPECIFIED), 0),
            true,
            allow_loopback,
            false,
        ) else {
            return Vec::new();
        };

        let mut local_ifaces = enumerate_local_lan_ipv4();
        for extra in extra_local_ifaces {
            if !local_ifaces.iter().any(|i| i.ip == extra.ip)
                && validate_lan_address(&extra.ip.to_string(), false, None) == LanPolicyError::Ok
            {
                local_ifaces.push(extra.clone());
            }
        }

        let mut iface_sockets: Vec<(UdpSocket, LocalIpv4Interface)> = Vec::new();
        for iface in &local_ifaces {
            if let Ok(sock) = UdpSocket::bind_with_options(
                SocketAddr::new(IpAddr::V4(iface.ip), 0),
                true,
                allow_loopback,
                false,
            ) {
                iface_sockets.push((sock, iface.clone()));
            }
        }

        let usb_arp_peers = enumerate_active_usb_arp_peers(&local_ifaces);
        let mut known_usb_ips: BTreeSet<String> = usb_arp_peers.iter().cloned().collect();
        let mut probed_usb_ips: BTreeSet<String> = BTreeSet::new();
        let req_bytes = K_LAN_DISCOVERY_REQUEST_PREFIX.as_bytes();

        let send_probes = |iface_sockets: &[(UdpSocket, LocalIpv4Interface)]| {
            let _ = udp.send_limited_broadcast(req_bytes, discovery_udp_port);
            for (sock, iface) in iface_sockets {
                let _ = sock.send_limited_broadcast(req_bytes, discovery_udp_port);
                if let Some(bcast) = iface.broadcast {
                    let _ = sock.send_to(
                        req_bytes,
                        SocketAddr::new(IpAddr::V4(bcast), discovery_udp_port),
                    );
                } else {
                    let mask = iface.netmask.map(|m| m.to_string()).unwrap_or_default();
                    if let Some(bcast_str) =
                        compute_subnet_broadcast_ipv4(&iface.ip.to_string(), &mask)
                    {
                        if let Ok(bcast_ip) = bcast_str.parse::<Ipv4Addr>() {
                            let _ = sock.send_to(
                                req_bytes,
                                SocketAddr::new(IpAddr::V4(bcast_ip), discovery_udp_port),
                            );
                        }
                    }
                }
            }
            for target_str in extra_broadcast_ips {
                let trimmed = target_str.trim();
                if let Ok(ip) = trimmed.parse::<Ipv4Addr>() {
                    if ip == Ipv4Addr::BROADCAST {
                        let _ = udp.send_limited_broadcast(req_bytes, discovery_udp_port);
                    } else if validate_lan_address(trimmed, allow_loopback, None)
                        == LanPolicyError::Ok
                    {
                        let _ = udp.send_to(
                            req_bytes,
                            SocketAddr::new(IpAddr::V4(ip), discovery_udp_port),
                        );
                    }
                }
            }
            for arp_ip in &usb_arp_peers {
                if let Ok(ip) = arp_ip.parse::<IpAddr>() {
                    let _ = udp.send_to(req_bytes, SocketAddr::new(ip, discovery_udp_port));
                }
            }
            if let Some(target) = explicit_target_ip {
                let trimmed = target.trim();
                if !trimmed.is_empty()
                    && validate_lan_address(trimmed, allow_loopback, None) == LanPolicyError::Ok
                {
                    if let Ok(ip) = trimmed.parse::<IpAddr>() {
                        let _ = udp.send_to(req_bytes, SocketAddr::new(ip, discovery_udp_port));
                    }
                }
            }
        };

        send_probes(&iface_sockets);

        let effective_timeout_ms = timeout_ms.max(50);
        let start = Instant::now();
        let mut deadline = start + Duration::from_millis(u64::from(effective_timeout_ms));
        let second_probe_at =
            start + Duration::from_millis(u64::from(effective_timeout_ms.min(200)));
        let mut sent_second_probe = false;
        let mut extended_for_usb_probe = false;
        let mut results: Vec<DiscoveredLanHost> = Vec::new();
        let mut buf = [0u8; 2048];

        let mut drain = |sock: &UdpSocket, deadline: &mut Instant| -> bool {
            let mut got_any = false;
            for _ in 0..32 {
                let Ok(Some((len, peer_addr))) = sock.recv_from(&mut buf) else {
                    break;
                };
                got_any = true;
                let Ok(text) = std::str::from_utf8(&buf[..len]) else {
                    continue;
                };
                let peer_ip = peer_addr.ip().to_string();
                let Some(mut parsed) = parse_discovery_response(text, &peer_ip, allow_loopback)
                else {
                    continue;
                };
                for usb_ip in &parsed.advertised_usb_ips {
                    known_usb_ips.insert(usb_ip.clone());
                    if probed_usb_ips.insert(usb_ip.clone()) && usb_ip != &peer_ip {
                        if let Ok(ip) = usb_ip.parse::<IpAddr>() {
                            let _ = udp.send_to(req_bytes, SocketAddr::new(ip, discovery_udp_port));
                            for (isock, iface) in &iface_sockets {
                                if let IpAddr::V4(v4) = ip {
                                    let mask = iface
                                        .netmask
                                        .map(u32::from)
                                        .filter(|&m| m != 0)
                                        .unwrap_or(0xFFFF_FF00);
                                    if (u32::from(v4) & mask) == (u32::from(iface.ip) & mask) {
                                        let _ = isock.send_to(
                                            req_bytes,
                                            SocketAddr::new(ip, discovery_udp_port),
                                        );
                                    }
                                }
                            }
                        }
                        if !extended_for_usb_probe {
                            let min_deadline = Instant::now() + Duration::from_millis(150);
                            if *deadline < min_deadline {
                                *deadline = min_deadline;
                                extended_for_usb_probe = true;
                            }
                        }
                    }
                }
                parsed.is_usb_ip = parsed.is_usb_ip
                    || is_peer_on_usb_network(&peer_ip, &local_ifaces)
                    || known_usb_ips.contains(&peer_ip);
                merge_discovered_host(&mut results, parsed);
            }
            got_any
        };

        loop {
            let now = Instant::now();
            if !sent_second_probe && now >= second_probe_at {
                send_probes(&iface_sockets);
                sent_second_probe = true;
            }
            let mut got_any = drain(&udp, &mut deadline);
            for (isock, _) in &iface_sockets {
                if drain(isock, &mut deadline) {
                    got_any = true;
                }
            }
            if Instant::now() >= deadline {
                break;
            }
            if !got_any {
                thread::sleep(Duration::from_millis(5));
            }
        }

        for host in &mut results {
            if !host.is_usb_ip && known_usb_ips.contains(&host.ip) {
                host.is_usb_ip = true;
            }
        }

        results.sort_by(|a, b| {
            b.is_usb_ip
                .cmp(&a.is_usb_ip)
                .then_with(|| a.host_name.cmp(&b.host_name))
                .then_with(|| a.ip.cmp(&b.ip))
        });
        results
    }
}

/// Client-side Ed25519 identity and trusted-host store wrapping [`LanIdentityStore`].
#[derive(Default)]
pub struct LanClientTrustStore {
    inner: LanIdentityStore,
}

impl LanClientTrustStore {
    #[must_use]
    pub fn new() -> Self {
        Self {
            inner: LanIdentityStore::new(),
        }
    }

    pub fn load(&mut self, path: &str) -> Result<(), String> {
        self.inner.load(path)
    }

    pub fn load_or_create(&mut self, path: &str) -> Result<(), String> {
        self.inner.load_or_create(path)
    }

    pub fn load_or_create_with_seed(
        &mut self,
        path: &str,
        fallback_seed: [u8; 32],
    ) -> Result<(), String> {
        self.inner.load_or_create_with_seed(path, fallback_seed)
    }

    pub fn save(&self) -> Result<(), String> {
        self.inner.save()
    }

    #[must_use]
    pub fn is_loaded(&self) -> bool {
        self.inner.is_loaded()
    }

    #[must_use]
    pub fn client_fingerprint(&self) -> &str {
        self.inner.host_fingerprint()
    }

    #[must_use]
    pub fn trusted_hosts(&self) -> &[TrustedLanDevice] {
        self.inner.trusted_devices()
    }

    pub fn remember_host(
        &mut self,
        peer: &LanPeerIdentity,
        last_seen_epoch_s: i64,
    ) -> Result<(), String> {
        self.inner.trust_device(peer, last_seen_epoch_s)
    }

    pub fn forget_host(&mut self, fingerprint: &str) -> Result<bool, String> {
        self.inner.revoke_device(fingerprint)
    }

    pub fn clear(&mut self) -> Result<(), String> {
        self.inner.clear_trusted_devices()
    }

    #[must_use]
    pub fn find_by_fingerprint(&self, fingerprint: &str) -> Option<&TrustedLanDevice> {
        let lower = fingerprint.to_ascii_lowercase();
        self.inner
            .trusted_devices()
            .iter()
            .find(|d| d.fingerprint.to_ascii_lowercase() == lower)
    }

    #[must_use]
    pub fn is_trusted(&self, ed25519_pub: &[u8; 32]) -> bool {
        self.inner.is_trusted(ed25519_pub)
    }

    #[must_use]
    pub fn inner(&self) -> &LanIdentityStore {
        &self.inner
    }

    pub fn inner_mut(&mut self) -> &mut LanIdentityStore {
        &mut self.inner
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
#[repr(u8)]
pub enum LanClientError {
    #[default]
    None = 0,
    InvalidAddress = 1,
    PublicAddressForbidden = 2,
    InvalidPort = 3,
    InvalidPairingUri = 4,
    ConnectFailed = 5,
    HandshakeTimeout = 6,
    HandshakeFailed = 7,
    PairingRequired = 8,
    FingerprintMismatch = 9,
    PinLockedOut = 10,
    IdentityStoreError = 11,
    IoError = 12,
    Cancelled = 13,
}

#[must_use]
pub const fn lan_client_error_name(error: LanClientError) -> &'static str {
    match error {
        LanClientError::None => "none",
        LanClientError::InvalidAddress => "invalid_address",
        LanClientError::PublicAddressForbidden => "public_address_forbidden",
        LanClientError::InvalidPort => "invalid_port",
        LanClientError::InvalidPairingUri => "invalid_pairing_uri",
        LanClientError::ConnectFailed => "connect_failed",
        LanClientError::HandshakeTimeout => "handshake_timeout",
        LanClientError::HandshakeFailed => "handshake_failed",
        LanClientError::PairingRequired => "pairing_required",
        LanClientError::FingerprintMismatch => "fingerprint_mismatch",
        LanClientError::PinLockedOut => "pin_locked_out",
        LanClientError::IdentityStoreError => "identity_store_error",
        LanClientError::IoError => "io_error",
        LanClientError::Cancelled => "cancelled",
    }
}

fn map_policy_error(err: LanPolicyError) -> LanClientError {
    match err {
        LanPolicyError::InvalidAddress => LanClientError::InvalidAddress,
        LanPolicyError::PublicAddressForbidden => LanClientError::PublicAddressForbidden,
        LanPolicyError::InvalidPort => LanClientError::InvalidPort,
        LanPolicyError::InvalidPairingUri => LanClientError::InvalidPairingUri,
        LanPolicyError::Ok => LanClientError::None,
    }
}

#[derive(Debug, Clone)]
pub struct LanConnectRequest {
    pub host_ip: String,
    pub tcp_port: u16,
    pub pin: String,
    pub qr_uri: String,
    pub expected_fingerprint: String,
    pub device_name: String,
    pub client_platform: ClientPlatform,
    pub fec_mode: LanFecMode,
    pub max_shard_payload: u16,
    pub allow_loopback: bool,
    pub connect_timeout_ms: i32,
    pub handshake_timeout_ms: i32,
    pub pbkdf2_iterations: u32,
}

impl Default for LanConnectRequest {
    fn default() -> Self {
        Self {
            host_ip: String::new(),
            tcp_port: K_DEFAULT_LAN_CONTROL_PORT,
            pin: String::new(),
            qr_uri: String::new(),
            expected_fingerprint: String::new(),
            device_name: String::new(),
            client_platform: ClientPlatform::Unknown,
            fec_mode: LanFecMode::Auto,
            max_shard_payload: K_DEFAULT_LAN_SHARD_PAYLOAD as u16,
            allow_loopback: false,
            connect_timeout_ms: K_DEFAULT_LAN_CONNECT_TIMEOUT_MS,
            handshake_timeout_ms: 10_000,
            pbkdf2_iterations: K_DEFAULT_PIN_PBKDF2_ITERATIONS,
        }
    }
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct LanClientStats {
    pub connected: bool,
    pub is_usb_ip: bool,
    pub udp_active: bool,
    pub fallback_tcp: bool,
    pub transport_label: String,
    pub host_ip: String,
    pub tcp_port: u16,
    pub host_udp_port: u16,
    pub local_udp_port: u16,
    pub host_name: String,
    pub host_fingerprint: String,
    pub rtt_us: u32,
    pub jitter_us: u32,
    pub loss_ppm: u32,
    pub udp_frames_completed: u64,
    pub fec_recovered_frames: u64,
    pub unrecoverable_frames: u64,
    pub tcp_fallback_frames: u64,
    pub udp_bytes_received: u64,
    pub udp_data_bytes_received: u64,
    pub udp_fec_bytes_received: u64,
    pub udp_datagrams_received: u64,
    pub udp_datagrams_accepted: u64,
    pub tcp_video_frames: u64,
    pub tcp_total_bytes_received: u64,
    pub tcp_total_bytes_sent: u64,
    pub rx_bitrate_kbps: u32,
    pub udp_renegotiate_attempts: u32,
    pub udp_renegotiate_successes: u32,
    pub udp_fallback_recoverable: bool,
    pub desired_video_stream_id: u32,
    pub acked_video_stream_id: u32,
    pub video_config_retries: u8,
    pub video_config_acked: bool,
    pub udp_audio_active: bool,
    pub udp_audio_received: u64,
    pub udp_audio_recovered: u64,
    pub udp_bind_send_errors: u64,
    pub trust_persist_failures: u64,
    pub last_trust_persist_error: String,
    pub last_error: LanClientError,
    pub last_error_detail: String,
}

impl Default for LanClientStats {
    fn default() -> Self {
        Self {
            connected: false,
            is_usb_ip: false,
            udp_active: false,
            fallback_tcp: false,
            transport_label: "LAN TCP".to_string(),
            host_ip: String::new(),
            tcp_port: 0,
            host_udp_port: 0,
            local_udp_port: 0,
            host_name: String::new(),
            host_fingerprint: String::new(),
            rtt_us: 0,
            jitter_us: 0,
            loss_ppm: 0,
            udp_frames_completed: 0,
            fec_recovered_frames: 0,
            unrecoverable_frames: 0,
            tcp_fallback_frames: 0,
            udp_bytes_received: 0,
            udp_data_bytes_received: 0,
            udp_fec_bytes_received: 0,
            udp_datagrams_received: 0,
            udp_datagrams_accepted: 0,
            tcp_video_frames: 0,
            tcp_total_bytes_received: 0,
            tcp_total_bytes_sent: 0,
            rx_bitrate_kbps: 0,
            udp_renegotiate_attempts: 0,
            udp_renegotiate_successes: 0,
            udp_fallback_recoverable: false,
            desired_video_stream_id: 0,
            acked_video_stream_id: 0,
            video_config_retries: 0,
            video_config_acked: false,
            udp_audio_active: false,
            udp_audio_received: 0,
            udp_audio_recovered: 0,
            udp_bind_send_errors: 0,
            trust_persist_failures: 0,
            last_trust_persist_error: String::new(),
            last_error: LanClientError::None,
            last_error_detail: String::new(),
        }
    }
}

#[derive(Debug, Clone, Default)]
pub struct LanMediaPumpOutput {
    pub udp_frames: Vec<LanReassembledFrame>,
    pub should_request_idr: bool,
    pub reference_loss_detected: bool,
    pub feedback_sent: bool,
}

type AudioCallback = Arc<dyn Fn(&ReceivedAudioFrame) + Send + Sync>;
type UdpFrameCallback = Arc<dyn Fn(LanReassembledFrame) + Send + Sync>;
type UdpWakeCallback = Arc<dyn Fn() + Send + Sync>;

struct MediaState {
    reassembler: Option<LanVideoReassembler>,
    audio_receiver: Option<LanUdpAudioReceiver>,
    async_ready_frames: VecDeque<LanReassembledFrame>,
    received_udp_audio: VecDeque<ReceivedAudioFrame>,
    udp_audio_callback: Option<AudioCallback>,
    win_rx_bytes: u64,
    received_any_udp: bool,
    last_udp_rx_us: u64,
    last_udp_frame_completed_us: u64,
    last_udp_stall_probe_us: u64,
    renegotiate_in_flight: bool,
    udp_renegotiate_successes: u32,
}

/// Cross-platform pure-Rust LAN client session.
pub struct LanClientSession {
    encrypted_io: Option<EncryptedByteIo<TcpByteIo>>,
    udp: Option<Arc<UdpSocket>>,
    udp_key: [u8; AEAD_KEY_SIZE],
    session_nonce: u32,
    peer: LanPeerIdentity,
    host_ip: String,
    tcp_port: u16,
    host_udp_port: u16,
    fec_mode: LanFecMode,
    max_shard_payload: u16,
    allow_loopback: bool,
    is_usb_ip: bool,

    connected: bool,
    udp_active: bool,
    fallback_tcp: bool,
    recoverable_udp_fallback: bool,
    pending_fallback_config_notify: bool,
    renegotiate_seen_tcp_frame: bool,
    udp_renegotiate_attempts: u8,
    /// `(video_stream_id, key_epoch)` for which the client initiated a
    /// recoverable TCP fallback after UDP bind timeout, so duplicate/delayed
    /// `FALLBACK_TCP` echo ACKs are recognized idempotently.
    self_fallback_origin: Option<(u32, u8)>,
    renegotiate_earliest_us: u64,
    last_tcp_video_seq: Option<u32>,
    legacy_udp_keyframe_for_request: Option<u32>,
    bind_retry_count: u8,
    video_stream_id: u32,
    key_epoch: u8,
    desired_config_stream_id: u32,
    desired_config_key_epoch: u8,
    acked_config_stream_id: u32,
    acked_config_key_epoch: u8,
    config_in_flight: bool,
    config_ack_received: bool,
    config_retries_sent: u8,
    last_config_sent_us: u64,
    last_bind_sent_us: u64,
    last_feedback_us: u64,

    clock: SteadyClock,
    interrupted: Arc<AtomicBool>,
    active_tcp_handle: Arc<Mutex<RawSocketHandle>>,
    active_udp_handle: Arc<Mutex<RawSocketHandle>>,
    active_tcp_shutdown: Arc<Mutex<Option<TcpStream>>>,
    active_udp: Arc<Mutex<Option<Arc<UdpSocket>>>>,
    tcp_rx_counter: Option<Arc<AtomicU64>>,
    tcp_tx_counter: Option<Arc<AtomicU64>>,
    media: Arc<Mutex<MediaState>>,
    stats: Arc<Mutex<LanClientStats>>,
    trust_persist_failures: u64,
    last_trust_persist_error: String,

    udp_rx_running: Arc<AtomicBool>,
    udp_rx_stop: Arc<AtomicBool>,
    udp_audio_active_flag: Arc<AtomicBool>,
    async_idr_needed: Arc<AtomicBool>,
    async_reference_loss_seen: Arc<AtomicBool>,
    local_recovery_gated: Arc<AtomicBool>,
    session_recovery_gated: Arc<AtomicBool>,
    target_frame_interval_us: Arc<AtomicU64>,
    udp_rx_thread: Option<JoinHandle<()>>,
}

impl Drop for LanClientSession {
    fn drop(&mut self) {
        self.disconnect();
        secure_zero(&mut self.udp_key);
    }
}

impl Default for LanClientSession {
    fn default() -> Self {
        Self::new()
    }
}

impl LanClientSession {
    #[must_use]
    pub fn new() -> Self {
        Self {
            encrypted_io: None,
            udp: None,
            udp_key: [0u8; AEAD_KEY_SIZE],
            session_nonce: 0,
            peer: LanPeerIdentity::default(),
            host_ip: String::new(),
            tcp_port: 0,
            host_udp_port: 0,
            fec_mode: LanFecMode::Auto,
            max_shard_payload: K_DEFAULT_LAN_SHARD_PAYLOAD as u16,
            allow_loopback: false,
            is_usb_ip: false,
            connected: false,
            udp_active: false,
            fallback_tcp: false,
            recoverable_udp_fallback: false,
            pending_fallback_config_notify: false,
            renegotiate_seen_tcp_frame: false,
            udp_renegotiate_attempts: 0,
            self_fallback_origin: None,
            renegotiate_earliest_us: 0,
            last_tcp_video_seq: None,
            legacy_udp_keyframe_for_request: None,
            bind_retry_count: 0,
            video_stream_id: 0,
            key_epoch: 0,
            desired_config_stream_id: 0,
            desired_config_key_epoch: 0,
            acked_config_stream_id: 0,
            acked_config_key_epoch: 0,
            config_in_flight: false,
            config_ack_received: false,
            config_retries_sent: 0,
            last_config_sent_us: 0,
            last_bind_sent_us: 0,
            last_feedback_us: 0,
            clock: SteadyClock::new(),
            interrupted: Arc::new(AtomicBool::new(false)),
            active_tcp_handle: Arc::new(Mutex::new(INVALID_RAW_SOCKET)),
            active_udp_handle: Arc::new(Mutex::new(INVALID_RAW_SOCKET)),
            active_tcp_shutdown: Arc::new(Mutex::new(None)),
            active_udp: Arc::new(Mutex::new(None)),
            tcp_rx_counter: None,
            tcp_tx_counter: None,
            media: Arc::new(Mutex::new(MediaState {
                reassembler: None,
                audio_receiver: None,
                async_ready_frames: VecDeque::new(),
                received_udp_audio: VecDeque::new(),
                udp_audio_callback: None,
                win_rx_bytes: 0,
                received_any_udp: false,
                last_udp_rx_us: 0,
                last_udp_frame_completed_us: 0,
                last_udp_stall_probe_us: 0,
                renegotiate_in_flight: false,
                udp_renegotiate_successes: 0,
            })),
            stats: Arc::new(Mutex::new(LanClientStats::default())),
            trust_persist_failures: 0,
            last_trust_persist_error: String::new(),
            udp_rx_running: Arc::new(AtomicBool::new(false)),
            udp_rx_stop: Arc::new(AtomicBool::new(false)),
            udp_audio_active_flag: Arc::new(AtomicBool::new(false)),
            async_idr_needed: Arc::new(AtomicBool::new(false)),
            async_reference_loss_seen: Arc::new(AtomicBool::new(false)),
            local_recovery_gated: Arc::new(AtomicBool::new(false)),
            session_recovery_gated: Arc::new(AtomicBool::new(false)),
            target_frame_interval_us: Arc::new(AtomicU64::new(16_667)),
            udp_rx_thread: None,
        }
    }

    fn set_error(&self, err: LanClientError, detail: impl Into<String>) {
        let mut s = self.stats.lock().unwrap_or_else(|e| e.into_inner());
        s.last_error = err;
        s.last_error_detail = detail.into();
    }

    fn persist_trusted_peer(
        &mut self,
        identity_store: &mut LanIdentityStore,
        peer: &LanPeerIdentity,
    ) {
        if let Err(err) = identity_store.trust_device(peer, 0) {
            let msg = format!(
                "failed to persist trusted device {}: {err}",
                peer.fingerprint
            );
            eprintln!("[deskmate-lan-client] {msg}");
            self.trust_persist_failures = self.trust_persist_failures.saturating_add(1);
            self.last_trust_persist_error = msg.clone();
            let mut s = self.stats.lock().unwrap_or_else(|e| e.into_inner());
            s.trust_persist_failures = self.trust_persist_failures;
            s.last_trust_persist_error = msg;
        }
    }

    /// Thread-safe non-destructive interrupt waking blocked socket I/O.
    pub fn interrupt(&self) {
        self.interrupted.store(true, Ordering::Release);
        if let Some(stream) = self
            .active_tcp_shutdown
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .as_ref()
        {
            let _ = stream.shutdown(Shutdown::Both);
        }
        if let Some(udp) = self
            .active_udp
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .as_ref()
        {
            udp.shutdown_for_interrupt();
        }
    }

    /// Returns a cloneable interrupt trigger handle for cross-thread cancellation.
    #[must_use]
    pub fn interrupt_flag(&self) -> Arc<AtomicBool> {
        Arc::clone(&self.interrupted)
    }

    /// Connects and performs mutual-auth X25519+Ed25519+PIN/QR/trusted handshake.
    pub fn connect(
        &mut self,
        identity_store: &mut LanIdentityStore,
        req: &LanConnectRequest,
        cancel_flag: Option<&AtomicBool>,
    ) -> LanClientError {
        self.disconnect();
        self.interrupted.store(false, Ordering::Release);
        let is_cancelled = || {
            self.interrupted.load(Ordering::Acquire)
                || cancel_flag.is_some_and(|f| f.load(Ordering::Acquire))
        };

        let target_ip: String;
        let target_port: u16;
        let mut expected_fp = req.expected_fingerprint.clone();
        let mode: LanHandshakeMode;
        let mut qr_token = [0u8; 16];

        if !req.qr_uri.is_empty() {
            let mut parsed = LanPairingEndpoint::default();
            let perr = parse_pairing_uri(&req.qr_uri, &mut parsed, req.allow_loopback);
            if perr != LanPolicyError::Ok {
                let err = map_policy_error(perr);
                self.set_error(err, format!("{perr:?}"));
                return err;
            }
            let mut validated = ValidatedLanAddress::default();
            let verr = validate_lan_address(&parsed.ip, req.allow_loopback, Some(&mut validated));
            if verr != LanPolicyError::Ok {
                let err = map_policy_error(verr);
                self.set_error(err, format!("{verr:?}"));
                return err;
            }
            target_ip = validated.address;
            target_port = parsed.port;
            expected_fp = parsed.fingerprint_hex;
            qr_token = parsed.token;
            mode = LanHandshakeMode::FirstPairQr;
        } else {
            let mut validated = ValidatedLanAddress::default();
            let addr_err =
                validate_lan_address(&req.host_ip, req.allow_loopback, Some(&mut validated));
            if addr_err != LanPolicyError::Ok {
                let err = map_policy_error(addr_err);
                self.set_error(err, format!("{addr_err:?}"));
                return err;
            }
            if req.tcp_port == 0 {
                self.set_error(LanClientError::InvalidPort, "invalid_port");
                return LanClientError::InvalidPort;
            }
            target_ip = validated.address;
            target_port = req.tcp_port;
            mode = if !req.pin.is_empty() {
                LanHandshakeMode::FirstPairPin
            } else {
                LanHandshakeMode::TrustedReconnect
            };
        }

        expected_fp.make_ascii_lowercase();

        if !identity_store.is_loaded() {
            self.set_error(
                LanClientError::IdentityStoreError,
                "identity_store_not_loaded",
            );
            return LanClientError::IdentityStoreError;
        }

        if mode == LanHandshakeMode::TrustedReconnect {
            let trusted = identity_store.trusted_devices();
            let has_match = if expected_fp.is_empty() {
                !trusted.is_empty()
            } else {
                trusted
                    .iter()
                    .any(|d| d.fingerprint.eq_ignore_ascii_case(&expected_fp))
            };
            if !has_match {
                self.set_error(LanClientError::PairingRequired, "host_not_trusted");
                return LanClientError::PairingRequired;
            }
        }

        if is_cancelled() {
            self.set_error(LanClientError::Cancelled, "cancelled");
            return LanClientError::Cancelled;
        }

        let params =
            resolve_lan_connect_params(&target_ip, req.connect_timeout_ms, req.max_shard_payload);
        let Ok(ip_addr) = target_ip.parse::<IpAddr>() else {
            self.set_error(LanClientError::InvalidAddress, "invalid_address");
            return LanClientError::InvalidAddress;
        };
        let peer_addr = SocketAddr::new(ip_addr, target_port);
        let mut tcp = match TcpByteIo::connect_interruptible(
            peer_addr,
            req.allow_loopback,
            Duration::from_millis(params.connect_timeout_ms.max(1) as u64),
            cancel_flag,
            Some(&self.interrupted),
        ) {
            Ok(sock) => sock,
            Err(e) => {
                if is_cancelled() || e.kind() == std::io::ErrorKind::Interrupted {
                    self.set_error(LanClientError::Cancelled, "cancelled");
                    return LanClientError::Cancelled;
                }
                self.set_error(LanClientError::ConnectFailed, format_tcp_connect_error(&e));
                return LanClientError::ConnectFailed;
            }
        };
        *self
            .active_tcp_handle
            .lock()
            .unwrap_or_else(|e| e.into_inner()) = tcp.raw_handle();
        *self
            .active_tcp_shutdown
            .lock()
            .unwrap_or_else(|e| e.into_inner()) = tcp.try_clone_stream().ok();

        let mut eph_priv = [0u8; 32];
        let mut rand_nonce = [0u8; 32];
        if fill_os_random(&mut eph_priv).is_err() || fill_os_random(&mut rand_nonce).is_err() {
            *self
                .active_tcp_shutdown
                .lock()
                .unwrap_or_else(|e| e.into_inner()) = None;
            *self
                .active_tcp_handle
                .lock()
                .unwrap_or_else(|e| e.into_inner()) = INVALID_RAW_SOCKET;
            tcp.cancel();
            self.set_error(LanClientError::IoError, "rng_failed");
            return LanClientError::IoError;
        }

        let mut hs_cfg = LanHandshakeConfig::default();
        hs_cfg.role = LanHandshakeRole::Device;
        hs_cfg.mode = mode;
        hs_cfg.ed25519_seed = identity_store.host_seed();
        hs_cfg.ed25519_public = identity_store.host_public_key();
        hs_cfg.ephemeral_x25519_private = eph_priv;
        hs_cfg.random_nonce = rand_nonce;
        hs_cfg.device_name = req.device_name.clone();
        hs_cfg.platform = req.client_platform;
        secure_zero(&mut eph_priv);

        match mode {
            LanHandshakeMode::FirstPairPin => {
                hs_cfg.pin = req.pin.clone();
                hs_cfg.pbkdf2_iterations = req.pbkdf2_iterations;
            }
            LanHandshakeMode::FirstPairQr => {
                hs_cfg.qr_token = qr_token;
            }
            LanHandshakeMode::TrustedReconnect => {
                let trusted_snapshot: Vec<[u8; 32]> = identity_store
                    .trusted_devices()
                    .iter()
                    .map(|d| d.ed25519_public)
                    .collect();
                let exp_fp = expected_fp.clone();
                hs_cfg.trust_verifier = Some(Box::new(move |peer_pub| {
                    if !trusted_snapshot.iter().any(|k| k == peer_pub) {
                        return false;
                    }
                    if !exp_fp.is_empty() && compute_device_fingerprint(peer_pub) != exp_fp {
                        return false;
                    }
                    true
                }));
            }
        }
        secure_zero(&mut qr_token);

        let mut hs = LanHandshake::new(hs_cfg);
        hs.start();
        let hs_timeout_ms = req.handshake_timeout_ms.clamp(500, 30_000) as u64;
        let deadline = Instant::now() + Duration::from_millis(hs_timeout_ms);

        while hs.state() != LanHandshakeState::Completed && hs.state() != LanHandshakeState::Failed
        {
            if is_cancelled() {
                *self
                    .active_tcp_shutdown
                    .lock()
                    .unwrap_or_else(|e| e.into_inner()) = None;
                *self
                    .active_tcp_handle
                    .lock()
                    .unwrap_or_else(|e| e.into_inner()) = INVALID_RAW_SOCKET;
                tcp.cancel();
                self.set_error(LanClientError::Cancelled, "cancelled");
                return LanClientError::Cancelled;
            }
            hs.pump(&mut tcp);
            if matches!(
                hs.state(),
                LanHandshakeState::Completed | LanHandshakeState::Failed
            ) {
                break;
            }
            if Instant::now() >= deadline {
                *self
                    .active_tcp_shutdown
                    .lock()
                    .unwrap_or_else(|e| e.into_inner()) = None;
                *self
                    .active_tcp_handle
                    .lock()
                    .unwrap_or_else(|e| e.into_inner()) = INVALID_RAW_SOCKET;
                tcp.cancel();
                self.set_error(LanClientError::HandshakeTimeout, "handshake_timeout");
                return LanClientError::HandshakeTimeout;
            }
            thread::sleep(Duration::from_millis(2));
        }

        if hs.state() != LanHandshakeState::Completed {
            let hs_err = hs.error();
            *self
                .active_tcp_shutdown
                .lock()
                .unwrap_or_else(|e| e.into_inner()) = None;
            *self
                .active_tcp_handle
                .lock()
                .unwrap_or_else(|e| e.into_inner()) = INVALID_RAW_SOCKET;
            tcp.cancel();
            if is_cancelled() {
                self.set_error(LanClientError::Cancelled, "cancelled");
                return LanClientError::Cancelled;
            }
            if hs_err == LanHandshakeError::UntrustedPeer
                || (mode == LanHandshakeMode::TrustedReconnect
                    && matches!(
                        hs_err,
                        LanHandshakeError::AuthenticationFailed | LanHandshakeError::IoError
                    ))
            {
                self.set_error(LanClientError::PairingRequired, "pairing_required");
                return LanClientError::PairingRequired;
            }
            if hs_err == LanHandshakeError::PinLockedOut {
                self.set_error(LanClientError::PinLockedOut, "pin_locked_out");
                return LanClientError::PinLockedOut;
            }
            self.set_error(LanClientError::HandshakeFailed, format!("{hs_err:?}"));
            return LanClientError::HandshakeFailed;
        }

        let Some(keys) = hs.session_keys().cloned() else {
            *self
                .active_tcp_shutdown
                .lock()
                .unwrap_or_else(|e| e.into_inner()) = None;
            *self
                .active_tcp_handle
                .lock()
                .unwrap_or_else(|e| e.into_inner()) = INVALID_RAW_SOCKET;
            tcp.cancel();
            self.set_error(LanClientError::HandshakeFailed, "missing_session_keys");
            return LanClientError::HandshakeFailed;
        };
        if !expected_fp.is_empty() && !keys.peer.fingerprint.eq_ignore_ascii_case(&expected_fp) {
            *self
                .active_tcp_shutdown
                .lock()
                .unwrap_or_else(|e| e.into_inner()) = None;
            *self
                .active_tcp_handle
                .lock()
                .unwrap_or_else(|e| e.into_inner()) = INVALID_RAW_SOCKET;
            tcp.cancel();
            self.set_error(LanClientError::FingerprintMismatch, "fingerprint_mismatch");
            return LanClientError::FingerprintMismatch;
        }

        self.persist_trusted_peer(identity_store, &keys.peer);

        // Client TX = k_tcp_c2h, Client RX = k_tcp_h2c.
        let encrypted_io =
            EncryptedByteIo::new(tcp, keys.k_tcp_c2h, keys.k_tcp_h2c, keys.session_nonce);
        let udp_bind_ip = if peer_addr.is_ipv6() {
            if req.allow_loopback && peer_addr.ip().is_loopback() {
                IpAddr::V6(Ipv6Addr::LOCALHOST)
            } else {
                IpAddr::V6(Ipv6Addr::UNSPECIFIED)
            }
        } else if req.allow_loopback && peer_addr.ip().is_loopback() {
            IpAddr::V4(Ipv4Addr::LOCALHOST)
        } else {
            IpAddr::V4(Ipv4Addr::UNSPECIFIED)
        };
        let udp_sock = UdpSocket::bind_with_options(
            SocketAddr::new(udp_bind_ip, 0),
            false,
            req.allow_loopback,
            true,
        )
        .ok()
        .map(Arc::new);

        self.tcp_rx_counter = Some(encrypted_io.inner().bytes_read_counter());
        self.tcp_tx_counter = Some(encrypted_io.inner().bytes_written_counter());
        *self
            .active_tcp_handle
            .lock()
            .unwrap_or_else(|e| e.into_inner()) = encrypted_io.inner().raw_handle();
        *self
            .active_udp_handle
            .lock()
            .unwrap_or_else(|e| e.into_inner()) = udp_sock
            .as_ref()
            .map_or(INVALID_RAW_SOCKET, |s| s.raw_handle());
        *self.active_udp.lock().unwrap_or_else(|e| e.into_inner()) = udp_sock.clone();
        let local_udp_port = udp_sock
            .as_ref()
            .and_then(|s| s.local_addr().ok())
            .map_or(0, |a| a.port());

        self.encrypted_io = Some(encrypted_io);
        self.fallback_tcp = udp_sock.is_none();
        self.udp = udp_sock;
        self.udp_key = keys.k_udp_video;
        self.session_nonce = keys.session_nonce;
        self.peer = keys.peer.clone();
        self.host_ip = target_ip.clone();
        self.tcp_port = target_port;
        self.host_udp_port = 0;
        self.fec_mode = req.fec_mode;
        self.max_shard_payload = params
            .max_shard_payload
            .clamp(K_LAN_MIN_SHARD_PAYLOAD, K_LAN_MAX_SHARD_PAYLOAD);
        self.allow_loopback = req.allow_loopback;
        self.is_usb_ip = is_peer_on_usb_network(&target_ip, &enumerate_local_lan_ipv4());

        self.connected = true;
        self.udp_active = false;
        self.recoverable_udp_fallback = false;
        self.pending_fallback_config_notify = false;
        self.renegotiate_seen_tcp_frame = false;
        self.udp_renegotiate_attempts = 0;
        self.self_fallback_origin = None;
        self.renegotiate_earliest_us = 0;
        self.last_tcp_video_seq = None;
        self.legacy_udp_keyframe_for_request = None;
        self.bind_retry_count = 0;
        self.video_stream_id = 0;
        self.key_epoch = 0;
        self.desired_config_stream_id = 0;
        self.desired_config_key_epoch = 0;
        self.acked_config_stream_id = 0;
        self.acked_config_key_epoch = 0;
        self.config_in_flight = false;
        self.config_ack_received = false;
        self.config_retries_sent = 0;
        self.last_config_sent_us = 0;
        self.last_bind_sent_us = 0;
        self.last_feedback_us = 0;
        self.udp_audio_active_flag.store(false, Ordering::Release);
        self.async_idr_needed.store(false, Ordering::Release);
        self.async_reference_loss_seen
            .store(false, Ordering::Release);
        self.local_recovery_gated.store(false, Ordering::Release);
        self.session_recovery_gated.store(false, Ordering::Release);

        {
            let mut m = self.media.lock().unwrap_or_else(|e| e.into_inner());
            m.reassembler = None;
            m.audio_receiver = None;
            m.async_ready_frames.clear();
            m.received_udp_audio.clear();
            m.win_rx_bytes = 0;
            m.received_any_udp = false;
            m.last_udp_rx_us = 0;
            m.last_udp_frame_completed_us = 0;
            m.last_udp_stall_probe_us = 0;
            m.renegotiate_in_flight = false;
            m.udp_renegotiate_successes = 0;
        }
        {
            let mut s = self.stats.lock().unwrap_or_else(|e| e.into_inner());
            *s = LanClientStats {
                connected: true,
                is_usb_ip: self.is_usb_ip,
                udp_active: false,
                fallback_tcp: self.fallback_tcp,
                transport_label: "LAN TCP".to_string(),
                host_ip: target_ip,
                tcp_port: target_port,
                local_udp_port,
                host_name: keys.peer.device_name.clone(),
                host_fingerprint: keys.peer.fingerprint.clone(),
                trust_persist_failures: self.trust_persist_failures,
                last_trust_persist_error: self.last_trust_persist_error.clone(),
                ..Default::default()
            };
        }
        LanClientError::None
    }

    pub fn disconnect(&mut self) {
        if let Some(udp) = self.udp.as_ref() {
            udp.shutdown_for_interrupt();
        }
        self.stop_udp_rx_thread();
        *self
            .active_tcp_shutdown
            .lock()
            .unwrap_or_else(|e| e.into_inner()) = None;
        *self.active_udp.lock().unwrap_or_else(|e| e.into_inner()) = None;
        *self
            .active_tcp_handle
            .lock()
            .unwrap_or_else(|e| e.into_inner()) = INVALID_RAW_SOCKET;
        *self
            .active_udp_handle
            .lock()
            .unwrap_or_else(|e| e.into_inner()) = INVALID_RAW_SOCKET;
        self.tcp_rx_counter = None;
        self.tcp_tx_counter = None;
        self.connected = false;
        self.udp_active = false;
        self.fallback_tcp = false;
        self.pending_fallback_config_notify = false;
        self.reset_udp_renegotiation_state();
        self.last_tcp_video_seq = None;
        self.legacy_udp_keyframe_for_request = None;
        self.bind_retry_count = 0;
        self.video_stream_id = 0;
        self.key_epoch = 0;
        self.desired_config_stream_id = 0;
        self.desired_config_key_epoch = 0;
        self.acked_config_stream_id = 0;
        self.acked_config_key_epoch = 0;
        self.config_in_flight = false;
        self.config_ack_received = false;
        self.config_retries_sent = 0;
        self.last_config_sent_us = 0;
        self.last_bind_sent_us = 0;
        self.last_feedback_us = 0;
        self.udp_audio_active_flag.store(false, Ordering::Release);
        self.async_idr_needed.store(false, Ordering::Release);
        self.async_reference_loss_seen
            .store(false, Ordering::Release);
        self.local_recovery_gated.store(false, Ordering::Release);
        self.session_recovery_gated.store(false, Ordering::Release);
        if let Some(mut enc) = self.encrypted_io.take() {
            enc.cancel();
        }
        self.udp = None;
        secure_zero(&mut self.udp_key);
        let mut m = self.media.lock().unwrap_or_else(|e| e.into_inner());
        m.reassembler = None;
        m.audio_receiver = None;
        m.async_ready_frames.clear();
        m.received_udp_audio.clear();
        m.win_rx_bytes = 0;
        m.received_any_udp = false;
        m.last_udp_rx_us = 0;
        m.last_udp_frame_completed_us = 0;
        m.last_udp_stall_probe_us = 0;
        let mut s = self.stats.lock().unwrap_or_else(|e| e.into_inner());
        s.connected = false;
        s.udp_active = false;
        s.udp_audio_active = false;
        s.udp_fallback_recoverable = false;
        s.desired_video_stream_id = 0;
        s.acked_video_stream_id = 0;
        s.video_config_retries = 0;
        s.video_config_acked = false;
    }

    #[must_use]
    pub const fn is_connected(&self) -> bool {
        self.connected
    }

    #[must_use]
    pub const fn is_usb_ip(&self) -> bool {
        self.is_usb_ip
    }

    #[must_use]
    pub fn tcp_raw_handle(&self) -> RawSocketHandle {
        *self
            .active_tcp_handle
            .lock()
            .unwrap_or_else(|e| e.into_inner())
    }

    #[must_use]
    pub fn udp_raw_handle(&self) -> RawSocketHandle {
        *self
            .active_udp_handle
            .lock()
            .unwrap_or_else(|e| e.into_inner())
    }

    pub fn prepare_trusted_reconnect(&self, req: &mut LanConnectRequest) -> bool {
        if !self.connected || self.peer.fingerprint.is_empty() {
            return false;
        }
        req.host_ip = self.host_ip.clone();
        req.tcp_port = self.tcp_port;
        req.expected_fingerprint = self.peer.fingerprint.clone();
        req.pin.clear();
        req.qr_uri.clear();
        true
    }

    pub fn byte_io_mut(&mut self) -> Option<&mut EncryptedByteIo<TcpByteIo>> {
        self.encrypted_io.as_mut()
    }

    pub fn take_encrypted_io(&mut self) -> Option<EncryptedByteIo<TcpByteIo>> {
        let enc = self.encrypted_io.take()?;
        *self
            .active_tcp_shutdown
            .lock()
            .unwrap_or_else(|e| e.into_inner()) = None;
        *self
            .active_tcp_handle
            .lock()
            .unwrap_or_else(|e| e.into_inner()) = INVALID_RAW_SOCKET;
        Some(enc)
    }

    #[must_use]
    pub const fn session_nonce(&self) -> u32 {
        self.session_nonce
    }

    #[must_use]
    pub fn peer_identity(&self) -> LanPeerIdentity {
        self.peer.clone()
    }

    #[must_use]
    pub fn tcp_rx_bytes(&self) -> u64 {
        if let Some(ref enc) = self.encrypted_io {
            enc.inner().bytes_read()
        } else if let Some(ref c) = self.tcp_rx_counter {
            c.load(Ordering::Relaxed)
        } else {
            0
        }
    }

    #[must_use]
    pub fn tcp_tx_bytes(&self) -> u64 {
        if let Some(ref enc) = self.encrypted_io {
            enc.inner().bytes_written()
        } else if let Some(ref c) = self.tcp_tx_counter {
            c.load(Ordering::Relaxed)
        } else {
            0
        }
    }

    pub fn flush_tx(&mut self) -> IoStatus {
        self.encrypted_io
            .as_mut()
            .map_or(IoStatus::Closed, EncryptedByteIo::flush_tx)
    }

    fn reset_stream_stats_locked(s: &mut LanClientStats) {
        s.udp_bytes_received = 0;
        s.udp_data_bytes_received = 0;
        s.udp_fec_bytes_received = 0;
        s.udp_datagrams_received = 0;
        s.udp_datagrams_accepted = 0;
        s.tcp_video_frames = 0;
        s.tcp_fallback_frames = 0;
        s.udp_frames_completed = 0;
        s.fec_recovered_frames = 0;
        s.unrecoverable_frames = 0;
        s.udp_audio_received = 0;
        s.udp_audio_recovered = 0;
        s.rx_bitrate_kbps = 0;
        s.rtt_us = 0;
        s.jitter_us = 0;
        s.loss_ppm = 0;
    }

    fn reset_udp_renegotiation_state(&mut self) {
        self.recoverable_udp_fallback = false;
        self.renegotiate_seen_tcp_frame = false;
        self.udp_renegotiate_attempts = 0;
        self.self_fallback_origin = None;
        self.renegotiate_earliest_us = 0;
        let mut m = self.media.lock().unwrap_or_else(|e| e.into_inner());
        m.renegotiate_in_flight = false;
        m.udp_renegotiate_successes = 0;
    }

    fn sync_renegotiation_stats_locked(&self, s: &mut LanClientStats, successes: u32) {
        s.udp_renegotiate_attempts = u32::from(self.udp_renegotiate_attempts);
        s.udp_renegotiate_successes = successes;
        s.udp_fallback_recoverable = self.recoverable_udp_fallback;
    }

    fn build_video_config_request_inner(
        &mut self,
        video_stream_id: u32,
        key_epoch: u8,
        force_fallback_tcp: bool,
        ignore_fallback_state: bool,
    ) -> LanVideoConfigMessage {
        let local_udp_port = self
            .udp
            .as_ref()
            .and_then(|s| s.local_addr().ok())
            .map_or(0, |a| a.port());
        let mut flags = 0u8;
        if force_fallback_tcp || (!ignore_fallback_state && self.fallback_tcp) || self.udp.is_none()
        {
            flags |= K_LAN_VIDEO_CONFIG_FLAG_FALLBACK_TCP;
        } else {
            flags |= K_LAN_VIDEO_CONFIG_FLAG_MULTI_BLOCK_UDP | K_LAN_VIDEO_CONFIG_FLAG_UDP_AUDIO;
        }
        self.desired_config_stream_id = video_stream_id;
        self.desired_config_key_epoch = key_epoch;
        self.config_in_flight = true;
        self.config_ack_received = false;
        LanVideoConfigMessage {
            version: K_LAN_VIDEO_CONFIG_ENCODING_VERSION,
            flags,
            udp_port: if (flags & K_LAN_VIDEO_CONFIG_FLAG_FALLBACK_TCP) != 0 {
                0
            } else {
                local_udp_port
            },
            max_shard_payload: self.max_shard_payload,
            fec_mode: self.fec_mode,
            key_epoch,
            video_stream_id,
        }
    }

    #[must_use]
    pub fn build_video_config_request(
        &mut self,
        video_stream_id: u32,
        key_epoch: u8,
        force_fallback_tcp: bool,
    ) -> LanVideoConfigMessage {
        self.build_video_config_request_inner(video_stream_id, key_epoch, force_fallback_tcp, false)
    }

    fn send_video_config_inner<I, C, B>(
        &mut self,
        session: &mut DeviceSession<I, C, B>,
        video_stream_id: u32,
        key_epoch: u8,
        ignore_fallback_state: bool,
    ) -> bool
    where
        I: ByteIo,
        C: MonotonicClock + Clone,
        B: DeviceBoundary,
    {
        if !self.connected || session.state() != SessionState::Streaming || video_stream_id == 0 {
            return false;
        }
        let msg = self.build_video_config_request_inner(
            video_stream_id,
            key_epoch,
            false,
            ignore_fallback_state,
        );
        let ok = session.send_lan_video_config(&msg) == SessionCommandStatus::Ok;
        if ok {
            let mut s = self.stats.lock().unwrap_or_else(|e| e.into_inner());
            s.desired_video_stream_id = video_stream_id;
            s.video_config_acked = false;
        }
        ok
    }

    pub fn send_video_config<I, C, B>(
        &mut self,
        session: &mut DeviceSession<I, C, B>,
        video_stream_id: u32,
        key_epoch: u8,
    ) -> bool
    where
        I: ByteIo,
        C: MonotonicClock + Clone,
        B: DeviceBoundary,
    {
        self.send_video_config_inner(session, video_stream_id, key_epoch, false)
    }

    pub fn ensure_video_config<I, C, B>(
        &mut self,
        session: &mut DeviceSession<I, C, B>,
        video_stream_id: u32,
        key_epoch: u8,
        now_us: u64,
    ) -> bool
    where
        I: ByteIo,
        C: MonotonicClock + Clone,
        B: DeviceBoundary,
    {
        if !self.connected || session.state() != SessionState::Streaming || video_stream_id == 0 {
            return false;
        }
        let stream_changed = self.desired_config_stream_id != video_stream_id
            || self.desired_config_key_epoch != key_epoch;
        if stream_changed {
            self.desired_config_stream_id = video_stream_id;
            self.desired_config_key_epoch = key_epoch;
            self.acked_config_stream_id = 0;
            self.acked_config_key_epoch = 0;
            self.config_in_flight = false;
            self.config_retries_sent = 0;
            self.config_ack_received = false;
            self.last_config_sent_us = 0;
            let mut s = self.stats.lock().unwrap_or_else(|e| e.into_inner());
            s.desired_video_stream_id = video_stream_id;
            s.acked_video_stream_id = 0;
            s.video_config_retries = 0;
            s.video_config_acked = false;
        } else if (self.config_ack_received
            && self.acked_config_stream_id == video_stream_id
            && self.acked_config_key_epoch == key_epoch)
            || self
                .media
                .lock()
                .unwrap_or_else(|e| e.into_inner())
                .renegotiate_in_flight
        {
            return false;
        } else if self.config_in_flight {
            if self.config_retries_sent >= K_LAN_VIDEO_CONFIG_MAX_RETRIES {
                return false;
            }
            let delay = lan_video_config_retry_delay_us(self.config_retries_sent.saturating_add(1));
            if now_us.saturating_sub(self.last_config_sent_us) < delay {
                return false;
            }
            self.config_retries_sent = self.config_retries_sent.saturating_add(1);
        }
        let ok = self.send_video_config(session, video_stream_id, key_epoch);
        if ok {
            self.last_config_sent_us = now_us;
            self.stats
                .lock()
                .unwrap_or_else(|e| e.into_inner())
                .video_config_retries = self.config_retries_sent;
        }
        ok
    }

    /// Processes an incoming `0x1B LanVideoConfig` ACK from the host and
    /// immediately sends a `DMBD` UDP bind burst when UDP is active.
    pub fn handle_video_config_ack(&mut self, ack: &LanVideoConfigMessage, now_us: u64) {
        if (ack.flags & K_LAN_VIDEO_CONFIG_FLAG_ACK) == 0 {
            return;
        }
        if self.desired_config_stream_id != 0 {
            if ack.video_stream_id != self.desired_config_stream_id
                || ack.key_epoch != self.desired_config_key_epoch
            {
                return;
            }
            self.acked_config_stream_id = ack.video_stream_id;
            self.acked_config_key_epoch = ack.key_epoch;
            self.config_ack_received = true;
            self.config_in_flight = false;
        }

        let stream_started = self.video_stream_id == 0;
        let stream_changed = !stream_started
            && (self.video_stream_id != ack.video_stream_id || self.key_epoch != ack.key_epoch);
        if stream_started || stream_changed {
            self.reset_udp_renegotiation_state();
            self.last_tcp_video_seq = None;
        }
        if ack.video_stream_id != 0 {
            self.video_stream_id = ack.video_stream_id;
        }
        self.key_epoch = ack.key_epoch;

        let ack_has_fallback_flag = (ack.flags & K_LAN_VIDEO_CONFIG_FLAG_FALLBACK_TCP) != 0;
        let host_forced_tcp = ack.udp_port == 0 || self.udp.is_none();
        let force_tcp = ack_has_fallback_flag || host_forced_tcp;
        let audio_enabled = (ack.flags & K_LAN_VIDEO_CONFIG_FLAG_UDP_AUDIO) != 0;
        let was_udp_active = self.udp_active;
        let was_fallback_tcp = self.fallback_tcp;
        let should_reset_stats = stream_changed || force_tcp != was_fallback_tcp;

        let reneg_successes = if force_tcp {
            let expected_self_fallback_flags =
                K_LAN_VIDEO_CONFIG_FLAG_ACK | K_LAN_VIDEO_CONFIG_FLAG_FALLBACK_TCP;
            let recoverable_flags_match = !host_forced_tcp
                && ack_has_fallback_flag
                && ack.flags == expected_self_fallback_flags;
            let is_self_fallback_echo = !stream_changed
                && recoverable_flags_match
                && self.self_fallback_origin == Some((ack.video_stream_id, ack.key_epoch));
            let is_host_recoverable_fallback = !stream_changed
                && recoverable_flags_match
                && !is_self_fallback_echo
                && ack.video_stream_id != 0
                && self.udp_renegotiate_attempts < K_LAN_UDP_RENEGOTIATE_MAX_ATTEMPTS;
            if is_host_recoverable_fallback {
                let backoff_us =
                    K_LAN_UDP_RENEGOTIATE_BASE_DELAY_US << self.udp_renegotiate_attempts.min(3);
                self.recoverable_udp_fallback = true;
                self.renegotiate_seen_tcp_frame = false;
                self.renegotiate_earliest_us = now_us.saturating_add(backoff_us);
                self.self_fallback_origin = Some((ack.video_stream_id, ack.key_epoch));
            } else if !is_self_fallback_echo {
                self.self_fallback_origin = None;
                self.recoverable_udp_fallback = false;
                self.renegotiate_seen_tcp_frame = false;
                self.renegotiate_earliest_us = 0;
            }
            self.fallback_tcp = true;
            self.udp_active = false;
            self.host_udp_port = 0;
            self.pending_fallback_config_notify = false;
            self.legacy_udp_keyframe_for_request = None;
            self.udp_audio_active_flag.store(false, Ordering::Release);
            self.local_recovery_gated.store(false, Ordering::Release);
            self.async_reference_loss_seen
                .store(false, Ordering::Release);
            if was_udp_active {
                self.async_idr_needed.store(true, Ordering::Release);
                self.session_recovery_gated.store(true, Ordering::Release);
            }
            let mut m = self.media.lock().unwrap_or_else(|e| e.into_inner());
            if !is_self_fallback_echo {
                m.renegotiate_in_flight = false;
            }
            m.reassembler = None;
            m.audio_receiver = None;
            m.async_ready_frames.clear();
            m.received_udp_audio.clear();
            m.win_rx_bytes = 0;
            m.received_any_udp = false;
            m.last_udp_rx_us = 0;
            m.last_udp_frame_completed_us = 0;
            m.last_udp_stall_probe_us = 0;
            m.udp_renegotiate_successes
        } else {
            self.host_udp_port = ack.udp_port;
            self.fallback_tcp = false;
            self.udp_active = true;
            self.pending_fallback_config_notify = false;
            self.legacy_udp_keyframe_for_request = None;
            self.self_fallback_origin = None;
            self.recoverable_udp_fallback = false;
            self.renegotiate_seen_tcp_frame = false;
            self.renegotiate_earliest_us = 0;
            self.bind_retry_count = 0;
            self.last_bind_sent_us = now_us;
            self.last_feedback_us = 0;
            self.udp_audio_active_flag
                .store(audio_enabled, Ordering::Release);
            if stream_changed {
                self.async_idr_needed.store(false, Ordering::Release);
                self.async_reference_loss_seen
                    .store(false, Ordering::Release);
                self.local_recovery_gated.store(false, Ordering::Release);
            }
            let mut m = self.media.lock().unwrap_or_else(|e| e.into_inner());
            let stream_id = ack.video_stream_id.max(1);
            let mut reasm = LanVideoReassembler::new(
                self.udp_key,
                self.session_nonce,
                stream_id,
                ack.key_epoch,
            );
            reasm.set_reorder_grace_us(K_DEFAULT_LAN_REORDER_GRACE_US);
            m.reassembler = Some(reasm);
            m.audio_receiver = if audio_enabled {
                Some(LanUdpAudioReceiver::new(
                    self.udp_key,
                    self.session_nonce,
                    ack.key_epoch,
                ))
            } else {
                None
            };
            m.async_ready_frames.clear();
            if stream_changed || !audio_enabled {
                m.received_udp_audio.clear();
            }
            m.win_rx_bytes = 0;
            m.received_any_udp = false;
            m.last_udp_rx_us = 0;
            m.last_udp_frame_completed_us = 0;
            m.last_udp_stall_probe_us = 0;
            m.udp_renegotiate_successes
        };

        if self.udp_active {
            self.send_udp_bind_burst();
        }

        let mut s = self.stats.lock().unwrap_or_else(|e| e.into_inner());
        if should_reset_stats {
            Self::reset_stream_stats_locked(&mut s);
        }
        s.host_udp_port = self.host_udp_port;
        s.udp_active = self.udp_active;
        s.fallback_tcp = self.fallback_tcp;
        s.desired_video_stream_id = self.desired_config_stream_id;
        s.acked_video_stream_id = self.acked_config_stream_id;
        s.video_config_retries = self.config_retries_sent;
        s.video_config_acked = self.config_ack_received;
        s.udp_audio_active = self.udp_audio_active_flag.load(Ordering::Acquire);
        self.sync_renegotiation_stats_locked(&mut s, reneg_successes);
        s.transport_label = if self.udp_active {
            if self.is_usb_ip {
                "USB LAN UDP".to_string()
            } else {
                "LAN UDP".to_string()
            }
        } else {
            "LAN TCP".to_string()
        };
    }

    pub fn send_udp_bind_burst(&self) {
        if self.host_udp_port == 0 {
            return;
        }
        let Some(udp) = self.udp.as_ref() else {
            return;
        };
        let normalized = self
            .host_ip
            .trim()
            .strip_prefix('[')
            .and_then(|s| s.strip_suffix(']'))
            .unwrap_or_else(|| self.host_ip.trim());
        let Ok(ip) = normalized.parse::<IpAddr>() else {
            return;
        };
        let addr = SocketAddr::new(ip, self.host_udp_port);
        let pkt = build_udp_bind_packet(&self.udp_key, self.session_nonce);
        let mut send_errors = 0u64;
        let mut last_err_detail: Option<String> = None;
        for _ in 0..3 {
            if let Err(err) = udp.send_to(&pkt, addr) {
                send_errors = send_errors.saturating_add(1);
                last_err_detail = Some(format!("udp_bind_send_failed: {err}"));
            }
        }
        if send_errors > 0 {
            let mut s = self.stats.lock().unwrap_or_else(|e| e.into_inner());
            s.udp_bind_send_errors = s.udp_bind_send_errors.saturating_add(send_errors);
            if let Some(detail) = last_err_detail {
                s.last_error = LanClientError::IoError;
                s.last_error_detail = detail;
            }
        }
    }

    fn dispatch_audio_events_locked(
        audio_events: &[ReceivedAudioFrame],
        m: &mut MediaState,
        stats: &Mutex<LanClientStats>,
        audio_active_flag: &AtomicBool,
    ) -> Option<AudioCallback> {
        if audio_events.is_empty() {
            return None;
        }
        let cb = m.udp_audio_callback.clone();
        if cb.is_none() {
            for f in audio_events {
                while m.received_udp_audio.len() >= K_MAX_QUEUED_UDP_AUDIO_FRAMES {
                    m.received_udp_audio.pop_front();
                }
                m.received_udp_audio.push_back(f.clone());
            }
        }
        if let Some(ref arx) = m.audio_receiver {
            let ast = arx.stats();
            let mut s = stats.lock().unwrap_or_else(|e| e.into_inner());
            s.udp_audio_received = ast.emitted_frames;
            s.udp_audio_recovered = ast.recovered_frames;
            s.udp_audio_active = audio_active_flag.load(Ordering::Acquire);
        }
        cb
    }

    #[allow(clippy::too_many_arguments)]
    fn drain_udp_socket(
        udp: &UdpSocket,
        media: &Mutex<MediaState>,
        stats: &Mutex<LanClientStats>,
        audio_active_flag: &AtomicBool,
        async_idr_needed: &AtomicBool,
        async_reference_loss_seen: &AtomicBool,
        local_recovery_gated: &AtomicBool,
        session_recovery_gated: &AtomicBool,
        target_frame_interval_us: u64,
        now_us: u64,
        on_frame: Option<&UdpFrameCallback>,
        on_wake: Option<&UdpWakeCallback>,
    ) -> usize {
        let mut buf = [0u8; 2048];
        let mut completed_count = 0usize;
        let now_ns = now_us.saturating_mul(1000);
        let mut batch_frames = Vec::new();
        let mut direct_frames = Vec::new();
        let mut audio_events = Vec::new();
        let mut batch_requests_idr = false;
        let mut batch_reference_loss = false;
        let mut need_wake = false;
        let audio_cb;

        {
            let mut m = media.lock().unwrap_or_else(|e| e.into_inner());
            let mut datagrams_rx = 0u64;
            let mut renegotiation_succeeded = false;
            for _ in 0..256 {
                let Ok(Some((len, _peer))) = udp.recv_from(&mut buf) else {
                    break;
                };
                datagrams_rx += 1;
                let pkt = &buf[..len];
                if is_lan_udp_audio_datagram(pkt) {
                    if let Some(ref mut arx) = m.audio_receiver {
                        let frames = arx.feed_datagram(pkt, now_ns);
                        if !frames.is_empty() {
                            audio_events.extend(frames);
                        }
                    }
                    continue;
                }
                if let Some(ref mut reasm) = m.reassembler {
                    let prev_accepted = reasm.stats().accepted_datagrams;
                    let res = reasm.feed_datagram(pkt, now_us);
                    let accepted = reasm.stats().accepted_datagrams > prev_accepted;
                    let lost_reference = reasm.take_reference_loss_detected();
                    if accepted {
                        m.received_any_udp = true;
                        m.last_udp_rx_us = now_us;
                        m.last_udp_stall_probe_us = 0;
                        m.win_rx_bytes = m.win_rx_bytes.saturating_add(len as u64);
                        if m.renegotiate_in_flight {
                            m.renegotiate_in_flight = false;
                            m.udp_renegotiate_successes =
                                m.udp_renegotiate_successes.saturating_add(1);
                            renegotiation_succeeded = true;
                        }
                    }
                    if res.should_request_idr {
                        batch_requests_idr = true;
                    }
                    if lost_reference {
                        batch_reference_loss = true;
                        // A keyframe queued before this loss cannot reopen the
                        // gate for P-frames that depend on the missing picture.
                        batch_frames.clear();
                        m.async_ready_frames.clear();
                    }
                    if res.status == LanReassembleStatus::Completed {
                        m.last_udp_frame_completed_us = now_us;
                        if let Some(frame) = res.frame {
                            batch_frames.push(frame);
                        }
                        batch_frames.extend(res.extra_frames);
                    }
                }
            }
            let mut expired_or_held_update = false;
            if let Some(ref mut reasm) = m.reassembler {
                if reasm.expire_stale_frames(now_us, target_frame_interval_us) {
                    batch_requests_idr = true;
                    expired_or_held_update = true;
                }
                let mut held_idr = false;
                let ready_held = reasm.drain_ready_held_frames(now_us, &mut held_idr);
                if held_idr {
                    batch_requests_idr = true;
                    expired_or_held_update = true;
                }
                let lost_reference = reasm.take_reference_loss_detected();
                if lost_reference {
                    batch_reference_loss = true;
                    expired_or_held_update = true;
                }
                if reasm.poll_deferred_idr(now_us) {
                    batch_requests_idr = true;
                    expired_or_held_update = true;
                }
                if lost_reference {
                    batch_frames.clear();
                    m.async_ready_frames.clear();
                }
                if !ready_held.is_empty() {
                    expired_or_held_update = true;
                    m.last_udp_frame_completed_us = now_us;
                    batch_frames.extend(ready_held);
                }
            }
            if batch_requests_idr || batch_reference_loss {
                if batch_requests_idr {
                    async_idr_needed.store(true, Ordering::Release);
                }
                if batch_reference_loss {
                    async_reference_loss_seen.store(true, Ordering::Release);
                    local_recovery_gated.store(true, Ordering::Release);
                }
                session_recovery_gated.store(true, Ordering::Release);
                need_wake = true;
            }
            if !batch_frames.is_empty() {
                completed_count = batch_frames.len();
                let can_direct = on_frame.is_some()
                    && !batch_requests_idr
                    && !batch_reference_loss
                    && !local_recovery_gated.load(Ordering::Acquire)
                    && !session_recovery_gated.load(Ordering::Acquire)
                    && !async_idr_needed.load(Ordering::Acquire)
                    && m.async_ready_frames.is_empty();
                if can_direct {
                    direct_frames = batch_frames;
                } else {
                    if push_async_ready_frames(
                        &mut m.async_ready_frames,
                        batch_frames,
                        async_idr_needed,
                    ) {
                        session_recovery_gated.store(true, Ordering::Release);
                    }
                    need_wake = true;
                }
            }
            if let Some(ref mut arx) = m.audio_receiver {
                let flushed = arx.poll_timeout(now_ns);
                if !flushed.is_empty() {
                    audio_events.extend(flushed);
                }
            }
            if datagrams_rx > 0 || expired_or_held_update || renegotiation_succeeded {
                let mut s = stats.lock().unwrap_or_else(|e| e.into_inner());
                s.udp_datagrams_received = s.udp_datagrams_received.saturating_add(datagrams_rx);
                if let Some(ref reasm) = m.reassembler {
                    let ts = reasm.stats();
                    s.udp_datagrams_accepted = ts.accepted_datagrams;
                    s.udp_bytes_received = ts.accepted_bytes;
                    s.udp_data_bytes_received = ts.accepted_data_bytes;
                    s.udp_fec_bytes_received = ts.accepted_fec_bytes;
                    s.udp_frames_completed = ts.completed_frames;
                    s.fec_recovered_frames = ts.fec_recovered_frames;
                    s.unrecoverable_frames = ts.unrecoverable_frames;
                    s.jitter_us = ts.jitter_us;
                }
                if renegotiation_succeeded {
                    s.udp_renegotiate_successes = m.udp_renegotiate_successes;
                }
            }
            audio_cb =
                Self::dispatch_audio_events_locked(&audio_events, &mut m, stats, audio_active_flag);
        }

        if let Some(cb) = audio_cb {
            for f in &audio_events {
                cb(f);
            }
        }
        if let Some(cb) = on_frame {
            for f in direct_frames {
                cb(f);
            }
        }
        if need_wake {
            if let Some(wake) = on_wake {
                wake();
            }
        }
        completed_count
    }

    fn emit_udp_frame<I, C, B>(
        session: &mut DeviceSession<I, C, B>,
        local_recovery_gated: &AtomicBool,
        legacy_udp_keyframe_for_request: &mut Option<u32>,
        frame: LanReassembledFrame,
        dest: &mut Vec<LanReassembledFrame>,
    ) where
        I: ByteIo,
        C: MonotonicClock + Clone,
        B: DeviceBoundary,
    {
        let local_gated = local_recovery_gated.load(Ordering::Acquire);
        if session.recovery_gated() {
            local_recovery_gated.store(false, Ordering::Release);
            if frame.is_keyframe && frame.is_recovery_idr {
                let _ = session.acknowledge_external_recovery_idr();
                *legacy_udp_keyframe_for_request = None;
            } else if frame.is_keyframe {
                // Older hosts send IDRs over UDP without K_LAN_VIDEO_SHARD_FLAG_RECOVERY_IDR.
                // An authenticated keyframe can restart decoding, but only the matching
                // TCP recovery can acknowledge the session request.
                *legacy_udp_keyframe_for_request = session.recovery_id();
            } else if session.recovery_id().is_none()
                || *legacy_udp_keyframe_for_request != session.recovery_id()
            {
                return;
            }
        } else if local_gated {
            // Second reference loss happened inside the 250ms IDR throttle window:
            // hold back dependent P-frames locally until either a fresh keyframe
            // arrives or the deferred IDR request fires.
            if frame.is_keyframe {
                local_recovery_gated.store(false, Ordering::Release);
                *legacy_udp_keyframe_for_request = None;
            } else {
                return;
            }
        } else {
            *legacy_udp_keyframe_for_request = None;
        }
        dest.push(frame);
    }

    /// Pumps UDP video/audio datagrams, handles bind retries, expires stale
    /// frames, and builds a periodic `0x1C LanTransportFeedback` message when due.
    pub fn pump_udp_frames(
        &mut self,
        now_us: u64,
        target_frame_interval_us: u64,
        rtt_us: u32,
    ) -> (LanMediaPumpOutput, Option<LanTransportFeedbackMessage>) {
        self.target_frame_interval_us
            .store(target_frame_interval_us.max(1000), Ordering::Release);
        let mut out = LanMediaPumpOutput::default();

        if self.udp_active && !self.udp_rx_running.load(Ordering::Acquire) {
            if let Some(udp) = self.udp.clone() {
                let _ = Self::drain_udp_socket(
                    &udp,
                    &self.media,
                    &self.stats,
                    &self.udp_audio_active_flag,
                    &self.async_idr_needed,
                    &self.async_reference_loss_seen,
                    &self.local_recovery_gated,
                    &self.session_recovery_gated,
                    target_frame_interval_us,
                    now_us,
                    None,
                    None,
                );
            }
        }

        let (received_any_udp, deferred_idr, pending_ref_loss, should_send_stall_probe) = {
            let mut m = self.media.lock().unwrap_or_else(|e| e.into_inner());
            while let Some(frame) = m.async_ready_frames.pop_front() {
                out.udp_frames.push(frame);
            }
            let mut deferred_idr = false;
            let mut pending_ref_loss = false;
            if let Some(ref mut reasm) = m.reassembler {
                if reasm.take_reference_loss_detected() {
                    pending_ref_loss = true;
                }
                if reasm.poll_deferred_idr(now_us) {
                    deferred_idr = true;
                }
            }
            let stalled = self.udp_active
                && m.received_any_udp
                && m.last_udp_rx_us > 0
                && now_us.saturating_sub(m.last_udp_rx_us) >= K_LAN_UDP_STALL_FEEDBACK_DELAY_US;
            let send_probe = stalled
                && (m.last_udp_stall_probe_us == 0
                    || now_us.saturating_sub(m.last_udp_stall_probe_us)
                        >= K_LAN_UDP_STALL_BIND_PROBE_INTERVAL_US);
            if send_probe {
                m.last_udp_stall_probe_us = now_us;
            }
            (
                m.received_any_udp,
                deferred_idr,
                pending_ref_loss,
                send_probe,
            )
        };

        if pending_ref_loss {
            self.local_recovery_gated.store(true, Ordering::Release);
            self.session_recovery_gated.store(true, Ordering::Release);
            out.reference_loss_detected = true;
        }
        if self.async_reference_loss_seen.swap(false, Ordering::AcqRel) {
            out.reference_loss_detected = true;
        }
        if self.async_idr_needed.swap(false, Ordering::AcqRel) || deferred_idr {
            out.should_request_idr = true;
        }
        if should_send_stall_probe {
            self.send_udp_bind_burst();
        }

        if self.udp_active
            && !received_any_udp
            && now_us.saturating_sub(self.last_bind_sent_us) >= K_LAN_UDP_BIND_RETRY_DELAY_US
        {
            if self.bind_retry_count < K_LAN_UDP_BIND_MAX_RETRIES {
                self.bind_retry_count = self.bind_retry_count.saturating_add(1);
                self.last_bind_sent_us = now_us;
                self.send_udp_bind_burst();
            } else {
                self.fallback_tcp = true;
                self.udp_active = false;
                self.host_udp_port = 0;
                self.udp_audio_active_flag.store(false, Ordering::Release);
                self.async_idr_needed.store(false, Ordering::Release);
                self.config_ack_received = false;
                self.config_in_flight = false;
                self.pending_fallback_config_notify = true;
                self.renegotiate_seen_tcp_frame = false;
                let fallback_stream_id = self.video_stream_id.max(self.desired_config_stream_id);
                self.recoverable_udp_fallback = self.udp.is_some()
                    && fallback_stream_id != 0
                    && self.udp_renegotiate_attempts < K_LAN_UDP_RENEGOTIATE_MAX_ATTEMPTS;
                if self.recoverable_udp_fallback {
                    let backoff_us =
                        K_LAN_UDP_RENEGOTIATE_BASE_DELAY_US << self.udp_renegotiate_attempts.min(3);
                    self.renegotiate_earliest_us = now_us.saturating_add(backoff_us);
                    self.self_fallback_origin = Some((fallback_stream_id, self.key_epoch));
                } else {
                    self.renegotiate_earliest_us = 0;
                    self.self_fallback_origin = None;
                }
                let reneg_successes = {
                    let mut m = self.media.lock().unwrap_or_else(|e| e.into_inner());
                    m.renegotiate_in_flight = false;
                    m.reassembler = None;
                    m.audio_receiver = None;
                    m.async_ready_frames.clear();
                    m.received_udp_audio.clear();
                    m.win_rx_bytes = 0;
                    m.received_any_udp = false;
                    m.last_udp_rx_us = 0;
                    m.last_udp_frame_completed_us = 0;
                    m.last_udp_stall_probe_us = 0;
                    m.udp_renegotiate_successes
                };
                self.local_recovery_gated.store(false, Ordering::Release);
                self.async_reference_loss_seen
                    .store(false, Ordering::Release);
                let mut s = self.stats.lock().unwrap_or_else(|e| e.into_inner());
                Self::reset_stream_stats_locked(&mut s);
                s.udp_active = false;
                s.fallback_tcp = true;
                s.udp_audio_active = false;
                s.host_udp_port = 0;
                s.video_config_acked = false;
                self.sync_renegotiation_stats_locked(&mut s, reneg_successes);
                s.transport_label = "LAN TCP".to_string();
            }
        }

        let mut feedback = None;
        if self.udp_active
            && received_any_udp
            && (self.last_feedback_us == 0
                || now_us.saturating_sub(self.last_feedback_us) >= K_LAN_FEEDBACK_INTERVAL_US)
        {
            let elapsed_us = if self.last_feedback_us == 0 {
                K_LAN_FEEDBACK_INTERVAL_US
            } else {
                now_us.saturating_sub(self.last_feedback_us).max(1)
            };
            self.last_feedback_us = now_us;
            let mut m = self.media.lock().unwrap_or_else(|e| e.into_inner());
            let rx_bytes = m.win_rx_bytes;
            m.win_rx_bytes = 0;
            let elapsed_ms = (elapsed_us / 1000).max(1);
            let rx_kbps = ((rx_bytes.saturating_mul(8)) / elapsed_ms).min(1_000_000) as u32;
            let udp_rx_stalled = m.last_udp_rx_us > 0
                && now_us.saturating_sub(m.last_udp_rx_us) >= K_LAN_UDP_STALL_FEEDBACK_DELAY_US;
            if let Some(ref mut reasm) = m.reassembler {
                if reasm.has_window_samples() || udp_rx_stalled {
                    let fb_rx_kbps = if reasm.has_window_samples() {
                        rx_kbps
                    } else {
                        0
                    };
                    let fb = reasm.take_window_feedback(rtt_us, fb_rx_kbps);
                    let mut s = self.stats.lock().unwrap_or_else(|e| e.into_inner());
                    s.rtt_us = fb.rtt_us;
                    s.jitter_us = fb.jitter_us;
                    s.loss_ppm = fb.loss_ppm;
                    s.rx_bitrate_kbps = fb.rx_bitrate_kbps;
                    feedback = Some(fb);
                }
            }
        }

        (out, feedback)
    }

    /// Drives incoming `0x1B` acks, UDP bind retry, UDP/RS-FEC reassembly,
    /// recovery IDR gating, stale frame expiration, TCP-fallback -> UDP
    /// auto-renegotiation, and 250ms `0x1C` feedback directly against `DeviceSession`.
    pub fn pump_media<I, C, B>(
        &mut self,
        session: &mut DeviceSession<I, C, B>,
        now_us: u64,
        target_frame_interval_us: u64,
        rtt_us: u32,
    ) -> LanMediaPumpOutput
    where
        I: ByteIo,
        C: MonotonicClock + Clone,
        B: DeviceBoundary,
    {
        for ack in session.take_lan_video_config_messages() {
            self.handle_video_config_ack(&ack, now_us);
        }

        if let Some(tcp) = session.last_good_frame() {
            if self.video_stream_id != 0
                && tcp.header.video_stream_id == self.video_stream_id
                && Some(tcp.header.seq) != self.last_tcp_video_seq
            {
                self.last_tcp_video_seq = Some(tcp.header.seq);
                self.renegotiate_seen_tcp_frame = true;
                if let Some(ref mut reasm) = self
                    .media
                    .lock()
                    .unwrap_or_else(|e| e.into_inner())
                    .reassembler
                {
                    reasm.note_tcp_frame();
                }
            }
        }

        if session.recovery_gated() {
            self.session_recovery_gated.store(true, Ordering::Release);
        }

        if !self.udp_active && !self.udp_rx_running.load(Ordering::Acquire) {
            if let Some(udp) = self.udp.as_ref() {
                let mut discard = [0u8; 2048];
                for _ in 0..64 {
                    if !matches!(udp.recv_from(&mut discard), Ok(Some(_))) {
                        break;
                    }
                }
            }
        }

        let (mut out, feedback) = self.pump_udp_frames(now_us, target_frame_interval_us, rtt_us);

        if out.should_request_idr {
            let _ = session.request_idr();
            if session.recovery_gated() {
                self.local_recovery_gated.store(false, Ordering::Release);
                self.session_recovery_gated.store(true, Ordering::Release);
            }
        }

        if !out.udp_frames.is_empty() {
            let raw_frames = std::mem::take(&mut out.udp_frames);
            let mut gated = Vec::with_capacity(raw_frames.len());
            for frame in raw_frames {
                Self::emit_udp_frame(
                    session,
                    &self.local_recovery_gated,
                    &mut self.legacy_udp_keyframe_for_request,
                    frame,
                    &mut gated,
                );
            }
            out.udp_frames = gated;
        }
        let gated_now =
            session.recovery_gated() || self.local_recovery_gated.load(Ordering::Acquire);
        self.session_recovery_gated
            .store(gated_now, Ordering::Release);

        if self.pending_fallback_config_notify {
            self.pending_fallback_config_notify = false;
            let stream_id = self.video_stream_id.max(self.desired_config_stream_id);
            if self.connected && session.state() == SessionState::Streaming && stream_id != 0 {
                let msg = self.build_video_config_request(stream_id, self.key_epoch, true);
                if session.send_lan_video_config(&msg) == SessionCommandStatus::Ok {
                    self.last_config_sent_us = now_us;
                    let mut s = self.stats.lock().unwrap_or_else(|e| e.into_inner());
                    s.desired_video_stream_id = stream_id;
                    s.video_config_acked = false;
                } else {
                    self.pending_fallback_config_notify = true;
                }
            }
        }

        let try_renegotiate = !self.udp_active
            && self.fallback_tcp
            && self.recoverable_udp_fallback
            && self.udp.is_some()
            && self.udp_renegotiate_attempts < K_LAN_UDP_RENEGOTIATE_MAX_ATTEMPTS
            && self.video_stream_id != 0
            && self.renegotiate_seen_tcp_frame
            && now_us >= self.renegotiate_earliest_us
            && !self
                .media
                .lock()
                .unwrap_or_else(|e| e.into_inner())
                .renegotiate_in_flight;
        if try_renegotiate
            && self.send_video_config_inner(session, self.video_stream_id, self.key_epoch, true)
        {
            self.last_config_sent_us = now_us;
            self.udp_renegotiate_attempts = self.udp_renegotiate_attempts.saturating_add(1);
            self.renegotiate_seen_tcp_frame = false;
            let reneg_successes = {
                let mut m = self.media.lock().unwrap_or_else(|e| e.into_inner());
                m.renegotiate_in_flight = true;
                m.udp_renegotiate_successes
            };
            let mut s = self.stats.lock().unwrap_or_else(|e| e.into_inner());
            self.sync_renegotiation_stats_locked(&mut s, reneg_successes);
        }

        if let Some(fb) = feedback {
            if session.send_lan_transport_feedback(&fb) == SessionCommandStatus::Ok {
                out.feedback_sent = true;
            }
        }
        out
    }

    /// Starts a dedicated UDP receive thread using `poll`/`select` wait.
    pub fn start_udp_rx_thread(
        &mut self,
        on_frame: Option<UdpFrameCallback>,
        on_wake: Option<UdpWakeCallback>,
    ) {
        self.stop_udp_rx_thread();
        let Some(udp) = self.udp.clone() else {
            return;
        };
        {
            let mut m = self.media.lock().unwrap_or_else(|e| e.into_inner());
            m.async_ready_frames.clear();
        }
        self.async_idr_needed.store(false, Ordering::Release);
        self.async_reference_loss_seen
            .store(false, Ordering::Release);
        self.local_recovery_gated.store(false, Ordering::Release);
        self.session_recovery_gated.store(false, Ordering::Release);
        self.udp_rx_stop.store(false, Ordering::Release);
        self.udp_rx_running.store(true, Ordering::Release);
        let stop = Arc::clone(&self.udp_rx_stop);
        let running = Arc::clone(&self.udp_rx_running);
        let media = Arc::clone(&self.media);
        let stats = Arc::clone(&self.stats);
        let audio_flag = Arc::clone(&self.udp_audio_active_flag);
        let idr_flag = Arc::clone(&self.async_idr_needed);
        let ref_loss_flag = Arc::clone(&self.async_reference_loss_seen);
        let local_recovery_flag = Arc::clone(&self.local_recovery_gated);
        let recovery_flag = Arc::clone(&self.session_recovery_gated);
        let interval = Arc::clone(&self.target_frame_interval_us);
        let clock = self.clock.clone();
        self.udp_rx_thread = Some(thread::spawn(move || {
            while !stop.load(Ordering::Acquire) {
                let readable =
                    wait_readable(udp.raw_handle(), Duration::from_millis(5)).unwrap_or(false);
                if stop.load(Ordering::Acquire) {
                    break;
                }
                let now_ns = clock.now_ns();
                let now_us = now_ns / 1000;
                if readable {
                    let _ = Self::drain_udp_socket(
                        &udp,
                        &media,
                        &stats,
                        &audio_flag,
                        &idr_flag,
                        &ref_loss_flag,
                        &local_recovery_flag,
                        &recovery_flag,
                        interval.load(Ordering::Acquire),
                        now_us,
                        on_frame.as_ref(),
                        on_wake.as_ref(),
                    );
                } else {
                    let mut flushed_audio = Vec::new();
                    let mut direct_held = Vec::new();
                    let mut need_wake = false;
                    let audio_cb = {
                        let mut m = media.lock().unwrap_or_else(|e| e.into_inner());
                        let mut have_frame_stats = false;
                        let mut batch_requests_idr = false;
                        let mut batch_reference_loss = false;
                        if let Some(ref mut reasm) = m.reassembler {
                            if reasm.expire_stale_frames(now_us, interval.load(Ordering::Acquire)) {
                                batch_requests_idr = true;
                                have_frame_stats = true;
                            }
                            let mut held_idr = false;
                            let ready_held = reasm.drain_ready_held_frames(now_us, &mut held_idr);
                            if held_idr {
                                batch_requests_idr = true;
                                have_frame_stats = true;
                            }
                            if reasm.take_reference_loss_detected() {
                                batch_reference_loss = true;
                                have_frame_stats = true;
                            }
                            if reasm.poll_deferred_idr(now_us) {
                                batch_requests_idr = true;
                                have_frame_stats = true;
                            }
                            if batch_requests_idr || batch_reference_loss {
                                if batch_requests_idr {
                                    idr_flag.store(true, Ordering::Release);
                                }
                                if batch_reference_loss {
                                    m.async_ready_frames.clear();
                                    ref_loss_flag.store(true, Ordering::Release);
                                    local_recovery_flag.store(true, Ordering::Release);
                                }
                                recovery_flag.store(true, Ordering::Release);
                                need_wake = true;
                            }
                            if !ready_held.is_empty() {
                                have_frame_stats = true;
                                m.last_udp_frame_completed_us = now_us;
                                let can_direct = on_frame.is_some()
                                    && !batch_requests_idr
                                    && !batch_reference_loss
                                    && !local_recovery_flag.load(Ordering::Acquire)
                                    && !recovery_flag.load(Ordering::Acquire)
                                    && !idr_flag.load(Ordering::Acquire)
                                    && m.async_ready_frames.is_empty();
                                if can_direct {
                                    direct_held = ready_held;
                                } else {
                                    if push_async_ready_frames(
                                        &mut m.async_ready_frames,
                                        ready_held,
                                        &idr_flag,
                                    ) {
                                        recovery_flag.store(true, Ordering::Release);
                                    }
                                    need_wake = true;
                                }
                            }
                        }
                        if have_frame_stats {
                            if let Some(ref reasm) = m.reassembler {
                                let ts = reasm.stats();
                                let mut s = stats.lock().unwrap_or_else(|e| e.into_inner());
                                s.udp_frames_completed = ts.completed_frames;
                                s.fec_recovered_frames = ts.fec_recovered_frames;
                                s.unrecoverable_frames = ts.unrecoverable_frames;
                            }
                        }
                        if let Some(ref mut arx) = m.audio_receiver {
                            flushed_audio = arx.poll_timeout(now_ns);
                        }
                        Self::dispatch_audio_events_locked(
                            &flushed_audio,
                            &mut m,
                            &stats,
                            &audio_flag,
                        )
                    };
                    if let Some(cb) = audio_cb {
                        for f in &flushed_audio {
                            cb(f);
                        }
                    }
                    if let Some(cb) = on_frame.as_ref() {
                        for f in direct_held {
                            cb(f);
                        }
                    }
                    if need_wake {
                        if let Some(wake) = on_wake.as_ref() {
                            wake();
                        }
                    }
                }
            }
            running.store(false, Ordering::Release);
        }));
    }

    pub fn stop_udp_rx_thread(&mut self) {
        self.udp_rx_stop.store(true, Ordering::Release);
        if let Some(handle) = self.udp_rx_thread.take() {
            let _ = handle.join();
        }
        self.udp_rx_running.store(false, Ordering::Release);
    }

    #[must_use]
    pub fn udp_rx_thread_running(&self) -> bool {
        self.udp_rx_running.load(Ordering::Acquire)
    }

    pub fn note_tcp_fallback_frame(&mut self) {
        if self.fallback_tcp && self.recoverable_udp_fallback {
            self.renegotiate_seen_tcp_frame = true;
        }
        let mut s = self.stats.lock().unwrap_or_else(|e| e.into_inner());
        s.tcp_fallback_frames = s.tcp_fallback_frames.saturating_add(1);
        s.tcp_video_frames = s.tcp_video_frames.saturating_add(1);
    }

    pub fn set_udp_audio_callback(&self, cb: Option<AudioCallback>) {
        self.media
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .udp_audio_callback = cb;
    }

    pub fn take_udp_audio_frames(&self) -> Vec<ReceivedAudioFrame> {
        let mut m = self.media.lock().unwrap_or_else(|e| e.into_inner());
        m.received_udp_audio.drain(..).collect()
    }

    #[must_use]
    pub fn udp_audio_active(&self) -> bool {
        self.udp_audio_active_flag.load(Ordering::Acquire)
    }

    #[must_use]
    pub fn stats(&self) -> LanClientStats {
        let mut s = self.stats.lock().unwrap_or_else(|e| e.into_inner()).clone();
        if let Some(ref enc) = self.encrypted_io {
            s.tcp_total_bytes_received = enc.inner().bytes_read();
            s.tcp_total_bytes_sent = enc.inner().bytes_written();
        } else {
            if let Some(ref c) = self.tcp_rx_counter {
                s.tcp_total_bytes_received = c.load(Ordering::Relaxed);
            }
            if let Some(ref c) = self.tcp_tx_counter {
                s.tcp_total_bytes_sent = c.load(Ordering::Relaxed);
            }
        }
        s.udp_renegotiate_attempts = u32::from(self.udp_renegotiate_attempts);
        s.udp_renegotiate_successes = self
            .media
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .udp_renegotiate_successes;
        s.udp_fallback_recoverable = self.recoverable_udp_fallback;
        s
    }
}

/// High-level pure-Rust LAN client service owning a [`LanClientTrustStore`] and
/// [`LanClientSession`].
#[derive(Default)]
pub struct LanClientService {
    trust_store: LanClientTrustStore,
    session: LanClientSession,
}

impl LanClientService {
    #[must_use]
    pub fn new() -> Self {
        Self::default()
    }

    pub fn load_or_create_trust_store(&mut self, path: &str) -> Result<(), String> {
        self.trust_store.load_or_create(path)
    }

    pub fn trust_store(&self) -> &LanClientTrustStore {
        &self.trust_store
    }

    pub fn trust_store_mut(&mut self) -> &mut LanClientTrustStore {
        &mut self.trust_store
    }

    pub fn session(&self) -> &LanClientSession {
        &self.session
    }

    pub fn session_mut(&mut self) -> &mut LanClientSession {
        &mut self.session
    }

    pub fn connect(
        &mut self,
        req: &LanConnectRequest,
        cancel_flag: Option<&AtomicBool>,
    ) -> LanClientError {
        self.session
            .connect(self.trust_store.inner_mut(), req, cancel_flag)
    }

    pub fn disconnect(&mut self) {
        self.session.disconnect();
    }

    #[must_use]
    pub fn stats(&self) -> LanClientStats {
        self.session.stats()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn make_reassembled(frame_seq: u32) -> LanReassembledFrame {
        LanReassembledFrame {
            video_stream_id: 1,
            frame_seq,
            timestamp_us: u64::from(frame_seq),
            is_keyframe: false,
            is_recovery_idr: false,
            recovered_by_fec: false,
            payload: vec![frame_seq as u8],
        }
    }

    #[test]
    fn async_ready_frames_queue_is_bounded_and_requests_idr_on_drop() {
        let mut queue = VecDeque::new();
        let idr_flag = AtomicBool::new(false);

        let frames: Vec<_> = (0..(K_MAX_ASYNC_READY_FRAMES as u32))
            .map(make_reassembled)
            .collect();
        let dropped = push_async_ready_frames(&mut queue, frames, &idr_flag);
        assert!(!dropped);
        assert!(!idr_flag.load(Ordering::Acquire));
        assert_eq!(queue.len(), K_MAX_ASYNC_READY_FRAMES);

        let overflow: Vec<_> = ((K_MAX_ASYNC_READY_FRAMES as u32)
            ..(K_MAX_ASYNC_READY_FRAMES as u32 + 5))
            .map(make_reassembled)
            .collect();
        let dropped = push_async_ready_frames(&mut queue, overflow, &idr_flag);
        assert!(dropped);
        assert!(idr_flag.load(Ordering::Acquire));
        assert_eq!(queue.len(), K_MAX_ASYNC_READY_FRAMES);
        assert_eq!(queue.front().unwrap().frame_seq, 5);
        assert_eq!(
            queue.back().unwrap().frame_seq,
            K_MAX_ASYNC_READY_FRAMES as u32 + 4
        );
    }

    #[test]
    fn trust_device_persistence_failure_is_surfaced_in_stats() {
        let dir = std::env::temp_dir().join(format!(
            "deskmate_lan_client_trust_err_{}",
            std::process::id()
        ));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();

        // Load from a real file, then replace it with a directory so trust_device() save() fails.
        let store_path = dir.join("identity.json");
        let mut store = LanIdentityStore::new();
        store.load_or_create(&store_path.to_string_lossy()).unwrap();
        std::fs::remove_file(&store_path).unwrap();
        std::fs::create_dir_all(&store_path).unwrap();
        let peer = LanPeerIdentity {
            fingerprint: "11:22:33:44".to_string(),
            device_name: "HostPC".to_string(),
            ed25519_public: [9u8; 32],
            platform: ClientPlatform::MacOS,
        };
        let mut session = LanClientSession::new();
        session.persist_trusted_peer(&mut store, &peer);

        let stats = session.stats();
        assert_eq!(stats.trust_persist_failures, 1);
        assert!(
            stats.last_trust_persist_error.contains("11:22:33:44"),
            "unexpected error message: {}",
            stats.last_trust_persist_error
        );
        let _ = std::fs::remove_dir_all(&dir);
    }
}
