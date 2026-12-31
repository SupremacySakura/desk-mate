//! Pure-Rust `LanHostService`, `LanHostServer`, and `LanUdpVideoSender`.
//!
//! Full behavioral and wire-compatible port of
//! `apps/common/include/deskmate/platform/lan_host_service.hpp` and
//! `apps/common/src/lan_host_service.cpp`.

use std::net::{IpAddr, Ipv4Addr, SocketAddr};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Condvar, Mutex};
use std::thread::{self, JoinHandle};
use std::time::{Duration, Instant};

use deskmate_protocol::host_session::HostSession;
use deskmate_protocol::io::{ByteIo, IoResult, IoStatus, MonotonicClock, SteadyClock};
use deskmate_protocol::lan_crypto::{secure_zero, AEAD_KEY_SIZE};
use deskmate_protocol::lan_policy::{
    K_DEFAULT_LAN_CONTROL_PORT, K_DEFAULT_LAN_DISCOVERY_UDP_PORT, K_DEFAULT_LAN_VIDEO_UDP_PORT,
};
use deskmate_protocol::lan_transport::{
    EncryptedByteIo, LanHandshake, LanHandshakeConfig, LanHandshakeError, LanHandshakeMode,
    LanHandshakeRole, LanHandshakeState, LanPeerIdentity, PinAttemptTracker,
    K_DEFAULT_PIN_PBKDF2_ITERATIONS, K_PIN_COOLDOWN_NS, K_PIN_MAX_CONSECUTIVE_FAILURES,
};
use deskmate_protocol::lan_video::{
    encrypt_lan_udp_audio_datagram, LanAbrController, LanFragmentStatus, LanVideoFragmenter,
    K_DEFAULT_LAN_SHARD_PAYLOAD, K_LAN_PACING_BURST_SIZE, K_LAN_UDP_AUDIO_REDUNDANCY_MAX_GAP_NS,
};
use deskmate_protocol::protocol::{
    AudioFrame, ClientPlatform, LanFecMode, LanTransportFeedbackMessage, LanVideoConfigMessage,
    K_LAN_MAX_SHARD_PAYLOAD, K_LAN_MIN_SHARD_PAYLOAD, K_LAN_VIDEO_CONFIG_ENCODING_VERSION,
    K_LAN_VIDEO_CONFIG_FLAG_ACK, K_LAN_VIDEO_CONFIG_FLAG_FALLBACK_TCP,
    K_LAN_VIDEO_CONFIG_FLAG_MULTI_BLOCK_UDP, K_LAN_VIDEO_CONFIG_FLAG_UDP_AUDIO,
};
use deskmate_protocol::session::{HostBoundary, SessionState};

pub use crate::lan_discovery::{
    build_udp_bind_packet, verify_udp_bind_packet, LanDiscoveryResponder,
    K_LAN_DISCOVERY_REQUEST_PREFIX, K_LAN_DISCOVERY_RESPONSE_PREFIX, K_LAN_UDP_BIND_PACKET_SIZE,
};
pub use crate::lan_service::{
    compute_lan_udp_pacing_plan, lan_udp_datagram_is_parity, record_lan_udp_shard_result,
    LanIdentityStore, LanPairingSessionManager, LanUdpFrameSendAccounting, LanUdpPacingPlan,
    LanVideoSendOutcome, TrustedLanDevice, K_DEFAULT_PAIRING_QR_TTL_NS, K_LAN_HANDSHAKE_TIMEOUT_NS,
    K_LAN_PACING_MAX_INTERVAL_US, K_LAN_UDP_BIND_TIMEOUT_NS,
};
use crate::lan_socket::{
    enumerate_local_lan_ipv4, fill_os_random, TcpByteIo, TcpListener, UdpSocket,
};

pub const K_MAX_PENDING_LAN_HANDSHAKES: usize = 32;
pub const K_LAN_UDP_RUNTIME_STALL_TIMEOUT_NS: u64 = 1_200_000_000;
pub const K_LAN_UDP_RUNTIME_STALL_MIN_FRAMES: u32 = 2;

const K_MSG_TYPE_PAIR_HELLO: u8 = 0x01;
const K_MSG_TYPE_RECONNECT_HELLO: u8 = 0x03;

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
#[repr(u8)]
pub enum LanUdpFallbackReason {
    #[default]
    None = 0,
    LocalUdpOpenFailed = 1,
    ClientFallbackTcpFlag = 2,
    HostBindTimeout = 3,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
#[repr(u8)]
pub enum LanUdpBindTimeoutPath {
    #[default]
    None = 0,
    PumpBindPackets = 1,
    SendVideoFrame = 2,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
#[repr(u8)]
pub enum LanUdpState {
    #[default]
    Idle = 0,
    UdpOpenFailed = 1,
    AwaitingBind = 2,
    UdpBound = 3,
    UdpActive = 4,
    FallbackClientFlag = 5,
    FallbackHostBindTimeout = 6,
    LateBindAfterFallback = 7,
}

#[must_use]
pub const fn lan_udp_fallback_reason_name(reason: LanUdpFallbackReason) -> &'static str {
    match reason {
        LanUdpFallbackReason::None => "none",
        LanUdpFallbackReason::LocalUdpOpenFailed => "local_udp_open_failed",
        LanUdpFallbackReason::ClientFallbackTcpFlag => "client_fallback_tcp_flag",
        LanUdpFallbackReason::HostBindTimeout => "host_bind_timeout",
    }
}

#[must_use]
pub const fn lan_udp_bind_timeout_path_name(path: LanUdpBindTimeoutPath) -> &'static str {
    match path {
        LanUdpBindTimeoutPath::None => "none",
        LanUdpBindTimeoutPath::PumpBindPackets => "pump_bind_packets",
        LanUdpBindTimeoutPath::SendVideoFrame => "send_video_frame",
    }
}

