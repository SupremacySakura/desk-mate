//! Shared session types, boundary traits, capability negotiation, and `EndpointCore`.
//!
//! 1:1 port of `core/include/deskmate/session_types.hpp`,
//! `core/src/session_internal.hpp`, and `core/src/session.cpp`.

use std::collections::VecDeque;

use crate::io::{ByteIo, IoStatus};
use crate::lifecycle::{encode_clock_message, ClockMessage};
use crate::message_stream::{
    MessageStreamDecoder, StreamDecoderConfig, StreamEvent, StreamEventKind,
};
use crate::protocol::{
    decode_color_profile, decode_control_payload, decode_lan_transport_feedback,
    decode_lan_video_config, decode_mic_control, encode_capabilities, encode_clipboard_sync_chunk,
    encode_color_profile, encode_control_payload, encode_lan_transport_feedback,
    encode_lan_video_config, encode_mic_control, encode_packet,
    is_pixel_format_compatible_with_encoder, is_stream_profile_compatible, is_valid_utf8,
    make_clipboard_ack_chunk, split_clipboard_text, AudioFrame, CapabilitySet, ClientPlatform,
    ClipboardFeedStatus, ClipboardReassembler, ColorProfileMessage, ControlMessage, ControlOpcode,
    DisplayResolution, ErrorAction, ErrorCode, Header, HostCapabilities, InputEvent,
    LanTransportFeedbackMessage, LanVideoConfigMessage, MessageType, MicControlMessage, Packet,
    PixelFormat, ReassembledClipboardText, StreamProfile, TextInputMessage, VideoEncoder, WorkMode,
    K_CLIPBOARD_MAX_UTF8_BYTES, K_COLOR_PROFILE_FLAG_ACK, K_LAN_VIDEO_CONFIG_FLAG_ACK,
    K_MAX_PACKET_PAYLOAD, K_PROTOCOL_REVISION,
};
use crate::recovery::DeviceRecoveryConfig;
use crate::scheduler::SendSchedulerConfig;

pub const K_HANDSHAKE_STAGE_TIMEOUT_NS: u64 = 2_000_000_000;
pub const K_HEARTBEAT_INTERVAL_NS: u64 = 1_000_000_000;
pub const K_KEYBOARD_TRACKPAD_KEEPALIVE_INTERVAL_NS: u64 = 8_000_000;
pub const K_PEER_SILENCE_TIMEOUT_NS: u64 = 3_000_000_000;
pub const K_MIN_PAUSE_GRACE_TIMEOUT_NS: u64 = 30_000_000_000;
pub const K_MAX_PAUSE_GRACE_TIMEOUT_NS: u64 = 60_000_000_000;
pub const K_DEFAULT_PAUSE_GRACE_TIMEOUT_NS: u64 = K_MIN_PAUSE_GRACE_TIMEOUT_NS;
pub const K_DEFAULT_VIDEO_FRAGMENT_PAYLOAD: usize = 32 * 1024;
pub const K_MAX_QUEUED_INPUT_EVENTS: usize = 256;
pub const K_MAX_QUEUED_TEXT_INPUT_MESSAGES: usize = 64;
pub const K_MAX_QUEUED_READINESS_MESSAGES: usize = 64;
pub const K_MAX_QUEUED_INPUT_SHARE_CONTROL_MESSAGES: usize = 64;
pub const K_MAX_QUEUED_AUDIO_FRAMES: usize = 8;
pub const K_MAX_QUEUED_VIDEO_FRAMES: usize = 64;

