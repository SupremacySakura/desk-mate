//! C-ABI bindings for `deskmate-protocol` wire codecs, control messages,
//! clipboard reassembly, TouchBar messages, clock sync, recovery ID, and
//! session type helpers.

use std::ptr;

use deskmate_protocol::lifecycle::{
    decode_clock_message, encode_clock_message, ClockEstimate, ClockMessage, ClockMessageKind,
    ClockSample, ClockSyncEstimator,
};
use deskmate_protocol::protocol::{
    color_profile_mode_name, decode_audio_payload, decode_capabilities,
    decode_clipboard_sync_chunk, decode_color_profile, decode_control_payload, decode_header,
    decode_input_payload, decode_input_share_control, decode_lan_transport_feedback,
    decode_lan_video_config, decode_mic_control, decode_pen_input_payload, decode_refresh_hz,
    decode_session_readiness, decode_set_work_mode, decode_stream_prepare_body,
    decode_stream_profile, decode_stream_quality, decode_tablet_target_info, decode_text_input,
    decode_touch_bar_action, decode_touch_bar_app_list, decode_touch_bar_lyric_state,
    decode_touch_bar_media_art, decode_touch_bar_media_state, decode_touch_bar_spectrum,
    decode_touch_bar_subscribe, decode_touch_bar_system_state, dynamic_range_mode_name,
    encode_audio_payload, encode_capabilities, encode_clipboard_sync_chunk, encode_color_profile,
    encode_control_payload, encode_header, encode_input_payload, encode_input_share_control,
    encode_lan_transport_feedback, encode_lan_video_config, encode_mic_control, encode_packet,
    encode_pen_input_payload, encode_refresh_hz, encode_session_readiness, encode_set_work_mode,
    encode_stream_prepare_body, encode_stream_profile, encode_stream_quality,
    encode_tablet_target_info, encode_text_input, encode_touch_bar_action,
    encode_touch_bar_app_list, encode_touch_bar_lyric_state, encode_touch_bar_media_art,
    encode_touch_bar_media_state, encode_touch_bar_spectrum, encode_touch_bar_subscribe,
    encode_touch_bar_system_state, encode_video_fragments, format_refresh_hz, host_os_name,
    input_share_action_name, is_pen_input_payload, is_session_level_message,
    is_supported_message_type, lan_fec_mode_name, make_clipboard_ack_chunk,
    mic_control_command_name, readiness_stage_name, split_clipboard_text,
    stream_quality_preset_name, trackpad_backend_name, validate_header_structure, work_mode_name,
    AudioCodec, AudioFrame, CapabilitySet, ClipboardFeedResult, ClipboardFeedStatus,
    ClipboardReassembler, ClipboardSyncChunk, ColorProfileMessage, ColorProfileMode,
    ControlMessage, ControlOpcode, DisplayResolution, DynamicRangeMode, Header, HostCapabilities,
    HostOs, InputEvent, InputKind, InputShareAction, InputShareControlMessage, LanFecMode,
    LanTransportFeedbackMessage, LanVideoConfigMessage, MicControlCommand, MicControlMessage,
    Packet, PenInputEvent, PenPhase, PixelFormat, ReadinessStage, SessionReadinessMessage,
    SetWorkModeMessage, StreamChromaHint, StreamProfile, StreamQualityMessage, StreamQualityPreset,
    TabletTargetInfoMessage, TextInputMessage, TouchBarActionKind, TouchBarActionMessage,
    TouchBarAppCategory, TouchBarAppEntry, TouchBarAppListMessage, TouchBarArtFormat,
    TouchBarImeMode, TouchBarLyricStateMessage, TouchBarLyricWordSpan, TouchBarMediaArtMessage,
    TouchBarMediaStateMessage, TouchBarPlaybackState, TouchBarSpectrumMessage,
    TouchBarSubscribeMessage, TouchBarSystemStateMessage, TrackpadBackend, VideoEncoder,
    VideoFrameToSend, WorkMode, K_MAX_CAPABILITY_ITEMS, K_TB_MAX_APP_LIST_ENTRIES,
    K_TB_MAX_LYRIC_WORD_SPANS, K_WIRE_HEADER_SIZE,
};
use deskmate_protocol::recovery::{decode_recovery_id, encode_recovery_id};
use deskmate_protocol::session::{
    session_failure_name, session_state_name, should_restart_session_on_same_link, SessionFailure,
    SessionState,
};

use crate::ffi_util::{is_valid_slice_len, DmOwnedBytes, DmProtoError, DmSlice};

// ---------------------------------------------------------------------------
// Conversion helpers for small enums (preserve raw values where protocol allows)
// ---------------------------------------------------------------------------

pub(crate) fn work_mode_from_u8(v: u8) -> Option<WorkMode> {
    match v {
        1 => Some(WorkMode::ExtendedDisplay),
        2 => Some(WorkMode::KeyboardTrackpad),
        3 => Some(WorkMode::MirrorDisplay),
        4 => Some(WorkMode::DrawingTablet),
        5 => Some(WorkMode::InputShare),
        _ => None,
    }
}

pub(crate) fn host_os_from_u8(v: u8) -> HostOs {
    match v {
        1 => HostOs::MacOS,
        2 => HostOs::Windows,
        _ => HostOs::Unknown,
    }
}

pub(crate) fn trackpad_backend_from_u8(v: u8) -> TrackpadBackend {
    match v {
        1 => TrackpadBackend::NativeVirtualHid,
        2 => TrackpadBackend::QuartzCompatible,
        3 => TrackpadBackend::SimulatedPhysics,
        _ => TrackpadBackend::Unknown,
    }
}

pub(crate) fn control_opcode_from_u8(v: u8) -> Option<ControlOpcode> {
    ControlOpcode::from_u8(v)
}

pub(crate) fn input_kind_from_u8(v: u8) -> Option<InputKind> {
    match v {
        1 => Some(InputKind::TouchDown),
        2 => Some(InputKind::TouchMove),
        3 => Some(InputKind::TouchUp),
        4 => Some(InputKind::TouchCancel),
        5 => Some(InputKind::Scroll),
        6 => Some(InputKind::Key),
        7 => Some(InputKind::Pen),
        _ => None,
    }
}

pub(crate) fn pen_phase_from_u8(v: u8) -> Option<PenPhase> {
    match v {
        1 => Some(PenPhase::HoverEnter),
        2 => Some(PenPhase::HoverMove),
        3 => Some(PenPhase::HoverExit),
        4 => Some(PenPhase::Down),
        5 => Some(PenPhase::Move),
        6 => Some(PenPhase::Up),
        7 => Some(PenPhase::Cancel),
        _ => None,
    }
}

pub(crate) fn audio_codec_from_u8(v: u8) -> Option<AudioCodec> {
    match v {
        1 => Some(AudioCodec::PcmS16Le),
        _ => None,
    }
}

pub(crate) fn stream_quality_preset_from_u8(v: u8) -> Option<StreamQualityPreset> {
    match v {
        0 => Some(StreamQualityPreset::Standard),
        1 => Some(StreamQualityPreset::TextSharp),
        _ => None,
    }
}

pub(crate) fn stream_chroma_hint_from_u8(v: u8) -> Option<StreamChromaHint> {
    match v {
        0 => Some(StreamChromaHint::Auto420),
        1 => Some(StreamChromaHint::Prefer444),
        _ => None,
    }
}

pub(crate) fn color_profile_mode_from_u8(v: u8) -> Option<ColorProfileMode> {
    match v {
        0 => Some(ColorProfileMode::Auto),
        1 => Some(ColorProfileMode::StandardSrgb),
        2 => Some(ColorProfileMode::DisplayP3),
        _ => None,
    }
}

pub(crate) fn mic_control_command_from_u8(v: u8) -> Option<MicControlCommand> {
    match v {
        1 => Some(MicControlCommand::Start),
        2 => Some(MicControlCommand::Stop),
        3 => Some(MicControlCommand::Mute),
        4 => Some(MicControlCommand::Unmute),
        5 => Some(MicControlCommand::StatusReport),
        _ => None,
    }
}

pub(crate) fn lan_fec_mode_from_u8(v: u8) -> Option<LanFecMode> {
    match v {
        0 => Some(LanFecMode::Auto),
        1 => Some(LanFecMode::Off),
        2 => Some(LanFecMode::High),
        _ => None,
    }
}

pub(crate) fn readiness_stage_from_u8(v: u8) -> Option<ReadinessStage> {
    match v {
        0 => Some(ReadinessStage::Waiting),
        1 => Some(ReadinessStage::PacketsReceived),
        2 => Some(ReadinessStage::DecodedOutput),
        3 => Some(ReadinessStage::RenderCommitted),
        4 => Some(ReadinessStage::SystemPresented),
        5 => Some(ReadinessStage::InputChannelReady),
        6 => Some(ReadinessStage::PeerUnsupported),
        7 => Some(ReadinessStage::Failed),
        _ => None,
    }
}

pub(crate) fn input_share_action_from_u8(v: u8) -> Option<InputShareAction> {
    match v {
        1 => Some(InputShareAction::CapabilityProbe),
        2 => Some(InputShareAction::RequestConsent),
        3 => Some(InputShareAction::ConsentGrantOnce),
        4 => Some(InputShareAction::ConsentGrantAlways),
        5 => Some(InputShareAction::ConsentDeny),
        6 => Some(InputShareAction::Revoke),
        7 => Some(InputShareAction::FocusEnter),
        8 => Some(InputShareAction::FocusLeave),
        9 => Some(InputShareAction::EmergencyStop),
        10 => Some(InputShareAction::Heartbeat),
        11 => Some(InputShareAction::StatusSync),
        _ => None,
    }
}

pub(crate) fn video_encoder_from_u8(v: u8) -> Option<VideoEncoder> {
    match v {
        1 => Some(VideoEncoder::H264),
        2 => Some(VideoEncoder::Hevc),
        _ => None,
    }
}

pub(crate) fn pixel_format_from_u8(v: u8) -> Option<PixelFormat> {
    match v {
        1 => Some(PixelFormat::Nv12),
        2 => Some(PixelFormat::P010),
        3 => Some(PixelFormat::Bgra8),
        _ => None,
    }
}

pub(crate) fn session_failure_from_u8(v: u8) -> Option<SessionFailure> {
    match v {
        0 => Some(SessionFailure::None),
        1 => Some(SessionFailure::UnsupportedProtocolRevision),
        2 => Some(SessionFailure::NoCommonCapabilities),
        3 => Some(SessionFailure::InvalidConfiguration),
        4 => Some(SessionFailure::MalformedControlMessage),
        5 => Some(SessionFailure::UnexpectedMessage),
        6 => Some(SessionFailure::HelloTimeout),
        7 => Some(SessionFailure::ReadyTimeout),
        8 => Some(SessionFailure::CommittedTimeout),
        9 => Some(SessionFailure::PrepareTimeout),
        10 => Some(SessionFailure::CommitTimeout),
        11 => Some(SessionFailure::InitialIdrTimeout),
        12 => Some(SessionFailure::PrepareFailed),
        13 => Some(SessionFailure::CommitFailed),
        14 => Some(SessionFailure::DisplayError),
        15 => Some(SessionFailure::IoError),
        16 => Some(SessionFailure::InvalidWireData),
        17 => Some(SessionFailure::HeartbeatTimeout),
        18 => Some(SessionFailure::PauseGraceExpired),
        19 => Some(SessionFailure::SystemSleep),
        20 => Some(SessionFailure::PeerReconnect),
        21 => Some(SessionFailure::PeerDisconnected),
        _ => None,
    }
}

pub(crate) fn session_state_from_u8(v: u8) -> Option<SessionState> {
    match v {
        0 => Some(SessionState::Idle),
        1 => Some(SessionState::AwaitingClientHello),
        2 => Some(SessionState::AwaitingPrepare),
        3 => Some(SessionState::AwaitingReady),
        4 => Some(SessionState::AwaitingCommit),
        5 => Some(SessionState::AwaitingCommitted),
        6 => Some(SessionState::AwaitingFirstIdr),
        7 => Some(SessionState::Streaming),
        8 => Some(SessionState::Paused),
        9 => Some(SessionState::Reconfiguring),
        10 => Some(SessionState::Stopping),
        11 => Some(SessionState::Stopped),
        12 => Some(SessionState::Failed),
        _ => None,
    }
}