#[must_use]
pub const fn lan_udp_state_name(state: LanUdpState) -> &'static str {
    match state {
        LanUdpState::Idle => "idle",
        LanUdpState::UdpOpenFailed => "udp_open_failed",
        LanUdpState::AwaitingBind => "awaiting_bind",
        LanUdpState::UdpBound => "udp_bound",
        LanUdpState::UdpActive => "udp_active",
        LanUdpState::FallbackClientFlag => "fallback_client_flag",
        LanUdpState::FallbackHostBindTimeout => "fallback_host_bind_timeout",
        LanUdpState::LateBindAfterFallback => "late_bind_after_fallback",
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct PrevStreamLanSummary {
    pub valid: bool,
    pub stream_id: u32,
    pub udp_sent_frames: u64,
    pub udp_bytes: u64,
    pub fallback_tcp_queued: u64,
    pub fallback_frame_too_large: u64,
    pub fallback_no_bind: u64,
    pub fallback_session_gate: u64,
    pub fallback_session_pending_tcp_bytes: u64,
    pub cfg_rx: u64,
    pub bind_ok: u64,
    pub first_cfg_ms: i64,
    pub bind_ms: i64,
}

impl Default for PrevStreamLanSummary {
    fn default() -> Self {
        Self {
            valid: false,
            stream_id: 0,
            udp_sent_frames: 0,
            udp_bytes: 0,
            fallback_tcp_queued: 0,
            fallback_frame_too_large: 0,
            fallback_no_bind: 0,
            fallback_session_gate: 0,
            fallback_session_pending_tcp_bytes: 0,
            cfg_rx: 0,
            bind_ok: 0,
            first_cfg_ms: -1,
            bind_ms: -1,
        }
    }
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct LanLinkMetrics {
    pub rtt_us: u32,
    pub jitter_us: u32,
    pub loss_ppm: u32,
    pub fec_recovered_frames: u32,
    pub unrecoverable_frames: u32,
    pub rx_bitrate_kbps: u32,
    pub target_bitrate_kbps: u32,
    pub udp_bound: bool,
    pub fallback_tcp: bool,
    pub udp_frames_sent: u64,
    pub tcp_fallback_frames: u64,
    pub udp_bytes_sent: u64,
    pub udp_data_bytes_sent: u64,
    pub udp_fec_bytes_sent: u64,
    pub udp_datagrams_sent: u64,
    pub udp_frames_failed: u64,
    pub udp_partial_bytes_sent: u64,
    pub fallback_no_bind_frames: u64,
    pub fallback_config_frames: u64,
    pub fallback_frame_too_large_frames: u64,
    pub fallback_session_gate_frames: u64,
    pub fallback_session_not_streaming: u64,
    pub fallback_session_pending_idr: u64,
    pub fallback_session_pending_tcp_bytes: u64,
    pub fallback_stream_mismatch_frames: u64,
    pub fallback_send_error_frames: u64,
    pub fallback_attempts: u64,
    pub fallback_tcp_queued_frames: u64,
    pub fallback_tcp_rejected_frames: u64,
    pub fallback_tcp_sent_frames: u64,
    pub fallback_resolved_attempts: u64,
    pub udp_open: bool,
    pub udp_state: LanUdpState,
    pub first_fallback_reason: LanUdpFallbackReason,
    pub active_fallback_reason: LanUdpFallbackReason,
    pub latest_fallback_reason: LanUdpFallbackReason,
    pub host_bind_timeout_path: LanUdpBindTimeoutPath,
    pub udp_open_failed_events: u64,
    pub client_fallback_flag_events: u64,
    pub client_fallback_flag_after_fallback_events: u64,
    pub host_bind_timeout_events: u64,
    pub late_bind_events: u64,
    pub config_received_events: u64,
    pub config_ack_events: u64,
    pub config_ack_send_failed_events: u64,
    pub bind_verified_events: u64,
    pub fallback_udp_open_failed_frames: u64,
    pub fallback_client_flag_frames: u64,
    pub fallback_host_bind_timeout_frames: u64,
    pub has_diag_origin_ns: bool,
    pub diag_origin_ns: u64,
    pub has_first_config_received_ns: bool,
    pub first_config_received_ns: u64,
    pub has_config_received_ns: bool,
    pub last_config_received_ns: u64,
    pub has_first_config_ack_generated_ns: bool,
    pub first_config_ack_generated_ns: u64,
    pub has_config_ack_ns: bool,
    pub last_config_ack_ns: u64,
    pub has_bind_verified_ns: bool,
    pub bind_verified_ns: u64,
    pub has_late_bind_ns: bool,
    pub late_bind_ns: u64,
    pub has_first_udp_sent_ns: bool,
    pub first_udp_sent_ns: u64,
    pub has_first_fallback_ns: bool,
    pub first_fallback_ns: u64,
    pub has_latest_fallback_ns: bool,
    pub latest_fallback_ns: u64,
    pub has_host_bind_timeout_ns: bool,
    pub host_bind_timeout_ns: u64,
    pub diag_video_stream_id: u32,
    pub diag_key_epoch: u8,
    pub prev_stream: PrevStreamLanSummary,
    pub udp_audio_active: bool,
    pub udp_audio_sent: u64,
}

impl Default for LanLinkMetrics {
    fn default() -> Self {
        Self {
            rtt_us: 0,
            jitter_us: 0,
            loss_ppm: 0,
            fec_recovered_frames: 0,
            unrecoverable_frames: 0,
            rx_bitrate_kbps: 0,
            target_bitrate_kbps: 0,
            udp_bound: false,
            fallback_tcp: false,
            udp_frames_sent: 0,
            tcp_fallback_frames: 0,
            udp_bytes_sent: 0,
            udp_data_bytes_sent: 0,
            udp_fec_bytes_sent: 0,
            udp_datagrams_sent: 0,
            udp_frames_failed: 0,
            udp_partial_bytes_sent: 0,
            fallback_no_bind_frames: 0,
            fallback_config_frames: 0,
            fallback_frame_too_large_frames: 0,
            fallback_session_gate_frames: 0,
            fallback_session_not_streaming: 0,
            fallback_session_pending_idr: 0,
            fallback_session_pending_tcp_bytes: 0,
            fallback_stream_mismatch_frames: 0,
            fallback_send_error_frames: 0,
            fallback_attempts: 0,
            fallback_tcp_queued_frames: 0,
            fallback_tcp_rejected_frames: 0,
            fallback_tcp_sent_frames: 0,
            fallback_resolved_attempts: 0,
            udp_open: false,
            udp_state: LanUdpState::Idle,
            first_fallback_reason: LanUdpFallbackReason::None,
            active_fallback_reason: LanUdpFallbackReason::None,
            latest_fallback_reason: LanUdpFallbackReason::None,
            host_bind_timeout_path: LanUdpBindTimeoutPath::None,
            udp_open_failed_events: 0,
            client_fallback_flag_events: 0,
            client_fallback_flag_after_fallback_events: 0,
            host_bind_timeout_events: 0,
            late_bind_events: 0,
            config_received_events: 0,
            config_ack_events: 0,
            config_ack_send_failed_events: 0,
            bind_verified_events: 0,
            fallback_udp_open_failed_frames: 0,
            fallback_client_flag_frames: 0,
            fallback_host_bind_timeout_frames: 0,
            has_diag_origin_ns: false,
            diag_origin_ns: 0,
            has_first_config_received_ns: false,
            first_config_received_ns: 0,
            has_config_received_ns: false,
            last_config_received_ns: 0,
            has_first_config_ack_generated_ns: false,
            first_config_ack_generated_ns: 0,
            has_config_ack_ns: false,
            last_config_ack_ns: 0,
            has_bind_verified_ns: false,
            bind_verified_ns: 0,
            has_late_bind_ns: false,
            late_bind_ns: 0,
            has_first_udp_sent_ns: false,
            first_udp_sent_ns: 0,
            has_first_fallback_ns: false,
            first_fallback_ns: 0,
            has_latest_fallback_ns: false,
            latest_fallback_ns: 0,
            has_host_bind_timeout_ns: false,
            host_bind_timeout_ns: 0,
            diag_video_stream_id: 1,
            diag_key_epoch: 0,
            prev_stream: PrevStreamLanSummary::default(),
            udp_audio_active: false,
            udp_audio_sent: 0,
        }
    }
}

/// Formats observation-only UDP lifecycle & fallback diagnostics (no keys/secrets).
#[must_use]
pub fn format_lan_udp_diagnostics(m: &LanLinkMetrics, external_origin_ns: Option<u64>) -> String {
    let origin = external_origin_ns.or(m.has_diag_origin_ns.then_some(m.diag_origin_ns));
    let rel_ms = |has: bool, ts: u64| -> i64 {
        match (origin, has) {
            (Some(o), true) => (ts.saturating_sub(o) / 1_000_000) as i64,
            _ => -1,
        }
    };
    let mut out = format!(
        "state={} stream={} epoch={} udp_open={} udp_bound={} fallback_tcp={} \
         first_reason={} active_reason={} latest_reason={} bind_timeout_path={} \
         udp_sent={} udp_failed={} udp_bytes={} data_bytes={} fec_bytes={} \
         fallback_attempts={} tcp_queued={} tcp_rejected={} no_bind={} cfg_fb={} \
         too_large={} gate={} cfg_rx={} cfg_ack={} bind_ok={} late_bind={} \
         first_cfg_ms={} first_ack_ms={} bind_ms={} first_udp_ms={} first_fb_ms={}",
        lan_udp_state_name(m.udp_state),
        m.diag_video_stream_id,
        m.diag_key_epoch,
        m.udp_open,
        m.udp_bound,
        m.fallback_tcp,
        lan_udp_fallback_reason_name(m.first_fallback_reason),
        lan_udp_fallback_reason_name(m.active_fallback_reason),
        lan_udp_fallback_reason_name(m.latest_fallback_reason),
        lan_udp_bind_timeout_path_name(m.host_bind_timeout_path),
        m.udp_frames_sent,
        m.udp_frames_failed,
        m.udp_bytes_sent,
        m.udp_data_bytes_sent,
        m.udp_fec_bytes_sent,
        m.fallback_attempts,
        m.fallback_tcp_queued_frames,
        m.fallback_tcp_rejected_frames,
        m.fallback_no_bind_frames,
        m.fallback_config_frames,
        m.fallback_frame_too_large_frames,
        m.fallback_session_gate_frames,
        m.config_received_events,
        m.config_ack_events,
        m.bind_verified_events,
        m.late_bind_events,
        rel_ms(m.has_first_config_received_ns, m.first_config_received_ns),
        rel_ms(
            m.has_first_config_ack_generated_ns,
            m.first_config_ack_generated_ns
        ),
        rel_ms(m.has_bind_verified_ns, m.bind_verified_ns),
        rel_ms(m.has_first_udp_sent_ns, m.first_udp_sent_ns),
        rel_ms(m.has_first_fallback_ns, m.first_fallback_ns),
    );
    if m.prev_stream.valid {
        out.push_str(&format!(
            " prev_stream={} prev_udp_sent={} prev_udp_bytes={} prev_tcp_queued={}",
            m.prev_stream.stream_id,
            m.prev_stream.udp_sent_frames,
            m.prev_stream.udp_bytes,
            m.prev_stream.fallback_tcp_queued,
        ));
    }
    out
}

/// Computes the absolute steady-clock deadline for shard `shard_index`.
#[must_use]
pub fn compute_lan_udp_shard_deadline(
    anchor: Instant,
    shard_index: usize,
    plan: LanUdpPacingPlan,
) -> Instant {
    if !plan.enabled || shard_index == 0 {
        return anchor;
    }
    anchor + Duration::from_micros(shard_index as u64 * u64::from(plan.interval_us))
}

/// Commits per-frame shard accounting into `metrics`.
pub fn finalize_lan_udp_frame_send_accounting(
    metrics: &mut LanLinkMetrics,
    acc: &LanUdpFrameSendAccounting,
) -> LanVideoSendOutcome {
    metrics.udp_bytes_sent = metrics.udp_bytes_sent.saturating_add(acc.sent_bytes);
    metrics.udp_data_bytes_sent = metrics
        .udp_data_bytes_sent
        .saturating_add(acc.sent_data_bytes);
    metrics.udp_fec_bytes_sent = metrics
        .udp_fec_bytes_sent
        .saturating_add(acc.sent_fec_bytes);
    metrics.udp_datagrams_sent = metrics
        .udp_datagrams_sent
        .saturating_add(acc.sent_datagrams);
    metrics.udp_partial_bytes_sent = metrics
        .udp_partial_bytes_sent
        .saturating_add(acc.partial_bytes);
    if acc.failed {
        metrics.udp_frames_failed = metrics.udp_frames_failed.saturating_add(1);
        metrics.fallback_send_error_frames = metrics.fallback_send_error_frames.saturating_add(1);
        metrics.fallback_attempts = metrics.fallback_attempts.saturating_add(1);
        LanVideoSendOutcome::FallbackToTcp
    } else {
        metrics.udp_frames_sent = metrics.udp_frames_sent.saturating_add(1);
        LanVideoSendOutcome::UdpSent
    }
}

/// Sends prepared UDP datagrams with per-shard steady-clock pacing.
pub fn send_lan_udp_paced_shards<SendFn, NowFn, SleepFn>(
    datagrams: &[Vec<u8>],
    data_shards: usize,
    pacing_interval_us: u32,
    mut send_shard: SendFn,
    mut now: NowFn,
    mut sleep_until: SleepFn,
) -> LanUdpFrameSendAccounting
where
    SendFn: FnMut(usize, &[u8]) -> IoResult,
    NowFn: FnMut() -> Instant,
    SleepFn: FnMut(Instant),
{
    let mut acc = LanUdpFrameSendAccounting::default();
    if datagrams.is_empty() {
        return acc;
    }
    let plan = compute_lan_udp_pacing_plan(datagrams.len(), pacing_interval_us);
    if !plan.enabled {
        for (i, dgram) in datagrams.iter().enumerate() {
            let res = send_shard(i, dgram);
            if !record_lan_udp_shard_result(&mut acc, i, data_shards, dgram, res) {
                break;
            }
        }
        return acc;
    }
    let anchor = now();
    for (i, dgram) in datagrams.iter().enumerate() {
        if i > 0 {
            let deadline = compute_lan_udp_shard_deadline(anchor, i, plan);
            if now() < deadline {
                sleep_until(deadline);
            }
        }
        let res = send_shard(i, dgram);
        if !record_lan_udp_shard_result(&mut acc, i, data_shards, dgram, res) {
            break;
        }
    }
    acc
}

/// Sends prepared UDP datagrams in micro-bursts of `burst_size`, sleeping only
/// between bursts to avoid piling up timer wake latency on high-refresh streams.
pub fn send_lan_udp_burst_paced_shards<SendFn, NowFn, SleepFn>(
    datagrams: &[Vec<u8>],
    data_shards: usize,
    pacing_interval_us: u32,
    burst_size: usize,
    mut send_shard: SendFn,
    mut now: NowFn,
    mut sleep_until: SleepFn,
) -> LanUdpFrameSendAccounting
where
    SendFn: FnMut(usize, &[u8]) -> IoResult,
    NowFn: FnMut() -> Instant,
    SleepFn: FnMut(Instant),
{
    let mut acc = LanUdpFrameSendAccounting::default();
    if datagrams.is_empty() {
        return acc;
    }
    let plan = compute_lan_udp_pacing_plan(datagrams.len(), pacing_interval_us);
    let effective_burst = if burst_size == 0 {
        K_LAN_PACING_BURST_SIZE
    } else {
        burst_size
    };
    if !plan.enabled {
        for (i, dgram) in datagrams.iter().enumerate() {
            let res = send_shard(i, dgram);
            if !record_lan_udp_shard_result(&mut acc, i, data_shards, dgram, res) {
                break;
            }
        }
        return acc;
    }
    let anchor = now();
    for (i, dgram) in datagrams.iter().enumerate() {
        if i > 0 && (i % effective_burst) == 0 {
            let deadline = compute_lan_udp_shard_deadline(anchor, i, plan);
            if now() < deadline {
                sleep_until(deadline);
            }
        }
        let res = send_shard(i, dgram);
        if !record_lan_udp_shard_result(&mut acc, i, data_shards, dgram, res) {
            break;
        }
    }
    acc
}

struct SenderState {
    in_flight_sends: usize,
    stopping: bool,
    udp: Option<Arc<UdpSocket>>,
    allow_loopback: bool,
    expected_peer_ip: String,
    max_shard_payload: usize,
    multi_block_enabled: bool,
    abr: LanAbrController,
    fec_mode: LanFecMode,
    video_stream_id: u32,
    key_epoch: u8,
    frame_seq: u32,
    fallback_tcp: bool,
    udp_bound: bool,
    udp_audio_negotiated: bool,
    local_udp_open_failed: bool,
    host_bind_timeout_latched: bool,
    late_bind_recorded: bool,
    current_fallback_reason: LanUdpFallbackReason,
    bound_peer_addr: Option<SocketAddr>,
    config_ack_ns: Option<u64>,
    runtime_udp_stall_since_ns: Option<u64>,
    last_udp_frame_sent_ns: Option<u64>,
    udp_frames_sent_since_rx_progress: u32,
    runtime_udp_stall_latched: bool,
    runtime_udp_stall_events: u64,
    pending_runtime_fallback_config: Option<LanVideoConfigMessage>,
    audio_seq: u32,
    prev_audio: Option<(u8, u32, u64, u64, AudioFrame)>,
    metrics: LanLinkMetrics,
}

impl SenderState {
    fn anchor_diag_origin(&mut self, now_ns: u64) {
        if !self.metrics.has_diag_origin_ns {
            self.metrics.has_diag_origin_ns = true;
            self.metrics.diag_origin_ns = now_ns;
        }
    }

    fn record_fallback(&mut self, reason: LanUdpFallbackReason, now_ns: u64) {
        self.anchor_diag_origin(now_ns);
        if self.metrics.first_fallback_reason == LanUdpFallbackReason::None {
            self.metrics.first_fallback_reason = reason;
            self.metrics.has_first_fallback_ns = true;
            self.metrics.first_fallback_ns = now_ns;
        }
        self.current_fallback_reason = reason;
        self.metrics.active_fallback_reason = reason;
        self.metrics.latest_fallback_reason = reason;
        self.metrics.has_latest_fallback_ns = true;
        self.metrics.latest_fallback_ns = now_ns;
    }

    fn refresh_udp_state(&mut self) {
        let udp_open = self.udp.is_some();
        self.metrics.udp_open = udp_open;
        self.metrics.udp_bound = self.udp_bound;
        self.metrics.fallback_tcp = self.fallback_tcp;
        self.metrics.diag_video_stream_id = self.video_stream_id;
        self.metrics.diag_key_epoch = self.key_epoch;
        self.metrics.active_fallback_reason = self.current_fallback_reason;
        self.metrics.udp_audio_active = !self.stopping
            && udp_open
            && self.udp_bound
            && !self.fallback_tcp
            && self.udp_audio_negotiated;
        self.metrics.udp_state = if !udp_open && self.local_udp_open_failed {
            LanUdpState::UdpOpenFailed
        } else if self.late_bind_recorded && self.udp_bound {
            LanUdpState::LateBindAfterFallback
        } else if self.fallback_tcp {
            match self.current_fallback_reason {
                LanUdpFallbackReason::HostBindTimeout => LanUdpState::FallbackHostBindTimeout,
                LanUdpFallbackReason::LocalUdpOpenFailed => LanUdpState::UdpOpenFailed,
                _ => LanUdpState::FallbackClientFlag,
            }
        } else if self.udp_bound {
            if self.metrics.udp_frames_sent > 0 {
                LanUdpState::UdpActive
            } else {
                LanUdpState::UdpBound
            }
        } else if self.config_ack_ns.is_some() {
            LanUdpState::AwaitingBind
        } else {
            LanUdpState::Idle
        };
    }

    fn check_bind_timeout(&mut self, now_ns: u64, path: LanUdpBindTimeoutPath) {
        if self.udp_bound || self.fallback_tcp || self.host_bind_timeout_latched {
            return;
        }
        let Some(ack_ns) = self.config_ack_ns else {
            return;
        };
        if now_ns.saturating_sub(ack_ns) < K_LAN_UDP_BIND_TIMEOUT_NS {
            return;
        }
        self.host_bind_timeout_latched = true;
        self.fallback_tcp = true;
        self.metrics.host_bind_timeout_events =
            self.metrics.host_bind_timeout_events.saturating_add(1);
        self.metrics.host_bind_timeout_path = path;
        if !self.metrics.has_host_bind_timeout_ns {
            self.metrics.has_host_bind_timeout_ns = true;
            self.metrics.host_bind_timeout_ns = now_ns;
        }
        self.record_fallback(LanUdpFallbackReason::HostBindTimeout, now_ns);
        self.refresh_udp_state();
    }

    fn clear_runtime_stall_window(&mut self) {
        self.runtime_udp_stall_since_ns = None;
        self.last_udp_frame_sent_ns = None;
        self.udp_frames_sent_since_rx_progress = 0;
    }

    fn note_udp_frame_sent(&mut self, now_ns: u64) {
        if self
            .last_udp_frame_sent_ns
            .is_some_and(|prev| now_ns.saturating_sub(prev) >= K_LAN_UDP_RUNTIME_STALL_TIMEOUT_NS)
        {
            // A long idle gap indicates a static desktop rather than continuous loss.
            self.runtime_udp_stall_since_ns = Some(now_ns);
            self.udp_frames_sent_since_rx_progress = 1;
        } else {
            if self.runtime_udp_stall_since_ns.is_none() {
                self.runtime_udp_stall_since_ns = Some(now_ns);
            }
            self.udp_frames_sent_since_rx_progress =
                self.udp_frames_sent_since_rx_progress.saturating_add(1);
        }
        self.last_udp_frame_sent_ns = Some(now_ns);
    }

    fn note_udp_rx_progress(&mut self) {
        self.runtime_udp_stall_since_ns = None;
        self.udp_frames_sent_since_rx_progress = 0;
    }

    fn build_runtime_fallback_config(&self) -> LanVideoConfigMessage {
        let udp_port = self
            .udp
            .as_ref()
            .and_then(|s| s.local_addr().ok())
            .map_or(0, |a| a.port());
        let max_shard_payload =
            (self.max_shard_payload as u16).clamp(K_LAN_MIN_SHARD_PAYLOAD, K_LAN_MAX_SHARD_PAYLOAD);
        LanVideoConfigMessage {
            version: K_LAN_VIDEO_CONFIG_ENCODING_VERSION,
            flags: K_LAN_VIDEO_CONFIG_FLAG_ACK | K_LAN_VIDEO_CONFIG_FLAG_FALLBACK_TCP,
            udp_port,
            max_shard_payload,
            fec_mode: self.fec_mode,
            key_epoch: self.key_epoch,
            video_stream_id: self.video_stream_id,
        }
    }

    fn check_runtime_udp_stall(&mut self, now_ns: u64) {
        if !self.udp_bound || self.fallback_tcp || self.runtime_udp_stall_latched {
            return;
        }
        let Some(since_ns) = self.runtime_udp_stall_since_ns else {
            return;
        };
        if self.udp_frames_sent_since_rx_progress < K_LAN_UDP_RUNTIME_STALL_MIN_FRAMES {
            return;
        }
        if now_ns.saturating_sub(since_ns) < K_LAN_UDP_RUNTIME_STALL_TIMEOUT_NS {
            return;
        }
        self.runtime_udp_stall_latched = true;
        self.runtime_udp_stall_events = self.runtime_udp_stall_events.saturating_add(1);
        self.fallback_tcp = true;
        self.udp_bound = false;
        self.bound_peer_addr = None;
        self.clear_runtime_stall_window();
        self.pending_runtime_fallback_config = Some(self.build_runtime_fallback_config());
        self.record_fallback(LanUdpFallbackReason::HostBindTimeout, now_ns);
        self.refresh_udp_state();
    }

    fn reset_stream_metrics(&mut self, stream_changed: bool) {
        let rtt_us = self.metrics.rtt_us;
        let jitter_us = self.metrics.jitter_us;
        let loss_ppm = self.metrics.loss_ppm;
        let rx_bitrate_kbps = self.metrics.rx_bitrate_kbps;
        let has_origin = self.metrics.has_diag_origin_ns;
        let origin_ns = self.metrics.diag_origin_ns;
        let udp_audio_sent = self.metrics.udp_audio_sent;
        let mut next_prev = self.metrics.prev_stream;
        if stream_changed {
            let has_activity = self.video_stream_id != 0
                || self.metrics.udp_frames_sent > 0
                || self.metrics.udp_bytes_sent > 0
                || self.metrics.fallback_attempts > 0
                || self.metrics.config_received_events > 0
                || self.metrics.bind_verified_events > 0;
            if has_activity {
                next_prev = PrevStreamLanSummary {
                    valid: true,
                    stream_id: self.video_stream_id,
                    udp_sent_frames: self.metrics.udp_frames_sent,
                    udp_bytes: self.metrics.udp_bytes_sent,
                    fallback_tcp_queued: self.metrics.fallback_tcp_queued_frames,
                    fallback_frame_too_large: self.metrics.fallback_frame_too_large_frames,
                    fallback_no_bind: self.metrics.fallback_no_bind_frames,
                    fallback_session_gate: self.metrics.fallback_session_gate_frames,
                    fallback_session_pending_tcp_bytes: self
                        .metrics
                        .fallback_session_pending_tcp_bytes,
                    cfg_rx: self.metrics.config_received_events,
                    bind_ok: self.metrics.bind_verified_events,
                    first_cfg_ms: if has_origin && self.metrics.has_first_config_received_ns {
                        (self
                            .metrics
                            .first_config_received_ns
                            .saturating_sub(origin_ns)
                            / 1_000_000) as i64
                    } else {
                        -1
                    },
                    bind_ms: if has_origin && self.metrics.has_bind_verified_ns {
                        (self.metrics.bind_verified_ns.saturating_sub(origin_ns) / 1_000_000) as i64
                    } else {
                        -1
                    },
                };
            }
        }
        let keep_active_fallback = !stream_changed
            && (self.fallback_tcp || (self.local_udp_open_failed && self.udp.is_none()));
        if !keep_active_fallback {
            self.current_fallback_reason = LanUdpFallbackReason::None;
            self.host_bind_timeout_latched = false;
            self.late_bind_recorded = false;
            self.runtime_udp_stall_latched = false;
            self.pending_runtime_fallback_config = None;
        }
        if stream_changed {
            self.clear_runtime_stall_window();
        }
        self.metrics = LanLinkMetrics {
            rtt_us,
            jitter_us,
            loss_ppm,
            rx_bitrate_kbps,
            target_bitrate_kbps: self.abr.target_bitrate_kbps(),
            udp_bound: self.udp_bound,
            fallback_tcp: self.fallback_tcp,
            has_diag_origin_ns: has_origin,
            diag_origin_ns: origin_ns,
            prev_stream: next_prev,
            udp_audio_sent,
            ..Default::default()
        };
        self.refresh_udp_state();
    }
}

/// Per-session UDP/RS-FEC video sender with DMBD bind authentication, automatic
/// TCP fallback, and `0x1C LanTransportFeedback` AIMD bitrate control.
pub struct LanUdpVideoSender {
    udp_key: [u8; AEAD_KEY_SIZE],
    session_nonce: u32,
    configured_max_bitrate_kbps: u32,
    stopping_flag: AtomicBool,
    fragmenter: Mutex<LanVideoFragmenter>,
    state: Mutex<SenderState>,
    send_done_cv: Condvar,
}

impl Drop for LanUdpVideoSender {
    fn drop(&mut self) {
        self.stop();
        secure_zero(&mut self.udp_key);
    }
}

impl LanUdpVideoSender {
    #[must_use]
    pub fn new(
        udp_video_key: [u8; AEAD_KEY_SIZE],
        session_nonce: u32,
        initial_bitrate_kbps: u32,
        max_bitrate_kbps: u32,
        min_bitrate_kbps: u32,
    ) -> Self {
        let abr = LanAbrController::new(initial_bitrate_kbps, max_bitrate_kbps, min_bitrate_kbps);
        let target = abr.target_bitrate_kbps();
        let fragmenter = LanVideoFragmenter::new(
            udp_video_key,
            session_nonce,
            1,
            0,
            deskmate_protocol::lan_video::K_DEFAULT_LAN_SHARD_PAYLOAD,
        );
        let metrics = LanLinkMetrics {
            target_bitrate_kbps: target,
            ..Default::default()
        };
        Self {
            udp_key: udp_video_key,
            session_nonce,
            configured_max_bitrate_kbps: max_bitrate_kbps.max(1000),
            stopping_flag: AtomicBool::new(false),
            fragmenter: Mutex::new(fragmenter),
            state: Mutex::new(SenderState {
                in_flight_sends: 0,
                stopping: false,
                udp: None,
                allow_loopback: false,
                expected_peer_ip: String::new(),
                max_shard_payload: deskmate_protocol::lan_video::K_DEFAULT_LAN_SHARD_PAYLOAD,
                multi_block_enabled: false,
                abr,
                fec_mode: LanFecMode::Auto,
                video_stream_id: 1,
                key_epoch: 0,
                frame_seq: 0,
                fallback_tcp: false,
                udp_bound: false,
                udp_audio_negotiated: false,
                local_udp_open_failed: false,
                host_bind_timeout_latched: false,
                late_bind_recorded: false,
                current_fallback_reason: LanUdpFallbackReason::None,
                bound_peer_addr: None,
                config_ack_ns: None,
                runtime_udp_stall_since_ns: None,
                last_udp_frame_sent_ns: None,
                udp_frames_sent_since_rx_progress: 0,
                runtime_udp_stall_latched: false,
                runtime_udp_stall_events: 0,
                pending_runtime_fallback_config: None,
                audio_seq: 0,
                prev_audio: None,
                metrics,
            }),
            send_done_cv: Condvar::new(),
        }
    }

    pub fn start(
        &self,
        preferred_udp_port: u16,
        allow_loopback: bool,
        bind_ip: &str,
    ) -> Result<(), String> {
        self.stop();
        let ip: IpAddr = if bind_ip.trim().is_empty() {
            IpAddr::V4(Ipv4Addr::UNSPECIFIED)
        } else {
            bind_ip
                .trim()
                .parse()
                .map_err(|_| format!("invalid UDP bind IP: {bind_ip}"))?
        };
        let sock = UdpSocket::bind_with_options(
            SocketAddr::new(ip, preferred_udp_port),
            false,
            allow_loopback,
            true,
        )
        .or_else(|_| {
            // Fall back to OS-assigned ephemeral UDP port if preferred port is busy.
            UdpSocket::bind_with_options(SocketAddr::new(ip, 0), false, allow_loopback, true)
        });
        let mut st = self.state.lock().unwrap_or_else(|e| e.into_inner());
        self.stopping_flag.store(false, Ordering::Release);
        st.stopping = false;
        match sock {
            Ok(s) => {
                st.udp = Some(Arc::new(s));
                st.allow_loopback = allow_loopback;
                st.local_udp_open_failed = false;
                st.refresh_udp_state();
                Ok(())
            }
            Err(e) => {
                st.udp = None;
                st.local_udp_open_failed = true;
                st.metrics.udp_open_failed_events =
                    st.metrics.udp_open_failed_events.saturating_add(1);
                st.refresh_udp_state();
                Err(format!("failed to bind UDP video socket: {e}"))
            }
        }
    }

    pub fn stop(&self) {
        self.stopping_flag.store(true, Ordering::Release);
        let mut st = self.state.lock().unwrap_or_else(|e| e.into_inner());
        st.stopping = true;
        if let Some(udp) = st.udp.as_ref() {
            udp.shutdown_for_interrupt();
        }
        while st.in_flight_sends > 0 {
            st = self.send_done_cv.wait(st).unwrap();
        }
        st.udp = None;
        st.udp_bound = false;
        st.bound_peer_addr = None;
        st.clear_runtime_stall_window();
        st.runtime_udp_stall_latched = false;
        st.pending_runtime_fallback_config = None;
        st.refresh_udp_state();
    }

    #[must_use]
    pub fn is_open(&self) -> bool {
        self.state
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .udp
            .is_some()
    }

    #[must_use]
    pub fn local_port(&self) -> u16 {
        self.state
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .udp
            .as_ref()
            .and_then(|s| s.local_addr().ok())
            .map_or(0, |a| a.port())
    }

    pub fn set_expected_peer_ip(&self, peer_ip: String) {
        self.state
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .expected_peer_ip = peer_ip;
    }

    pub fn reset_binding(&self) {
        let mut st = self.state.lock().unwrap_or_else(|e| e.into_inner());
        st.udp_bound = false;
        st.bound_peer_addr = None;
        st.clear_runtime_stall_window();
        st.runtime_udp_stall_latched = false;
        st.pending_runtime_fallback_config = None;
        st.refresh_udp_state();
    }

    pub fn handle_video_config(
        &self,
        request: &LanVideoConfigMessage,
        now_ns: u64,
    ) -> LanVideoConfigMessage {
        let mut st = self.state.lock().unwrap_or_else(|e| e.into_inner());
        let shard_payload = if request.max_shard_payload == 0 {
            K_DEFAULT_LAN_SHARD_PAYLOAD as u16
        } else {
            request.max_shard_payload
        }
        .clamp(K_LAN_MIN_SHARD_PAYLOAD, K_LAN_MAX_SHARD_PAYLOAD);
        let stream_changed = request.video_stream_id != 0
            && st.video_stream_id != 0
            && (request.video_stream_id != st.video_stream_id || request.key_epoch != st.key_epoch);
        if stream_changed {
            st.reset_stream_metrics(true);
            st.prev_audio = None;
        }
        if request.video_stream_id != 0 {
            st.video_stream_id = request.video_stream_id;
        }
        st.fec_mode = request.fec_mode;
        st.key_epoch = request.key_epoch;
        st.max_shard_payload = shard_payload as usize;

        st.anchor_diag_origin(now_ns);
        st.metrics.config_received_events = st.metrics.config_received_events.saturating_add(1);
        if !st.metrics.has_first_config_received_ns {
            st.metrics.has_first_config_received_ns = true;
            st.metrics.first_config_received_ns = now_ns;
        }
        st.metrics.has_config_received_ns = true;
        st.metrics.last_config_received_ns = now_ns;

        let client_requested_tcp = (request.flags & K_LAN_VIDEO_CONFIG_FLAG_FALLBACK_TCP) != 0;
        let client_multi_block = (request.flags & K_LAN_VIDEO_CONFIG_FLAG_MULTI_BLOCK_UDP) != 0;
        let client_udp_audio = (request.flags & K_LAN_VIDEO_CONFIG_FLAG_UDP_AUDIO) != 0;
        let had_prior_fallback = !stream_changed
            && (st.fallback_tcp || st.current_fallback_reason != LanUdpFallbackReason::None);
        st.fallback_tcp = client_requested_tcp;
        let udp_open = st.udp.is_some();
        let enable_multi_block = client_multi_block && !st.fallback_tcp && udp_open;
        let enable_udp_audio = client_udp_audio && !st.fallback_tcp && udp_open;
        st.udp_audio_negotiated = enable_udp_audio;
        st.multi_block_enabled = enable_multi_block;
        if client_requested_tcp {
            st.metrics.client_fallback_flag_events =
                st.metrics.client_fallback_flag_events.saturating_add(1);
            if had_prior_fallback {
                st.metrics.client_fallback_flag_after_fallback_events = st
                    .metrics
                    .client_fallback_flag_after_fallback_events
                    .saturating_add(1);
            }
            st.clear_runtime_stall_window();
            st.pending_runtime_fallback_config = None;
            st.record_fallback(LanUdpFallbackReason::ClientFallbackTcpFlag, now_ns);
        } else if !udp_open {
            st.clear_runtime_stall_window();
            st.pending_runtime_fallback_config = None;
            st.record_fallback(LanUdpFallbackReason::LocalUdpOpenFailed, now_ns);
        } else {
            st.current_fallback_reason = LanUdpFallbackReason::None;
            st.host_bind_timeout_latched = false;
            st.late_bind_recorded = false;
            st.runtime_udp_stall_latched = false;
            st.pending_runtime_fallback_config = None;
            st.clear_runtime_stall_window();
        }
        if !st.fallback_tcp && !st.udp_bound {
            st.config_ack_ns = Some(now_ns);
        }

        let mut flags = K_LAN_VIDEO_CONFIG_FLAG_ACK;
        if st.fallback_tcp || !udp_open {
            flags |= K_LAN_VIDEO_CONFIG_FLAG_FALLBACK_TCP;
        } else {
            if enable_multi_block {
                flags |= K_LAN_VIDEO_CONFIG_FLAG_MULTI_BLOCK_UDP;
            }
            if enable_udp_audio {
                flags |= K_LAN_VIDEO_CONFIG_FLAG_UDP_AUDIO;
            }
        }
        let udp_port = st
            .udp
            .as_ref()
            .and_then(|s| s.local_addr().ok())
            .map_or(0, |a| a.port());
        st.metrics.config_ack_events = st.metrics.config_ack_events.saturating_add(1);
        if !st.metrics.has_first_config_ack_generated_ns {
            st.metrics.has_first_config_ack_generated_ns = true;
            st.metrics.first_config_ack_generated_ns = now_ns;
        }
        st.metrics.has_config_ack_ns = true;
        st.metrics.last_config_ack_ns = now_ns;
        st.refresh_udp_state();

        LanVideoConfigMessage {
            version: K_LAN_VIDEO_CONFIG_ENCODING_VERSION,
            flags,
            udp_port,
            max_shard_payload: shard_payload,
            fec_mode: st.fec_mode,
            key_epoch: st.key_epoch,
            video_stream_id: st.video_stream_id,
        }
    }

    pub fn pump_bind_packets(&self, now_ns: u64) -> bool {
        let mut st = self.state.lock().unwrap_or_else(|e| e.into_inner());
        let Some(udp) = st.udp.clone() else {
            return false;
        };
        let mut newly_bound = false;
        let mut buf = [0u8; 256];
        for _ in 0..32 {
            let Ok(Some((len, peer_addr))) = udp.recv_from(&mut buf) else {
                break;
            };
            let peer_ip = peer_addr.ip().to_string();
            if !st.expected_peer_ip.is_empty() && peer_ip != st.expected_peer_ip {
                continue;
            }
            if st.udp_bound && st.bound_peer_addr != Some(peer_addr) {
                continue;
            }
            if verify_udp_bind_packet(&self.udp_key, self.session_nonce, &buf[..len]) {
                st.udp_bound = true;
                st.bound_peer_addr = Some(peer_addr);
                newly_bound = true;
                st.anchor_diag_origin(now_ns);
                st.metrics.bind_verified_events = st.metrics.bind_verified_events.saturating_add(1);
                if !st.metrics.has_bind_verified_ns {
                    st.metrics.has_bind_verified_ns = true;
                    st.metrics.bind_verified_ns = now_ns;
                }
                if st.fallback_tcp {
                    st.metrics.late_bind_events = st.metrics.late_bind_events.saturating_add(1);
                    st.late_bind_recorded = true;
                    if !st.metrics.has_late_bind_ns {
                        st.metrics.has_late_bind_ns = true;
                        st.metrics.late_bind_ns = now_ns;
                    }
                }
                st.refresh_udp_state();
            }
        }
        st.check_bind_timeout(now_ns, LanUdpBindTimeoutPath::PumpBindPackets);
        st.check_runtime_udp_stall(now_ns);
        newly_bound
    }

    pub fn on_transport_feedback(&self, feedback: &LanTransportFeedbackMessage) -> u32 {
        let mut st = self.state.lock().unwrap_or_else(|e| e.into_inner());
        if feedback.rx_bitrate_kbps > 0 || feedback.fec_recovered_frames > 0 {
            st.note_udp_rx_progress();
        }
        let target = st.abr.update(feedback);
        st.metrics.rtt_us = feedback.rtt_us;
        st.metrics.jitter_us = feedback.jitter_us;
        st.metrics.loss_ppm = feedback.loss_ppm;
        st.metrics.fec_recovered_frames = st
            .metrics
            .fec_recovered_frames
            .saturating_add(feedback.fec_recovered_frames);
        st.metrics.unrecoverable_frames = st
            .metrics
            .unrecoverable_frames
            .saturating_add(feedback.unrecoverable_frames);
        st.metrics.rx_bitrate_kbps = feedback.rx_bitrate_kbps;
        st.metrics.target_bitrate_kbps = target;
        target
    }

    pub fn set_max_bitrate_kbps(&self, max_bitrate_kbps: u32) {
        let mut st = self.state.lock().unwrap_or_else(|e| e.into_inner());
        if st.abr.max_bitrate_kbps() == max_bitrate_kbps {
            return;
        }
        st.abr.set_max_bitrate_kbps(max_bitrate_kbps);
        st.metrics.target_bitrate_kbps = st.abr.target_bitrate_kbps();
    }

    pub fn set_stream_bitrate_limit_mbps(&self, max_mbps: u16) {
        let limit = if max_mbps == 0 {
            self.configured_max_bitrate_kbps
        } else {
            self.configured_max_bitrate_kbps
                .min(u32::from(max_mbps).saturating_mul(1000))
        };
        self.set_max_bitrate_kbps(limit);
    }

    pub fn try_send_session_frame<I, C, B>(
        &self,
        session: &HostSession<I, C, B>,
        annex_b_frame: &[u8],
        timestamp_us: u64,
        is_keyframe: bool,
        now_ns: u64,
    ) -> LanVideoSendOutcome
    where
        I: ByteIo,
        C: MonotonicClock + Clone,
        B: HostBoundary,
    {
        let stream = session.active_video_stream();
        let not_streaming = session.state() != SessionState::Streaming || stream.is_none();
        let pending_idr = session.pending_idr_request().is_some();
        let pending_tcp_bytes = session.pending_video_bytes() != 0;
        if not_streaming || pending_idr || pending_tcp_bytes {
            let mut st = self.state.lock().unwrap_or_else(|e| e.into_inner());
            st.metrics.fallback_session_gate_frames =
                st.metrics.fallback_session_gate_frames.saturating_add(1);
            if not_streaming {
                st.metrics.fallback_session_not_streaming =
                    st.metrics.fallback_session_not_streaming.saturating_add(1);
            }
            if pending_idr {
                st.metrics.fallback_session_pending_idr =
                    st.metrics.fallback_session_pending_idr.saturating_add(1);
            }
            if pending_tcp_bytes {
                st.metrics.fallback_session_pending_tcp_bytes = st
                    .metrics
                    .fallback_session_pending_tcp_bytes
                    .saturating_add(1);
            }
            st.metrics.fallback_attempts = st.metrics.fallback_attempts.saturating_add(1);
            return LanVideoSendOutcome::FallbackToTcp;
        }
        {
            let mut st = self.state.lock().unwrap_or_else(|e| e.into_inner());
            if stream.map(|s| s.video_stream_id) != Some(st.video_stream_id) {
                st.metrics.fallback_stream_mismatch_frames =
                    st.metrics.fallback_stream_mismatch_frames.saturating_add(1);
                st.metrics.fallback_attempts = st.metrics.fallback_attempts.saturating_add(1);
                return LanVideoSendOutcome::FallbackToTcp;
            }
        }
        self.send_video_frame(annex_b_frame, timestamp_us, is_keyframe, false, now_ns)
    }

    pub fn send_video_frame(
        &self,
        annex_b_frame: &[u8],
        timestamp_us: u64,
        is_keyframe: bool,
        is_recovery_idr: bool,
        now_ns: u64,
    ) -> LanVideoSendOutcome {
        self.send_video_frame_with_drop_filter(
            annex_b_frame,
            timestamp_us,
            is_keyframe,
            is_recovery_idr,
            now_ns,
            None,
        )
    }

    /// Sends an Annex-B video frame with an optional shard-drop predicate
    /// (useful for tests verifying FEC recovery over real loopback UDP).
    pub fn send_video_frame_with_drop_filter(
        &self,
        annex_b_frame: &[u8],
        timestamp_us: u64,
        is_keyframe: bool,
        is_recovery_idr: bool,
        now_ns: u64,
        mut should_drop_shard: Option<&mut dyn FnMut(usize) -> bool>,
    ) -> LanVideoSendOutcome {
        let (
            udp,
            seq,
            loss_ppm,
            fec_mode,
            peer_addr,
            max_shard_payload,
            video_stream_id,
            key_epoch,
            multi_block_enabled,
        ) = {
            let mut st = self.state.lock().unwrap_or_else(|e| e.into_inner());
            st.check_bind_timeout(now_ns, LanUdpBindTimeoutPath::SendVideoFrame);
            let Some(udp) = st.udp.clone() else {
                st.metrics.fallback_no_bind_frames =
                    st.metrics.fallback_no_bind_frames.saturating_add(1);
                st.metrics.fallback_udp_open_failed_frames =
                    st.metrics.fallback_udp_open_failed_frames.saturating_add(1);
                if st.local_udp_open_failed && !st.metrics.has_first_fallback_ns {
                    st.record_fallback(LanUdpFallbackReason::LocalUdpOpenFailed, now_ns);
                }
                st.metrics.fallback_attempts = st.metrics.fallback_attempts.saturating_add(1);
                st.refresh_udp_state();
                return LanVideoSendOutcome::FallbackToTcp;
            };
            if st.stopping || !st.udp_bound || st.fallback_tcp {
                if st.fallback_tcp {
                    st.metrics.fallback_config_frames =
                        st.metrics.fallback_config_frames.saturating_add(1);
                    match st.current_fallback_reason {
                        LanUdpFallbackReason::LocalUdpOpenFailed => {
                            st.metrics.fallback_udp_open_failed_frames =
                                st.metrics.fallback_udp_open_failed_frames.saturating_add(1);
                        }
                        LanUdpFallbackReason::ClientFallbackTcpFlag => {
                            st.metrics.fallback_client_flag_frames =
                                st.metrics.fallback_client_flag_frames.saturating_add(1);
                        }
                        LanUdpFallbackReason::HostBindTimeout => {
                            st.metrics.fallback_host_bind_timeout_frames = st
                                .metrics
                                .fallback_host_bind_timeout_frames
                                .saturating_add(1);
                        }
                        LanUdpFallbackReason::None => {}
                    }
                } else {
                    st.metrics.fallback_no_bind_frames =
                        st.metrics.fallback_no_bind_frames.saturating_add(1);
                }
                st.metrics.fallback_attempts = st.metrics.fallback_attempts.saturating_add(1);
                st.refresh_udp_state();
                return LanVideoSendOutcome::FallbackToTcp;
            }
            let Some(peer_addr) = st.bound_peer_addr else {
                st.metrics.fallback_no_bind_frames =
                    st.metrics.fallback_no_bind_frames.saturating_add(1);
                st.metrics.fallback_attempts = st.metrics.fallback_attempts.saturating_add(1);
                return LanVideoSendOutcome::FallbackToTcp;
            };
            st.frame_seq = st.frame_seq.wrapping_add(1);
            st.in_flight_sends += 1;
            (
                udp,
                st.frame_seq,
                st.metrics.loss_ppm,
                st.fec_mode,
                peer_addr,
                st.max_shard_payload,
                st.video_stream_id,
                st.key_epoch,
                st.multi_block_enabled,
            )
        };

        // Run RS-FEC + ChaCha20 fragmentation under the dedicated `fragmenter` mutex
        // so `self.state` stays free for audio, bind packets, feedback, and metrics.
        let frag = {
            let mut fragmenter = self.fragmenter.lock().unwrap_or_else(|e| e.into_inner());
            fragmenter.set_max_shard_payload(max_shard_payload);
            fragmenter.update_stream(video_stream_id, key_epoch);
            fragmenter.set_multi_block_enabled(multi_block_enabled);
            fragmenter.fragment_and_encrypt(
                annex_b_frame,
                seq,
                timestamp_us,
                is_keyframe,
                is_recovery_idr,
                loss_ppm,
                fec_mode,
            )
        };

        if frag.status != LanFragmentStatus::Ok {
            let mut st = self.state.lock().unwrap_or_else(|e| e.into_inner());
            st.in_flight_sends = st.in_flight_sends.saturating_sub(1);
            if st.in_flight_sends == 0 {
                self.send_done_cv.notify_all();
            }
            st.metrics.fallback_attempts = st.metrics.fallback_attempts.saturating_add(1);
            if frag.status == LanFragmentStatus::ExceedsUdpBlockLimit {
                st.metrics.fallback_frame_too_large_frames =
                    st.metrics.fallback_frame_too_large_frames.saturating_add(1);
                return LanVideoSendOutcome::FallbackToTcp;
            }
            st.metrics.fallback_send_error_frames =
                st.metrics.fallback_send_error_frames.saturating_add(1);
            return LanVideoSendOutcome::Error;
        }

        let data_shards = if frag.total_data_shards != 0 {
            frag.total_data_shards as usize
        } else {
            frag.data_shards as usize
        };
        let datagrams = frag.datagrams;
        let pacing_us = frag.pacing_interval_us;

        let acc = send_lan_udp_burst_paced_shards(
            &datagrams,
            data_shards,
            pacing_us,
            K_LAN_PACING_BURST_SIZE,
            |idx, dgram| {
                if self.stopping_flag.load(Ordering::Acquire) {
                    return IoResult::closed();
                }
                if let Some(drop_fn) = should_drop_shard.as_deref_mut() {
                    if drop_fn(idx) {
                        return IoResult::ok(dgram.len());
                    }
                }
                match udp.send_to(dgram, peer_addr) {
                    Ok(n) => IoResult::ok(n),
                    Err(e) if e.kind() == std::io::ErrorKind::WouldBlock => IoResult::would_block(),
                    Err(_) => IoResult::error(),
                }
            },
            Instant::now,
            |deadline| {
                let now = Instant::now();
                if deadline > now {
                    thread::sleep(deadline - now);
                }
            },
        );

        let mut st = self.state.lock().unwrap_or_else(|e| e.into_inner());
        st.in_flight_sends = st.in_flight_sends.saturating_sub(1);
        if st.in_flight_sends == 0 {
            self.send_done_cv.notify_all();
        }
        let outcome = finalize_lan_udp_frame_send_accounting(&mut st.metrics, &acc);
        if outcome == LanVideoSendOutcome::UdpSent {
            if !st.metrics.has_first_udp_sent_ns {
                st.anchor_diag_origin(now_ns);
                st.metrics.has_first_udp_sent_ns = true;
                st.metrics.first_udp_sent_ns = now_ns;
                st.refresh_udp_state();
            }
            st.note_udp_frame_sent(now_ns);
            st.check_runtime_udp_stall(now_ns);
        }
        outcome
    }

    #[must_use]
    pub fn udp_audio_active(&self) -> bool {
        let st = self.state.lock().unwrap_or_else(|e| e.into_inner());
        !st.stopping
            && st.udp.is_some()
            && st.udp_bound
            && !st.fallback_tcp
            && st.udp_audio_negotiated
    }

    pub fn send_audio_frame(&self, frame: &AudioFrame, timestamp_us: u64, now_ns: u64) -> bool {
        let (udp, peer_addr, primary_dgram, redundant_dgram) = {
            let mut st = self.state.lock().unwrap_or_else(|e| e.into_inner());
            if st.stopping || !st.udp_bound || st.fallback_tcp || !st.udp_audio_negotiated {
                return false;
            }
            let (Some(udp), Some(peer_addr)) = (st.udp.clone(), st.bound_peer_addr) else {
                return false;
            };
            let seq = st.audio_seq.wrapping_add(1);
            let Some(primary) = encrypt_lan_udp_audio_datagram(
                &self.udp_key,
                self.session_nonce,
                st.key_epoch,
                seq,
                false,
                timestamp_us,
                frame,
            ) else {
                return false;
            };
            let redundant = st.prev_audio.as_ref().and_then(
                |(prev_ep, prev_seq, prev_ts, prev_ns, prev_frame)| {
                    if *prev_ep == st.key_epoch
                        && prev_seq.wrapping_add(1) == seq
                        && now_ns >= *prev_ns
                        && now_ns.saturating_sub(*prev_ns) <= K_LAN_UDP_AUDIO_REDUNDANCY_MAX_GAP_NS
                    {
                        encrypt_lan_udp_audio_datagram(
                            &self.udp_key,
                            self.session_nonce,
                            st.key_epoch,
                            *prev_seq,
                            true,
                            *prev_ts,
                            prev_frame,
                        )
                    } else {
                        None
                    }
                },
            );
            st.audio_seq = seq;
            st.prev_audio = Some((st.key_epoch, seq, timestamp_us, now_ns, frame.clone()));
            st.in_flight_sends += 1;
            (udp, peer_addr, primary, redundant)
        };

        let ok = if self.stopping_flag.load(Ordering::Acquire) {
            false
        } else {
            let primary_ok = udp
                .send_to(&primary_dgram, peer_addr)
                .is_ok_and(|n| n == primary_dgram.len());
            if primary_ok {
                if let Some(ref red) = redundant_dgram {
                    if !self.stopping_flag.load(Ordering::Acquire) {
                        let _ = udp.send_to(red, peer_addr);
                    }
                }
            }
            primary_ok
        };

        let mut st = self.state.lock().unwrap_or_else(|e| e.into_inner());
        st.in_flight_sends = st.in_flight_sends.saturating_sub(1);
        if st.in_flight_sends == 0 {
            self.send_done_cv.notify_all();
        }
        if ok {
            st.metrics.udp_audio_sent = st.metrics.udp_audio_sent.saturating_add(1);
        }
        ok
    }

    #[must_use]
    pub fn is_udp_bound(&self) -> bool {
        self.state
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .udp_bound
    }

    #[must_use]
    pub fn is_fallback_tcp(&self) -> bool {
        self.state
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .fallback_tcp
    }

    #[must_use]
    pub fn is_runtime_udp_stalled(&self) -> bool {
        self.state
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .runtime_udp_stall_latched
    }

    #[must_use]
    pub fn runtime_udp_stall_events(&self) -> u64 {
        self.state
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .runtime_udp_stall_events
    }

    pub fn take_pending_fallback_config(&self) -> Option<LanVideoConfigMessage> {
        self.state
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .pending_runtime_fallback_config
            .take()
    }

    #[must_use]
    pub fn metrics(&self) -> LanLinkMetrics {
        self.state
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .metrics
            .clone()
    }

    pub fn reset_stream_metrics(&self) {
        self.state
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .reset_stream_metrics(false);
    }

    pub fn record_config_ack_send_failed(&self) {
        let mut st = self.state.lock().unwrap_or_else(|e| e.into_inner());
        st.metrics.config_ack_send_failed_events =
            st.metrics.config_ack_send_failed_events.saturating_add(1);
    }

    pub fn record_tcp_fallback_queued(&self, queued: bool) {
        let mut st = self.state.lock().unwrap_or_else(|e| e.into_inner());
        if queued {
            st.metrics.fallback_tcp_queued_frames =
                st.metrics.fallback_tcp_queued_frames.saturating_add(1);
        } else {
            st.metrics.fallback_tcp_rejected_frames =
                st.metrics.fallback_tcp_rejected_frames.saturating_add(1);
        }
        if st.metrics.fallback_attempts > st.metrics.fallback_resolved_attempts {
            st.metrics.fallback_resolved_attempts =
                st.metrics.fallback_resolved_attempts.saturating_add(1);
        }
        st.metrics.fallback_tcp_sent_frames = st.metrics.fallback_tcp_queued_frames;
        st.metrics.tcp_fallback_frames = st.metrics.fallback_tcp_queued_frames;
    }

    pub fn record_tcp_fallback_sent(&self, sent: bool) {
        self.record_tcp_fallback_queued(sent);
    }
}

/// Authenticated LAN client returned by [`LanHostServer`] / [`LanHostService`],
/// ready to be wrapped in a `HostSession` on any thread (`Send`).
pub struct AcceptedLanPeer {
    pub tcp_io: Option<TcpByteIo>,
    pub k_tcp_h2c: [u8; AEAD_KEY_SIZE],
    pub k_tcp_c2h: [u8; AEAD_KEY_SIZE],
    pub udp_video: Arc<LanUdpVideoSender>,
    pub peer: LanPeerIdentity,
    pub peer_ip: String,
    pub session_nonce: u32,
    pub handshake_mode: LanHandshakeMode,
}

impl Drop for AcceptedLanPeer {
    fn drop(&mut self) {
        secure_zero(&mut self.k_tcp_h2c);
        secure_zero(&mut self.k_tcp_c2h);
    }
}

impl AcceptedLanPeer {
    /// Constructs the host-side AEAD record stream (`TX = k_tcp_h2c`, `RX = k_tcp_c2h`)
    /// by taking ownership of the accepted TCP socket and zeroing key material.
    pub fn take_encrypted_io(&mut self) -> Option<EncryptedByteIo<TcpByteIo>> {
        let tcp_io = self.tcp_io.take()?;
        let k_h2c = self.k_tcp_h2c;
        let k_c2h = self.k_tcp_c2h;
        secure_zero(&mut self.k_tcp_h2c);
        secure_zero(&mut self.k_tcp_c2h);
        Some(EncryptedByteIo::new(
            tcp_io,
            k_h2c,
            k_c2h,
            self.session_nonce,
        ))
    }

    /// Consumes this accepted peer into its host-side encrypted TCP stream,
    /// UDP video sender, peer identity, IP, session nonce, and handshake mode.
    #[must_use]
    pub fn into_parts(
        mut self,
    ) -> (
        EncryptedByteIo<TcpByteIo>,
        Arc<LanUdpVideoSender>,
        LanPeerIdentity,
        String,
        u32,
        LanHandshakeMode,
    ) {
        let enc = self
            .take_encrypted_io()
            .expect("AcceptedLanPeer tcp_io was already taken");
        (
            enc,
            Arc::clone(&self.udp_video),
            self.peer.clone(),
            self.peer_ip.clone(),
            self.session_nonce,
            self.handshake_mode,
        )
    }
}

#[derive(Debug, Clone)]
pub struct LanHostServerConfig {
    pub tcp_port: u16,
    pub udp_video_port: u16,
    pub host_name: String,
    pub host_platform: ClientPlatform,
    pub allow_loopback: bool,
    pub bind_ip: String,
    pub pbkdf2_iterations: u32,
    pub initial_bitrate_kbps: u32,
    pub max_bitrate_kbps: u32,
    pub min_bitrate_kbps: u32,
}

impl Default for LanHostServerConfig {
    fn default() -> Self {
        Self {
            tcp_port: K_DEFAULT_LAN_CONTROL_PORT,
            udp_video_port: K_DEFAULT_LAN_VIDEO_UDP_PORT,
            host_name: String::new(),
            host_platform: ClientPlatform::Unknown,
            allow_loopback: false,
            bind_ip: String::new(),
            pbkdf2_iterations: K_DEFAULT_PIN_PBKDF2_ITERATIONS,
            initial_bitrate_kbps: 24_000,
            max_bitrate_kbps: 80_000,
            min_bitrate_kbps: 6_000,
        }
    }
}

struct PrefixedByteIo<'a> {
    inner: &'a mut TcpByteIo,
    prefix: &'a mut Vec<u8>,
    offset: &'a mut usize,
}

impl ByteIo for PrefixedByteIo<'_> {
    fn read(&mut self, destination: &mut [u8]) -> IoResult {
        if *self.offset < self.prefix.len() {
            let avail = self.prefix.len() - *self.offset;
            let take = avail.min(destination.len());
            destination[..take].copy_from_slice(&self.prefix[*self.offset..*self.offset + take]);
            *self.offset += take;
            if *self.offset == self.prefix.len() {
                self.prefix.clear();
                *self.offset = 0;
            }
            return IoResult::ok(take);
        }
        self.inner.read(destination)
    }

    fn write(&mut self, source: &[u8]) -> IoResult {
        self.inner.write(source)
    }

    fn cancel(&mut self) {
        self.inner.cancel();
    }
}