pub(crate) const K_COMMIT_ACK_FIRST_IDR_STAGE: u8 = 2;
pub(crate) const K_MAX_PENDING_LOW_PRIORITY_OUTBOUND: usize = 36;
pub(crate) const K_MAX_PENDING_OUTBOUND: usize = 512;
pub(crate) const K_MAX_QUEUED_CLIPBOARD_TEXTS: usize = 32;
pub(crate) const K_MAX_QUEUED_V120_CONTROL_MESSAGES: usize = 64;
const K_MAX_COALESCED_WRITE_BYTES: usize = 4096;

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct NegotiatedStream {
    pub profile: StreamProfile,
    pub config_id: u32,
    pub video_stream_id: u32,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct ReceivedVideoFrame {
    pub header: Header,
    pub payload: Vec<u8>,
    pub surface_generation: u64,
    pub recovery_id: Option<u32>,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct ReceivedAudioFrame {
    pub header: Header,
    pub frame: AudioFrame,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct ReceivedTouchBarMessage {
    pub opcode: ControlOpcode,
    pub body: Vec<u8>,
}

pub type ReceivedClipboardText = ReassembledClipboardText;

#[derive(Debug, Clone, PartialEq)]
pub struct OrderedHostInputItem {
    pub seq: u64,
    pub is_text: bool,
    pub input: InputEvent,
    pub text: TextInputMessage,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub enum SessionState {
    #[default]
    Idle,
    AwaitingClientHello,
    AwaitingPrepare,
    AwaitingReady,
    AwaitingCommit,
    AwaitingCommitted,
    AwaitingFirstIdr,
    Streaming,
    Paused,
    Reconfiguring,
    Stopping,
    Stopped,
    Failed,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, PartialOrd, Ord, Default)]
#[repr(u8)]
pub enum SessionFailure {
    #[default]
    None = 0,
    UnsupportedProtocolRevision = 1,
    NoCommonCapabilities = 2,
    InvalidConfiguration = 3,
    MalformedControlMessage = 4,
    UnexpectedMessage = 5,
    HelloTimeout = 6,
    ReadyTimeout = 7,
    CommittedTimeout = 8,
    PrepareTimeout = 9,
    CommitTimeout = 10,
    InitialIdrTimeout = 11,
    PrepareFailed = 12,
    CommitFailed = 13,
    DisplayError = 14,
    IoError = 15,
    InvalidWireData = 16,
    HeartbeatTimeout = 17,
    PauseGraceExpired = 18,
    SystemSleep = 19,
    PeerReconnect = 20,
    PeerDisconnected = 21,
}

impl SessionFailure {
    #[must_use]
    pub const fn from_u8(raw: u8) -> Option<Self> {
        match raw {
            1 => Some(Self::UnsupportedProtocolRevision),
            2 => Some(Self::NoCommonCapabilities),
            3 => Some(Self::InvalidConfiguration),
            4 => Some(Self::MalformedControlMessage),
            5 => Some(Self::UnexpectedMessage),
            6 => Some(Self::HelloTimeout),
            7 => Some(Self::ReadyTimeout),
            8 => Some(Self::CommittedTimeout),
            9 => Some(Self::PrepareTimeout),
            10 => Some(Self::CommitTimeout),
            11 => Some(Self::InitialIdrTimeout),
            12 => Some(Self::PrepareFailed),
            13 => Some(Self::CommitFailed),
            14 => Some(Self::DisplayError),
            15 => Some(Self::IoError),
            16 => Some(Self::InvalidWireData),
            17 => Some(Self::HeartbeatTimeout),
            18 => Some(Self::PauseGraceExpired),
            19 => Some(Self::SystemSleep),
            20 => Some(Self::PeerReconnect),
            21 => Some(Self::PeerDisconnected),
            _ => None,
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub enum VideoSendStatus {
    Sent,
    NotStreaming,
    Paused,
    Stopping,
    VideoUnavailable,
    IdrRequired,
    EmptyPayload,
    InvalidArgument,
    SessionFailed,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub enum AudioSendStatus {
    Sent,
    NotStreaming,
    Paused,
    Stopping,
    EmptyPayload,
    InvalidArgument,
    SessionFailed,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub enum ClipboardSendStatus {
    Sent,
    NotNegotiated,
    NotStreaming,
    EmptyPayload,
    TooLarge,
    InvalidUtf8,
    SessionFailed,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub enum SessionCommandStatus {
    Ok,
    InvalidState,
    InvalidArgument,
    Duplicate,
    DisplayUnavailable,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub enum HostVideoState {
    #[default]
    Inactive,
    Active,
    Paused,
    ScreenLocked,
    RecordingPermissionRevoked,
    DisplayError,
    AwaitingResume,
    Sleeping,
    Stopping,
    Stopped,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub enum HostInputState {
    #[default]
    Inactive,
    Active,
    Paused,
    ScreenLocked,
    AccessibilityPermissionRevoked,
    DisplayError,
    AwaitingResume,
    Sleeping,
    Stopping,
    Stopped,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub enum HostEvent {
    ScreenLocked,
    ScreenUnlocked,
    WillSleep,
    ScreenRecordingPermissionRevoked,
    AccessibilityPermissionRevoked,
    DisplayError,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub enum ReconfigurationPhase {
    #[default]
    Preparing,
    AwaitingReady,
    AwaitingCommitted,
    AwaitingFirstIdr,
    Completed,
    Failed,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct ReconfigurationStatus {
    pub config_id: u32,
    pub phase: ReconfigurationPhase,
    pub failure: Option<SessionFailure>,
    pub resuming: bool,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub enum BoundaryResult {
    Ok,
    DisplayError,
    Failed,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct SessionLimits {
    pub stage_timeout_ns: u64,
    /// Zero falls back to `stage_timeout_ns`.
    pub initial_idr_timeout_ns: u64,
    pub pause_grace_timeout_ns: u64,
    pub video_fragment_payload: usize,
}

impl Default for SessionLimits {
    fn default() -> Self {
        Self {
            stage_timeout_ns: K_HANDSHAKE_STAGE_TIMEOUT_NS,
            initial_idr_timeout_ns: 0,
            pause_grace_timeout_ns: K_DEFAULT_PAUSE_GRACE_TIMEOUT_NS,
            video_fragment_payload: K_DEFAULT_VIDEO_FRAGMENT_PAYLOAD,
        }
    }
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct HostSessionConfig {
    pub capabilities: CapabilitySet,
    pub video_stream_id: u32,
    pub initial_config_id: u32,
    pub protocol_revision: u32,
    pub limits: SessionLimits,
    pub scheduler: SendSchedulerConfig,
    pub accept_device_resolution: bool,
    pub host_capabilities: HostCapabilities,
}

impl Default for HostSessionConfig {
    fn default() -> Self {
        Self {
            capabilities: CapabilitySet::default(),
            video_stream_id: 0,
            initial_config_id: 1,
            protocol_revision: K_PROTOCOL_REVISION,
            limits: SessionLimits::default(),
            scheduler: SendSchedulerConfig::default(),
            accept_device_resolution: false,
            host_capabilities: HostCapabilities::default(),
        }
    }
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct DeviceSessionConfig {
    pub session_nonce: u32,
    pub capabilities: CapabilitySet,
    pub protocol_revision: u32,
    pub client_platform: ClientPlatform,
    pub limits: SessionLimits,
    pub recovery: DeviceRecoveryConfig,
    pub supports_clipboard_sync: bool,
    pub supports_readiness_feedback: bool,
    pub supports_input_share: bool,
}

impl Default for DeviceSessionConfig {
    fn default() -> Self {
        Self {
            session_nonce: 0,
            capabilities: CapabilitySet::default(),
            protocol_revision: K_PROTOCOL_REVISION,
            client_platform: ClientPlatform::Unknown,
            limits: SessionLimits::default(),
            recovery: DeviceRecoveryConfig::default(),
            supports_clipboard_sync: true,
            supports_readiness_feedback: false,
            supports_input_share: false,
        }
    }
}

/// Platform boundary hooks invoked by `DeviceSession`.
pub trait DeviceBoundary {
    fn prepare_stream(&mut self, profile: &StreamProfile, config_id: u32) -> BoundaryResult;
    fn commit_stream(
        &mut self,
        profile: &StreamProfile,
        config_id: u32,
        video_stream_id: u32,
    ) -> BoundaryResult;
    fn discard_prepared_stream(&mut self, _config_id: u32) {}
    fn rollback_stream(&mut self, _config_id: u32, _video_stream_id: u32) {}
    fn release_stream(&mut self, _config_id: u32, _video_stream_id: u32) {}
    fn drain_callbacks(&mut self) {}
}

/// No-op [`DeviceBoundary`] implementation for tests or headless sessions.
#[derive(Debug, Default, Clone, Copy)]
pub struct NoopDeviceBoundary;

impl DeviceBoundary for NoopDeviceBoundary {
    fn prepare_stream(&mut self, _profile: &StreamProfile, _config_id: u32) -> BoundaryResult {
        BoundaryResult::Ok
    }

    fn commit_stream(
        &mut self,
        _profile: &StreamProfile,
        _config_id: u32,
        _video_stream_id: u32,
    ) -> BoundaryResult {
        BoundaryResult::Ok
    }
}

/// Platform boundary hooks invoked by `HostSession`.
pub trait HostBoundary {
    fn set_capture_encoding_intent(&mut self, _enabled: bool) {}
    fn set_input_injection_intent(&mut self, _enabled: bool) {}
    fn destroy_extended_display(&mut self) {}
    fn drain_callbacks(&mut self) {}
}

/// No-op [`HostBoundary`] implementation for tests or headless sessions.
#[derive(Debug, Default, Clone, Copy)]
pub struct NoopHostBoundary;

impl HostBoundary for NoopHostBoundary {}

#[must_use]
pub const fn session_failure_name(failure: SessionFailure) -> &'static str {
    match failure {
        SessionFailure::None => "none",
        SessionFailure::UnsupportedProtocolRevision => "unsupported_protocol_revision",
        SessionFailure::NoCommonCapabilities => "no_common_capabilities",
        SessionFailure::InvalidConfiguration => "invalid_configuration",
        SessionFailure::MalformedControlMessage => "malformed_control_message",
        SessionFailure::UnexpectedMessage => "unexpected_message",
        SessionFailure::HelloTimeout => "hello_timeout",
        SessionFailure::ReadyTimeout => "ready_timeout",
        SessionFailure::CommittedTimeout => "committed_timeout",
        SessionFailure::PrepareTimeout => "prepare_timeout",
        SessionFailure::CommitTimeout => "commit_timeout",
        SessionFailure::InitialIdrTimeout => "initial_idr_timeout",
        SessionFailure::PrepareFailed => "prepare_failed",
        SessionFailure::CommitFailed => "commit_failed",
        SessionFailure::DisplayError => "display_error",
        SessionFailure::IoError => "io_error",
        SessionFailure::InvalidWireData => "invalid_wire_data",
        SessionFailure::HeartbeatTimeout => "heartbeat_timeout",
        SessionFailure::PauseGraceExpired => "pause_grace_expired",
        SessionFailure::SystemSleep => "system_sleep",
        SessionFailure::PeerReconnect => "peer_reconnect",
        SessionFailure::PeerDisconnected => "peer_disconnected",
    }
}

#[must_use]
pub const fn session_state_name(state: SessionState) -> &'static str {
    match state {
        SessionState::Idle => "idle",
        SessionState::AwaitingClientHello => "awaiting_client_hello",
        SessionState::AwaitingPrepare => "awaiting_prepare",
        SessionState::AwaitingReady => "awaiting_ready",
        SessionState::AwaitingCommit => "awaiting_commit",
        SessionState::AwaitingCommitted => "awaiting_committed",
        SessionState::AwaitingFirstIdr => "awaiting_first_idr",
        SessionState::Streaming => "streaming",
        SessionState::Paused => "paused",
        SessionState::Reconfiguring => "reconfiguring",
        SessionState::Stopping => "stopping",
        SessionState::Stopped => "stopped",
        SessionState::Failed => "failed",
    }
}

#[must_use]
pub const fn should_restart_session_on_same_link(
    failure: SessionFailure,
    device_answered: bool,
) -> bool {
    match failure {
        SessionFailure::PeerReconnect
        | SessionFailure::HeartbeatTimeout
        | SessionFailure::UnexpectedMessage => true,
        SessionFailure::HelloTimeout
        | SessionFailure::ReadyTimeout
        | SessionFailure::CommittedTimeout
        | SessionFailure::CommitTimeout => !device_answered,
        _ => false,
    }
}

// --- Internal shared helpers ---

pub(crate) fn is_video_paused_work_mode(mode: WorkMode) -> bool {
    matches!(
        mode,
        WorkMode::KeyboardTrackpad | WorkMode::DrawingTablet | WorkMode::InputShare
    )
}

pub(crate) fn write_u32(value: u32) -> Vec<u8> {
    value.to_le_bytes().to_vec()
}

pub(crate) fn supports_profile(capabilities: &CapabilitySet, profile: &StreamProfile) -> bool {
    is_stream_profile_compatible(profile)
        && capabilities.encoders.contains(&profile.encoder)
        && capabilities.pixel_formats.contains(&profile.pixel_format)
        && capabilities.resolutions.contains(&profile.resolution)
}

pub(crate) fn supports_mirror_profile(
    capabilities: &CapabilitySet,
    profile: &StreamProfile,
) -> bool {
    if !is_stream_profile_compatible(profile)
        || !capabilities.encoders.contains(&profile.encoder)
        || !capabilities.pixel_formats.contains(&profile.pixel_format)
        || profile.resolution.width < 320
        || profile.resolution.height < 240
        || profile.resolution.refresh_hz == 0
        || capabilities.resolutions.is_empty()
    {
        return false;
    }
    let mut max_w = 0u16;
    let mut max_h = 0u16;
    let mut refresh_supported = false;
    for res in &capabilities.resolutions {
        max_w = max_w.max(res.width);
        max_h = max_h.max(res.height);
        if res.refresh_hz == profile.resolution.refresh_hz {
            refresh_supported = true;
        }
    }
    if !refresh_supported {
        return false;
    }
    let max_dim = max_w.max(max_h);
    profile.resolution.width <= max_dim && profile.resolution.height <= max_dim
}

pub(crate) fn intersect_capabilities(
    host: &CapabilitySet,
    device: &CapabilitySet,
    accept_device_resolution: bool,
) -> Option<StreamProfile> {
    let mut selected_encoder = VideoEncoder::H264;
    let mut selected_format = PixelFormat::Nv12;
    let mut have_enc_fmt = false;

    'outer: for &encoder in &host.encoders {
        if !device.encoders.contains(&encoder) {
            continue;
        }
        for &format in &device.pixel_formats {
            if is_pixel_format_compatible_with_encoder(encoder, format)
                && host.pixel_formats.contains(&format)
            {
                selected_encoder = encoder;
                selected_format = format;
                have_enc_fmt = true;
                break 'outer;
            }
        }
    }

    let resolution: DisplayResolution =
        if accept_device_resolution && !device.resolutions.is_empty() {
            device.resolutions[0]
        } else {
            *host
                .resolutions
                .iter()
                .find(|r| device.resolutions.contains(r))?
        };

    if !have_enc_fmt {
        return None;
    }
    Some(StreamProfile {
        encoder: selected_encoder,
        pixel_format: selected_format,
        resolution,
    })
}

pub(crate) fn decode_failure_body(body: &[u8]) -> Option<SessionFailure> {
    if body.len() != 1 {
        return None;
    }
    SessionFailure::from_u8(body[0])
}

pub(crate) fn decode_stream_id_body(body: &[u8]) -> Option<u32> {
    if body.len() != 4 {
        return None;
    }
    let value = u32::from_le_bytes(body.try_into().ok()?);
    if value == 0 {
        None
    } else {
        Some(value)
    }
}

pub(crate) fn decode_stream_id_prefix(body: &[u8]) -> Option<u32> {
    if body.len() != 4 && body.len() != 5 {
        return None;
    }
    let value = u32::from_le_bytes(body[0..4].try_into().ok()?);
    if value == 0 {
        None
    } else {
        Some(value)
    }
}

pub(crate) fn commit_ack_body(video_stream_id: u32, first_idr_confirmed: bool) -> Vec<u8> {
    let mut body = write_u32(video_stream_id);
    if first_idr_confirmed {
        body.push(K_COMMIT_ACK_FIRST_IDR_STAGE);
    }
    body
}

pub(crate) fn validate_limits(limits: &SessionLimits) -> bool {
    limits.stage_timeout_ns != 0
        && limits.video_fragment_payload != 0
        && limits.video_fragment_payload <= K_MAX_PACKET_PAYLOAD
        && limits.pause_grace_timeout_ns >= K_MIN_PAUSE_GRACE_TIMEOUT_NS
        && limits.pause_grace_timeout_ns <= K_MAX_PAUSE_GRACE_TIMEOUT_NS
}

pub(crate) fn validate_capabilities_for_start(capabilities: &CapabilitySet) -> bool {
    encode_capabilities(capabilities).is_ok()
}

/// Core framing, liveness, clipboard, v1.2 control, and ≤4096 B coalescing state
/// shared by `HostSession` and `DeviceSession`.
pub struct EndpointCore {
    limits: SessionLimits,
    decoder: MessageStreamDecoder,
    state: SessionState,
    failure: Option<SessionFailure>,
    timeout_failure: Option<SessionFailure>,
    deadline_ns: Option<u64>,
    negotiated: Option<NegotiatedStream>,
    outbound: VecDeque<Vec<u8>>,
    audio_outbound: VecDeque<Vec<u8>>,
    low_priority_outbound: VecDeque<Vec<u8>>,
    write_offset: usize,
    outbound_front_is_low_priority: bool,
    session_nonce: u32,
    next_control_seq: u32,
    next_video_seq: u32,
    next_audio_seq: u32,
    next_clipboard_transfer_id: u32,
    clipboard_reassembler: ClipboardReassembler,
    received_clipboard_texts: Vec<ReceivedClipboardText>,
    color_profile: ColorProfileMessage,
    color_profile_revision: u64,
    received_color_profiles: Vec<ColorProfileMessage>,
    received_mic_controls: Vec<MicControlMessage>,
    lan_video_config: Option<LanVideoConfigMessage>,
    lan_video_config_revision: u64,
    received_lan_video_configs: Vec<LanVideoConfigMessage>,
    last_lan_transport_feedback: Option<LanTransportFeedbackMessage>,
    received_lan_transport_feedbacks: Vec<LanTransportFeedbackMessage>,
    started: bool,
    liveness_active: bool,
    last_valid_message_ns: u64,
    next_heartbeat_ns: u64,
}

/// Action returned by `EndpointCore::decode_stream_event` so each session side
/// dispatches cleanly without virtual-method inheritance.
pub(crate) enum DecodedEndpointEvent {
    Ignore,
    StreamError,
    Recovery(StreamEvent),
    Video {
        header: Header,
        payload: Vec<u8>,
        recovery_id: Option<u32>,
    },
    Clock {
        header: Header,
        payload: Vec<u8>,
    },
    Input {
        header: Header,
        payload: Vec<u8>,
    },
    Audio {
        header: Header,
        payload: Vec<u8>,
    },
    Control {
        header: Header,
        message: ControlMessage,
    },
    MalformedControl,
}

impl EndpointCore {
    #[must_use]
    pub(crate) fn new(limits: SessionLimits, expected_session_nonce: u32) -> Self {
        Self {
            limits,
            decoder: MessageStreamDecoder::new(StreamDecoderConfig {
                expected_session_nonce,
                expected_video_stream_id: 0,
            }),
            state: SessionState::Idle,
            failure: None,
            timeout_failure: None,
            deadline_ns: None,
            negotiated: None,
            outbound: VecDeque::new(),
            audio_outbound: VecDeque::new(),
            low_priority_outbound: VecDeque::new(),
            write_offset: 0,
            outbound_front_is_low_priority: false,
            session_nonce: 0,
            next_control_seq: 1,
            next_video_seq: 1,
            next_audio_seq: 1,
            next_clipboard_transfer_id: 1,
            clipboard_reassembler: ClipboardReassembler::new(),
            received_clipboard_texts: Vec::new(),
            color_profile: ColorProfileMessage::default(),
            color_profile_revision: 0,
            received_color_profiles: Vec::new(),
            received_mic_controls: Vec::new(),
            lan_video_config: None,
            lan_video_config_revision: 0,
            received_lan_video_configs: Vec::new(),
            last_lan_transport_feedback: None,
            received_lan_transport_feedbacks: Vec::new(),
            started: false,
            liveness_active: false,
            last_valid_message_ns: 0,
            next_heartbeat_ns: 0,
        }
    }

    #[must_use]
    pub const fn state(&self) -> SessionState {
        self.state
    }

    #[must_use]
    pub const fn is_terminal(&self) -> bool {
        matches!(self.state, SessionState::Failed | SessionState::Stopped)
    }

    #[must_use]
    pub const fn failure(&self) -> Option<SessionFailure> {
        self.failure
    }

    #[must_use]
    pub const fn failure_detail(&self) -> &'static str {
        match self.failure {
            Some(f) => session_failure_name(f),
            None => "",
        }
    }

    #[must_use]
    pub const fn session_nonce(&self) -> u32 {
        self.session_nonce
    }

    #[must_use]
    pub const fn negotiated_stream(&self) -> Option<&NegotiatedStream> {
        self.negotiated.as_ref()
    }

    #[must_use]
    pub(crate) const fn started(&self) -> bool {
        self.started
    }

    #[must_use]
    pub(crate) const fn timeout_reason(&self) -> Option<SessionFailure> {
        self.timeout_failure
    }

    #[must_use]
    pub(crate) const fn deadline_ns(&self) -> Option<u64> {
        self.deadline_ns
    }

    #[must_use]
    pub(crate) const fn liveness_active(&self) -> bool {
        self.liveness_active
    }

    #[must_use]
    pub(crate) const fn last_valid_message_ns(&self) -> u64 {
        self.last_valid_message_ns
    }

    #[must_use]
    pub(crate) const fn active_video_header(&self) -> Option<&Header> {
        self.decoder.active_video_header()
    }

    pub(crate) fn feed_bytes(&mut self, bytes: &[u8]) -> Vec<StreamEvent> {
        self.decoder.feed(bytes)
    }

    pub(crate) fn mark_started(
        &mut self,
        state: SessionState,
        timeout_failure: SessionFailure,
        now_ns: u64,
    ) {
        if self.started || self.state != SessionState::Idle {
            return;
        }
        self.started = true;
        self.state = state;
        self.arm_timeout(timeout_failure, now_ns);
    }

    pub(crate) fn transition(
        &mut self,
        state: SessionState,
        timeout_failure: Option<SessionFailure>,
        now_ns: u64,
    ) {
        self.state = state;
        if let Some(reason) = timeout_failure {
            self.arm_timeout(reason, now_ns);
        } else {
            self.disarm_timeout();
        }
    }

    pub(crate) fn transition_with_timeout(
        &mut self,
        state: SessionState,
        timeout_failure: SessionFailure,
        timeout_ns: u64,
        now_ns: u64,
    ) {
        self.state = state;
        self.timeout_failure = Some(timeout_failure);
        self.deadline_ns = Some(now_ns.saturating_add(timeout_ns));
    }

    pub(crate) fn begin_liveness(&mut self, now_ns: u64) {
        self.liveness_active = true;
        self.last_valid_message_ns = now_ns;
        self.next_heartbeat_ns = now_ns.saturating_add(K_HEARTBEAT_INTERVAL_NS);
    }

    pub(crate) fn end_liveness(&mut self) {
        self.liveness_active = false;
    }

    pub(crate) fn mark_valid_message(&mut self, now_ns: u64) {
        if self.liveness_active {
            self.last_valid_message_ns = now_ns;
        }
    }

    pub(crate) fn record_failure(&mut self, failure: SessionFailure) {
        self.failure = Some(failure);
    }

    pub(crate) fn set_failed_state(&mut self, failure: SessionFailure) {
        self.state = SessionState::Failed;
        self.failure = Some(failure);
        self.disarm_timeout();
    }

    pub(crate) fn clear_outbound(&mut self) {
        self.outbound.clear();
        self.audio_outbound.clear();
        self.low_priority_outbound.clear();
        self.write_offset = 0;
        self.outbound_front_is_low_priority = false;
    }

    pub(crate) fn prepare_peer_fail_outbound(&mut self) {
        self.audio_outbound.clear();
        self.low_priority_outbound.clear();
        if self.write_offset == 0 {
            self.clear_outbound();
        } else if self.outbound.len() > 1 {
            self.outbound.truncate(1);
        }
    }

    pub(crate) fn set_session_nonce(&mut self, nonce: u32, video_stream_id: u32) {
        self.session_nonce = nonce;
        self.decoder.update_stream_filter(nonce, video_stream_id);
    }

    pub(crate) fn update_decoder_stream(&mut self, video_stream_id: u32) {
        self.decoder
            .update_stream_filter(self.session_nonce, video_stream_id);
    }

    pub(crate) fn retarget_decoder_stream(&mut self, video_stream_id: u32) {
        self.decoder.retarget_video_stream(video_stream_id);
    }

    pub(crate) fn set_negotiated_stream(&mut self, stream: NegotiatedStream) {
        self.negotiated = Some(stream);
    }

    pub(crate) fn next_video_seq(&mut self) -> u32 {
        let s = self.next_video_seq;
        self.next_video_seq = self.next_video_seq.wrapping_add(1);
        s
    }

    pub(crate) fn next_audio_seq(&mut self) -> u32 {
        let s = self.next_audio_seq;
        self.next_audio_seq = self.next_audio_seq.wrapping_add(1);
        s
    }

    pub(crate) fn encode_control_packet(
        &mut self,
        opcode: ControlOpcode,
        proto_rev: u32,
        config_id: u32,
        body: Vec<u8>,
        header_video_stream_id: u32,
    ) -> Option<Vec<u8>> {
        let message = ControlMessage {
            opcode,
            proto_rev,
            config_id,
            body,
        };
        let payload = encode_control_payload(&message).ok()?;
        let seq = self.next_control_seq;
        self.next_control_seq = self.next_control_seq.wrapping_add(1);
        let packet = Packet {
            header: Header {
                msg_type: MessageType::Control as u8,
                session_nonce: self.session_nonce,
                video_stream_id: header_video_stream_id,
                seq,
                payload_len: payload.len() as u32,
                ..Default::default()
            },
            payload,
        };
        encode_packet(&packet).ok()
    }

    pub(crate) fn encode_clock_packet(
        &mut self,
        message: &ClockMessage,
        seq: u32,
    ) -> Option<Vec<u8>> {
        let payload = encode_clock_message(message).ok()?;
        let packet = Packet {
            header: Header {
                msg_type: MessageType::Clock as u8,
                session_nonce: self.session_nonce,
                seq,
                payload_len: payload.len() as u32,
                timestamp_us: message.t0_ns / 1_000,
                ..Default::default()
            },
            payload: payload.to_vec(),
        };
        encode_packet(&packet).ok()
    }

    pub(crate) fn queue_outbound(&mut self, bytes: Vec<u8>) {
        if bytes.is_empty() {
            return;
        }
        while self.outbound.len() >= K_MAX_PENDING_OUTBOUND {
            if self.write_offset > 0 && self.outbound.len() > 1 {
                // Preserve the partially written front frame to avoid corrupting wire framing.
                let _ = self.outbound.remove(1);
            } else if self.write_offset == 0 {
                let _ = self.outbound.pop_front();
                self.outbound_front_is_low_priority = false;
            } else {
                return;
            }
        }
        self.outbound.push_back(bytes);
    }

    pub(crate) fn queue_low_priority_outbound(&mut self, bytes: Vec<u8>) {
        if bytes.is_empty() {
            return;
        }
        while self.low_priority_outbound.len() >= K_MAX_PENDING_LOW_PRIORITY_OUTBOUND {
            self.low_priority_outbound.pop_front();
        }
        self.low_priority_outbound.push_back(bytes);
    }

    pub(crate) fn queue_audio_outbound(&mut self, bytes: Vec<u8>) {
        if bytes.is_empty() {
            return;
        }
        while self.audio_outbound.len() >= K_MAX_QUEUED_AUDIO_FRAMES {
            self.audio_outbound.pop_front();
        }
        self.audio_outbound.push_back(bytes);
    }

    #[must_use]
    pub(crate) fn pending_audio_outbound(&self) -> usize {
        self.audio_outbound.len()
    }

    #[must_use]
    pub(crate) fn has_outbound(&self) -> bool {
        !self.outbound.is_empty()
    }

    pub(crate) fn maybe_build_heartbeat(
        &mut self,
        now_ns: u64,
        interval_ns: u64,
    ) -> Option<Vec<u8>> {
        if !self.liveness_active
            || matches!(self.state, SessionState::Stopping | SessionState::Stopped)
        {
            return None;
        }
        let max_next = now_ns.saturating_add(interval_ns);
        if self.next_heartbeat_ns > max_next {
            self.next_heartbeat_ns = max_next;
        }
        if now_ns < self.next_heartbeat_ns {
            return None;
        }
        self.next_heartbeat_ns = now_ns.saturating_add(interval_ns);
        self.encode_control_packet(ControlOpcode::Heartbeat, 0, 0, Vec::new(), 0)
    }

    pub(crate) fn decode_stream_event(
        &mut self,
        event: StreamEvent,
        now_ns: u64,
    ) -> DecodedEndpointEvent {
        match event.kind {
            StreamEventKind::StreamError => DecodedEndpointEvent::StreamError,
            StreamEventKind::RejectedMessage => {
                if event.error.action == ErrorAction::RequestRecovery {
                    DecodedEndpointEvent::Recovery(event)
                } else {
                    DecodedEndpointEvent::Ignore
                }
            }
            StreamEventKind::VideoFrame => {
                if self.session_nonce != 0 && event.header.session_nonce != self.session_nonce {
                    return DecodedEndpointEvent::Ignore;
                }
                self.mark_valid_message(now_ns);
                DecodedEndpointEvent::Video {
                    header: event.header,
                    payload: event.payload,
                    recovery_id: event.recovery_id,
                }
            }
            StreamEventKind::Message => {
                if self.session_nonce != 0 && event.header.session_nonce != self.session_nonce {
                    return DecodedEndpointEvent::Ignore;
                }
                let msg_type = event.header.msg_type;
                if msg_type == MessageType::Clock as u8 {
                    self.mark_valid_message(now_ns);
                    return DecodedEndpointEvent::Clock {
                        header: event.header,
                        payload: event.payload,
                    };
                }
                if msg_type == MessageType::Input as u8 {
                    self.mark_valid_message(now_ns);
                    return DecodedEndpointEvent::Input {
                        header: event.header,
                        payload: event.payload,
                    };
                }
                if msg_type == MessageType::Audio as u8 {
                    self.mark_valid_message(now_ns);
                    return DecodedEndpointEvent::Audio {
                        header: event.header,
                        payload: event.payload,
                    };
                }
                if msg_type != MessageType::Control as u8 {
                    return DecodedEndpointEvent::Ignore;
                }
                match decode_control_payload(&event.payload) {
                    Ok(message) => {
                        self.mark_valid_message(now_ns);
                        DecodedEndpointEvent::Control {
                            header: event.header,
                            message,
                        }
                    }
                    Err(err) => {
                        if err.code == ErrorCode::UnsupportedControlOpcode
                            && err.action == ErrorAction::DiscardMessage
                        {
                            self.mark_valid_message(now_ns);
                            DecodedEndpointEvent::Ignore
                        } else {
                            DecodedEndpointEvent::MalformedControl
                        }
                    }
                }
            }
        }
    }

    /// Flushes outbound, audio, and up to 1 low-priority packet per cycle,
    /// coalescing consecutive packets up to 4096 bytes.
    /// Returns `Err(IoError)` if the underlying `ByteIo` fails.
    pub(crate) fn flush(&mut self, io: &mut dyn ByteIo) -> Result<(), SessionFailure> {
        let mut sent_low_priority_this_flush = false;
        loop {
            while !self.outbound.is_empty() {
                if self.write_offset == 0
                    && self.outbound.len() >= 2
                    && self.outbound[0].len() < K_MAX_COALESCED_WRITE_BYTES
                {
                    let mut coalesced = self.outbound.pop_front().unwrap();
                    while let Some(next) = self.outbound.front() {
                        if coalesced.len() + next.len() <= K_MAX_COALESCED_WRITE_BYTES {
                            let part = self.outbound.pop_front().unwrap();
                            coalesced.extend_from_slice(&part);
                        } else {
                            break;
                        }
                    }
                    self.outbound.push_front(coalesced);
                }
                if !self.write_front_packet(io)? {
                    return Ok(());
                }
                if self.write_offset == 0 && self.outbound_front_is_low_priority {
                    self.outbound_front_is_low_priority = false;
                    sent_low_priority_this_flush = true;
                }
            }
            if let Some(audio) = self.audio_outbound.pop_front() {
                self.outbound.push_back(audio);
                self.outbound_front_is_low_priority = false;
                continue;
            }
            break;
        }

        if sent_low_priority_this_flush {
            return Ok(());
        }
        let Some(low) = self.low_priority_outbound.pop_front() else {
            return Ok(());
        };
        self.outbound.push_back(low);
        self.outbound_front_is_low_priority = true;
        while !self.outbound.is_empty() {
            if !self.write_front_packet(io)? {
                return Ok(());
            }
            if self.write_offset == 0 && self.outbound_front_is_low_priority {
                self.outbound_front_is_low_priority = false;
                return Ok(());
            }
        }
        Ok(())
    }

    fn write_front_packet(&mut self, io: &mut dyn ByteIo) -> Result<bool, SessionFailure> {
        let remaining = &self.outbound[0][self.write_offset..];
        let result = io.write(remaining);
        if result.status == IoStatus::WouldBlock {
            return Ok(false);
        }
        if result.status != IoStatus::Ok || result.bytes == 0 || result.bytes > remaining.len() {
            self.clear_outbound();
            return Err(SessionFailure::IoError);
        }
        self.write_offset += result.bytes;
        if self.write_offset == self.outbound[0].len() {
            self.outbound.pop_front();
            self.write_offset = 0;
        }
        Ok(true)
    }

    // --- Shared Clipboard & v1.2 control helpers ---

    pub(crate) fn build_clipboard_packets(
        &mut self,
        utf8: &str,
        negotiated: bool,
        config_id: u32,
    ) -> Result<Vec<Vec<u8>>, ClipboardSendStatus> {
        if self.is_terminal() {
            return Err(ClipboardSendStatus::SessionFailed);
        }
        if self.state != SessionState::Streaming || self.negotiated.is_none() {
            return Err(ClipboardSendStatus::NotStreaming);
        }
        if !negotiated {
            return Err(ClipboardSendStatus::NotNegotiated);
        }
        if utf8.is_empty() {
            return Err(ClipboardSendStatus::EmptyPayload);
        }
        if utf8.len() > K_CLIPBOARD_MAX_UTF8_BYTES {
            return Err(ClipboardSendStatus::TooLarge);
        }
        if !is_valid_utf8(utf8.as_bytes()) {
            return Err(ClipboardSendStatus::InvalidUtf8);
        }
        let transfer_id = self.next_clipboard_transfer_id;
        self.next_clipboard_transfer_id = self.next_clipboard_transfer_id.wrapping_add(1);
        if self.next_clipboard_transfer_id == 0 {
            self.next_clipboard_transfer_id = 1;
        }
        let chunks = split_clipboard_text(utf8.as_bytes(), transfer_id)
            .map_err(|_| ClipboardSendStatus::InvalidUtf8)?;
        let mut bodies = Vec::with_capacity(chunks.len());
        for chunk in &chunks {
            bodies.push(
                encode_clipboard_sync_chunk(chunk).map_err(|_| ClipboardSendStatus::InvalidUtf8)?,
            );
        }
        let mut packets = Vec::with_capacity(bodies.len());
        for body in bodies {
            if let Some(pkt) =
                self.encode_control_packet(ControlOpcode::ClipboardSync, 0, config_id, body, 0)
            {
                packets.push(pkt);
            }
        }
        Ok(packets)
    }

    pub(crate) fn handle_clipboard_sync_inner(
        &mut self,
        message: &ControlMessage,
        negotiated: bool,
        config_id: u32,
    ) -> Option<Vec<u8>> {
        if self.state != SessionState::Streaming || !negotiated {
            return None;
        }
        let res = self.clipboard_reassembler.feed_encoded(&message.body);
        if res.status != ClipboardFeedStatus::Complete {
            return None;
        }
        let text = res.text?;
        let transfer_id = text.transfer_id;
        let total_bytes = text.text.len() as u32;
        let content_hash32 = text.content_hash32;
        if self.received_clipboard_texts.len() >= K_MAX_QUEUED_CLIPBOARD_TEXTS {
            self.received_clipboard_texts.remove(0);
        }
        self.received_clipboard_texts.push(text);
        let ack_chunk = make_clipboard_ack_chunk(transfer_id, total_bytes, content_hash32);
        let ack_body = encode_clipboard_sync_chunk(&ack_chunk).ok()?;
        self.encode_control_packet(ControlOpcode::ClipboardSync, 0, config_id, ack_body, 0)
    }

    pub(crate) fn take_clipboard_texts(&mut self) -> Vec<ReceivedClipboardText> {
        std::mem::take(&mut self.received_clipboard_texts)
    }

    pub(crate) fn clear_clipboard_state(&mut self) {
        self.clipboard_reassembler.reset();
        self.received_clipboard_texts.clear();
    }

    pub(crate) fn build_color_profile_packet(
        &mut self,
        message: &ColorProfileMessage,
        config_id: u32,
    ) -> Result<Vec<u8>, SessionCommandStatus> {
        if self.is_terminal() || self.state != SessionState::Streaming || self.negotiated.is_none()
        {
            return Err(SessionCommandStatus::InvalidState);
        }
        let body =
            encode_color_profile(message).map_err(|_| SessionCommandStatus::InvalidArgument)?;
        self.encode_control_packet(ControlOpcode::SetColorProfile, 0, config_id, body, 0)
            .ok_or(SessionCommandStatus::InvalidState)
    }

    pub(crate) fn handle_set_color_profile_inner(
        &mut self,
        header: &Header,
        message: &ControlMessage,
    ) {
        if header.video_stream_id != 0
            || self.state != SessionState::Streaming
            || self.negotiated.is_none()
        {
            return;
        }
        let Ok(decoded) = decode_color_profile(&message.body) else {
            return;
        };
        let mut next = decoded;
        next.flags &= !K_COLOR_PROFILE_FLAG_ACK;
        if next != self.color_profile {
            self.color_profile = next;
            self.color_profile_revision += 1;
        }
        if self.received_color_profiles.len() >= K_MAX_QUEUED_V120_CONTROL_MESSAGES {
            self.received_color_profiles.remove(0);
        }
        self.received_color_profiles.push(decoded);
    }

    pub(crate) fn take_color_profile_messages(&mut self) -> Vec<ColorProfileMessage> {
        std::mem::take(&mut self.received_color_profiles)
    }

    pub(crate) const fn color_profile(&self) -> ColorProfileMessage {
        self.color_profile
    }

    pub(crate) const fn color_profile_revision(&self) -> u64 {
        self.color_profile_revision
    }

    pub(crate) fn build_mic_control_packet(
        &mut self,
        message: &MicControlMessage,
        config_id: u32,
    ) -> Result<Vec<u8>, SessionCommandStatus> {
        if self.is_terminal() || self.state != SessionState::Streaming || self.negotiated.is_none()
        {
            return Err(SessionCommandStatus::InvalidState);
        }
        let body =
            encode_mic_control(message).map_err(|_| SessionCommandStatus::InvalidArgument)?;
        self.encode_control_packet(ControlOpcode::MicControl, 0, config_id, body, 0)
            .ok_or(SessionCommandStatus::InvalidState)
    }

    pub(crate) fn handle_mic_control_inner(&mut self, header: &Header, message: &ControlMessage) {
        if header.video_stream_id != 0
            || self.state != SessionState::Streaming
            || self.negotiated.is_none()
        {
            return;
        }
        let Ok(decoded) = decode_mic_control(&message.body) else {
            return;
        };
        if self.received_mic_controls.len() >= K_MAX_QUEUED_V120_CONTROL_MESSAGES {
            self.received_mic_controls.remove(0);
        }
        self.received_mic_controls.push(decoded);
    }

    pub(crate) fn take_mic_control_messages(&mut self) -> Vec<MicControlMessage> {
        std::mem::take(&mut self.received_mic_controls)
    }

    pub(crate) fn build_lan_video_config_packet(
        &mut self,
        message: &LanVideoConfigMessage,
        config_id: u32,
    ) -> Result<Vec<u8>, SessionCommandStatus> {
        if self.is_terminal() || self.state != SessionState::Streaming || self.negotiated.is_none()
        {
            return Err(SessionCommandStatus::InvalidState);
        }
        let body =
            encode_lan_video_config(message).map_err(|_| SessionCommandStatus::InvalidArgument)?;
        self.encode_control_packet(ControlOpcode::LanVideoConfig, 0, config_id, body, 0)
            .ok_or(SessionCommandStatus::InvalidState)
    }

    pub(crate) fn handle_lan_video_config_inner(
        &mut self,
        header: &Header,
        message: &ControlMessage,
    ) {
        if header.video_stream_id != 0
            || self.state != SessionState::Streaming
            || self.negotiated.is_none()
        {
            return;
        }
        let Ok(decoded) = decode_lan_video_config(&message.body) else {
            return;
        };
        let mut next = decoded;
        next.flags &= !K_LAN_VIDEO_CONFIG_FLAG_ACK;
        if self.lan_video_config != Some(next) {
            self.lan_video_config = Some(next);
            self.lan_video_config_revision += 1;
        }
        if self.received_lan_video_configs.len() >= K_MAX_QUEUED_V120_CONTROL_MESSAGES {
            self.received_lan_video_configs.remove(0);
        }
        self.received_lan_video_configs.push(decoded);
    }

    pub(crate) fn take_lan_video_config_messages(&mut self) -> Vec<LanVideoConfigMessage> {
        std::mem::take(&mut self.received_lan_video_configs)
    }

    pub(crate) const fn lan_video_config(&self) -> Option<&LanVideoConfigMessage> {
        self.lan_video_config.as_ref()
    }

    pub(crate) const fn lan_video_config_revision(&self) -> u64 {
        self.lan_video_config_revision
    }

    pub(crate) fn build_lan_transport_feedback_packet(
        &mut self,
        message: &LanTransportFeedbackMessage,
        config_id: u32,
    ) -> Result<Vec<u8>, SessionCommandStatus> {
        if self.is_terminal() || self.state != SessionState::Streaming || self.negotiated.is_none()
        {
            return Err(SessionCommandStatus::InvalidState);
        }
        let body = encode_lan_transport_feedback(message)
            .map_err(|_| SessionCommandStatus::InvalidArgument)?;
        self.encode_control_packet(ControlOpcode::LanTransportFeedback, 0, config_id, body, 0)
            .ok_or(SessionCommandStatus::InvalidState)
    }

    pub(crate) fn handle_lan_transport_feedback_inner(
        &mut self,
        header: &Header,
        message: &ControlMessage,
    ) {
        if header.video_stream_id != 0
            || self.state != SessionState::Streaming
            || self.negotiated.is_none()
        {
            return;
        }
        let Ok(decoded) = decode_lan_transport_feedback(&message.body) else {
            return;
        };
        self.last_lan_transport_feedback = Some(decoded);
        if self.received_lan_transport_feedbacks.len() >= K_MAX_QUEUED_V120_CONTROL_MESSAGES {
            self.received_lan_transport_feedbacks.remove(0);
        }
        self.received_lan_transport_feedbacks.push(decoded);
    }

    pub(crate) fn take_lan_transport_feedback_messages(
        &mut self,
    ) -> Vec<LanTransportFeedbackMessage> {
        std::mem::take(&mut self.received_lan_transport_feedbacks)
    }

    pub(crate) const fn last_lan_transport_feedback(&self) -> Option<&LanTransportFeedbackMessage> {
        self.last_lan_transport_feedback.as_ref()
    }

    pub(crate) fn clear_v120_control_state(&mut self) {
        self.received_color_profiles.clear();
        self.received_mic_controls.clear();
        self.received_lan_video_configs.clear();
        self.received_lan_transport_feedbacks.clear();
    }

    fn arm_timeout(&mut self, failure: SessionFailure, now_ns: u64) {
        self.timeout_failure = Some(failure);
        let timeout_ns = if failure == SessionFailure::InitialIdrTimeout
            && self.limits.initial_idr_timeout_ns != 0
        {
            self.limits.initial_idr_timeout_ns
        } else {
            self.limits.stage_timeout_ns
        };
        self.deadline_ns = Some(now_ns.saturating_add(timeout_ns));
    }

    fn disarm_timeout(&mut self) {
        self.deadline_ns = None;
        self.timeout_failure = None;
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn endpoint_core_outbound_queue_is_bounded() {
        let mut core = EndpointCore::new(SessionLimits::default(), 1);
        let total = K_MAX_PENDING_OUTBOUND + 128;
        for i in 0..total {
            core.queue_outbound(i.to_le_bytes().to_vec());
        }
        assert_eq!(core.outbound.len(), K_MAX_PENDING_OUTBOUND);
        // Oldest entries should have been dropped, preserving the newest packet.
        assert_eq!(
            core.outbound.front().unwrap(),
            &(total - K_MAX_PENDING_OUTBOUND).to_le_bytes()
        );
        assert_eq!(core.outbound.back().unwrap(), &(total - 1).to_le_bytes());
    }

    #[test]
    fn endpoint_core_outbound_preserves_partially_written_front_packet() {
        let mut core = EndpointCore::new(SessionLimits::default(), 1);
        let first = vec![0xAA; 16];
        core.queue_outbound(first.clone());
        core.write_offset = 4;
        for i in 1..(K_MAX_PENDING_OUTBOUND + 32) {
            core.queue_outbound(i.to_le_bytes().to_vec());
        }
        assert_eq!(core.outbound.len(), K_MAX_PENDING_OUTBOUND);
        assert_eq!(core.outbound.front().unwrap(), &first);
        assert_eq!(core.write_offset, 4);
    }
}