pub(crate) fn session_state_to_u8(s: SessionState) -> u8 {
    match s {
        SessionState::Idle => 0,
        SessionState::AwaitingClientHello => 1,
        SessionState::AwaitingPrepare => 2,
        SessionState::AwaitingReady => 3,
        SessionState::AwaitingCommit => 4,
        SessionState::AwaitingCommitted => 5,
        SessionState::AwaitingFirstIdr => 6,
        SessionState::Streaming => 7,
        SessionState::Paused => 8,
        SessionState::Reconfiguring => 9,
        SessionState::Stopping => 10,
        SessionState::Stopped => 11,
        SessionState::Failed => 12,
    }
}

fn clock_kind_from_u8(v: u8) -> Option<ClockMessageKind> {
    match v {
        1 => Some(ClockMessageKind::Request),
        2 => Some(ClockMessageKind::Response),
        _ => None,
    }
}

// ---------------------------------------------------------------------------
// C-ABI structs shared with session_ffi / lan_ffi / platform_ffi
// ---------------------------------------------------------------------------

#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct DmInputEvent {
    pub kind: u8,
    pub pointer_id: u8,
    pub flags: u16,
    pub x: f32,
    pub y: f32,
    pub dx: f32,
    pub dy: f32,
    pub keycode: u32,
    pub timestamp_us: u64,
}

impl From<InputEvent> for DmInputEvent {
    fn from(e: InputEvent) -> Self {
        Self {
            kind: e.kind as u8,
            pointer_id: e.pointer_id,
            flags: e.flags,
            x: e.x,
            y: e.y,
            dx: e.dx,
            dy: e.dy,
            keycode: e.keycode,
            timestamp_us: e.timestamp_us,
        }
    }
}