struct PendingConnection {
    tcp_io: Option<TcpByteIo>,
    peek_buf: Vec<u8>,
    peek_offset: usize,
    handshake: Option<LanHandshake>,
    mode: LanHandshakeMode,
    accepted_ns: u64,
    qr_generation: u64,
    pin_generation: u64,
    holds_qr_token: bool,
    holds_pin_slot: bool,
    done: bool,
}

/// Single-port TCP LAN host server routing incoming connections between
/// `FirstPairPin (0x01/1)`, `FirstPairQr (0x01/2)`, and `TrustedReconnect (0x03)`.
pub struct LanHostServer {
    config: LanHostServerConfig,
    listener: Option<TcpListener>,
    pending: Vec<PendingConnection>,
    accepted: Vec<AcceptedLanPeer>,
    trust_persist_failures: u64,
    last_trust_persist_error: String,
}

impl Default for LanHostServer {
    fn default() -> Self {
        Self::new()
    }
}

impl LanHostServer {
    #[must_use]
    pub fn new() -> Self {
        Self {
            config: LanHostServerConfig::default(),
            listener: None,
            pending: Vec::new(),
            accepted: Vec::new(),
            trust_persist_failures: 0,
            last_trust_persist_error: String::new(),
        }
    }

    #[must_use]
    pub fn trust_persist_failures(&self) -> u64 {
        self.trust_persist_failures
    }

    #[must_use]
    pub fn last_trust_persist_error(&self) -> &str {
        &self.last_trust_persist_error
    }

    fn persist_trusted_peer_into(
        trust_persist_failures: &mut u64,
        last_trust_persist_error: &mut String,
        identity_store: &mut LanIdentityStore,
        peer: &LanPeerIdentity,
    ) {
        if let Err(err) = identity_store.trust_device(peer, 0) {
            let msg = format!(
                "failed to persist trusted device {}: {err}",
                peer.fingerprint
            );
            eprintln!("[deskmate-lan-host] {msg}");
            *trust_persist_failures = trust_persist_failures.saturating_add(1);
            *last_trust_persist_error = msg;
        }
    }

    pub fn start(&mut self, config: LanHostServerConfig) -> Result<(), String> {
        self.stop();
        let ip: IpAddr = if config.bind_ip.trim().is_empty() {
            IpAddr::V4(Ipv4Addr::UNSPECIFIED)
        } else {
            config
                .bind_ip
                .trim()
                .parse()
                .map_err(|_| format!("invalid TCP bind IP: {}", config.bind_ip))?
        };
        let listener = TcpListener::bind_with_reuse(
            SocketAddr::new(ip, config.tcp_port),
            config.allow_loopback,
        )
        .map_err(|e| format!("failed to bind TCP listener: {e}"))?;
        self.config = config;
        self.listener = Some(listener);
        Ok(())
    }