impl DmInputEvent {
    pub(crate) fn to_proto(self) -> Result<InputEvent, DmProtoError> {
        let kind = input_kind_from_u8(self.kind)
            .ok_or_else(|| DmProtoError::invalid_local("invalid input kind"))?;
        Ok(InputEvent {
            kind,
            pointer_id: self.pointer_id,
            flags: self.flags,
            x: self.x,
            y: self.y,
            dx: self.dx,
            dy: self.dy,
            keycode: self.keycode,
            timestamp_us: self.timestamp_us,
        })
    }
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct DmPenInputEvent {
    pub phase: u8,
    pub flags: u16,
    pub x: f32,
    pub y: f32,
    pub pressure: f32,
    pub tilt_x: f32,
    pub tilt_y: f32,
    pub twist: f32,
    pub timestamp_us: u64,
}

impl From<PenInputEvent> for DmPenInputEvent {
    fn from(e: PenInputEvent) -> Self {
        Self {
            phase: e.phase as u8,
            flags: e.flags,
            x: e.x,
            y: e.y,
            pressure: e.pressure,
            tilt_x: e.tilt_x,
            tilt_y: e.tilt_y,
            twist: e.twist,
            timestamp_us: e.timestamp_us,
        }
    }
}

impl DmPenInputEvent {
    pub(crate) fn to_proto(self) -> Result<PenInputEvent, DmProtoError> {
        let phase = pen_phase_from_u8(self.phase)
            .ok_or_else(|| DmProtoError::invalid_local("invalid pen phase"))?;
        Ok(PenInputEvent {
            phase,
            flags: self.flags,
            x: self.x,
            y: self.y,
            pressure: self.pressure,
            tilt_x: self.tilt_x,
            tilt_y: self.tilt_y,
            twist: self.twist,
            timestamp_us: self.timestamp_us,
        })
    }
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct DmAudioFrame {
    pub codec: u8,
    pub channels: u8,
    pub flags: u16,
    pub sample_rate_hz: u32,
    pub data: DmSlice,
}

impl DmAudioFrame {
    pub(crate) unsafe fn to_proto(self) -> Result<AudioFrame, DmProtoError> {
        let codec = audio_codec_from_u8(self.codec)
            .ok_or_else(|| DmProtoError::invalid_local("invalid audio codec"))?;
        let data = unsafe { self.data.as_bytes() }
            .map_err(|()| DmProtoError::invalid_local("invalid audio data slice"))?
            .to_vec();
        Ok(AudioFrame {
            codec,
            channels: self.channels,
            flags: self.flags,
            sample_rate_hz: self.sample_rate_hz,
            data,
        })
    }
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct DmHostCapabilities {
    pub host_os: u8,
    pub trackpad_backend: u8,
    pub input_capabilities: u16,
}

impl From<HostCapabilities> for DmHostCapabilities {
    fn from(c: HostCapabilities) -> Self {
        Self {
            host_os: c.host_os as u8,
            trackpad_backend: c.trackpad_backend as u8,
            input_capabilities: c.input_capabilities,
        }
    }
}

impl From<DmHostCapabilities> for HostCapabilities {
    fn from(c: DmHostCapabilities) -> Self {
        Self {
            host_os: host_os_from_u8(c.host_os),
            trackpad_backend: trackpad_backend_from_u8(c.trackpad_backend),
            input_capabilities: c.input_capabilities,
        }
    }
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct DmSetWorkModeMessage {
    pub mode: u8,
    pub flags: u8,
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct DmStreamQualityMessage {
    pub preset: u8,
    pub chroma_hint: u8,
    pub max_bitrate_mbps: u16,
    pub flags: u8,
}

impl From<StreamQualityMessage> for DmStreamQualityMessage {
    fn from(m: StreamQualityMessage) -> Self {
        Self {
            preset: m.preset as u8,
            chroma_hint: m.chroma_hint as u8,
            max_bitrate_mbps: m.max_bitrate_mbps,
            flags: m.flags,
        }
    }
}

impl DmStreamQualityMessage {
    pub(crate) fn to_proto(self) -> Result<StreamQualityMessage, DmProtoError> {
        let preset = stream_quality_preset_from_u8(self.preset)
            .ok_or_else(|| DmProtoError::invalid_local("invalid stream quality preset"))?;
        let chroma_hint = stream_chroma_hint_from_u8(self.chroma_hint)
            .ok_or_else(|| DmProtoError::invalid_local("invalid chroma hint"))?;
        Ok(StreamQualityMessage {
            preset,
            chroma_hint,
            max_bitrate_mbps: self.max_bitrate_mbps,
            flags: self.flags,
        })
    }
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct DmTabletTargetInfoMessage {
    pub flags: u8,
    pub target_width_px: u32,
    pub target_height_px: u32,
}

impl From<TabletTargetInfoMessage> for DmTabletTargetInfoMessage {
    fn from(m: TabletTargetInfoMessage) -> Self {
        Self {
            flags: m.flags,
            target_width_px: m.target_width_px,
            target_height_px: m.target_height_px,
        }
    }
}

impl From<DmTabletTargetInfoMessage> for TabletTargetInfoMessage {
    fn from(m: DmTabletTargetInfoMessage) -> Self {
        Self {
            flags: m.flags,
            target_width_px: m.target_width_px,
            target_height_px: m.target_height_px,
        }
    }
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct DmColorProfileMessage {
    pub flags: u8,
    pub color_mode: u8,
    pub dynamic_range_mode: u8,
}

impl From<ColorProfileMessage> for DmColorProfileMessage {
    fn from(m: ColorProfileMessage) -> Self {
        Self {
            flags: m.flags,
            color_mode: m.color_mode as u8,
            dynamic_range_mode: m.dynamic_range_mode.as_u8(),
        }
    }
}

impl DmColorProfileMessage {
    pub(crate) fn to_proto(self) -> Result<ColorProfileMessage, DmProtoError> {
        let color_mode = color_profile_mode_from_u8(self.color_mode)
            .ok_or_else(|| DmProtoError::invalid_local("invalid color profile mode"))?;
        Ok(ColorProfileMessage {
            flags: self.flags,
            color_mode,
            dynamic_range_mode: DynamicRangeMode::from_u8(self.dynamic_range_mode),
        })
    }
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct DmMicControlMessage {
    pub command: u8,
    pub flags: u8,
    pub channels: u8,
    pub sample_rate_hz: u32,
}

impl From<MicControlMessage> for DmMicControlMessage {
    fn from(m: MicControlMessage) -> Self {
        Self {
            command: m.command as u8,
            flags: m.flags,
            channels: m.channels,
            sample_rate_hz: m.sample_rate_hz,
        }
    }
}

impl DmMicControlMessage {
    pub(crate) fn to_proto(self) -> Result<MicControlMessage, DmProtoError> {
        let command = mic_control_command_from_u8(self.command)
            .ok_or_else(|| DmProtoError::invalid_local("invalid mic control command"))?;
        Ok(MicControlMessage {
            command,
            flags: self.flags,
            channels: self.channels,
            sample_rate_hz: self.sample_rate_hz,
        })
    }
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct DmLanVideoConfigMessage {
    pub version: u8,
    pub flags: u8,
    pub udp_port: u16,
    pub max_shard_payload: u16,
    pub fec_mode: u8,
    pub key_epoch: u8,
    pub video_stream_id: u32,
}

impl From<LanVideoConfigMessage> for DmLanVideoConfigMessage {
    fn from(m: LanVideoConfigMessage) -> Self {
        Self {
            version: m.version,
            flags: m.flags,
            udp_port: m.udp_port,
            max_shard_payload: m.max_shard_payload,
            fec_mode: m.fec_mode as u8,
            key_epoch: m.key_epoch,
            video_stream_id: m.video_stream_id,
        }
    }
}

impl DmLanVideoConfigMessage {
    pub(crate) fn to_proto(self) -> Result<LanVideoConfigMessage, DmProtoError> {
        let fec_mode = lan_fec_mode_from_u8(self.fec_mode)
            .ok_or_else(|| DmProtoError::invalid_local("invalid lan fec mode"))?;
        Ok(LanVideoConfigMessage {
            version: self.version,
            flags: self.flags,
            udp_port: self.udp_port,
            max_shard_payload: self.max_shard_payload,
            fec_mode,
            key_epoch: self.key_epoch,
            video_stream_id: self.video_stream_id,
        })
    }
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct DmLanTransportFeedbackMessage {
    pub version: u8,
    pub flags: u8,
    pub rtt_us: u32,
    pub jitter_us: u32,
    pub loss_ppm: u32,
    pub fec_recovered_frames: u32,
    pub unrecoverable_frames: u32,
    pub rx_bitrate_kbps: u32,
}

impl From<LanTransportFeedbackMessage> for DmLanTransportFeedbackMessage {
    fn from(m: LanTransportFeedbackMessage) -> Self {
        Self {
            version: m.version,
            flags: m.flags,
            rtt_us: m.rtt_us,
            jitter_us: m.jitter_us,
            loss_ppm: m.loss_ppm,
            fec_recovered_frames: m.fec_recovered_frames,
            unrecoverable_frames: m.unrecoverable_frames,
            rx_bitrate_kbps: m.rx_bitrate_kbps,
        }
    }
}

impl From<DmLanTransportFeedbackMessage> for LanTransportFeedbackMessage {
    fn from(m: DmLanTransportFeedbackMessage) -> Self {
        Self {
            version: m.version,
            flags: m.flags,
            rtt_us: m.rtt_us,
            jitter_us: m.jitter_us,
            loss_ppm: m.loss_ppm,
            fec_recovered_frames: m.fec_recovered_frames,
            unrecoverable_frames: m.unrecoverable_frames,
            rx_bitrate_kbps: m.rx_bitrate_kbps,
        }
    }
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct DmSessionReadinessMessage {
    pub version: u8,
    pub work_mode: u8,
    pub stage: u8,
    pub flags: u8,
    pub video_stream_id: u32,
    pub surface_generation: u32,
    pub config_generation: u32,
    pub reason_code: u16,
}

impl From<SessionReadinessMessage> for DmSessionReadinessMessage {
    fn from(m: SessionReadinessMessage) -> Self {
        Self {
            version: m.version,
            work_mode: m.work_mode as u8,
            stage: m.stage as u8,
            flags: m.flags,
            video_stream_id: m.video_stream_id,
            surface_generation: m.surface_generation,
            config_generation: m.config_generation,
            reason_code: m.reason_code,
        }
    }
}

impl DmSessionReadinessMessage {
    pub(crate) fn to_proto(self) -> Result<SessionReadinessMessage, DmProtoError> {
        let work_mode = work_mode_from_u8(self.work_mode)
            .ok_or_else(|| DmProtoError::invalid_local("invalid work mode"))?;
        let stage = readiness_stage_from_u8(self.stage)
            .ok_or_else(|| DmProtoError::invalid_local("invalid readiness stage"))?;
        Ok(SessionReadinessMessage {
            version: self.version,
            work_mode,
            stage,
            flags: self.flags,
            video_stream_id: self.video_stream_id,
            surface_generation: self.surface_generation,
            config_generation: self.config_generation,
            reason_code: self.reason_code,
        })
    }
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct DmInputShareControlMessage {
    pub version: u8,
    pub action: u8,
    pub flags: u8,
    pub auth_generation: u32,
    pub lease_ttl_ms: u32,
    pub reason_code: u16,
    pub host_identity_hash: DmSlice,
}

impl DmInputShareControlMessage {
    pub(crate) unsafe fn to_proto(self) -> Result<InputShareControlMessage, DmProtoError> {
        let action = input_share_action_from_u8(self.action)
            .ok_or_else(|| DmProtoError::invalid_local("invalid input share action"))?;
        let host_identity_hash = unsafe { self.host_identity_hash.as_str() }
            .map_err(|()| DmProtoError::invalid_local("invalid utf-8 host_identity_hash"))?
            .to_string();
        Ok(InputShareControlMessage {
            version: self.version,
            action,
            flags: self.flags,
            auth_generation: self.auth_generation,
            lease_ttl_ms: self.lease_ttl_ms,
            reason_code: self.reason_code,
            host_identity_hash,
        })
    }
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct DmDisplayResolution {
    pub width: u16,
    pub height: u16,
    pub refresh_hz: u16,
}

impl From<DisplayResolution> for DmDisplayResolution {
    fn from(r: DisplayResolution) -> Self {
        Self {
            width: r.width,
            height: r.height,
            refresh_hz: r.refresh_hz,
        }
    }
}

impl From<DmDisplayResolution> for DisplayResolution {
    fn from(r: DmDisplayResolution) -> Self {
        Self {
            width: r.width,
            height: r.height,
            refresh_hz: r.refresh_hz,
        }
    }
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct DmCapabilitySetView {
    pub encoders: *const u8,
    pub encoders_len: usize,
    pub pixel_formats: *const u8,
    pub pixel_formats_len: usize,
    pub resolutions: *const DmDisplayResolution,
    pub resolutions_len: usize,
}

impl DmCapabilitySetView {
    pub(crate) unsafe fn to_proto(self) -> Result<CapabilitySet, DmProtoError> {
        if self.encoders_len > 0
            && (self.encoders.is_null()
                || !is_valid_slice_len::<u8>(self.encoders_len, K_MAX_CAPABILITY_ITEMS))
        {
            return Err(DmProtoError::invalid_local("invalid encoders slice"));
        }
        if self.pixel_formats_len > 0
            && (self.pixel_formats.is_null()
                || !is_valid_slice_len::<u8>(self.pixel_formats_len, K_MAX_CAPABILITY_ITEMS))
        {
            return Err(DmProtoError::invalid_local("invalid pixel_formats slice"));
        }
        if self.resolutions_len > 0
            && (self.resolutions.is_null()
                || !is_valid_slice_len::<DmDisplayResolution>(
                    self.resolutions_len,
                    K_MAX_CAPABILITY_ITEMS,
                ))
        {
            return Err(DmProtoError::invalid_local("invalid resolutions slice"));
        }
        let mut encoders = Vec::with_capacity(self.encoders_len);
        if self.encoders_len > 0 {
            let slice = unsafe { std::slice::from_raw_parts(self.encoders, self.encoders_len) };
            for &e in slice {
                encoders.push(
                    video_encoder_from_u8(e)
                        .ok_or_else(|| DmProtoError::invalid_local("invalid video encoder"))?,
                );
            }
        }
        let mut pixel_formats = Vec::with_capacity(self.pixel_formats_len);
        if self.pixel_formats_len > 0 {
            let slice =
                unsafe { std::slice::from_raw_parts(self.pixel_formats, self.pixel_formats_len) };
            for &p in slice {
                pixel_formats.push(
                    pixel_format_from_u8(p)
                        .ok_or_else(|| DmProtoError::invalid_local("invalid pixel format"))?,
                );
            }
        }
        let mut resolutions = Vec::with_capacity(self.resolutions_len);
        if self.resolutions_len > 0 {
            let slice =
                unsafe { std::slice::from_raw_parts(self.resolutions, self.resolutions_len) };
            for &r in slice {
                resolutions.push(r.into());
            }
        }
        Ok(CapabilitySet {
            encoders,
            pixel_formats,
            resolutions,
        })
    }
}

pub(crate) unsafe fn emit_capability_set(
    caps: &CapabilitySet,
    ctx: *mut std::ffi::c_void,
    cb: Option<unsafe extern "C" fn(*mut std::ffi::c_void, DmCapabilitySetView)>,
) {
    let Some(cb) = cb else { return };
    let enc: Vec<u8> = caps.encoders.iter().map(|&e| e as u8).collect();
    let pf: Vec<u8> = caps.pixel_formats.iter().map(|&p| p as u8).collect();
    let res: Vec<DmDisplayResolution> = caps.resolutions.iter().copied().map(Into::into).collect();
    let view = DmCapabilitySetView {
        encoders: if enc.is_empty() {
            ptr::null()
        } else {
            enc.as_ptr()
        },
        encoders_len: enc.len(),
        pixel_formats: if pf.is_empty() {
            ptr::null()
        } else {
            pf.as_ptr()
        },
        pixel_formats_len: pf.len(),
        resolutions: if res.is_empty() {
            ptr::null()
        } else {
            res.as_ptr()
        },
        resolutions_len: res.len(),
    };
    unsafe { cb(ctx, view) };
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct DmStreamProfile {
    pub encoder: u8,
    pub pixel_format: u8,
    pub resolution: DmDisplayResolution,
}

impl From<StreamProfile> for DmStreamProfile {
    fn from(p: StreamProfile) -> Self {
        Self {
            encoder: p.encoder as u8,
            pixel_format: p.pixel_format as u8,
            resolution: p.resolution.into(),
        }
    }
}

impl DmStreamProfile {
    pub(crate) fn to_proto(self) -> Result<StreamProfile, DmProtoError> {
        let encoder = video_encoder_from_u8(self.encoder)
            .ok_or_else(|| DmProtoError::invalid_local("invalid video encoder"))?;
        let pixel_format = pixel_format_from_u8(self.pixel_format)
            .ok_or_else(|| DmProtoError::invalid_local("invalid pixel format"))?;
        Ok(StreamProfile {
            encoder,
            pixel_format,
            resolution: self.resolution.into(),
        })
    }
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct DmClipboardSyncChunk {
    pub encoding_version: u8,
    pub flags: u8,
    pub chunk_index: u8,
    pub chunk_total: u8,
    pub transfer_id: u32,
    pub total_utf8_bytes: u32,
    pub content_hash32: u32,
    pub utf8_chunk: DmSlice,
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct DmClipboardFeedResult {
    pub status: u8,
    pub has_text: bool,
    pub transfer_id: u32,
    pub total_utf8_bytes: u32,
    pub content_hash32: u32,
    pub text_transfer_id: u32,
    pub text_content_hash32: u32,
    pub text: DmSlice,
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct DmClockMessage {
    pub kind: u8,
    pub t0_ns: u64,
    pub t1_ns: u64,
    pub t2_ns: u64,
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct DmClockSample {
    pub t0_host_ns: u64,
    pub t1_device_ns: u64,
    pub t2_device_ns: u64,
    pub t3_host_ns: u64,
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct DmClockEstimate {
    pub offset_ns: i64,
    pub rtt_ns: u64,
    pub drift_ppb: i64,
    pub error_bound_ns: u64,
    pub sample_count: usize,
}

impl From<ClockEstimate> for DmClockEstimate {
    fn from(e: ClockEstimate) -> Self {
        Self {
            offset_ns: e.offset_ns,
            rtt_ns: e.rtt_ns,
            drift_ppb: e.drift_ppb,
            error_bound_ns: e.error_bound_ns,
            sample_count: e.sample_count,
        }
    }
}

// ---------------------------------------------------------------------------
// Core header / packet / video fragmentation / control framing
// ---------------------------------------------------------------------------

#[no_mangle]
pub unsafe extern "C" fn dm_proto_encode_header(header: *const Header, out_32: *mut u8) -> bool {
    if header.is_null() || out_32.is_null() {
        return false;
    }
    let bytes = encode_header(unsafe { &*header });
    unsafe { ptr::copy_nonoverlapping(bytes.as_ptr(), out_32, K_WIRE_HEADER_SIZE) };
    true
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_decode_header(
    bytes: DmSlice,
    out_header: *mut Header,
) -> DmProtoError {
    if out_header.is_null() {
        return DmProtoError::invalid_local("null header output pointer");
    }
    let Ok(slice) = (unsafe { bytes.as_bytes() }) else {
        return DmProtoError::invalid_local("invalid header slice");
    };
    match decode_header(slice) {
        Ok(h) => {
            unsafe { *out_header = h };
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_encode_packet(
    header: *const Header,
    payload: DmSlice,
    out_bytes: *mut DmOwnedBytes,
) -> DmProtoError {
    if header.is_null() || out_bytes.is_null() {
        return DmProtoError::invalid_local("null pointer");
    }
    let Ok(payload_slice) = (unsafe { payload.as_bytes() }) else {
        return DmProtoError::invalid_local("invalid payload slice");
    };
    let pkt = Packet {
        header: unsafe { *header },
        payload: payload_slice.to_vec(),
    };
    match encode_packet(&pkt) {
        Ok(buf) => {
            unsafe { *out_bytes = DmOwnedBytes::from_vec(buf) };
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_encode_video_fragments(
    session_nonce: u32,
    video_stream_id: u32,
    seq: u32,
    timestamp_us: u64,
    flags: u16,
    has_recovery_id: bool,
    recovery_id: u32,
    payload: DmSlice,
    max_fragment_payload: usize,
    ctx: *mut std::ffi::c_void,
    on_fragment: Option<unsafe extern "C" fn(*mut std::ffi::c_void, DmSlice)>,
) -> DmProtoError {
    let Ok(payload_slice) = (unsafe { payload.as_bytes() }) else {
        return DmProtoError::invalid_local("invalid video payload slice");
    };
    let frame = VideoFrameToSend {
        session_nonce,
        video_stream_id,
        seq,
        timestamp_us,
        flags,
        recovery_id: has_recovery_id.then_some(recovery_id),
        payload: payload_slice.to_vec(),
    };
    match encode_video_fragments(&frame, max_fragment_payload) {
        Ok(frags) => {
            if let Some(cb) = on_fragment {
                for frag in &frags {
                    unsafe { cb(ctx, DmSlice::from_bytes(frag)) };
                }
            }
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_encode_control_payload(
    opcode: u8,
    proto_rev: u32,
    config_id: u32,
    body: DmSlice,
    out_bytes: *mut DmOwnedBytes,
) -> DmProtoError {
    if out_bytes.is_null() {
        return DmProtoError::invalid_local("null output pointer");
    }
    let Some(opcode) = control_opcode_from_u8(opcode) else {
        return DmProtoError::invalid_local("unsupported control opcode");
    };
    let Ok(body_slice) = (unsafe { body.as_bytes() }) else {
        return DmProtoError::invalid_local("invalid body slice");
    };
    let msg = ControlMessage {
        opcode,
        proto_rev,
        config_id,
        body: body_slice.to_vec(),
    };
    match encode_control_payload(&msg) {
        Ok(buf) => {
            unsafe { *out_bytes = DmOwnedBytes::from_vec(buf) };
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_decode_control_payload(
    payload: DmSlice,
    out_opcode: *mut u8,
    out_proto_rev: *mut u32,
    out_config_id: *mut u32,
    out_body: *mut DmOwnedBytes,
) -> DmProtoError {
    if out_opcode.is_null()
        || out_proto_rev.is_null()
        || out_config_id.is_null()
        || out_body.is_null()
    {
        return DmProtoError::invalid_local("null output pointer");
    }
    let Ok(slice) = (unsafe { payload.as_bytes() }) else {
        return DmProtoError::invalid_local("invalid payload slice");
    };
    match decode_control_payload(slice) {
        Ok(msg) => {
            unsafe {
                *out_opcode = msg.opcode as u8;
                *out_proto_rev = msg.proto_rev;
                *out_config_id = msg.config_id;
                *out_body = DmOwnedBytes::from_vec(msg.body);
            }
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

#[no_mangle]
pub extern "C" fn dm_proto_is_supported_message_type(msg_type: u8) -> bool {
    is_supported_message_type(msg_type)
}

#[no_mangle]
pub extern "C" fn dm_proto_is_session_level_message(msg_type: u8) -> bool {
    is_session_level_message(msg_type)
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_validate_header_structure(header: *const Header) -> DmProtoError {
    if header.is_null() {
        return DmProtoError::invalid_local("null header pointer");
    }
    match validate_header_structure(unsafe { &*header }) {
        None => DmProtoError::OK,
        Some(e) => DmProtoError::from_proto(e),
    }
}

// ---------------------------------------------------------------------------
// Input / Pen / Audio codecs
// ---------------------------------------------------------------------------

#[no_mangle]
pub unsafe extern "C" fn dm_proto_encode_input_payload(
    event: *const DmInputEvent,
    out_bytes: *mut DmOwnedBytes,
) -> DmProtoError {
    if event.is_null() || out_bytes.is_null() {
        return DmProtoError::invalid_local("null pointer");
    }
    let ev = match unsafe { (*event).to_proto() } {
        Ok(v) => v,
        Err(e) => return e,
    };
    match encode_input_payload(&ev) {
        Ok(buf) => {
            unsafe { *out_bytes = DmOwnedBytes::from_vec(buf) };
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_decode_input_payload(
    payload: DmSlice,
    out_event: *mut DmInputEvent,
) -> DmProtoError {
    if out_event.is_null() {
        return DmProtoError::invalid_local("null output pointer");
    }
    let Ok(slice) = (unsafe { payload.as_bytes() }) else {
        return DmProtoError::invalid_local("invalid payload slice");
    };
    match decode_input_payload(slice) {
        Ok(ev) => {
            unsafe { *out_event = ev.into() };
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_is_pen_input_payload(payload: DmSlice) -> bool {
    let Ok(slice) = (unsafe { payload.as_bytes() }) else {
        return false;
    };
    is_pen_input_payload(slice)
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_encode_pen_input_payload(
    event: *const DmPenInputEvent,
    out_bytes: *mut DmOwnedBytes,
) -> DmProtoError {
    if event.is_null() || out_bytes.is_null() {
        return DmProtoError::invalid_local("null pointer");
    }
    let ev = match unsafe { (*event).to_proto() } {
        Ok(v) => v,
        Err(e) => return e,
    };
    match encode_pen_input_payload(&ev) {
        Ok(buf) => {
            unsafe { *out_bytes = DmOwnedBytes::from_vec(buf) };
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_decode_pen_input_payload(
    payload: DmSlice,
    out_event: *mut DmPenInputEvent,
) -> DmProtoError {
    if out_event.is_null() {
        return DmProtoError::invalid_local("null output pointer");
    }
    let Ok(slice) = (unsafe { payload.as_bytes() }) else {
        return DmProtoError::invalid_local("invalid payload slice");
    };
    match decode_pen_input_payload(slice) {
        Ok(ev) => {
            unsafe { *out_event = ev.into() };
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_encode_audio_payload(
    frame: *const DmAudioFrame,
    out_bytes: *mut DmOwnedBytes,
) -> DmProtoError {
    if frame.is_null() || out_bytes.is_null() {
        return DmProtoError::invalid_local("null pointer");
    }
    let f = match unsafe { (*frame).to_proto() } {
        Ok(v) => v,
        Err(e) => return e,
    };
    match encode_audio_payload(&f) {
        Ok(buf) => {
            unsafe { *out_bytes = DmOwnedBytes::from_vec(buf) };
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_decode_audio_payload(
    payload: DmSlice,
    out_codec: *mut u8,
    out_channels: *mut u8,
    out_flags: *mut u16,
    out_sample_rate_hz: *mut u32,
    out_data: *mut DmOwnedBytes,
) -> DmProtoError {
    if out_codec.is_null()
        || out_channels.is_null()
        || out_flags.is_null()
        || out_sample_rate_hz.is_null()
        || out_data.is_null()
    {
        return DmProtoError::invalid_local("null output pointer");
    }
    let Ok(slice) = (unsafe { payload.as_bytes() }) else {
        return DmProtoError::invalid_local("invalid payload slice");
    };
    match decode_audio_payload(slice) {
        Ok(frame) => {
            unsafe {
                *out_codec = frame.codec as u8;
                *out_channels = frame.channels;
                *out_flags = frame.flags;
                *out_sample_rate_hz = frame.sample_rate_hz;
                *out_data = DmOwnedBytes::from_vec(frame.data);
            }
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

// ---------------------------------------------------------------------------
// Control message codecs (protocol.hpp)
// ---------------------------------------------------------------------------

#[no_mangle]
pub unsafe extern "C" fn dm_proto_encode_set_work_mode(
    msg: *const DmSetWorkModeMessage,
    out_bytes: *mut DmOwnedBytes,
) -> DmProtoError {
    if msg.is_null() || out_bytes.is_null() {
        return DmProtoError::invalid_local("null pointer");
    }
    let m = unsafe { *msg };
    let Some(mode) = work_mode_from_u8(m.mode) else {
        return DmProtoError::invalid_local("invalid work mode");
    };
    match encode_set_work_mode(&SetWorkModeMessage {
        mode,
        flags: m.flags,
    }) {
        Ok(buf) => {
            unsafe { *out_bytes = DmOwnedBytes::from_vec(buf) };
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_decode_set_work_mode(
    body: DmSlice,
    out_msg: *mut DmSetWorkModeMessage,
) -> DmProtoError {
    if out_msg.is_null() {
        return DmProtoError::invalid_local("null output pointer");
    }
    let Ok(slice) = (unsafe { body.as_bytes() }) else {
        return DmProtoError::invalid_local("invalid body slice");
    };
    match decode_set_work_mode(slice) {
        Ok(m) => {
            unsafe {
                *out_msg = DmSetWorkModeMessage {
                    mode: m.mode as u8,
                    flags: m.flags,
                };
            }
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_encode_stream_quality(
    msg: *const DmStreamQualityMessage,
    out_bytes: *mut DmOwnedBytes,
) -> DmProtoError {
    if msg.is_null() || out_bytes.is_null() {
        return DmProtoError::invalid_local("null pointer");
    }
    let m = match unsafe { (*msg).to_proto() } {
        Ok(v) => v,
        Err(e) => return e,
    };
    match encode_stream_quality(&m) {
        Ok(buf) => {
            unsafe { *out_bytes = DmOwnedBytes::from_vec(buf) };
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_decode_stream_quality(
    body: DmSlice,
    out_msg: *mut DmStreamQualityMessage,
) -> DmProtoError {
    if out_msg.is_null() {
        return DmProtoError::invalid_local("null output pointer");
    }
    let Ok(slice) = (unsafe { body.as_bytes() }) else {
        return DmProtoError::invalid_local("invalid body slice");
    };
    match decode_stream_quality(slice) {
        Ok(m) => {
            unsafe { *out_msg = m.into() };
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_encode_tablet_target_info(
    msg: *const DmTabletTargetInfoMessage,
    out_bytes: *mut DmOwnedBytes,
) -> DmProtoError {
    if msg.is_null() || out_bytes.is_null() {
        return DmProtoError::invalid_local("null pointer");
    }
    let m: TabletTargetInfoMessage = unsafe { (*msg).into() };
    match encode_tablet_target_info(&m) {
        Ok(buf) => {
            unsafe { *out_bytes = DmOwnedBytes::from_vec(buf) };
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_decode_tablet_target_info(
    body: DmSlice,
    out_msg: *mut DmTabletTargetInfoMessage,
) -> DmProtoError {
    if out_msg.is_null() {
        return DmProtoError::invalid_local("null output pointer");
    }
    let Ok(slice) = (unsafe { body.as_bytes() }) else {
        return DmProtoError::invalid_local("invalid body slice");
    };
    match decode_tablet_target_info(slice) {
        Ok(m) => {
            unsafe { *out_msg = m.into() };
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_encode_color_profile(
    msg: *const DmColorProfileMessage,
    out_bytes: *mut DmOwnedBytes,
) -> DmProtoError {
    if msg.is_null() || out_bytes.is_null() {
        return DmProtoError::invalid_local("null pointer");
    }
    let m = match unsafe { (*msg).to_proto() } {
        Ok(v) => v,
        Err(e) => return e,
    };
    match encode_color_profile(&m) {
        Ok(buf) => {
            unsafe { *out_bytes = DmOwnedBytes::from_vec(buf) };
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_decode_color_profile(
    body: DmSlice,
    out_msg: *mut DmColorProfileMessage,
) -> DmProtoError {
    if out_msg.is_null() {
        return DmProtoError::invalid_local("null output pointer");
    }
    let Ok(slice) = (unsafe { body.as_bytes() }) else {
        return DmProtoError::invalid_local("invalid body slice");
    };
    match decode_color_profile(slice) {
        Ok(m) => {
            unsafe { *out_msg = m.into() };
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_encode_mic_control(
    msg: *const DmMicControlMessage,
    out_bytes: *mut DmOwnedBytes,
) -> DmProtoError {
    if msg.is_null() || out_bytes.is_null() {
        return DmProtoError::invalid_local("null pointer");
    }
    let m = match unsafe { (*msg).to_proto() } {
        Ok(v) => v,
        Err(e) => return e,
    };
    match encode_mic_control(&m) {
        Ok(buf) => {
            unsafe { *out_bytes = DmOwnedBytes::from_vec(buf) };
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_decode_mic_control(
    body: DmSlice,
    out_msg: *mut DmMicControlMessage,
) -> DmProtoError {
    if out_msg.is_null() {
        return DmProtoError::invalid_local("null output pointer");
    }
    let Ok(slice) = (unsafe { body.as_bytes() }) else {
        return DmProtoError::invalid_local("invalid body slice");
    };
    match decode_mic_control(slice) {
        Ok(m) => {
            unsafe { *out_msg = m.into() };
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_encode_lan_video_config(
    msg: *const DmLanVideoConfigMessage,
    out_bytes: *mut DmOwnedBytes,
) -> DmProtoError {
    if msg.is_null() || out_bytes.is_null() {
        return DmProtoError::invalid_local("null pointer");
    }
    let m = match unsafe { (*msg).to_proto() } {
        Ok(v) => v,
        Err(e) => return e,
    };
    match encode_lan_video_config(&m) {
        Ok(buf) => {
            unsafe { *out_bytes = DmOwnedBytes::from_vec(buf) };
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_decode_lan_video_config(
    body: DmSlice,
    out_msg: *mut DmLanVideoConfigMessage,
) -> DmProtoError {
    if out_msg.is_null() {
        return DmProtoError::invalid_local("null output pointer");
    }
    let Ok(slice) = (unsafe { body.as_bytes() }) else {
        return DmProtoError::invalid_local("invalid body slice");
    };
    match decode_lan_video_config(slice) {
        Ok(m) => {
            unsafe { *out_msg = m.into() };
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_encode_lan_transport_feedback(
    msg: *const DmLanTransportFeedbackMessage,
    out_bytes: *mut DmOwnedBytes,
) -> DmProtoError {
    if msg.is_null() || out_bytes.is_null() {
        return DmProtoError::invalid_local("null pointer");
    }
    let m: LanTransportFeedbackMessage = unsafe { (*msg).into() };
    match encode_lan_transport_feedback(&m) {
        Ok(buf) => {
            unsafe { *out_bytes = DmOwnedBytes::from_vec(buf) };
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_decode_lan_transport_feedback(
    body: DmSlice,
    out_msg: *mut DmLanTransportFeedbackMessage,
) -> DmProtoError {
    if out_msg.is_null() {
        return DmProtoError::invalid_local("null output pointer");
    }
    let Ok(slice) = (unsafe { body.as_bytes() }) else {
        return DmProtoError::invalid_local("invalid body slice");
    };
    match decode_lan_transport_feedback(slice) {
        Ok(m) => {
            unsafe { *out_msg = m.into() };
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_encode_text_input(
    text: DmSlice,
    out_bytes: *mut DmOwnedBytes,
) -> DmProtoError {
    if out_bytes.is_null() {
        return DmProtoError::invalid_local("null output pointer");
    }
    let Ok(text_str) = (unsafe { text.as_str() }) else {
        return DmProtoError::invalid_local("invalid utf-8 text");
    };
    match encode_text_input(&TextInputMessage {
        text: text_str.to_string(),
    }) {
        Ok(buf) => {
            unsafe { *out_bytes = DmOwnedBytes::from_vec(buf) };
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_decode_text_input(
    body: DmSlice,
    out_text: *mut DmOwnedBytes,
) -> DmProtoError {
    if out_text.is_null() {
        return DmProtoError::invalid_local("null output pointer");
    }
    let Ok(slice) = (unsafe { body.as_bytes() }) else {
        return DmProtoError::invalid_local("invalid body slice");
    };
    match decode_text_input(slice) {
        Ok(m) => {
            unsafe { *out_text = DmOwnedBytes::from_string(m.text) };
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_encode_session_readiness(
    msg: *const DmSessionReadinessMessage,
    out_bytes: *mut DmOwnedBytes,
) -> DmProtoError {
    if msg.is_null() || out_bytes.is_null() {
        return DmProtoError::invalid_local("null pointer");
    }
    let m = match unsafe { (*msg).to_proto() } {
        Ok(v) => v,
        Err(e) => return e,
    };
    match encode_session_readiness(&m) {
        Ok(buf) => {
            unsafe { *out_bytes = DmOwnedBytes::from_vec(buf) };
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_decode_session_readiness(
    body: DmSlice,
    out_msg: *mut DmSessionReadinessMessage,
) -> DmProtoError {
    if out_msg.is_null() {
        return DmProtoError::invalid_local("null output pointer");
    }
    let Ok(slice) = (unsafe { body.as_bytes() }) else {
        return DmProtoError::invalid_local("invalid body slice");
    };
    match decode_session_readiness(slice) {
        Ok(m) => {
            unsafe { *out_msg = m.into() };
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_encode_input_share_control(
    msg: *const DmInputShareControlMessage,
    out_bytes: *mut DmOwnedBytes,
) -> DmProtoError {
    if msg.is_null() || out_bytes.is_null() {
        return DmProtoError::invalid_local("null pointer");
    }
    let m = match unsafe { (*msg).to_proto() } {
        Ok(v) => v,
        Err(e) => return e,
    };
    match encode_input_share_control(&m) {
        Ok(buf) => {
            unsafe { *out_bytes = DmOwnedBytes::from_vec(buf) };
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_decode_input_share_control(
    body: DmSlice,
    out_msg: *mut DmInputShareControlMessage,
    out_hash: *mut DmOwnedBytes,
) -> DmProtoError {
    if out_msg.is_null() || out_hash.is_null() {
        return DmProtoError::invalid_local("null output pointer");
    }
    let Ok(slice) = (unsafe { body.as_bytes() }) else {
        return DmProtoError::invalid_local("invalid body slice");
    };
    match decode_input_share_control(slice) {
        Ok(m) => {
            let hash_owned = DmOwnedBytes::from_string(m.host_identity_hash);
            unsafe {
                *out_msg = DmInputShareControlMessage {
                    version: m.version,
                    action: m.action as u8,
                    flags: m.flags,
                    auth_generation: m.auth_generation,
                    lease_ttl_ms: m.lease_ttl_ms,
                    reason_code: m.reason_code,
                    host_identity_hash: DmSlice {
                        ptr: hash_owned.ptr,
                        len: hash_owned.len,
                    },
                };
                *out_hash = hash_owned;
            }
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

// ---------------------------------------------------------------------------
// Name helpers
// ---------------------------------------------------------------------------

#[no_mangle]
pub extern "C" fn dm_proto_stream_quality_preset_name(v: u8) -> DmSlice {
    match stream_quality_preset_from_u8(v) {
        Some(p) => DmSlice::from_str(stream_quality_preset_name(p)),
        None => DmSlice::from_str("unknown"),
    }
}

#[no_mangle]
pub extern "C" fn dm_proto_color_profile_mode_name(v: u8) -> DmSlice {
    match color_profile_mode_from_u8(v) {
        Some(m) => DmSlice::from_str(color_profile_mode_name(m)),
        None => DmSlice::from_str("unknown"),
    }
}

#[no_mangle]
pub extern "C" fn dm_proto_dynamic_range_mode_name(v: u8) -> DmSlice {
    DmSlice::from_str(dynamic_range_mode_name(DynamicRangeMode::from_u8(v)))
}

#[no_mangle]
pub extern "C" fn dm_proto_mic_control_command_name(v: u8) -> DmSlice {
    match mic_control_command_from_u8(v) {
        Some(c) => DmSlice::from_str(mic_control_command_name(c)),
        None => DmSlice::from_str("unknown"),
    }
}

#[no_mangle]
pub extern "C" fn dm_proto_lan_fec_mode_name(v: u8) -> DmSlice {
    match lan_fec_mode_from_u8(v) {
        Some(m) => DmSlice::from_str(lan_fec_mode_name(m)),
        None => DmSlice::from_str("unknown"),
    }
}

#[no_mangle]
pub extern "C" fn dm_proto_readiness_stage_name(v: u8) -> DmSlice {
    match readiness_stage_from_u8(v) {
        Some(s) => DmSlice::from_str(readiness_stage_name(s)),
        None => DmSlice::from_str("unknown"),
    }
}

#[no_mangle]
pub extern "C" fn dm_proto_input_share_action_name(v: u8) -> DmSlice {
    match input_share_action_from_u8(v) {
        Some(a) => DmSlice::from_str(input_share_action_name(a)),
        None => DmSlice::from_str("unknown"),
    }
}

#[no_mangle]
pub extern "C" fn dm_proto_work_mode_name(v: u8) -> DmSlice {
    match work_mode_from_u8(v) {
        Some(m) => DmSlice::from_str(work_mode_name(m)),
        None => DmSlice::from_str("unknown"),
    }
}

#[no_mangle]
pub extern "C" fn dm_proto_host_os_name(v: u8) -> DmSlice {
    DmSlice::from_str(host_os_name(host_os_from_u8(v)))
}

#[no_mangle]
pub extern "C" fn dm_proto_trackpad_backend_name(v: u8) -> DmSlice {
    DmSlice::from_str(trackpad_backend_name(trackpad_backend_from_u8(v)))
}

#[no_mangle]
pub extern "C" fn dm_proto_session_failure_name(v: u8) -> DmSlice {
    match session_failure_from_u8(v) {
        Some(f) => DmSlice::from_str(session_failure_name(f)),
        None => DmSlice::from_str("unknown"),
    }
}

#[no_mangle]
pub extern "C" fn dm_proto_session_state_name(v: u8) -> DmSlice {
    match session_state_from_u8(v) {
        Some(s) => DmSlice::from_str(session_state_name(s)),
        None => DmSlice::from_str("unknown"),
    }
}

#[no_mangle]
pub extern "C" fn dm_proto_should_restart_session_on_same_link(
    failure: u8,
    device_answered: bool,
) -> bool {
    session_failure_from_u8(failure)
        .is_some_and(|f| should_restart_session_on_same_link(f, device_answered))
}

// ---------------------------------------------------------------------------
// Capabilities / StreamProfile / Refresh Hz / Recovery ID
// ---------------------------------------------------------------------------

#[no_mangle]
pub extern "C" fn dm_proto_decode_refresh_hz(raw: u16) -> f64 {
    decode_refresh_hz(raw)
}

#[no_mangle]
pub extern "C" fn dm_proto_encode_refresh_hz(hz: f64) -> u16 {
    encode_refresh_hz(hz)
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_format_refresh_hz(raw: u16, out_text: *mut DmOwnedBytes) -> bool {
    if out_text.is_null() {
        return false;
    }
    unsafe { *out_text = DmOwnedBytes::from_string(format_refresh_hz(raw)) };
    true
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_encode_capabilities(
    caps: *const DmCapabilitySetView,
    out_bytes: *mut DmOwnedBytes,
) -> DmProtoError {
    if caps.is_null() || out_bytes.is_null() {
        return DmProtoError::invalid_local("null pointer");
    }
    let c = match unsafe { (*caps).to_proto() } {
        Ok(v) => v,
        Err(e) => return e,
    };
    match encode_capabilities(&c) {
        Ok(buf) => {
            unsafe { *out_bytes = DmOwnedBytes::from_vec(buf) };
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_decode_capabilities(
    bytes: DmSlice,
    ctx: *mut std::ffi::c_void,
    on_caps: Option<unsafe extern "C" fn(*mut std::ffi::c_void, DmCapabilitySetView)>,
) -> DmProtoError {
    let Ok(slice) = (unsafe { bytes.as_bytes() }) else {
        return DmProtoError::invalid_local("invalid slice");
    };
    match decode_capabilities(slice) {
        Ok(caps) => {
            unsafe { emit_capability_set(&caps, ctx, on_caps) };
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_encode_stream_profile(
    profile: *const DmStreamProfile,
    out_bytes: *mut DmOwnedBytes,
) -> DmProtoError {
    if profile.is_null() || out_bytes.is_null() {
        return DmProtoError::invalid_local("null pointer");
    }
    let p = match unsafe { (*profile).to_proto() } {
        Ok(v) => v,
        Err(e) => return e,
    };
    match encode_stream_profile(&p) {
        Ok(buf) => {
            unsafe { *out_bytes = DmOwnedBytes::from_vec(buf) };
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_decode_stream_profile(
    bytes: DmSlice,
    out_profile: *mut DmStreamProfile,
) -> DmProtoError {
    if out_profile.is_null() {
        return DmProtoError::invalid_local("null output pointer");
    }
    let Ok(slice) = (unsafe { bytes.as_bytes() }) else {
        return DmProtoError::invalid_local("invalid slice");
    };
    match decode_stream_profile(slice) {
        Ok(p) => {
            unsafe { *out_profile = p.into() };
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_encode_stream_prepare_body(
    profile: *const DmStreamProfile,
    has_host_caps: bool,
    host_caps: *const DmHostCapabilities,
    out_bytes: *mut DmOwnedBytes,
) -> DmProtoError {
    if profile.is_null() || out_bytes.is_null() {
        return DmProtoError::invalid_local("null pointer");
    }
    let p = match unsafe { (*profile).to_proto() } {
        Ok(v) => v,
        Err(e) => return e,
    };
    let hc = if has_host_caps && !host_caps.is_null() {
        Some(HostCapabilities::from(unsafe { *host_caps }))
    } else {
        None
    };
    match encode_stream_prepare_body(&p, hc.as_ref()) {
        Ok(buf) => {
            unsafe { *out_bytes = DmOwnedBytes::from_vec(buf) };
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_decode_stream_prepare_body(
    bytes: DmSlice,
    out_profile: *mut DmStreamProfile,
    out_has_host_caps: *mut bool,
    out_host_caps: *mut DmHostCapabilities,
) -> DmProtoError {
    if out_profile.is_null() || out_has_host_caps.is_null() || out_host_caps.is_null() {
        return DmProtoError::invalid_local("null output pointer");
    }
    let Ok(slice) = (unsafe { bytes.as_bytes() }) else {
        return DmProtoError::invalid_local("invalid slice");
    };
    match decode_stream_prepare_body(slice) {
        Ok(decoded) => {
            unsafe {
                *out_profile = decoded.profile.into();
                if let Some(hc) = decoded.host_capabilities {
                    *out_has_host_caps = true;
                    *out_host_caps = hc.into();
                } else {
                    *out_has_host_caps = false;
                    *out_host_caps = DmHostCapabilities::default();
                }
            }
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_encode_recovery_id(
    recovery_id: u32,
    out_bytes: *mut DmOwnedBytes,
) -> bool {
    if out_bytes.is_null() {
        return false;
    }
    unsafe { *out_bytes = DmOwnedBytes::from_vec(encode_recovery_id(recovery_id).to_vec()) };
    true
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_decode_recovery_id(
    bytes: DmSlice,
    out_recovery_id: *mut u32,
) -> DmProtoError {
    if out_recovery_id.is_null() {
        return DmProtoError::invalid_local("null output pointer");
    }
    let Ok(slice) = (unsafe { bytes.as_bytes() }) else {
        return DmProtoError::invalid_local("invalid slice");
    };
    match decode_recovery_id(slice) {
        Ok(id) => {
            unsafe { *out_recovery_id = id };
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

// ---------------------------------------------------------------------------
// ClipboardSync codecs & reassembler
// ---------------------------------------------------------------------------

#[no_mangle]
pub unsafe extern "C" fn dm_proto_encode_clipboard_sync_chunk(
    chunk: *const DmClipboardSyncChunk,
    out_bytes: *mut DmOwnedBytes,
) -> DmProtoError {
    if chunk.is_null() || out_bytes.is_null() {
        return DmProtoError::invalid_local("null pointer");
    }
    let c = unsafe { *chunk };
    let Ok(utf8_chunk) = (unsafe { c.utf8_chunk.as_bytes() }) else {
        return DmProtoError::invalid_local("invalid utf8 chunk slice");
    };
    let proto = ClipboardSyncChunk {
        encoding_version: c.encoding_version,
        flags: c.flags,
        chunk_index: c.chunk_index,
        chunk_total: c.chunk_total,
        transfer_id: c.transfer_id,
        total_utf8_bytes: c.total_utf8_bytes,
        content_hash32: c.content_hash32,
        utf8_chunk: utf8_chunk.to_vec(),
    };
    match encode_clipboard_sync_chunk(&proto) {
        Ok(buf) => {
            unsafe { *out_bytes = DmOwnedBytes::from_vec(buf) };
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_decode_clipboard_sync_chunk(
    body: DmSlice,
    out_chunk: *mut DmClipboardSyncChunk,
    out_utf8: *mut DmOwnedBytes,
) -> DmProtoError {
    if out_chunk.is_null() || out_utf8.is_null() {
        return DmProtoError::invalid_local("null output pointer");
    }
    let Ok(slice) = (unsafe { body.as_bytes() }) else {
        return DmProtoError::invalid_local("invalid body slice");
    };
    match decode_clipboard_sync_chunk(slice) {
        Ok(c) => {
            let owned = DmOwnedBytes::from_vec(c.utf8_chunk);
            unsafe {
                *out_chunk = DmClipboardSyncChunk {
                    encoding_version: c.encoding_version,
                    flags: c.flags,
                    chunk_index: c.chunk_index,
                    chunk_total: c.chunk_total,
                    transfer_id: c.transfer_id,
                    total_utf8_bytes: c.total_utf8_bytes,
                    content_hash32: c.content_hash32,
                    utf8_chunk: DmSlice {
                        ptr: owned.ptr,
                        len: owned.len,
                    },
                };
                *out_utf8 = owned;
            }
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_split_clipboard_text(
    utf8: DmSlice,
    transfer_id: u32,
    ctx: *mut std::ffi::c_void,
    on_chunk: Option<unsafe extern "C" fn(*mut std::ffi::c_void, *const DmClipboardSyncChunk)>,
) -> DmProtoError {
    let Ok(text) = (unsafe { utf8.as_bytes() }) else {
        return DmProtoError::invalid_local("invalid utf-8 text");
    };
    match split_clipboard_text(text, transfer_id) {
        Ok(chunks) => {
            if let Some(cb) = on_chunk {
                for c in &chunks {
                    let view = DmClipboardSyncChunk {
                        encoding_version: c.encoding_version,
                        flags: c.flags,
                        chunk_index: c.chunk_index,
                        chunk_total: c.chunk_total,
                        transfer_id: c.transfer_id,
                        total_utf8_bytes: c.total_utf8_bytes,
                        content_hash32: c.content_hash32,
                        utf8_chunk: DmSlice::from_bytes(&c.utf8_chunk),
                    };
                    unsafe { cb(ctx, &view) };
                }
            }
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

#[no_mangle]
pub extern "C" fn dm_proto_make_clipboard_ack_chunk(
    transfer_id: u32,
    total_utf8_bytes: u32,
    content_hash32: u32,
) -> DmClipboardSyncChunk {
    let c = make_clipboard_ack_chunk(transfer_id, total_utf8_bytes, content_hash32);
    DmClipboardSyncChunk {
        encoding_version: c.encoding_version,
        flags: c.flags,
        chunk_index: c.chunk_index,
        chunk_total: c.chunk_total,
        transfer_id: c.transfer_id,
        total_utf8_bytes: c.total_utf8_bytes,
        content_hash32: c.content_hash32,
        utf8_chunk: DmSlice::EMPTY,
    }
}

pub struct DmClipboardReassembler {
    inner: ClipboardReassembler,
}

fn emit_clipboard_feed_result(
    res: ClipboardFeedResult,
    ctx: *mut std::ffi::c_void,
    cb: Option<unsafe extern "C" fn(*mut std::ffi::c_void, *const DmClipboardFeedResult)>,
) {
    let Some(cb) = cb else { return };
    let status = match res.status {
        ClipboardFeedStatus::Incomplete => 0,
        ClipboardFeedStatus::Complete => 1,
        ClipboardFeedStatus::Ack => 2,
        ClipboardFeedStatus::Rejected => 3,
    };
    let text_opt = res.text;
    let out = if let Some(ref t) = text_opt {
        DmClipboardFeedResult {
            status,
            has_text: true,
            transfer_id: res.transfer_id,
            total_utf8_bytes: res.total_utf8_bytes,
            content_hash32: res.content_hash32,
            text_transfer_id: t.transfer_id,
            text_content_hash32: t.content_hash32,
            text: DmSlice::from_str(&t.text),
        }
    } else {
        DmClipboardFeedResult {
            status,
            has_text: false,
            transfer_id: res.transfer_id,
            total_utf8_bytes: res.total_utf8_bytes,
            content_hash32: res.content_hash32,
            text_transfer_id: 0,
            text_content_hash32: 0,
            text: DmSlice::EMPTY,
        }
    };
    unsafe { cb(ctx, &out) };
}

#[no_mangle]
pub extern "C" fn dm_clipboard_reassembler_new() -> *mut DmClipboardReassembler {
    Box::into_raw(Box::new(DmClipboardReassembler {
        inner: ClipboardReassembler::new(),
    }))
}

#[no_mangle]
pub unsafe extern "C" fn dm_clipboard_reassembler_free(ptr: *mut DmClipboardReassembler) {
    if !ptr.is_null() {
        drop(unsafe { Box::from_raw(ptr) });
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_clipboard_reassembler_reset(ptr: *mut DmClipboardReassembler) {
    if let Some(r) = unsafe { ptr.as_mut() } {
        r.inner.reset();
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_clipboard_reassembler_feed(
    ptr: *mut DmClipboardReassembler,
    chunk: *const DmClipboardSyncChunk,
    ctx: *mut std::ffi::c_void,
    cb: Option<unsafe extern "C" fn(*mut std::ffi::c_void, *const DmClipboardFeedResult)>,
) {
    let (Some(r), Some(c)) = (unsafe { ptr.as_mut() }, unsafe { chunk.as_ref() }) else {
        return;
    };
    let Ok(utf8_bytes) = (unsafe { c.utf8_chunk.as_bytes() }) else {
        emit_clipboard_feed_result(
            ClipboardFeedResult {
                status: ClipboardFeedStatus::Rejected,
                ..Default::default()
            },
            ctx,
            cb,
        );
        return;
    };
    let proto = ClipboardSyncChunk {
        encoding_version: c.encoding_version,
        flags: c.flags,
        chunk_index: c.chunk_index,
        chunk_total: c.chunk_total,
        transfer_id: c.transfer_id,
        total_utf8_bytes: c.total_utf8_bytes,
        content_hash32: c.content_hash32,
        utf8_chunk: utf8_bytes.to_vec(),
    };
    let res = r.inner.feed(&proto);
    emit_clipboard_feed_result(res, ctx, cb);
}

#[no_mangle]
pub unsafe extern "C" fn dm_clipboard_reassembler_feed_encoded(
    ptr: *mut DmClipboardReassembler,
    body: DmSlice,
    ctx: *mut std::ffi::c_void,
    cb: Option<unsafe extern "C" fn(*mut std::ffi::c_void, *const DmClipboardFeedResult)>,
) {
    let Some(r) = (unsafe { ptr.as_mut() }) else {
        return;
    };
    let Ok(slice) = (unsafe { body.as_bytes() }) else {
        emit_clipboard_feed_result(
            ClipboardFeedResult {
                status: ClipboardFeedStatus::Rejected,
                ..Default::default()
            },
            ctx,
            cb,
        );
        return;
    };
    let res = r.inner.feed_encoded(slice);
    emit_clipboard_feed_result(res, ctx, cb);
}

// ---------------------------------------------------------------------------
// Clock sync codec & estimator
// ---------------------------------------------------------------------------

#[no_mangle]
pub unsafe extern "C" fn dm_proto_encode_clock_message(
    msg: *const DmClockMessage,
    out_bytes: *mut DmOwnedBytes,
) -> DmProtoError {
    if msg.is_null() || out_bytes.is_null() {
        return DmProtoError::invalid_local("null pointer");
    }
    let m = unsafe { *msg };
    let Some(kind) = clock_kind_from_u8(m.kind) else {
        return DmProtoError::invalid_local("invalid clock message kind");
    };
    match encode_clock_message(&ClockMessage {
        kind,
        t0_ns: m.t0_ns,
        t1_ns: m.t1_ns,
        t2_ns: m.t2_ns,
    }) {
        Ok(buf) => {
            unsafe { *out_bytes = DmOwnedBytes::from_vec(buf.to_vec()) };
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_decode_clock_message(
    bytes: DmSlice,
    out_msg: *mut DmClockMessage,
) -> DmProtoError {
    if out_msg.is_null() {
        return DmProtoError::invalid_local("null output pointer");
    }
    let Ok(slice) = (unsafe { bytes.as_bytes() }) else {
        return DmProtoError::invalid_local("invalid slice");
    };
    match decode_clock_message(slice) {
        Ok(m) => {
            unsafe {
                *out_msg = DmClockMessage {
                    kind: m.kind as u8,
                    t0_ns: m.t0_ns,
                    t1_ns: m.t1_ns,
                    t2_ns: m.t2_ns,
                };
            }
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

pub struct DmClockSyncEstimator {
    inner: ClockSyncEstimator,
}

#[no_mangle]
pub extern "C" fn dm_clock_sync_estimator_new() -> *mut DmClockSyncEstimator {
    Box::into_raw(Box::new(DmClockSyncEstimator {
        inner: ClockSyncEstimator::new(),
    }))
}

#[no_mangle]
pub unsafe extern "C" fn dm_clock_sync_estimator_free(ptr: *mut DmClockSyncEstimator) {
    if !ptr.is_null() {
        drop(unsafe { Box::from_raw(ptr) });
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_clock_sync_estimator_observe(
    ptr: *mut DmClockSyncEstimator,
    sample: *const DmClockSample,
) -> bool {
    let (Some(e), Some(s)) = (unsafe { ptr.as_mut() }, unsafe { sample.as_ref() }) else {
        return false;
    };
    e.inner.observe(&ClockSample {
        t0_host_ns: s.t0_host_ns,
        t1_device_ns: s.t1_device_ns,
        t2_device_ns: s.t2_device_ns,
        t3_host_ns: s.t3_host_ns,
    })
}

#[no_mangle]
pub unsafe extern "C" fn dm_clock_sync_estimator_estimate(
    ptr: *const DmClockSyncEstimator,
    out_est: *mut DmClockEstimate,
) -> bool {
    let (Some(e), Some(out)) = (unsafe { ptr.as_ref() }, unsafe { out_est.as_mut() }) else {
        return false;
    };
    match e.inner.estimate() {
        Some(est) => {
            *out = (*est).into();
            true
        }
        None => false,
    }
}

// ---------------------------------------------------------------------------
// TouchBar codecs
// ---------------------------------------------------------------------------

#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct DmTouchBarSubscribeMessage {
    pub flags: u8,
    pub feature_mask: u16,
    pub spectrum_hz: u8,
    pub spectrum_bands: u8,
    pub art_max_px: u8,
    pub system_stats_hz: u8,
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct DmTouchBarSystemStateMessage {
    pub app_category: u8,
    pub state_flags: u16,
    pub volume_pct: u8,
    pub brightness_pct: u8,
    pub cpu_pct: u8,
    pub mem_pct: u8,
    pub battery_pct: u8,
    pub ime_mode: u8,
    pub host_epoch_ms: u64,
    pub app_id: DmSlice,
    pub app_name: DmSlice,
    pub ime_label: DmSlice,
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct DmTouchBarMediaStateMessage {
    pub playback_state: u8,
    pub media_flags: u16,
    pub track_id: u32,
    pub duration_ms: u32,
    pub position_ms: u32,
    pub playback_rate_x1000: u16,
    pub anchor_host_us: u64,
    pub title: DmSlice,
    pub artist: DmSlice,
    pub album: DmSlice,
    pub source_app: DmSlice,
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct DmTouchBarLyricWordSpan {
    pub offset_ms: u16,
    pub duration_x10_ms: u8,
    pub utf8_byte_len: u8,
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct DmTouchBarLyricStateMessage {
    pub lyric_flags: u8,
    pub track_id: u32,
    pub line_index: u32,
    pub line_start_ms: u32,
    pub line_end_ms: u32,
    pub text: DmSlice,
    pub sub_text: DmSlice,
    pub next_text: DmSlice,
    pub word_spans: *const DmTouchBarLyricWordSpan,
    pub word_spans_len: usize,
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct DmTouchBarMediaArtMessage {
    pub image_format: u8,
    pub width: u16,
    pub height: u16,
    pub accent_r: u8,
    pub accent_g: u8,
    pub accent_b: u8,
    pub track_id: u32,
    pub image_bytes: DmSlice,
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct DmTouchBarSpectrumMessage {
    pub peak_level: u8,
    pub flags: u8,
    pub frame_seq: u32,
    pub bands: DmSlice,
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct DmTouchBarActionMessage {
    pub action_kind: u8,
    pub flags: u16,
    pub param_i32: i32,
    pub payload: DmSlice,
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct DmTouchBarAppEntry {
    pub flags: u8,
    pub badge_count: u8,
    pub app_id: DmSlice,
    pub name: DmSlice,
}

fn tb_app_category_from_u8(v: u8) -> Option<TouchBarAppCategory> {
    match v {
        0 => Some(TouchBarAppCategory::General),
        1 => Some(TouchBarAppCategory::Ide),
        2 => Some(TouchBarAppCategory::Browser),
        3 => Some(TouchBarAppCategory::Terminal),
        4 => Some(TouchBarAppCategory::Media),
        5 => Some(TouchBarAppCategory::Design),
        6 => Some(TouchBarAppCategory::Office),
        7 => Some(TouchBarAppCategory::Chat),
        _ => None,
    }
}

fn tb_ime_mode_from_u8(v: u8) -> Option<TouchBarImeMode> {
    match v {
        0 => Some(TouchBarImeMode::Unknown),
        1 => Some(TouchBarImeMode::Ascii),
        2 => Some(TouchBarImeMode::Zh),
        3 => Some(TouchBarImeMode::Ja),
        4 => Some(TouchBarImeMode::Ko),
        5 => Some(TouchBarImeMode::Other),
        _ => None,
    }
}

fn tb_playback_state_from_u8(v: u8) -> Option<TouchBarPlaybackState> {
    match v {
        0 => Some(TouchBarPlaybackState::Stopped),
        1 => Some(TouchBarPlaybackState::Playing),
        2 => Some(TouchBarPlaybackState::Paused),
        3 => Some(TouchBarPlaybackState::Buffering),
        _ => None,
    }
}

fn tb_art_format_from_u8(v: u8) -> Option<TouchBarArtFormat> {
    match v {
        1 => Some(TouchBarArtFormat::WebP),
        2 => Some(TouchBarArtFormat::Jpeg),
        3 => Some(TouchBarArtFormat::Png),
        _ => None,
    }
}

fn tb_action_kind_from_u8(v: u8) -> Option<TouchBarActionKind> {
    match v {
        1 => Some(TouchBarActionKind::SetVolumeAbsolute),
        2 => Some(TouchBarActionKind::SetBrightnessAbsolute),
        3 => Some(TouchBarActionKind::ToggleMute),
        4 => Some(TouchBarActionKind::MediaPlayPause),
        5 => Some(TouchBarActionKind::MediaNext),
        6 => Some(TouchBarActionKind::MediaPrev),
        7 => Some(TouchBarActionKind::MediaSeekMs),
        8 => Some(TouchBarActionKind::CopyTextToClipboard),
        9 => Some(TouchBarActionKind::SwitchInputMethod),
        10 => Some(TouchBarActionKind::LockScreen),
        11 => Some(TouchBarActionKind::TriggerScreenshot),
        12 => Some(TouchBarActionKind::ActivateApp),
        _ => None,
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_encode_touch_bar_subscribe(
    msg: *const DmTouchBarSubscribeMessage,
    out_bytes: *mut DmOwnedBytes,
) -> DmProtoError {
    if msg.is_null() || out_bytes.is_null() {
        return DmProtoError::invalid_local("null pointer");
    }
    let m = unsafe { *msg };
    match encode_touch_bar_subscribe(&TouchBarSubscribeMessage {
        flags: m.flags,
        feature_mask: m.feature_mask,
        spectrum_hz: m.spectrum_hz,
        spectrum_bands: m.spectrum_bands,
        art_max_px: m.art_max_px,
        system_stats_hz: m.system_stats_hz,
    }) {
        Ok(buf) => {
            unsafe { *out_bytes = DmOwnedBytes::from_vec(buf) };
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_decode_touch_bar_subscribe(
    body: DmSlice,
    out_msg: *mut DmTouchBarSubscribeMessage,
) -> DmProtoError {
    if out_msg.is_null() {
        return DmProtoError::invalid_local("null output pointer");
    }
    let Ok(slice) = (unsafe { body.as_bytes() }) else {
        return DmProtoError::invalid_local("invalid slice");
    };
    match decode_touch_bar_subscribe(slice) {
        Ok(m) => {
            unsafe {
                *out_msg = DmTouchBarSubscribeMessage {
                    flags: m.flags,
                    feature_mask: m.feature_mask,
                    spectrum_hz: m.spectrum_hz,
                    spectrum_bands: m.spectrum_bands,
                    art_max_px: m.art_max_px,
                    system_stats_hz: m.system_stats_hz,
                };
            }
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_encode_touch_bar_system_state(
    msg: *const DmTouchBarSystemStateMessage,
    out_bytes: *mut DmOwnedBytes,
) -> DmProtoError {
    if msg.is_null() || out_bytes.is_null() {
        return DmProtoError::invalid_local("null pointer");
    }
    let m = unsafe { *msg };
    let Some(app_category) = tb_app_category_from_u8(m.app_category) else {
        return DmProtoError::invalid_local("invalid app category");
    };
    let Some(ime_mode) = tb_ime_mode_from_u8(m.ime_mode) else {
        return DmProtoError::invalid_local("invalid ime mode");
    };
    let (Ok(app_id), Ok(app_name), Ok(ime_label)) = (
        unsafe { m.app_id.as_str() },
        unsafe { m.app_name.as_str() },
        unsafe { m.ime_label.as_str() },
    ) else {
        return DmProtoError::invalid_local("invalid utf-8");
    };
    let proto = TouchBarSystemStateMessage {
        app_category,
        state_flags: m.state_flags,
        volume_pct: m.volume_pct,
        brightness_pct: m.brightness_pct,
        cpu_pct: m.cpu_pct,
        mem_pct: m.mem_pct,
        battery_pct: m.battery_pct,
        ime_mode,
        host_epoch_ms: m.host_epoch_ms,
        app_id: app_id.to_string(),
        app_name: app_name.to_string(),
        ime_label: ime_label.to_string(),
    };
    match encode_touch_bar_system_state(&proto) {
        Ok(buf) => {
            unsafe { *out_bytes = DmOwnedBytes::from_vec(buf) };
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_decode_touch_bar_system_state(
    body: DmSlice,
    ctx: *mut std::ffi::c_void,
    on_msg: Option<
        unsafe extern "C" fn(*mut std::ffi::c_void, *const DmTouchBarSystemStateMessage),
    >,
) -> DmProtoError {
    let Ok(slice) = (unsafe { body.as_bytes() }) else {
        return DmProtoError::invalid_local("invalid slice");
    };
    match decode_touch_bar_system_state(slice) {
        Ok(m) => {
            if let Some(cb) = on_msg {
                let view = DmTouchBarSystemStateMessage {
                    app_category: m.app_category as u8,
                    state_flags: m.state_flags,
                    volume_pct: m.volume_pct,
                    brightness_pct: m.brightness_pct,
                    cpu_pct: m.cpu_pct,
                    mem_pct: m.mem_pct,
                    battery_pct: m.battery_pct,
                    ime_mode: m.ime_mode as u8,
                    host_epoch_ms: m.host_epoch_ms,
                    app_id: DmSlice::from_str(&m.app_id),
                    app_name: DmSlice::from_str(&m.app_name),
                    ime_label: DmSlice::from_str(&m.ime_label),
                };
                unsafe { cb(ctx, &view) };
            }
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_encode_touch_bar_media_state(
    msg: *const DmTouchBarMediaStateMessage,
    out_bytes: *mut DmOwnedBytes,
) -> DmProtoError {
    if msg.is_null() || out_bytes.is_null() {
        return DmProtoError::invalid_local("null pointer");
    }
    let m = unsafe { *msg };
    let Some(playback_state) = tb_playback_state_from_u8(m.playback_state) else {
        return DmProtoError::invalid_local("invalid playback state");
    };
    let (Ok(title), Ok(artist), Ok(album), Ok(source_app)) = (
        unsafe { m.title.as_str() },
        unsafe { m.artist.as_str() },
        unsafe { m.album.as_str() },
        unsafe { m.source_app.as_str() },
    ) else {
        return DmProtoError::invalid_local("invalid utf-8");
    };
    let proto = TouchBarMediaStateMessage {
        playback_state,
        media_flags: m.media_flags,
        track_id: m.track_id,
        duration_ms: m.duration_ms,
        position_ms: m.position_ms,
        playback_rate_x1000: m.playback_rate_x1000,
        anchor_host_us: m.anchor_host_us,
        title: title.to_string(),
        artist: artist.to_string(),
        album: album.to_string(),
        source_app: source_app.to_string(),
    };
    match encode_touch_bar_media_state(&proto) {
        Ok(buf) => {
            unsafe { *out_bytes = DmOwnedBytes::from_vec(buf) };
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_decode_touch_bar_media_state(
    body: DmSlice,
    ctx: *mut std::ffi::c_void,
    on_msg: Option<unsafe extern "C" fn(*mut std::ffi::c_void, *const DmTouchBarMediaStateMessage)>,
) -> DmProtoError {
    let Ok(slice) = (unsafe { body.as_bytes() }) else {
        return DmProtoError::invalid_local("invalid slice");
    };
    match decode_touch_bar_media_state(slice) {
        Ok(m) => {
            if let Some(cb) = on_msg {
                let view = DmTouchBarMediaStateMessage {
                    playback_state: m.playback_state as u8,
                    media_flags: m.media_flags,
                    track_id: m.track_id,
                    duration_ms: m.duration_ms,
                    position_ms: m.position_ms,
                    playback_rate_x1000: m.playback_rate_x1000,
                    anchor_host_us: m.anchor_host_us,
                    title: DmSlice::from_str(&m.title),
                    artist: DmSlice::from_str(&m.artist),
                    album: DmSlice::from_str(&m.album),
                    source_app: DmSlice::from_str(&m.source_app),
                };
                unsafe { cb(ctx, &view) };
            }
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_encode_touch_bar_lyric_state(
    msg: *const DmTouchBarLyricStateMessage,
    out_bytes: *mut DmOwnedBytes,
) -> DmProtoError {
    if msg.is_null() || out_bytes.is_null() {
        return DmProtoError::invalid_local("null pointer");
    }
    let m = unsafe { *msg };
    let (Ok(text), Ok(sub_text), Ok(next_text)) = (
        unsafe { m.text.as_str() },
        unsafe { m.sub_text.as_str() },
        unsafe { m.next_text.as_str() },
    ) else {
        return DmProtoError::invalid_local("invalid utf-8");
    };
    if m.word_spans_len > 0
        && (m.word_spans.is_null()
            || !is_valid_slice_len::<DmTouchBarLyricWordSpan>(
                m.word_spans_len,
                K_TB_MAX_LYRIC_WORD_SPANS,
            ))
    {
        return DmProtoError::invalid_local("invalid word_spans slice");
    }
    let mut word_spans = Vec::with_capacity(m.word_spans_len);
    if m.word_spans_len > 0 {
        let s = unsafe { std::slice::from_raw_parts(m.word_spans, m.word_spans_len) };
        for w in s {
            word_spans.push(TouchBarLyricWordSpan {
                offset_ms: w.offset_ms,
                duration_x10_ms: w.duration_x10_ms,
                utf8_byte_len: w.utf8_byte_len,
            });
        }
    }
    let proto = TouchBarLyricStateMessage {
        lyric_flags: m.lyric_flags,
        track_id: m.track_id,
        line_index: m.line_index,
        line_start_ms: m.line_start_ms,
        line_end_ms: m.line_end_ms,
        text: text.to_string(),
        sub_text: sub_text.to_string(),
        next_text: next_text.to_string(),
        word_spans,
    };
    match encode_touch_bar_lyric_state(&proto) {
        Ok(buf) => {
            unsafe { *out_bytes = DmOwnedBytes::from_vec(buf) };
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_decode_touch_bar_lyric_state(
    body: DmSlice,
    ctx: *mut std::ffi::c_void,
    on_msg: Option<unsafe extern "C" fn(*mut std::ffi::c_void, *const DmTouchBarLyricStateMessage)>,
) -> DmProtoError {
    let Ok(slice) = (unsafe { body.as_bytes() }) else {
        return DmProtoError::invalid_local("invalid slice");
    };
    match decode_touch_bar_lyric_state(slice) {
        Ok(m) => {
            if let Some(cb) = on_msg {
                let spans: Vec<DmTouchBarLyricWordSpan> = m
                    .word_spans
                    .iter()
                    .map(|w| DmTouchBarLyricWordSpan {
                        offset_ms: w.offset_ms,
                        duration_x10_ms: w.duration_x10_ms,
                        utf8_byte_len: w.utf8_byte_len,
                    })
                    .collect();
                let view = DmTouchBarLyricStateMessage {
                    lyric_flags: m.lyric_flags,
                    track_id: m.track_id,
                    line_index: m.line_index,
                    line_start_ms: m.line_start_ms,
                    line_end_ms: m.line_end_ms,
                    text: DmSlice::from_str(&m.text),
                    sub_text: DmSlice::from_str(&m.sub_text),
                    next_text: DmSlice::from_str(&m.next_text),
                    word_spans: if spans.is_empty() {
                        ptr::null()
                    } else {
                        spans.as_ptr()
                    },
                    word_spans_len: spans.len(),
                };
                unsafe { cb(ctx, &view) };
            }
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_encode_touch_bar_media_art(
    msg: *const DmTouchBarMediaArtMessage,
    out_bytes: *mut DmOwnedBytes,
) -> DmProtoError {
    if msg.is_null() || out_bytes.is_null() {
        return DmProtoError::invalid_local("null pointer");
    }
    let m = unsafe { *msg };
    let Some(image_format) = tb_art_format_from_u8(m.image_format) else {
        return DmProtoError::invalid_local("invalid art format");
    };
    let Ok(image_bytes) = (unsafe { m.image_bytes.as_bytes() }) else {
        return DmProtoError::invalid_local("invalid image bytes");
    };
    let proto = TouchBarMediaArtMessage {
        image_format,
        width: m.width,
        height: m.height,
        accent_r: m.accent_r,
        accent_g: m.accent_g,
        accent_b: m.accent_b,
        track_id: m.track_id,
        image_bytes: image_bytes.to_vec(),
    };
    match encode_touch_bar_media_art(&proto) {
        Ok(buf) => {
            unsafe { *out_bytes = DmOwnedBytes::from_vec(buf) };
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_decode_touch_bar_media_art(
    body: DmSlice,
    ctx: *mut std::ffi::c_void,
    on_msg: Option<unsafe extern "C" fn(*mut std::ffi::c_void, *const DmTouchBarMediaArtMessage)>,
) -> DmProtoError {
    let Ok(slice) = (unsafe { body.as_bytes() }) else {
        return DmProtoError::invalid_local("invalid slice");
    };
    match decode_touch_bar_media_art(slice) {
        Ok(m) => {
            if let Some(cb) = on_msg {
                let view = DmTouchBarMediaArtMessage {
                    image_format: m.image_format as u8,
                    width: m.width,
                    height: m.height,
                    accent_r: m.accent_r,
                    accent_g: m.accent_g,
                    accent_b: m.accent_b,
                    track_id: m.track_id,
                    image_bytes: DmSlice::from_bytes(&m.image_bytes),
                };
                unsafe { cb(ctx, &view) };
            }
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_encode_touch_bar_spectrum(
    msg: *const DmTouchBarSpectrumMessage,
    out_bytes: *mut DmOwnedBytes,
) -> DmProtoError {
    if msg.is_null() || out_bytes.is_null() {
        return DmProtoError::invalid_local("null pointer");
    }
    let m = unsafe { *msg };
    let Ok(bands) = (unsafe { m.bands.as_bytes() }) else {
        return DmProtoError::invalid_local("invalid bands slice");
    };
    let proto = TouchBarSpectrumMessage {
        peak_level: m.peak_level,
        flags: m.flags,
        frame_seq: m.frame_seq,
        bands: bands.to_vec(),
    };
    match encode_touch_bar_spectrum(&proto) {
        Ok(buf) => {
            unsafe { *out_bytes = DmOwnedBytes::from_vec(buf) };
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_decode_touch_bar_spectrum(
    body: DmSlice,
    ctx: *mut std::ffi::c_void,
    on_msg: Option<unsafe extern "C" fn(*mut std::ffi::c_void, *const DmTouchBarSpectrumMessage)>,
) -> DmProtoError {
    let Ok(slice) = (unsafe { body.as_bytes() }) else {
        return DmProtoError::invalid_local("invalid slice");
    };
    match decode_touch_bar_spectrum(slice) {
        Ok(m) => {
            if let Some(cb) = on_msg {
                let view = DmTouchBarSpectrumMessage {
                    peak_level: m.peak_level,
                    flags: m.flags,
                    frame_seq: m.frame_seq,
                    bands: DmSlice::from_bytes(&m.bands),
                };
                unsafe { cb(ctx, &view) };
            }
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_encode_touch_bar_action(
    msg: *const DmTouchBarActionMessage,
    out_bytes: *mut DmOwnedBytes,
) -> DmProtoError {
    if msg.is_null() || out_bytes.is_null() {
        return DmProtoError::invalid_local("null pointer");
    }
    let m = unsafe { *msg };
    let Some(action_kind) = tb_action_kind_from_u8(m.action_kind) else {
        return DmProtoError::invalid_local("invalid action kind");
    };
    let Ok(payload) = (unsafe { m.payload.as_str() }) else {
        return DmProtoError::invalid_local("invalid utf-8 payload");
    };
    let proto = TouchBarActionMessage {
        action_kind,
        flags: m.flags,
        param_i32: m.param_i32,
        payload: payload.to_string(),
    };
    match encode_touch_bar_action(&proto) {
        Ok(buf) => {
            unsafe { *out_bytes = DmOwnedBytes::from_vec(buf) };
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_decode_touch_bar_action(
    body: DmSlice,
    ctx: *mut std::ffi::c_void,
    on_msg: Option<unsafe extern "C" fn(*mut std::ffi::c_void, *const DmTouchBarActionMessage)>,
) -> DmProtoError {
    let Ok(slice) = (unsafe { body.as_bytes() }) else {
        return DmProtoError::invalid_local("invalid slice");
    };
    match decode_touch_bar_action(slice) {
        Ok(m) => {
            if let Some(cb) = on_msg {
                let view = DmTouchBarActionMessage {
                    action_kind: m.action_kind as u8,
                    flags: m.flags,
                    param_i32: m.param_i32,
                    payload: DmSlice::from_str(&m.payload),
                };
                unsafe { cb(ctx, &view) };
            }
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_encode_touch_bar_app_list(
    apps: *const DmTouchBarAppEntry,
    apps_len: usize,
    out_bytes: *mut DmOwnedBytes,
) -> DmProtoError {
    if out_bytes.is_null() {
        return DmProtoError::invalid_local("null output pointer");
    }
    if apps_len > 0
        && (apps.is_null()
            || !is_valid_slice_len::<DmTouchBarAppEntry>(apps_len, K_TB_MAX_APP_LIST_ENTRIES))
    {
        return DmProtoError::invalid_local("invalid apps slice");
    }
    let mut vec = Vec::with_capacity(apps_len);
    if apps_len > 0 {
        let s = unsafe { std::slice::from_raw_parts(apps, apps_len) };
        for a in s {
            let (Ok(app_id), Ok(name)) = (unsafe { a.app_id.as_str() }, unsafe { a.name.as_str() })
            else {
                return DmProtoError::invalid_local("invalid utf-8");
            };
            vec.push(TouchBarAppEntry {
                flags: a.flags,
                badge_count: a.badge_count,
                app_id: app_id.to_string(),
                name: name.to_string(),
            });
        }
    }
    match encode_touch_bar_app_list(&TouchBarAppListMessage { apps: vec }) {
        Ok(buf) => {
            unsafe { *out_bytes = DmOwnedBytes::from_vec(buf) };
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_proto_decode_touch_bar_app_list(
    body: DmSlice,
    ctx: *mut std::ffi::c_void,
    on_app: Option<unsafe extern "C" fn(*mut std::ffi::c_void, *const DmTouchBarAppEntry)>,
) -> DmProtoError {
    let Ok(slice) = (unsafe { body.as_bytes() }) else {
        return DmProtoError::invalid_local("invalid slice");
    };
    match decode_touch_bar_app_list(slice) {
        Ok(m) => {
            if let Some(cb) = on_app {
                for a in &m.apps {
                    let view = DmTouchBarAppEntry {
                        flags: a.flags,
                        badge_count: a.badge_count,
                        app_id: DmSlice::from_str(&a.app_id),
                        name: DmSlice::from_str(&a.name),
                    };
                    unsafe { cb(ctx, &view) };
                }
            }
            DmProtoError::OK
        }
        Err(e) => DmProtoError::from_proto(e),
    }
}