    pub fn stop(&mut self) {
        self.listener = None;
        for conn in &mut self.pending {
            if let Some(hs) = conn.handshake.as_mut() {
                if conn.holds_pin_slot {
                    hs.cancel_pin_session();
                }
            }
        }
        self.pending.clear();
        self.accepted.clear();
    }

    pub fn set_host_name(&mut self, host_name: String) {
        self.config.host_name = host_name;
    }

    #[must_use]
    pub fn is_running(&self) -> bool {
        self.listener.is_some()
    }

    #[must_use]
    pub fn local_tcp_port(&self) -> u16 {
        self.listener
            .as_ref()
            .and_then(|l| l.local_addr().ok())
            .map_or(0, |a| a.port())
    }

    #[must_use]
    pub fn pending_handshake_count(&self) -> usize {
        self.pending.len()
    }

    pub fn take_accepted_peers(&mut self) -> Vec<AcceptedLanPeer> {
        std::mem::take(&mut self.accepted)
    }

    /// Accepts new LAN TCP connections and advances all in-flight handshakes.
    pub fn pump<C: MonotonicClock + Send + Sync + 'static>(
        &mut self,
        identity_store: &mut LanIdentityStore,
        pairing_manager: &mut LanPairingSessionManager<C>,
        now_ns: u64,
    ) {
        let Some(listener) = self.listener.as_ref() else {
            return;
        };
        for _ in 0..16 {
            let Ok(Some(mut client)) = listener.accept() else {
                break;
            };
            if self.pending.len() >= K_MAX_PENDING_LAN_HANDSHAKES {
                client.cancel();
                continue;
            }
            self.pending.push(PendingConnection {
                tcp_io: Some(client),
                peek_buf: Vec::with_capacity(5),
                peek_offset: 0,
                handshake: None,
                mode: LanHandshakeMode::FirstPairPin,
                accepted_ns: now_ns,
                qr_generation: 0,
                pin_generation: 0,
                holds_qr_token: false,
                holds_pin_slot: false,
                done: false,
            });
        }

        let active_gen = pairing_manager.pairing_generation();
        for conn in &mut self.pending {
            if !conn.done && conn.holds_pin_slot && conn.pin_generation != active_gen {
                if let Some(hs) = conn.handshake.as_mut() {
                    hs.cancel_pin_session();
                }
                conn.done = true;
            }
        }

        let mut pin_slot_busy = self.pending.iter().any(|c| !c.done && c.holds_pin_slot);

        let host_seed = identity_store.host_seed();
        let host_pub = identity_store.host_public_key();

        for idx in 0..self.pending.len() {
            if self.pending[idx].done {
                continue;
            }
            let conn = &mut self.pending[idx];
            if now_ns.saturating_sub(conn.accepted_ns) >= K_LAN_HANDSHAKE_TIMEOUT_NS {
                if let Some(hs) = conn.handshake.as_mut() {
                    hs.abort(LanHandshakeError::Timeout);
                }
                conn.done = true;
                if conn.holds_qr_token {
                    pairing_manager.release_qr_token(conn.qr_generation);
                    conn.holds_qr_token = false;
                }
                continue;
            }

            if conn.handshake.is_none() {
                let Some(tcp) = conn.tcp_io.as_mut() else {
                    conn.done = true;
                    continue;
                };
                while conn.peek_buf.len() < 5 {
                    let mut tmp = [0u8; 5];
                    let want = 5 - conn.peek_buf.len();
                    let res = tcp.read(&mut tmp[..want]);
                    if res.status == IoStatus::WouldBlock {
                        break;
                    }
                    if res.status != IoStatus::Ok || res.bytes == 0 {
                        conn.done = true;
                        break;
                    }
                    conn.peek_buf.extend_from_slice(&tmp[..res.bytes]);
                }
                if conn.done || conn.peek_buf.len() < 3 {
                    continue;
                }
                let msg_type = conn.peek_buf[2];
                if msg_type == K_MSG_TYPE_PAIR_HELLO && conn.peek_buf.len() < 5 {
                    continue;
                }

                let mut eph_priv = [0u8; 32];
                let mut rand_nonce = [0u8; 32];
                if fill_os_random(&mut eph_priv).is_err()
                    || fill_os_random(&mut rand_nonce).is_err()
                {
                    conn.done = true;
                    continue;
                }

                let mut hs_cfg = LanHandshakeConfig::default();
                hs_cfg.role = LanHandshakeRole::Host;
                hs_cfg.ed25519_seed = host_seed;
                hs_cfg.ed25519_public = host_pub;
                hs_cfg.ephemeral_x25519_private = eph_priv;
                hs_cfg.random_nonce = rand_nonce;
                hs_cfg.device_name = self.config.host_name.clone();
                hs_cfg.platform = self.config.host_platform;
                secure_zero(&mut eph_priv);

                if msg_type == K_MSG_TYPE_PAIR_HELLO {
                    let submode = conn.peek_buf[4];
                    if submode == LanHandshakeMode::FirstPairPin as u8 {
                        if pin_slot_busy {
                            conn.done = true;
                            continue;
                        }
                        let Some((pin, pin_gen)) = pairing_manager.current_pin_if_valid() else {
                            conn.done = true;
                            continue;
                        };
                        conn.pin_generation = pin_gen;
                        conn.holds_pin_slot = true;
                        pin_slot_busy = true;
                        hs_cfg.mode = LanHandshakeMode::FirstPairPin;
                        hs_cfg.pin = pin;
                        hs_cfg.pbkdf2_iterations = self.config.pbkdf2_iterations;
                        let tracker: Arc<dyn PinAttemptTracker> = pairing_manager.pin_guard_arc();
                        hs_cfg.pin_guard = Some(tracker);
                    } else if submode == LanHandshakeMode::FirstPairQr as u8 {
                        let Some((tok, qr_gen)) = pairing_manager.try_acquire_qr_token(now_ns)
                        else {
                            conn.done = true;
                            continue;
                        };
                        conn.qr_generation = qr_gen;
                        conn.holds_qr_token = true;
                        hs_cfg.mode = LanHandshakeMode::FirstPairQr;
                        hs_cfg.qr_token = tok;
                    } else {
                        conn.done = true;
                        continue;
                    }
                } else if msg_type == K_MSG_TYPE_RECONNECT_HELLO {
                    let trusted_snapshot: Vec<[u8; 32]> = identity_store
                        .trusted_devices()
                        .iter()
                        .map(|d| d.ed25519_public)
                        .collect();
                    hs_cfg.mode = LanHandshakeMode::TrustedReconnect;
                    hs_cfg.trust_verifier = Some(Box::new(move |peer_pub| {
                        trusted_snapshot.iter().any(|k| k == peer_pub)
                    }));
                } else {
                    conn.done = true;
                    continue;
                }

                conn.mode = hs_cfg.mode;
                let mut hs = LanHandshake::new(hs_cfg);
                hs.start();
                conn.handshake = Some(hs);
            }

            let Some(hs) = conn.handshake.as_mut() else {
                continue;
            };
            let Some(tcp) = conn.tcp_io.as_mut() else {
                conn.done = true;
                continue;
            };
            {
                let mut prefixed = PrefixedByteIo {
                    inner: tcp,
                    prefix: &mut conn.peek_buf,
                    offset: &mut conn.peek_offset,
                };
                hs.pump(&mut prefixed);
            }
            match hs.state() {
                LanHandshakeState::Failed => {
                    conn.done = true;
                    if conn.holds_qr_token {
                        pairing_manager.release_qr_token(conn.qr_generation);
                        conn.holds_qr_token = false;
                    }
                }
                LanHandshakeState::Completed => {
                    let Some(keys) = hs.session_keys().cloned() else {
                        conn.done = true;
                        continue;
                    };
                    if conn.mode == LanHandshakeMode::FirstPairQr {
                        pairing_manager.consume_qr_token(conn.qr_generation);
                        conn.holds_qr_token = false;
                    }
                    Self::persist_trusted_peer_into(
                        &mut self.trust_persist_failures,
                        &mut self.last_trust_persist_error,
                        identity_store,
                        &keys.peer,
                    );
                    let Some(tcp_io) = conn.tcp_io.take() else {
                        conn.done = true;
                        continue;
                    };
                    let peer_ip = tcp_io.peer_ip();
                    let udp_video = Arc::new(LanUdpVideoSender::new(
                        keys.k_udp_video,
                        keys.session_nonce,
                        self.config.initial_bitrate_kbps,
                        self.config.max_bitrate_kbps,
                        self.config.min_bitrate_kbps,
                    ));
                    udp_video.set_expected_peer_ip(peer_ip.clone());
                    let _ = udp_video.start(
                        self.config.udp_video_port,
                        self.config.allow_loopback,
                        &self.config.bind_ip,
                    );
                    self.accepted.push(AcceptedLanPeer {
                        tcp_io: Some(tcp_io),
                        k_tcp_h2c: keys.k_tcp_h2c,
                        k_tcp_c2h: keys.k_tcp_c2h,
                        udp_video,
                        peer: keys.peer.clone(),
                        peer_ip,
                        session_nonce: keys.session_nonce,
                        handshake_mode: conn.mode,
                    });
                    conn.done = true;
                }
                _ => {}
            }
        }

        self.pending.retain(|c| !c.done);
    }
}

/// High-level configuration for [`LanHostService`].
#[derive(Debug, Clone)]
pub struct LanHostConfig {
    pub host_name: String,
    pub host_os: String,
    pub host_platform: ClientPlatform,
    pub tcp_port: u16,
    pub udp_port: u16,
    pub discovery_port: u16,
    pub identity_store_path: String,
    pub allow_loopback: bool,
    pub bind_ip: String,
    pub qr_ttl_ns: u64,
    pub max_pin_failures: u32,
    pub pin_cooldown_ns: u64,
    pub pbkdf2_iterations: u32,
    pub initial_bitrate_kbps: u32,
    pub max_bitrate_kbps: u32,
    pub min_bitrate_kbps: u32,
    pub spawn_discovery_thread: bool,
}

impl Default for LanHostConfig {
    fn default() -> Self {
        Self {
            host_name: "DeskMate Host".to_string(),
            host_os: std::env::consts::OS.to_string(),
            host_platform: ClientPlatform::Unknown,
            tcp_port: K_DEFAULT_LAN_CONTROL_PORT,
            udp_port: K_DEFAULT_LAN_VIDEO_UDP_PORT,
            discovery_port: K_DEFAULT_LAN_DISCOVERY_UDP_PORT,
            identity_store_path: String::new(),
            allow_loopback: false,
            bind_ip: String::new(),
            qr_ttl_ns: K_DEFAULT_PAIRING_QR_TTL_NS,
            max_pin_failures: K_PIN_MAX_CONSECUTIVE_FAILURES,
            pin_cooldown_ns: K_PIN_COOLDOWN_NS,
            pbkdf2_iterations: K_DEFAULT_PIN_PBKDF2_ITERATIONS,
            initial_bitrate_kbps: 24_000,
            max_bitrate_kbps: 80_000,
            min_bitrate_kbps: 6_000,
            spawn_discovery_thread: true,
        }
    }
}

/// Snapshot status query struct matching macOS & Windows hosts.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct LanHostStatus {
    pub running: bool,
    pub tcp_port: u16,
    pub udp_port: u16,
    pub discovery_port: u16,
    pub host_name: String,
    pub host_fingerprint: String,
    pub preferred_ip: String,
    pub current_pin: String,
    pub pairing_qr_uri: String,
    pub qr_remaining_seconds: u64,
    pub pin_locked: bool,
    pub pin_lock_remaining_seconds: u64,
    pub pairing_generation: u64,
    pub pending_handshakes: usize,
    pub trusted_count: usize,
    pub usb_ips: Vec<String>,
    pub trust_persist_failures: u64,
    pub last_trust_persist_error: String,
}

/// High-level pure-Rust LAN host service coordinating identity persistence,
/// pairing state, TCP handshake routing, and UDP discovery responder.
pub struct LanHostService {
    config: LanHostConfig,
    clock: SteadyClock,
    identity_store: LanIdentityStore,
    pairing_manager: LanPairingSessionManager<SteadyClock>,
    server: LanHostServer,
    discovery: Arc<Mutex<LanDiscoveryResponder>>,
    discovery_stop: Arc<AtomicBool>,
    discovery_thread: Option<JoinHandle<()>>,
    usb_ips: Vec<String>,
}

impl Drop for LanHostService {
    fn drop(&mut self) {
        self.stop();
    }
}

impl LanHostService {
    #[must_use]
    pub fn new(config: LanHostConfig) -> Self {
        let clock = SteadyClock::new();
        let pairing_manager = LanPairingSessionManager::with_pin_policy(
            SteadyClock::new(),
            config.qr_ttl_ns,
            config.max_pin_failures,
            config.pin_cooldown_ns,
        );
        Self {
            config,
            clock,
            identity_store: LanIdentityStore::new(),
            pairing_manager,
            server: LanHostServer::new(),
            discovery: Arc::new(Mutex::new(LanDiscoveryResponder::new())),
            discovery_stop: Arc::new(AtomicBool::new(false)),
            discovery_thread: None,
            usb_ips: Vec::new(),
        }
    }

    pub fn start(&mut self) -> Result<(), String> {
        self.stop();
        if !self.identity_store.is_loaded() {
            if self.config.identity_store_path.is_empty() {
                return Err("identity_store_path is empty".to_string());
            }
            self.identity_store
                .load_or_create(&self.config.identity_store_path)?;
        }
        if self.pairing_manager.pairing_generation() == 0 {
            self.pairing_manager
                .refresh_pairing_random(self.clock.now_ns())?;
        }
        let server_cfg = LanHostServerConfig {
            tcp_port: self.config.tcp_port,
            udp_video_port: self.config.udp_port,
            host_name: self.config.host_name.clone(),
            host_platform: self.config.host_platform,
            allow_loopback: self.config.allow_loopback,
            bind_ip: self.config.bind_ip.clone(),
            pbkdf2_iterations: self.config.pbkdf2_iterations,
            initial_bitrate_kbps: self.config.initial_bitrate_kbps,
            max_bitrate_kbps: self.config.max_bitrate_kbps,
            min_bitrate_kbps: self.config.min_bitrate_kbps,
        };
        self.server.start(server_cfg)?;
        let tcp_port = self.server.local_tcp_port();
        let fp = self.identity_store.host_fingerprint().to_string();

        let detected_usb: Vec<String> = if self.usb_ips.is_empty() {
            enumerate_local_lan_ipv4()
                .into_iter()
                .filter(|iface| iface.is_usb_lan)
                .map(|iface| iface.ip.to_string())
                .collect()
        } else {
            self.usb_ips.clone()
        };

        let disc_res = {
            let mut disc = self.discovery.lock().unwrap_or_else(|e| e.into_inner());
            let res = disc.start(
                self.config.discovery_port,
                self.config.host_name.clone(),
                fp,
                self.config.host_os.clone(),
                tcp_port,
                self.config.allow_loopback,
                &self.config.bind_ip,
            );
            if res.is_ok() {
                disc.set_usb_ips(detected_usb);
            }
            res
        };
        if let Err(err) = disc_res {
            self.server.stop();
            return Err(err);
        }

        if self.config.spawn_discovery_thread {
            self.discovery_stop.store(false, Ordering::Release);
            let disc = Arc::clone(&self.discovery);
            let stop = Arc::clone(&self.discovery_stop);
            self.discovery_thread = Some(thread::spawn(move || {
                while !stop.load(Ordering::Acquire) {
                    let responded = {
                        let mut guard = disc.lock().unwrap_or_else(|e| e.into_inner());
                        guard.pump()
                    };
                    if responded == 0 {
                        thread::sleep(Duration::from_millis(5));
                    }
                }
            }));
        }
        Ok(())
    }

    pub fn stop(&mut self) {
        self.discovery_stop.store(true, Ordering::Release);
        if let Some(handle) = self.discovery_thread.take() {
            let _ = handle.join();
        }
        self.discovery
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .stop();
        self.server.stop();
    }

    #[must_use]
    pub fn is_running(&self) -> bool {
        self.server.is_running()
    }

    #[must_use]
    pub fn tcp_port(&self) -> u16 {
        self.server.local_tcp_port()
    }

    #[must_use]
    pub fn udp_port(&self) -> u16 {
        self.config.udp_port
    }

    #[must_use]
    pub fn discovery_port(&self) -> u16 {
        self.discovery
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .local_port()
    }

    #[must_use]
    pub fn host_fingerprint(&self) -> &str {
        self.identity_store.host_fingerprint()
    }

    #[must_use]
    pub fn trusted_devices(&self) -> &[TrustedLanDevice] {
        self.identity_store.trusted_devices()
    }

    pub fn trust_device(
        &mut self,
        peer: &LanPeerIdentity,
        last_seen_epoch_s: i64,
    ) -> Result<(), String> {
        self.identity_store.trust_device(peer, last_seen_epoch_s)
    }

    pub fn revoke_device(&mut self, fingerprint: &str) -> Result<bool, String> {
        self.identity_store.revoke_device(fingerprint)
    }

    pub fn clear_trusted_devices(&mut self) -> Result<(), String> {
        self.identity_store.clear_trusted_devices()
    }

    pub fn refresh_pairing(&mut self) -> Result<(), String> {
        self.pairing_manager
            .refresh_pairing_random(self.clock.now_ns())
    }

    pub fn refresh_pairing_with(&mut self, pin: String, qr_token: [u8; 16]) -> bool {
        self.pairing_manager
            .refresh_pairing(self.clock.now_ns(), pin, qr_token)
    }

    #[must_use]
    pub fn current_pin(&self) -> &str {
        self.pairing_manager.current_pin()
    }

    #[must_use]
    pub fn qr_remaining_seconds(&self) -> u64 {
        self.pairing_manager
            .qr_remaining_seconds(self.clock.now_ns())
    }

    #[must_use]
    pub fn pairing_qr_uri(&self) -> String {
        let local_ip = self.preferred_ip();
        if local_ip.is_empty() {
            return String::new();
        }
        self.pairing_manager.build_pairing_qr_uri(
            &local_ip,
            self.tcp_port(),
            &self.config.host_name,
            self.identity_store.host_fingerprint(),
            self.config.allow_loopback,
        )
    }

    #[must_use]
    pub fn pin_locked(&self) -> bool {
        self.pairing_manager.is_pin_locked_out()
    }

    #[must_use]
    pub fn pin_lock_remaining_seconds(&self) -> u64 {
        let ns = self.pairing_manager.pin_cooldown_remaining_ns();
        ns.div_ceil(1_000_000_000)
    }

    #[must_use]
    pub fn pairing_generation(&self) -> u64 {
        self.pairing_manager.pairing_generation()
    }

    pub fn set_host_name(&mut self, host_name: String) {
        self.config.host_name = host_name.clone();
        self.server.set_host_name(host_name.clone());
        let fp = self.identity_store.host_fingerprint().to_string();
        let port = self.tcp_port();
        self.discovery
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .update_advertisement(host_name, fp, port);
    }

    pub fn set_usb_ips(&mut self, usb_ips: Vec<String>) {
        self.usb_ips = usb_ips.clone();
        self.discovery
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .set_usb_ips(usb_ips);
    }

    pub fn pump(&mut self) {
        let now_ns = self.clock.now_ns();
        self.server
            .pump(&mut self.identity_store, &mut self.pairing_manager, now_ns);
        if !self.config.spawn_discovery_thread {
            let _ = self
                .discovery
                .lock()
                .unwrap_or_else(|e| e.into_inner())
                .pump();
        }
    }

    pub fn accept_pending_client(&mut self) -> Option<AcceptedLanPeer> {
        self.pump();
        let mut peers = self.server.take_accepted_peers();
        if peers.is_empty() {
            None
        } else {
            let first = peers.remove(0);
            if !peers.is_empty() {
                self.server.accepted.extend(peers);
            }
            Some(first)
        }
    }

    pub fn take_accepted_peers(&mut self) -> Vec<AcceptedLanPeer> {
        self.server.take_accepted_peers()
    }

    #[must_use]
    pub fn preferred_ip(&self) -> String {
        if !self.config.bind_ip.trim().is_empty() {
            return self.config.bind_ip.trim().to_string();
        }
        enumerate_local_lan_ipv4()
            .into_iter()
            .next()
            .map(|i| i.ip.to_string())
            .unwrap_or_else(|| {
                if self.config.allow_loopback {
                    "127.0.0.1".to_string()
                } else {
                    String::new()
                }
            })
    }

    #[must_use]
    pub fn status(&self) -> LanHostStatus {
        LanHostStatus {
            running: self.is_running(),
            tcp_port: self.tcp_port(),
            udp_port: self.udp_port(),
            discovery_port: self.discovery_port(),
            host_name: self.config.host_name.clone(),
            host_fingerprint: self.identity_store.host_fingerprint().to_string(),
            preferred_ip: self.preferred_ip(),
            current_pin: self.current_pin().to_string(),
            pairing_qr_uri: self.pairing_qr_uri(),
            qr_remaining_seconds: self.qr_remaining_seconds(),
            pin_locked: self.pin_locked(),
            pin_lock_remaining_seconds: self.pin_lock_remaining_seconds(),
            pairing_generation: self.pairing_generation(),
            pending_handshakes: self.server.pending_handshake_count(),
            trusted_count: self.identity_store.trusted_count(),
            usb_ips: self.usb_ips.clone(),
            trust_persist_failures: self.server.trust_persist_failures(),
            last_trust_persist_error: self.server.last_trust_persist_error().to_string(),
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn trust_device_persistence_failure_is_recorded_without_dropping_peer() {
        let dir = std::env::temp_dir().join(format!(
            "deskmate_lan_host_trust_err_{}",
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
            fingerprint: "AA:BB:CC:DD".to_string(),
            device_name: "Tablet".to_string(),
            ed25519_public: [7u8; 32],
            platform: ClientPlatform::Android,
        };
        let mut server = LanHostServer::new();
        LanHostServer::persist_trusted_peer_into(
            &mut server.trust_persist_failures,
            &mut server.last_trust_persist_error,
            &mut store,
            &peer,
        );

        assert_eq!(server.trust_persist_failures(), 1);
        assert!(
            server.last_trust_persist_error().contains("AA:BB:CC:DD"),
            "unexpected error message: {}",
            server.last_trust_persist_error()
        );
        let _ = std::fs::remove_dir_all(&dir);
    }
}
