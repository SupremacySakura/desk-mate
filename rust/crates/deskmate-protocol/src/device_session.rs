//! Device-side DeskMate session state machine.
//!
//! 1:1 port of `core/src/device_session.cpp`.

use std::collections::BTreeSet;
use std::sync::Arc;

use crate::io::{ByteIo, IoStatus, MonotonicClock};
use crate::lifecycle::{
    decode_clock_message, ClockMessage, ClockMessageKind, ClockSample, ClockSyncEstimator,
    SurfaceLease, SurfaceOwner,
};
use crate::message_stream::StreamEvent;
use crate::protocol::{
    decode_audio_payload, decode_input_share_control, decode_session_readiness,
    decode_set_work_mode, decode_stream_prepare_body, decode_stream_quality,
    decode_tablet_target_info, encode_audio_payload, encode_capabilities, encode_client_platform,
    encode_input_payload, encode_packet, encode_pen_input_payload, encode_set_work_mode,
    encode_stream_profile, encode_stream_quality, encode_text_input, is_touch_bar_opcode,
    AudioFrame, ColorProfileMessage, ControlMessage, ControlOpcode, ErrorAction, ErrorCode, Header,
    HostCapabilities, InputEvent, InputShareControlMessage, LanTransportFeedbackMessage,
    LanVideoConfigMessage, MessageType, MicControlMessage, Packet, PenInputEvent, ProtocolError,
    ProtocolResult, SessionReadinessMessage, SetWorkModeMessage, StreamProfile,
    StreamQualityMessage, TabletTargetInfoMessage, TextInputMessage, WorkMode,
    K_AUDIO_FLAG_UPLINK_MIC, K_CLIENT_CONFIG_FLAG_CLIPBOARD_SYNC,
    K_CLIENT_CONFIG_FLAG_EXTENDED_PREPARE, K_CLIENT_CONFIG_FLAG_INPUT_SHARE,
    K_CLIENT_CONFIG_FLAG_READINESS_FEEDBACK, K_FLAG_KEY_FRAME, K_FLAG_RECOVERY_IDR,
    K_INPUT_CAP_CLIPBOARD_SYNC, K_INPUT_CAP_INPUT_SHARE, K_INPUT_CAP_READINESS_FEEDBACK,
    K_INPUT_CAP_TEXT_INPUT, K_WORK_MODE_FLAG_REJECTED,
};
use crate::recovery::{encode_recovery_id, DeviceRecoveryGate, RecoveryFrameAction};
use crate::session::{
    commit_ack_body, decode_failure_body, decode_stream_id_body, is_video_paused_work_mode,
    supports_mirror_profile, supports_profile, validate_capabilities_for_start, validate_limits,
    AudioSendStatus, BoundaryResult, ClipboardSendStatus, DecodedEndpointEvent, DeviceBoundary,
    DeviceSessionConfig, EndpointCore, NegotiatedStream, ReceivedAudioFrame,
    ReceivedTouchBarMessage, ReceivedVideoFrame, ReconfigurationPhase, ReconfigurationStatus,
    SessionCommandStatus, SessionFailure, SessionState, K_HEARTBEAT_INTERVAL_NS,
    K_MAX_QUEUED_AUDIO_FRAMES, K_MAX_QUEUED_INPUT_SHARE_CONTROL_MESSAGES,
    K_MAX_QUEUED_READINESS_MESSAGES, K_MAX_QUEUED_VIDEO_FRAMES, K_PEER_SILENCE_TIMEOUT_NS,
};
use crate::session_shared_methods::{
    dm_common_session_methods, dm_core_getters, dm_io_boundary_accessors,
};

struct PendingClockRequest {
    seq: u32,
    t0_ns: u64,
}

const K_MAX_QUEUED_TOUCH_BAR_MESSAGES: usize = 64;

/// Device-side session handling handshake, video recovery gating, surface leasing,
/// pause/resume, reconfiguration rollback, and extension control messages.
pub struct DeviceSession<I: ByteIo, C: MonotonicClock + Clone, B: DeviceBoundary> {
    io: I,
    clock: C,
    boundary: B,
    core: EndpointCore,
    config: DeviceSessionConfig,
    surface: Option<Arc<SurfaceOwner>>,
    surface_lease: SurfaceLease,
    surface_generation: u64,

    prepared_config_id: Option<u32>,
    prepared_profile: Option<StreamProfile>,
    committed_stream_id: Option<u32>,
    reconfiguration_previous_state: Option<SessionState>,
    prepared_stream_id: Option<u32>,
    previous_stream: Option<NegotiatedStream>,
    pending_committed_stream: Option<NegotiatedStream>,
    reconfiguration: Option<ReconfigurationStatus>,
    last_failed_config_id: Option<u32>,
    last_failed_reason: Option<SessionFailure>,
    last_committed_config_id: Option<u32>,
    last_committed_profile: Option<StreamProfile>,
    last_committed_stream_id: Option<u32>,
    highest_config_id: u32,
    last_commit_succeeded: bool,
    last_commit_was_reconfiguration: bool,
    rolled_back_config_ids: BTreeSet<u32>,
    discard_called: bool,
    rollback_called: bool,
    released_previous_stream: bool,
    active_stream_released: bool,
    awaiting_reconfiguration_idr: bool,
    awaiting_rollback_idr: bool,
    received_frames: Vec<ReceivedVideoFrame>,
    received_audio_frames: Vec<ReceivedAudioFrame>,
    recovery_gate: DeviceRecoveryGate<C>,
    last_good_frame: Option<ReceivedVideoFrame>,
    requested_recovery_id: Option<u32>,
    pending_unsolicited_recovery_seq: Option<u32>,
    pending_clock_requests: Vec<PendingClockRequest>,
    clock_estimator: ClockSyncEstimator,
    next_clock_seq: u32,
    next_input_seq: u32,
    input_events_sent: u64,
    work_mode: WorkMode,
    last_work_mode_rejected: bool,
    work_mode_rejection_count: u64,
    work_mode_ack_revision: u64,
    stream_quality: StreamQualityMessage,
    tablet_target_info: Option<TabletTargetInfoMessage>,
    tablet_target_info_revision: u64,
    host_capabilities: HostCapabilities,
    received_touch_bar_messages: Vec<ReceivedTouchBarMessage>,
    readiness_messages: Vec<SessionReadinessMessage>,
    input_share_control_messages: Vec<InputShareControlMessage>,
}

impl<I: ByteIo, C: MonotonicClock + Clone, B: DeviceBoundary> DeviceSession<I, C, B> {
    #[must_use]
    pub fn new(
        io: I,
        clock: C,
        config: DeviceSessionConfig,
        boundary: B,
        surface: Option<Arc<SurfaceOwner>>,
    ) -> Self {
        let recovery_gate = DeviceRecoveryGate::new(clock.clone(), config.recovery);
        let core = EndpointCore::new(config.limits, config.session_nonce);
        Self {
            io,
            clock,
            boundary,
            core,
            config,
            surface,
            surface_lease: SurfaceLease::default(),
            surface_generation: 0,
            prepared_config_id: None,
            prepared_profile: None,
            committed_stream_id: None,
            reconfiguration_previous_state: None,
            prepared_stream_id: None,
            previous_stream: None,
            pending_committed_stream: None,
            reconfiguration: None,
            last_failed_config_id: None,
            last_failed_reason: None,
            last_committed_config_id: None,
            last_committed_profile: None,
            last_committed_stream_id: None,
            highest_config_id: 0,
            last_commit_succeeded: false,
            last_commit_was_reconfiguration: false,
            rolled_back_config_ids: BTreeSet::new(),
            discard_called: false,
            rollback_called: false,
            released_previous_stream: false,
            active_stream_released: false,
            awaiting_reconfiguration_idr: false,
            awaiting_rollback_idr: false,
            received_frames: Vec::new(),
            received_audio_frames: Vec::new(),
            recovery_gate,
            last_good_frame: None,
            requested_recovery_id: None,
            pending_unsolicited_recovery_seq: None,
            pending_clock_requests: Vec::new(),
            clock_estimator: ClockSyncEstimator::new(),
            next_clock_seq: 1,
            next_input_seq: 1,
            input_events_sent: 0,
            work_mode: WorkMode::ExtendedDisplay,
            last_work_mode_rejected: false,
            work_mode_rejection_count: 0,
            work_mode_ack_revision: 0,
            stream_quality: StreamQualityMessage::default(),
            tablet_target_info: None,
            tablet_target_info_revision: 0,
            host_capabilities: HostCapabilities::default(),
            received_touch_bar_messages: Vec::new(),
            readiness_messages: Vec::new(),
            input_share_control_messages: Vec::new(),
        }
    }

    pub fn start(&mut self) {
        if self.core.started() {
            return;
        }
        if !validate_limits(&self.config.limits)
            || self.config.session_nonce == 0
            || self.config.protocol_revision == 0
            || !validate_capabilities_for_start(&self.config.capabilities)
        {
            self.fail_with(SessionFailure::InvalidConfiguration, false);
            return;
        }
        let Ok(capabilities) = encode_capabilities(&self.config.capabilities) else {
            self.fail_with(SessionFailure::InvalidConfiguration, false);
            return;
        };
        self.core.set_session_nonce(self.config.session_nonce, 0);
        self.core.mark_started(
            SessionState::AwaitingPrepare,
            SessionFailure::PrepareTimeout,
            self.clock.now_ns(),
        );
        let mut client_config_flags = encode_client_platform(self.config.client_platform)
            | K_CLIENT_CONFIG_FLAG_EXTENDED_PREPARE;
        if self.config.supports_clipboard_sync {
            client_config_flags |= K_CLIENT_CONFIG_FLAG_CLIPBOARD_SYNC;
        }
        if self.config.supports_readiness_feedback {
            client_config_flags |= K_CLIENT_CONFIG_FLAG_READINESS_FEEDBACK;
        }
        if self.config.supports_input_share {
            client_config_flags |= K_CLIENT_CONFIG_FLAG_INPUT_SHARE;
        }
        self.queue_control(
            ControlOpcode::ClientHello,
            self.config.protocol_revision,
            client_config_flags,
            capabilities,
            0,
        );
    }

    pub fn pump(&mut self) {
        self.queue_recovery_retry_if_due();

        if !self.core.started() && self.core.state() == SessionState::Idle {
            return;
        }
        if matches!(
            self.core.state(),
            SessionState::Failed | SessionState::Stopping | SessionState::Stopped
        ) {
            if self.core.state() == SessionState::Failed
                && matches!(
                    self.core.failure(),
                    Some(SessionFailure::PeerDisconnected | SessionFailure::PeerReconnect)
                )
            {
                self.flush_outbound();
            } else {
                self.core.clear_outbound();
            }
            return;
        }

        self.flush_outbound();
        if matches!(
            self.core.state(),
            SessionState::Failed | SessionState::Stopping | SessionState::Stopped
        ) {
            self.core.clear_outbound();
            return;
        }

        let mut buffer = [0u8; 16384];
        while self.core.state() != SessionState::Failed {
            let result = self.io.read(&mut buffer);
            if result.status == IoStatus::WouldBlock {
                break;
            }
            if result.status == IoStatus::Closed {
                self.fail_with(SessionFailure::IoError, false);
                break;
            }
            if result.status != IoStatus::Ok || result.bytes == 0 || result.bytes > buffer.len() {
                self.fail_with(SessionFailure::IoError, false);
                break;
            }
            let events = self.core.feed_bytes(&buffer[..result.bytes]);
            for event in events {
                if self.core.state() == SessionState::Failed {
                    break;
                }
                let now = self.clock.now_ns();
                match self.core.decode_stream_event(event, now) {
                    DecodedEndpointEvent::Ignore => {}
                    DecodedEndpointEvent::StreamError => {
                        self.fail_with(SessionFailure::InvalidWireData, false);
                    }
                    DecodedEndpointEvent::Recovery(ev) => {
                        self.process_recovery_event(&ev);
                    }
                    DecodedEndpointEvent::Video {
                        header,
                        payload,
                        recovery_id,
                    } => {
                        self.process_video(header, payload, recovery_id);
                    }
                    DecodedEndpointEvent::Clock { header, payload } => {
                        self.process_clock(&header, &payload);
                    }
                    DecodedEndpointEvent::Input { .. } => {}
                    DecodedEndpointEvent::Audio { header, payload } => {
                        self.process_audio(&header, &payload);
                    }
                    DecodedEndpointEvent::Control { header, message } => {
                        self.process_control(&header, &message);
                    }
                    DecodedEndpointEvent::MalformedControl => {
                        self.fail_with(SessionFailure::MalformedControlMessage, true);
                    }
                }
            }
        }
        self.finish_receive_cycle();

        if matches!(
            self.core.state(),
            SessionState::Failed | SessionState::Stopping | SessionState::Stopped
        ) {
            self.core.clear_outbound();
            return;
        }

        if let Some(deadline) = self.core.deadline_ns() {
            if self.clock.now_ns() >= deadline {
                self.handle_stage_timeout();
                self.flush_outbound();
                if matches!(
                    self.core.state(),
                    SessionState::Failed | SessionState::Stopping | SessionState::Stopped
                ) {
                    self.core.clear_outbound();
                    return;
                }
            }
        }
        if self.core.liveness_active()
            && self.clock.now_ns()
                >= self
                    .core
                    .last_valid_message_ns()
                    .saturating_add(K_PEER_SILENCE_TIMEOUT_NS)
        {
            self.fail_with(SessionFailure::HeartbeatTimeout, false);
            return;
        }
        if let Some(hb) = self
            .core
            .maybe_build_heartbeat(self.clock.now_ns(), K_HEARTBEAT_INTERVAL_NS)
        {
            self.core.queue_outbound(hb);
        }
        self.flush_outbound();
    }

    dm_io_boundary_accessors!();

    dm_core_getters! {
        state -> SessionState,
        is_terminal -> bool,
        failure -> Option<SessionFailure>,
        failure_detail -> &'static str,
        session_nonce -> u32,
        negotiated_stream -> Option<&NegotiatedStream>,
    }

    dm_common_session_methods!();

    // --- Accessors ---

    #[must_use]
    pub fn video_stream_id(&self) -> u32 {
        self.core
            .negotiated_stream()
            .map_or(0, |s| s.video_stream_id)
    }

    #[must_use]
    pub const fn recovery_gated(&self) -> bool {
        self.recovery_gate.gated()
    }

    #[must_use]
    pub const fn recovery_id(&self) -> Option<u32> {
        self.recovery_gate.recovery_id()
    }

    #[must_use]
    pub const fn last_good_frame(&self) -> Option<&ReceivedVideoFrame> {
        self.last_good_frame.as_ref()
    }

    #[must_use]
    pub const fn last_work_mode_rejected(&self) -> bool {
        self.last_work_mode_rejected
    }

    #[must_use]
    pub const fn work_mode_rejection_count(&self) -> u64 {
        self.work_mode_rejection_count
    }

    #[must_use]
    pub const fn work_mode_ack_revision(&self) -> u64 {
        self.work_mode_ack_revision
    }

    #[must_use]
    pub const fn tablet_target_info_revision(&self) -> u64 {
        self.tablet_target_info_revision
    }

    #[must_use]
    pub const fn host_capabilities(&self) -> HostCapabilities {
        self.host_capabilities
    }

    #[must_use]
    pub fn pending_uplink_audio_packets(&self) -> usize {
        self.core.pending_audio_outbound()
    }

    #[must_use]
    pub const fn peer_supports_text_input(&self) -> bool {
        (self.host_capabilities.input_capabilities & K_INPUT_CAP_TEXT_INPUT) != 0
    }

    #[must_use]
    pub const fn peer_supports_clipboard_sync(&self) -> bool {
        (self.host_capabilities.input_capabilities & K_INPUT_CAP_CLIPBOARD_SYNC) != 0
    }

    #[must_use]
    pub const fn clipboard_sync_negotiated(&self) -> bool {
        self.config.supports_clipboard_sync && self.peer_supports_clipboard_sync()
    }

    #[must_use]
    pub const fn peer_supports_readiness_feedback(&self) -> bool {
        (self.host_capabilities.input_capabilities & K_INPUT_CAP_READINESS_FEEDBACK) != 0
    }

    #[must_use]
    pub const fn readiness_feedback_negotiated(&self) -> bool {
        self.config.supports_readiness_feedback && self.peer_supports_readiness_feedback()
    }

    #[must_use]
    pub const fn peer_supports_input_share(&self) -> bool {
        (self.host_capabilities.input_capabilities & K_INPUT_CAP_INPUT_SHARE) != 0
    }

    #[must_use]
    pub const fn input_share_negotiated(&self) -> bool {
        self.config.supports_input_share && self.peer_supports_input_share()
    }

    // --- Surface lifecycle ---

    pub fn attach_surface(&mut self) -> u64 {
        let Some(ref surface) = self.surface else {
            return 0;
        };
        self.surface_lease.release();
        self.surface_generation = surface.attach();
        let Some(lease) = surface.acquire() else {
            self.surface_generation = 0;
            return 0;
        };
        self.surface_lease = lease;
        self.surface_generation
    }

    pub fn invalidate_surface(&mut self) {
        let Some(ref surface) = self.surface else {
            return;
        };
        surface.invalidate();
        self.surface_lease.release();
        self.surface_generation = 0;
        self.received_frames.clear();
    }

    #[must_use]
    pub fn surface_available(&self) -> bool {
        let Some(ref surface) = self.surface else {
            return true;
        };
        self.surface_lease.holds_reference()
            && self.surface_lease.can_render()
            && surface.can_render(self.surface_generation)
    }

    // --- Commands ---

    pub fn request_reconnect(&mut self) {
        if self.core.is_terminal() || self.core.state() == SessionState::Stopping {
            return;
        }
        self.fail_with(SessionFailure::PeerReconnect, true);
    }

    pub fn request_stop(&mut self) {
        if self.core.is_terminal() || self.core.state() == SessionState::Stopping {
            return;
        }
        self.core
            .transition(SessionState::Stopping, None, self.clock.now_ns());
        self.core.end_liveness();
        self.core.clear_outbound();
        self.io.cancel();
    }

    pub fn complete_stop(&mut self) {
        if self.core.state() != SessionState::Stopping {
            return;
        }
        self.boundary.drain_callbacks();
        if let Some(cfg_id) = self.prepared_config_id {
            if !self.discard_called {
                self.boundary.discard_prepared_stream(cfg_id);
                self.discard_called = true;
            }
        }
        if let Some(ref pending) = self.pending_committed_stream {
            if !self.rollback_called {
                self.boundary
                    .rollback_stream(pending.config_id, pending.video_stream_id);
                self.rollback_called = true;
            }
        }
        self.release_active_stream_once();
        self.invalidate_surface();
        self.prepared_config_id = None;
        self.prepared_profile = None;
        self.prepared_stream_id = None;
        self.pending_committed_stream = None;
        self.previous_stream = None;
        self.received_frames.clear();
        self.received_audio_frames.clear();
        self.core.clear_clipboard_state();
        self.core.clear_v120_control_state();
        self.core
            .transition(SessionState::Stopped, None, self.clock.now_ns());
    }

    pub fn take_video_frames(&mut self) -> Vec<ReceivedVideoFrame> {
        if self.surface.is_some() && !self.surface_available() {
            self.received_frames.clear();
        }
        std::mem::take(&mut self.received_frames)
    }

    pub fn take_audio_frames(&mut self) -> Vec<ReceivedAudioFrame> {
        std::mem::take(&mut self.received_audio_frames)
    }

    pub fn send_uplink_audio_frame(
        &mut self,
        frame: &AudioFrame,
        timestamp_us: u64,
    ) -> AudioSendStatus {
        if self.core.is_terminal() {
            return AudioSendStatus::SessionFailed;
        }
        if self.core.state() == SessionState::Stopping {
            return AudioSendStatus::Stopping;
        }
        if self.core.state() == SessionState::Paused {
            return AudioSendStatus::Paused;
        }
        if !matches!(
            self.core.state(),
            SessionState::Streaming | SessionState::Reconfiguring
        ) || self.core.session_nonce() == 0
        {
            return AudioSendStatus::NotStreaming;
        }
        if frame.data.is_empty() {
            return AudioSendStatus::EmptyPayload;
        }
        let mut uplink = frame.clone();
        uplink.flags |= K_AUDIO_FLAG_UPLINK_MIC;
        let Ok(payload) = encode_audio_payload(&uplink) else {
            return AudioSendStatus::InvalidArgument;
        };
        let packet = Packet {
            header: Header {
                msg_type: MessageType::Audio as u8,
                session_nonce: self.config.session_nonce,
                video_stream_id: 0,
                seq: self.core.next_audio_seq(),
                timestamp_us,
                payload_len: payload.len() as u32,
                ..Default::default()
            },
            payload,
        };
        let Ok(encoded) = encode_packet(&packet) else {
            return AudioSendStatus::InvalidArgument;
        };
        self.core.queue_audio_outbound(encoded);
        AudioSendStatus::Sent
    }

    pub fn send_input(&mut self, event: &InputEvent) -> SessionCommandStatus {
        self.send_input_packet(event.timestamp_us, || encode_input_payload(event))
    }

    pub fn send_pen_input(&mut self, event: &PenInputEvent) -> SessionCommandStatus {
        self.send_input_packet(event.timestamp_us, || encode_pen_input_payload(event))
    }

    fn send_input_packet(
        &mut self,
        timestamp_us: u64,
        encode: impl FnOnce() -> crate::protocol::ProtocolResult<Vec<u8>>,
    ) -> SessionCommandStatus {
        let Some(stream_id) = self.committed_stream_id else {
            return SessionCommandStatus::InvalidState;
        };
        if self.core.is_terminal() || self.core.state() != SessionState::Streaming {
            return SessionCommandStatus::InvalidState;
        }
        let Ok(payload) = encode() else {
            return SessionCommandStatus::InvalidArgument;
        };
        let seq = self.next_input_seq;
        self.next_input_seq = self.next_input_seq.wrapping_add(1);
        let packet = Packet {
            header: Header {
                msg_type: MessageType::Input as u8,
                session_nonce: self.config.session_nonce,
                video_stream_id: stream_id,
                seq,
                timestamp_us: if timestamp_us != 0 {
                    timestamp_us
                } else {
                    self.clock.now_ns() / 1_000
                },
                payload_len: payload.len() as u32,
                ..Default::default()
            },
            payload,
        };
        let Ok(encoded) = encode_packet(&packet) else {
            return SessionCommandStatus::InvalidArgument;
        };
        self.core.queue_outbound(encoded);
        self.input_events_sent += 1;
        SessionCommandStatus::Ok
    }

    pub fn send_text_input(&mut self, utf8: &str) -> ProtocolResult<bool> {
        let Some(config_id) = self.core.negotiated_stream().map(|s| s.config_id) else {
            return Err(ProtocolError {
                code: ErrorCode::InvalidLocalArgument,
                action: ErrorAction::RejectLocalArgument,
                detail: "TEXT_INPUT requires an active Streaming session",
            });
        };
        if self.core.is_terminal() || self.core.state() != SessionState::Streaming {
            return Err(ProtocolError {
                code: ErrorCode::InvalidLocalArgument,
                action: ErrorAction::RejectLocalArgument,
                detail: "TEXT_INPUT requires an active Streaming session",
            });
        }
        if !self.peer_supports_text_input() {
            return Err(ProtocolError {
                code: ErrorCode::UnsupportedControlOpcode,
                action: ErrorAction::RejectLocalArgument,
                detail: "peer does not advertise kInputCapTextInput",
            });
        }
        let body = encode_text_input(&TextInputMessage {
            text: utf8.to_string(),
        })?;
        self.queue_control(ControlOpcode::TextInput, 0, config_id, body, 0);
        Ok(true)
    }

    pub fn request_work_mode(&mut self, mode: WorkMode) -> SessionCommandStatus {
        let Some(config_id) = self.core.negotiated_stream().map(|s| s.config_id) else {
            return SessionCommandStatus::InvalidState;
        };
        let allow_reconfig_paused = is_video_paused_work_mode(mode)
            && matches!(
                self.core.state(),
                SessionState::Reconfiguring | SessionState::AwaitingFirstIdr
            )
            && self.previous_stream.is_some();
        if self.core.is_terminal()
            || (self.core.state() != SessionState::Streaming && !allow_reconfig_paused)
        {
            return SessionCommandStatus::InvalidState;
        }
        if !matches!(
            mode,
            WorkMode::ExtendedDisplay
                | WorkMode::KeyboardTrackpad
                | WorkMode::MirrorDisplay
                | WorkMode::DrawingTablet
                | WorkMode::InputShare
        ) {
            return SessionCommandStatus::InvalidArgument;
        }
        if mode == WorkMode::InputShare && !self.input_share_negotiated() {
            return SessionCommandStatus::InvalidState;
        }
        let Ok(body) = encode_set_work_mode(&SetWorkModeMessage { mode, flags: 0 }) else {
            return SessionCommandStatus::InvalidArgument;
        };
        self.last_work_mode_rejected = false;
        self.work_mode = mode;
        self.queue_control(ControlOpcode::SetWorkMode, 0, config_id, body, 0);
        SessionCommandStatus::Ok
    }

    pub fn request_stream_quality(
        &mut self,
        message: &StreamQualityMessage,
    ) -> SessionCommandStatus {
        let Some(config_id) = self.core.negotiated_stream().map(|s| s.config_id) else {
            return SessionCommandStatus::InvalidState;
        };
        if self.core.is_terminal() || self.core.state() != SessionState::Streaming {
            return SessionCommandStatus::InvalidState;
        }
        let mut req = *message;
        req.flags = 0;
        let Ok(body) = encode_stream_quality(&req) else {
            return SessionCommandStatus::InvalidArgument;
        };
        self.stream_quality = req;
        self.queue_control(ControlOpcode::SetStreamQuality, 0, config_id, body, 0);
        SessionCommandStatus::Ok
    }

    pub fn send_clipboard_text(&mut self, utf8: &str) -> ClipboardSendStatus {
        let config_id = self.core.negotiated_stream().map_or(0, |s| s.config_id);
        let negotiated = self.clipboard_sync_negotiated();
        match self
            .core
            .build_clipboard_packets(utf8, negotiated, config_id)
        {
            Ok(packets) => {
                for pkt in packets {
                    self.core.queue_low_priority_outbound(pkt);
                }
                ClipboardSendStatus::Sent
            }
            Err(status) => status,
        }
    }

    pub fn send_color_profile(&mut self, message: &ColorProfileMessage) -> SessionCommandStatus {
        let config_id = self.core.negotiated_stream().map_or(0, |s| s.config_id);
        match self.core.build_color_profile_packet(message, config_id) {
            Ok(pkt) => {
                self.core.queue_outbound(pkt);
                SessionCommandStatus::Ok
            }
            Err(status) => status,
        }
    }

    pub fn send_mic_control(&mut self, message: &MicControlMessage) -> SessionCommandStatus {
        let config_id = self.core.negotiated_stream().map_or(0, |s| s.config_id);
        match self.core.build_mic_control_packet(message, config_id) {
            Ok(pkt) => {
                self.core.queue_outbound(pkt);
                SessionCommandStatus::Ok
            }
            Err(status) => status,
        }
    }

    pub fn send_lan_video_config(
        &mut self,
        message: &LanVideoConfigMessage,
    ) -> SessionCommandStatus {
        let config_id = self.core.negotiated_stream().map_or(0, |s| s.config_id);
        match self.core.build_lan_video_config_packet(message, config_id) {
            Ok(pkt) => {
                self.core.queue_outbound(pkt);
                SessionCommandStatus::Ok
            }
            Err(status) => status,
        }
    }

    pub fn send_lan_transport_feedback(
        &mut self,
        message: &LanTransportFeedbackMessage,
    ) -> SessionCommandStatus {
        let config_id = self.core.negotiated_stream().map_or(0, |s| s.config_id);
        match self
            .core
            .build_lan_transport_feedback_packet(message, config_id)
        {
            Ok(pkt) => {
                self.core.queue_outbound(pkt);
                SessionCommandStatus::Ok
            }
            Err(status) => status,
        }
    }

    pub fn request_idr(&mut self) -> SessionCommandStatus {
        if self.core.is_terminal()
            || self.core.state() != SessionState::Streaming
            || self.committed_stream_id.is_none()
        {
            return SessionCommandStatus::InvalidState;
        }
        if !self.recovery_gate.begin_recovery() {
            return SessionCommandStatus::Duplicate;
        }
        self.pending_unsolicited_recovery_seq = None;
        if let Some(id) = self.recovery_gate.recovery_id() {
            self.queue_recovery_request(id);
            self.requested_recovery_id = Some(id);
        }
        SessionCommandStatus::Ok
    }

    pub fn acknowledge_external_recovery_idr(&mut self) -> bool {
        if self.core.is_terminal() || self.core.state() != SessionState::Streaming {
            return false;
        }
        if !self.recovery_gate.acknowledge_external_recovery() {
            return false;
        }
        self.requested_recovery_id = None;
        self.pending_unsolicited_recovery_seq = None;
        true
    }

    pub fn request_clock_sync(&mut self) -> SessionCommandStatus {
        if self.core.session_nonce() == 0
            || self.core.is_terminal()
            || self.core.state() != SessionState::Streaming
        {
            return SessionCommandStatus::InvalidState;
        }
        if self.pending_clock_requests.len() >= 8 {
            self.pending_clock_requests.remove(0);
        }
        let t0_ns = self.clock.now_ns();
        let seq = self.next_clock_seq;
        self.next_clock_seq = self.next_clock_seq.wrapping_add(1);
        self.pending_clock_requests
            .push(PendingClockRequest { seq, t0_ns });
        if let Some(pkt) = self.core.encode_clock_packet(
            &ClockMessage {
                kind: ClockMessageKind::Request,
                t0_ns,
                t1_ns: 0,
                t2_ns: 0,
            },
            seq,
        ) {
            self.core.queue_outbound(pkt);
        }
        SessionCommandStatus::Ok
    }

    // --- Internal protocol handlers ---

    fn flush_outbound(&mut self) {
        if let Err(err) = self.core.flush(&mut self.io) {
            self.fail_with(err, false);
        }
    }

    fn fail_with(&mut self, failure: SessionFailure, send_wire_error: bool) {
        if self.core.is_terminal() || self.core.state() == SessionState::Stopping {
            self.core.clear_outbound();
            return;
        }
        self.core.set_failed_state(failure);
        if send_wire_error && self.core.session_nonce() != 0 {
            if matches!(
                failure,
                SessionFailure::PeerReconnect | SessionFailure::PeerDisconnected
            ) {
                self.core.prepare_peer_fail_outbound();
            }
            if let Some(pkt) = self.core.encode_control_packet(
                ControlOpcode::ProtocolError,
                0,
                0,
                vec![failure as u8],
                0,
            ) {
                self.core.queue_outbound(pkt);
            }
            let _ = self.core.flush(&mut self.io);
            for _ in 0..3 {
                if !self.core.has_outbound() {
                    break;
                }
                if self.core.flush(&mut self.io).is_err() {
                    break;
                }
            }
        }
        if !(send_wire_error && failure == SessionFailure::PeerDisconnected) {
            self.io.cancel();
        }
        self.core.end_liveness();
        self.boundary.drain_callbacks();
        if let Some(cfg_id) = self.prepared_config_id {
            if !self.discard_called {
                self.boundary.discard_prepared_stream(cfg_id);
                self.discard_called = true;
            }
        }
        if let Some(ref pending) = self.pending_committed_stream {
            if !self.rollback_called {
                self.boundary
                    .rollback_stream(pending.config_id, pending.video_stream_id);
                self.rollback_called = true;
            }
        }
        self.release_active_stream_once();
        self.invalidate_surface();
        self.received_frames.clear();
        self.received_audio_frames.clear();
        self.core.clear_clipboard_state();
        self.core.clear_v120_control_state();
    }

    fn queue_control(
        &mut self,
        opcode: ControlOpcode,
        proto_rev: u32,
        config_id: u32,
        body: Vec<u8>,
        header_video_stream_id: u32,
    ) {
        if let Some(pkt) = self.core.encode_control_packet(
            opcode,
            proto_rev,
            config_id,
            body,
            header_video_stream_id,
        ) {
            self.core.queue_outbound(pkt);
        } else {
            self.fail_with(SessionFailure::InvalidConfiguration, false);
        }
    }

    fn queue_profile_control(
        &mut self,
        opcode: ControlOpcode,
        config_id: u32,
        profile: &StreamProfile,
    ) {
        let Ok(body) = encode_stream_profile(profile) else {
            self.fail_with(SessionFailure::InvalidConfiguration, false);
            return;
        };
        self.queue_control(opcode, 0, config_id, body, 0);
    }

    fn queue_commit_ack(
        &mut self,
        config_id: u32,
        video_stream_id: u32,
        first_idr_confirmed: bool,
    ) {
        self.queue_control(
            ControlOpcode::StreamCommitted,
            0,
            config_id,
            commit_ack_body(video_stream_id, first_idr_confirmed),
            video_stream_id,
        );
    }

    fn queue_recovery_request(&mut self, recovery_id: u32) {
        if let Some(stream_id) = self.committed_stream_id {
            self.queue_control(
                ControlOpcode::RequestIdr,
                0,
                0,
                encode_recovery_id(recovery_id).to_vec(),
                stream_id,
            );
        }
    }

    fn queue_recovery_retry_if_due(&mut self) {
        if self.core.state() != SessionState::Streaming || self.committed_stream_id.is_none() {
            return;
        }
        if let Some(rid) = self.recovery_gate.retry_if_due() {
            self.queue_recovery_request(rid);
            self.requested_recovery_id = Some(rid);
        }
    }

    fn process_control(&mut self, header: &Header, message: &ControlMessage) {
        match message.opcode {
            ControlOpcode::ProtocolError => {
                let Some(failure) = decode_failure_body(&message.body) else {
                    self.fail_with(SessionFailure::MalformedControlMessage, false);
                    return;
                };
                if matches!(
                    failure,
                    SessionFailure::PeerReconnect | SessionFailure::PeerDisconnected
                ) {
                    self.fail_with(failure, false);
                } else if self.core.state() == SessionState::Reconfiguring
                    || (self.core.state() == SessionState::AwaitingFirstIdr
                        && self.previous_stream.is_some())
                {
                    self.abort_reconfiguration(failure, false);
                } else if self.reconfiguration.is_some_and(|r| {
                    r.phase == ReconfigurationPhase::Failed && message.config_id == r.config_id
                }) {
                } else {
                    self.fail_with(failure, false);
                }
            }
            ControlOpcode::Heartbeat => {}
            ControlOpcode::Pause => self.handle_pause(header, message),
            ControlOpcode::Resume => self.handle_resume(header, message),
            ControlOpcode::SetWorkMode => self.handle_set_work_mode(header, message),
            ControlOpcode::SetStreamQuality => {
                if header.video_stream_id == 0 {
                    if let Ok(mut ack) = decode_stream_quality(&message.body) {
                        ack.flags = 0;
                        self.stream_quality = ack;
                    }
                }
            }
            ControlOpcode::TabletTargetInfo => {
                if header.video_stream_id == 0 {
                    if let Ok(decoded) = decode_tablet_target_info(&message.body) {
                        if self.tablet_target_info.as_ref() != Some(&decoded) {
                            self.tablet_target_info = Some(decoded);
                            self.tablet_target_info_revision += 1;
                        }
                    }
                }
            }
            op if is_touch_bar_opcode(op) => {
                if self.core.state() == SessionState::Streaming {
                    if op == ControlOpcode::TouchBarSpectrum {
                        if let Some(existing) = self
                            .received_touch_bar_messages
                            .iter_mut()
                            .find(|m| m.opcode == ControlOpcode::TouchBarSpectrum)
                        {
                            existing.body = message.body.clone();
                            return;
                        }
                    }
                    if self.received_touch_bar_messages.len() >= K_MAX_QUEUED_TOUCH_BAR_MESSAGES {
                        self.received_touch_bar_messages.remove(0);
                    }
                    self.received_touch_bar_messages
                        .push(ReceivedTouchBarMessage {
                            opcode: message.opcode,
                            body: message.body.clone(),
                        });
                }
            }
            ControlOpcode::ClipboardSync => {
                let config_id = self.core.negotiated_stream().map_or(0, |s| s.config_id);
                let negotiated = self.clipboard_sync_negotiated();
                if let Some(ack) = self
                    .core
                    .handle_clipboard_sync_inner(message, negotiated, config_id)
                {
                    self.core.queue_low_priority_outbound(ack);
                }
            }
            ControlOpcode::MicControl => {
                self.core.handle_mic_control_inner(header, message);
            }
            ControlOpcode::SetColorProfile => {
                self.core.handle_set_color_profile_inner(header, message);
            }
            ControlOpcode::LanVideoConfig => {
                self.core.handle_lan_video_config_inner(header, message);
            }
            ControlOpcode::LanTransportFeedback => {
                self.core
                    .handle_lan_transport_feedback_inner(header, message);
            }
            ControlOpcode::SessionReadiness => {
                if header.video_stream_id == 0 && self.readiness_feedback_negotiated() {
                    if let Ok(decoded) = decode_session_readiness(&message.body) {
                        if self.readiness_messages.len() >= K_MAX_QUEUED_READINESS_MESSAGES {
                            self.readiness_messages.remove(0);
                        }
                        self.readiness_messages.push(decoded);
                    }
                }
            }
            ControlOpcode::InputShareControl => {
                if header.video_stream_id == 0 && self.input_share_negotiated() {
                    if let Ok(decoded) = decode_input_share_control(&message.body) {
                        if self.input_share_control_messages.len()
                            >= K_MAX_QUEUED_INPUT_SHARE_CONTROL_MESSAGES
                        {
                            self.input_share_control_messages.remove(0);
                        }
                        self.input_share_control_messages.push(decoded);
                    }
                }
            }
            ControlOpcode::StreamPrepare => self.handle_stream_prepare(header, message),
            ControlOpcode::StreamCommit => {
                let stream_id = decode_stream_id_body(&message.body);
                if self.rolled_back_config_ids.contains(&message.config_id) {
                    return;
                }
                if self.last_commit_succeeded
                    && self.last_committed_config_id == Some(message.config_id)
                    && self.last_committed_stream_id == stream_id
                {
                    let (Some(cfg_id), Some(sid)) = (self.last_committed_config_id, stream_id)
                    else {
                        return;
                    };
                    if header.video_stream_id != sid {
                        self.fail_with(SessionFailure::UnexpectedMessage, true);
                        return;
                    }
                    let is_active_stream_dup = self.core.state() == SessionState::Streaming
                        && self
                            .core
                            .negotiated_stream()
                            .is_some_and(|s| s.config_id == cfg_id && s.video_stream_id == sid);
                    if message.config_id < self.highest_config_id && !is_active_stream_dup {
                        self.fail_with(SessionFailure::UnexpectedMessage, true);
                        return;
                    }
                    if self.core.state() == SessionState::AwaitingFirstIdr {
                        self.queue_commit_ack(cfg_id, sid, false);
                    } else if self.core.state() == SessionState::Streaming
                        && self.last_commit_was_reconfiguration
                    {
                        self.queue_commit_ack(cfg_id, sid, true);
                    } else {
                        self.queue_commit_ack(cfg_id, sid, false);
                    }
                    return;
                }
                if !matches!(
                    self.core.state(),
                    SessionState::AwaitingCommit | SessionState::Reconfiguring
                ) {
                    self.fail_with(SessionFailure::UnexpectedMessage, true);
                    return;
                }
                self.handle_stream_commit(header, message);
            }
            _ => {
                self.fail_with(SessionFailure::UnexpectedMessage, true);
            }
        }
    }

    fn process_recovery_event(&mut self, event: &StreamEvent) {
        if self.core.state() != SessionState::Streaming
            || self.committed_stream_id != Some(event.header.video_stream_id)
        {
            return;
        }
        let was_gated = self.recovery_gate.gated();
        let is_unsolicited_gap = !was_gated
            && event.error.code == ErrorCode::SequenceDiscontinuity
            && (event.header.flags & (K_FLAG_KEY_FRAME | K_FLAG_RECOVERY_IDR))
                == (K_FLAG_KEY_FRAME | K_FLAG_RECOVERY_IDR);
        if self.recovery_gate.begin_recovery() {
            self.pending_unsolicited_recovery_seq = if is_unsolicited_gap {
                Some(event.header.seq)
            } else {
                None
            };
        }
    }

    fn finish_receive_cycle(&mut self) {
        if self.core.state() != SessionState::Streaming || !self.recovery_gate.gated() {
            self.pending_unsolicited_recovery_seq = None;
            return;
        }
        let Some(recovery_id) = self.recovery_gate.recovery_id() else {
            self.pending_unsolicited_recovery_seq = None;
            return;
        };
        if let Some(expected_seq) = self.pending_unsolicited_recovery_seq {
            if let Some(active) = self.core.active_video_header() {
                if active.seq == expected_seq
                    && (active.flags & (K_FLAG_KEY_FRAME | K_FLAG_RECOVERY_IDR))
                        == (K_FLAG_KEY_FRAME | K_FLAG_RECOVERY_IDR)
                {
                    return;
                }
            }
            self.pending_unsolicited_recovery_seq = None;
        }
        if self.requested_recovery_id == Some(recovery_id) {
            return;
        }
        self.queue_recovery_request(recovery_id);
        self.requested_recovery_id = Some(recovery_id);
    }

    fn process_video(&mut self, header: Header, payload: Vec<u8>, recovery_id: Option<u32>) {
        if self.core.state() == SessionState::Paused {
            return;
        }
        if header.session_nonce != self.config.session_nonce {
            self.fail_with(SessionFailure::UnexpectedMessage, true);
            return;
        }
        if self.surface.is_some() && !self.surface_available() {
            return;
        }
        let is_new_stream = self.committed_stream_id == Some(header.video_stream_id);
        let is_retained_old_stream = self
            .previous_stream
            .as_ref()
            .is_some_and(|s| header.video_stream_id == s.video_stream_id);
        if !is_new_stream && !is_retained_old_stream {
            self.fail_with(SessionFailure::UnexpectedMessage, true);
            return;
        }
        if is_retained_old_stream
            && !matches!(
                self.core.state(),
                SessionState::Reconfiguring | SessionState::AwaitingFirstIdr
            )
        {
            self.fail_with(SessionFailure::UnexpectedMessage, true);
            return;
        }

        if self.core.state() == SessionState::AwaitingFirstIdr {
            if is_retained_old_stream {
                let frame = ReceivedVideoFrame {
                    header,
                    payload,
                    surface_generation: self.surface_generation,
                    recovery_id: None,
                };
                let frame_clone = frame.clone();
                if self.push_received_frame(frame) {
                    self.last_good_frame = Some(frame_clone);
                }
                return;
            }
            if (header.flags & K_FLAG_KEY_FRAME) == 0 {
                return;
            }
            if let Some(prev) = self.previous_stream.take() {
                if !self.released_previous_stream {
                    self.boundary
                        .release_stream(prev.config_id, prev.video_stream_id);
                    self.released_previous_stream = true;
                }
            }
            if let Some(pending) = self.pending_committed_stream.take() {
                let cfg_id = pending.config_id;
                self.core.set_negotiated_stream(pending);
                self.reconfiguration = Some(ReconfigurationStatus {
                    config_id: cfg_id,
                    phase: ReconfigurationPhase::Completed,
                    failure: None,
                    resuming: false,
                });
            }
            let now = self.clock.now_ns();
            self.core.transition(SessionState::Streaming, None, now);
            self.core.begin_liveness(now);
            self.awaiting_rollback_idr = false;
            if self.awaiting_reconfiguration_idr {
                self.awaiting_reconfiguration_idr = false;
                let (cfg_id, sid) = {
                    let s = self.core.negotiated_stream().unwrap();
                    (s.config_id, s.video_stream_id)
                };
                self.queue_commit_ack(cfg_id, sid, true);
            }
        } else if self.core.state() == SessionState::Reconfiguring {
            let frame = ReceivedVideoFrame {
                header,
                payload,
                surface_generation: self.surface_generation,
                recovery_id: None,
            };
            let frame_clone = frame.clone();
            if self.push_received_frame(frame) {
                self.last_good_frame = Some(frame_clone);
            }
            return;
        } else if self.core.state() != SessionState::Streaming {
            self.fail_with(SessionFailure::UnexpectedMessage, true);
            return;
        }

        if self.awaiting_rollback_idr {
            if (header.flags & K_FLAG_KEY_FRAME) == 0 {
                return;
            }
            self.awaiting_rollback_idr = false;
        }
        if let Some(expected_seq) = self.pending_unsolicited_recovery_seq.take() {
            if header.seq == expected_seq
                && (header.flags & (K_FLAG_KEY_FRAME | K_FLAG_RECOVERY_IDR))
                    == (K_FLAG_KEY_FRAME | K_FLAG_RECOVERY_IDR)
                && self.requested_recovery_id.is_none()
            {
                if let Some(rid) = recovery_id {
                    self.recovery_gate.accept_unsolicited_recovery(rid);
                }
            }
        }
        if self.recovery_gate.observe_frame(header.flags, recovery_id) == RecoveryFrameAction::Drop
        {
            return;
        }
        self.requested_recovery_id = None;
        let frame = ReceivedVideoFrame {
            header,
            payload,
            surface_generation: self.surface_generation,
            recovery_id,
        };
        let frame_clone = frame.clone();
        if self.push_received_frame(frame) {
            self.last_good_frame = Some(frame_clone);
        }
    }

    fn push_received_frame(&mut self, frame: ReceivedVideoFrame) -> bool {
        if self.received_frames.len() >= K_MAX_QUEUED_VIDEO_FRAMES {
            if (frame.header.flags & K_FLAG_KEY_FRAME) != 0 {
                // Incoming keyframe starts a fresh complete GOP.
                self.received_frames.clear();
                self.received_frames.push(frame);
                return true;
            }
            if let Some(next_key_idx) = self
                .received_frames
                .iter()
                .enumerate()
                .skip(1)
                .find(|(_, f)| (f.header.flags & K_FLAG_KEY_FRAME) != 0)
                .map(|(idx, _)| idx)
            {
                // Drop the entire older GOP before the next queued keyframe.
                self.received_frames.drain(..next_key_idx);
                self.received_frames.push(frame);
                return true;
            }
            // Single long GOP with no newer keyframe and incoming frame is a P-frame:
            // preserve the intact prefix, drop this P-frame, and request recovery so
            // subsequent dependent P-frames are gated until a fresh IDR arrives.
            let _ = self.request_idr();
            return false;
        }
        self.received_frames.push(frame);
        true
    }

    fn process_audio(&mut self, header: &Header, payload: &[u8]) {
        if !matches!(
            self.core.state(),
            SessionState::Streaming | SessionState::Reconfiguring | SessionState::AwaitingFirstIdr
        ) {
            return;
        }
        if header.session_nonce != self.config.session_nonce {
            return;
        }
        let Ok(decoded) = decode_audio_payload(payload) else {
            return;
        };
        if (decoded.flags & K_AUDIO_FLAG_UPLINK_MIC) != 0 {
            return;
        }
        if self.received_audio_frames.len() >= K_MAX_QUEUED_AUDIO_FRAMES {
            self.received_audio_frames.remove(0);
        }
        self.received_audio_frames.push(ReceivedAudioFrame {
            header: *header,
            frame: decoded,
        });
    }

    fn process_clock(&mut self, header: &Header, payload: &[u8]) {
        let Ok(message) = decode_clock_message(payload) else {
            return;
        };
        if message.kind == ClockMessageKind::Request {
            let t1_ns = self.clock.now_ns();
            let t2_ns = self.clock.now_ns();
            if let Some(pkt) = self.core.encode_clock_packet(
                &ClockMessage {
                    kind: ClockMessageKind::Response,
                    t0_ns: message.t0_ns,
                    t1_ns,
                    t2_ns,
                },
                header.seq,
            ) {
                self.core.queue_outbound(pkt);
            }
            return;
        }
        if message.kind != ClockMessageKind::Response {
            return;
        }
        let Some(pos) = self
            .pending_clock_requests
            .iter()
            .position(|r| r.seq == header.seq)
        else {
            return;
        };
        let req = self.pending_clock_requests.remove(pos);
        let _ = self.clock_estimator.observe(&ClockSample {
            t0_host_ns: req.t0_ns,
            t1_device_ns: message.t1_ns,
            t2_device_ns: message.t2_ns,
            t3_host_ns: self.clock.now_ns(),
        });
    }

    fn handle_stream_prepare(&mut self, header: &Header, message: &ControlMessage) {
        if message.opcode != ControlOpcode::StreamPrepare
            || header.video_stream_id != 0
            || message.config_id == 0
        {
            self.fail_with(SessionFailure::UnexpectedMessage, true);
            return;
        }
        if message.proto_rev != self.config.protocol_revision {
            self.fail_with(SessionFailure::UnsupportedProtocolRevision, true);
            return;
        }
        let Ok(prepared) = decode_stream_prepare_body(&message.body) else {
            self.fail_with(SessionFailure::NoCommonCapabilities, true);
            return;
        };
        let supported = supports_profile(&self.config.capabilities, &prepared.profile)
            || (self.work_mode == WorkMode::MirrorDisplay
                && supports_mirror_profile(&self.config.capabilities, &prepared.profile));
        if !supported {
            self.fail_with(SessionFailure::NoCommonCapabilities, true);
            return;
        }
        if let Some(caps) = prepared.host_capabilities {
            self.host_capabilities = caps;
        }
        let profile = prepared.profile;

        if self.last_failed_config_id == Some(message.config_id) {
            let reason = self
                .last_failed_reason
                .unwrap_or(SessionFailure::PrepareFailed);
            self.queue_control(
                ControlOpcode::ProtocolError,
                0,
                message.config_id,
                vec![reason as u8],
                0,
            );
            return;
        }
        if self.last_commit_succeeded
            && self.last_committed_config_id == Some(message.config_id)
            && self.last_committed_profile.as_ref() == Some(&profile)
        {
            self.queue_profile_control(ControlOpcode::StreamReady, message.config_id, &profile);
            return;
        }
        if let Some(prep_cfg) = self.prepared_config_id {
            if !matches!(
                self.core.state(),
                SessionState::AwaitingCommit | SessionState::Reconfiguring
            ) || prep_cfg != message.config_id
                || self.prepared_profile.as_ref() != Some(&profile)
            {
                self.fail_with(SessionFailure::UnexpectedMessage, true);
                return;
            }
            self.queue_profile_control(ControlOpcode::StreamReady, prep_cfg, &profile);
            return;
        }

        let reconfiguring_existing = self.core.negotiated_stream().is_some()
            && self.core.state() != SessionState::AwaitingPrepare;
        if reconfiguring_existing && self.core.state() != SessionState::Reconfiguring {
            self.reconfiguration_previous_state = Some(self.core.state());
        }

        if self.surface.is_some() && !self.surface_available() {
            let failure = SessionFailure::PrepareFailed;
            if reconfiguring_existing {
                self.last_failed_config_id = Some(message.config_id);
                self.last_failed_reason = Some(failure);
                self.reconfiguration = Some(ReconfigurationStatus {
                    config_id: message.config_id,
                    phase: ReconfigurationPhase::Failed,
                    failure: Some(failure),
                    resuming: false,
                });
                let return_state = self
                    .reconfiguration_previous_state
                    .unwrap_or(SessionState::Streaming);
                self.core
                    .transition(return_state, None, self.clock.now_ns());
                self.queue_control(
                    ControlOpcode::ProtocolError,
                    0,
                    message.config_id,
                    vec![failure as u8],
                    0,
                );
            } else {
                self.fail_with(failure, true);
            }
            return;
        }

        let res = self.boundary.prepare_stream(&profile, message.config_id);
        if res != BoundaryResult::Ok {
            let failure = if res == BoundaryResult::DisplayError {
                SessionFailure::DisplayError
            } else {
                SessionFailure::PrepareFailed
            };
            if reconfiguring_existing {
                self.last_failed_config_id = Some(message.config_id);
                self.last_failed_reason = Some(failure);
                self.reconfiguration = Some(ReconfigurationStatus {
                    config_id: message.config_id,
                    phase: ReconfigurationPhase::Failed,
                    failure: Some(failure),
                    resuming: false,
                });
                let return_state = self
                    .reconfiguration_previous_state
                    .unwrap_or(SessionState::Streaming);
                let next_state = if return_state == SessionState::Paused {
                    SessionState::Paused
                } else {
                    SessionState::Streaming
                };
                self.core.transition(next_state, None, self.clock.now_ns());
                if return_state != SessionState::Paused {
                    if let Some(sid) = self.core.negotiated_stream().map(|s| s.video_stream_id) {
                        self.core.update_decoder_stream(sid);
                    }
                }
                self.queue_control(
                    ControlOpcode::ProtocolError,
                    0,
                    message.config_id,
                    vec![failure as u8],
                    0,
                );
            } else {
                self.fail_with(failure, true);
            }
            return;
        }

        self.prepared_config_id = Some(message.config_id);
        self.prepared_profile = Some(profile);
        self.prepared_stream_id = None;
        self.discard_called = false;
        self.rollback_called = false;
        self.highest_config_id = self.highest_config_id.max(message.config_id);
        self.last_failed_config_id = None;
        self.last_failed_reason = None;
        self.reconfiguration = Some(ReconfigurationStatus {
            config_id: message.config_id,
            phase: ReconfigurationPhase::AwaitingCommitted,
            failure: None,
            resuming: false,
        });
        let next_state = if reconfiguring_existing {
            SessionState::Reconfiguring
        } else {
            SessionState::AwaitingCommit
        };
        self.core.transition(
            next_state,
            Some(SessionFailure::CommitTimeout),
            self.clock.now_ns(),
        );
        self.queue_profile_control(ControlOpcode::StreamReady, message.config_id, &profile);
    }

    fn handle_pause(&mut self, header: &Header, message: &ControlMessage) {
        if header.video_stream_id != 0 || message.config_id == 0 {
            self.fail_with(SessionFailure::UnexpectedMessage, true);
            return;
        }
        if self.core.state() == SessionState::Paused {
            self.queue_control(ControlOpcode::PauseAck, 0, message.config_id, Vec::new(), 0);
            return;
        }
        if self.core.state() == SessionState::Reconfiguring
            || (self.core.state() == SessionState::AwaitingFirstIdr
                && self.previous_stream.is_some())
        {
            self.abort_reconfiguration(SessionFailure::UnexpectedMessage, false);
            if self.core.is_terminal() {
                return;
            }
            if self.core.state() == SessionState::Paused {
                self.queue_control(ControlOpcode::PauseAck, 0, message.config_id, Vec::new(), 0);
                return;
            }
        }
        if self.core.state() == SessionState::AwaitingFirstIdr && self.previous_stream.is_none() {
            if !self
                .core
                .negotiated_stream()
                .is_some_and(|s| message.config_id == s.config_id)
            {
                self.fail_with(SessionFailure::UnexpectedMessage, true);
                return;
            }
            self.awaiting_reconfiguration_idr = false;
            self.core
                .transition(SessionState::Paused, None, self.clock.now_ns());
            self.queue_control(ControlOpcode::PauseAck, 0, message.config_id, Vec::new(), 0);
            return;
        }
        if self.core.state() != SessionState::Streaming
            || !self
                .core
                .negotiated_stream()
                .is_some_and(|s| message.config_id == s.config_id)
        {
            self.fail_with(SessionFailure::UnexpectedMessage, true);
            return;
        }
        self.core
            .transition(SessionState::Paused, None, self.clock.now_ns());
        self.queue_control(ControlOpcode::PauseAck, 0, message.config_id, Vec::new(), 0);
    }

    fn handle_resume(&mut self, header: &Header, message: &ControlMessage) {
        if header.video_stream_id != 0 || message.config_id == 0 {
            self.fail_with(SessionFailure::UnexpectedMessage, true);
            return;
        }
        if self.core.state() == SessionState::Reconfiguring {
            return;
        }
        if self.core.state() != SessionState::Paused {
            self.fail_with(SessionFailure::UnexpectedMessage, true);
            return;
        }
        self.reconfiguration_previous_state = Some(SessionState::Paused);
        self.core.transition(
            SessionState::Reconfiguring,
            Some(SessionFailure::PrepareTimeout),
            self.clock.now_ns(),
        );
    }

    fn handle_set_work_mode(&mut self, header: &Header, message: &ControlMessage) {
        if header.video_stream_id != 0 {
            self.fail_with(SessionFailure::UnexpectedMessage, true);
            return;
        }
        let Ok(decoded) = decode_set_work_mode(&message.body) else {
            self.fail_with(SessionFailure::MalformedControlMessage, true);
            return;
        };
        self.work_mode = decoded.mode;
        self.work_mode_ack_revision += 1;
        if (decoded.flags & K_WORK_MODE_FLAG_REJECTED) != 0 {
            self.last_work_mode_rejected = true;
            self.work_mode_rejection_count += 1;
        } else {
            self.last_work_mode_rejected = false;
            if is_video_paused_work_mode(decoded.mode)
                && (self.core.state() == SessionState::Reconfiguring
                    || (self.core.state() == SessionState::AwaitingFirstIdr
                        && self.previous_stream.is_some()))
            {
                if let Some(prep_cfg) = self.prepared_config_id.take() {
                    self.rolled_back_config_ids.insert(prep_cfg);
                }
                self.prepared_profile = None;
                self.prepared_stream_id = None;
                if let Some(pending) = self.pending_committed_stream.take() {
                    self.boundary
                        .rollback_stream(pending.config_id, pending.video_stream_id);
                    self.rolled_back_config_ids.insert(pending.config_id);
                }
                if let Some(prev) = self.previous_stream.take() {
                    self.committed_stream_id = Some(prev.video_stream_id);
                    self.core.retarget_decoder_stream(prev.video_stream_id);
                    self.awaiting_rollback_idr = false;
                    self.rollback_called = false;
                }
                self.reconfiguration = None;
                self.reconfiguration_previous_state = None;
                self.awaiting_reconfiguration_idr = false;
                let now = self.clock.now_ns();
                self.core.transition(SessionState::Streaming, None, now);
                self.core.begin_liveness(now);
            }
        }
    }

    fn handle_stream_commit(&mut self, header: &Header, message: &ControlMessage) {
        let Some(stream_id) = decode_stream_id_body(&message.body) else {
            self.fail_with(SessionFailure::UnexpectedMessage, true);
            return;
        };
        let (Some(prep_cfg), Some(prep_profile)) = (self.prepared_config_id, self.prepared_profile)
        else {
            self.fail_with(SessionFailure::UnexpectedMessage, true);
            return;
        };
        if message.opcode != ControlOpcode::StreamCommit
            || message.config_id != prep_cfg
            || header.video_stream_id != stream_id
        {
            self.fail_with(SessionFailure::UnexpectedMessage, true);
            return;
        }
        self.prepared_stream_id = Some(stream_id);
        self.rollback_called = false;

        let res = self
            .boundary
            .commit_stream(&prep_profile, prep_cfg, stream_id);
        if res != BoundaryResult::Ok {
            let failure = if res == BoundaryResult::DisplayError {
                SessionFailure::DisplayError
            } else {
                SessionFailure::CommitFailed
            };
            if self.core.negotiated_stream().is_some() {
                self.abort_prepared_configuration(prep_cfg, failure, true, false);
            } else {
                self.fail_with(failure, true);
            }
            return;
        }

        let had_active = self.core.negotiated_stream().is_some();
        self.last_commit_was_reconfiguration = had_active;
        self.last_committed_config_id = Some(prep_cfg);
        self.last_committed_profile = Some(prep_profile);
        self.last_committed_stream_id = Some(stream_id);
        self.last_commit_succeeded = true;
        self.highest_config_id = self.highest_config_id.max(prep_cfg);

        if had_active {
            self.previous_stream = self.core.negotiated_stream().cloned();
            self.pending_committed_stream = Some(NegotiatedStream {
                profile: prep_profile,
                config_id: prep_cfg,
                video_stream_id: stream_id,
            });
            self.released_previous_stream = false;
            self.awaiting_reconfiguration_idr = true;
        } else {
            self.core.set_negotiated_stream(NegotiatedStream {
                profile: prep_profile,
                config_id: prep_cfg,
                video_stream_id: stream_id,
            });
        }
        self.core.update_decoder_stream(stream_id);
        self.reconfiguration = Some(ReconfigurationStatus {
            config_id: prep_cfg,
            phase: ReconfigurationPhase::AwaitingFirstIdr,
            failure: None,
            resuming: false,
        });
        self.committed_stream_id = Some(stream_id);
        self.prepared_config_id = None;
        self.prepared_profile = None;
        self.prepared_stream_id = None;
        self.recovery_gate.reset();
        self.requested_recovery_id = None;
        self.pending_unsolicited_recovery_seq = None;
        let now = self.clock.now_ns();
        self.core.transition(
            SessionState::AwaitingFirstIdr,
            Some(SessionFailure::InitialIdrTimeout),
            now,
        );
        self.core.begin_liveness(now);
        self.queue_commit_ack(prep_cfg, stream_id, false);
    }

    fn release_active_stream_once(&mut self) {
        if self.active_stream_released {
            return;
        }
        if let Some(stream) = self.core.negotiated_stream() {
            self.boundary
                .release_stream(stream.config_id, stream.video_stream_id);
            self.active_stream_released = true;
        }
    }

    fn abort_prepared_configuration(
        &mut self,
        config_id: u32,
        failure: SessionFailure,
        notify_peer: bool,
        commit_was_attempted: bool,
    ) {
        if self.prepared_config_id != Some(config_id) {
            return;
        }
        if commit_was_attempted {
            if let Some(sid) = self.prepared_stream_id {
                if !self.rollback_called {
                    self.boundary.rollback_stream(config_id, sid);
                    self.rollback_called = true;
                }
            }
        } else if !self.discard_called {
            self.boundary.discard_prepared_stream(config_id);
            self.discard_called = true;
        }
        self.last_failed_config_id = Some(config_id);
        self.last_failed_reason = Some(failure);
        self.reconfiguration = Some(ReconfigurationStatus {
            config_id,
            phase: ReconfigurationPhase::Failed,
            failure: Some(failure),
            resuming: false,
        });
        self.prepared_config_id = None;
        self.prepared_profile = None;
        self.prepared_stream_id = None;
        self.awaiting_reconfiguration_idr = false;
        let rollback_state = self
            .reconfiguration_previous_state
            .unwrap_or(SessionState::Streaming);
        if let Some(ref prev) = self.previous_stream {
            let prev_sid = prev.video_stream_id;
            self.committed_stream_id = Some(prev_sid);
            if commit_was_attempted {
                self.core.retarget_decoder_stream(prev_sid);
                self.awaiting_rollback_idr = true;
            }
        }
        self.core
            .transition(rollback_state, None, self.clock.now_ns());
        if notify_peer {
            self.queue_control(
                ControlOpcode::ProtocolError,
                0,
                config_id,
                vec![failure as u8],
                0,
            );
        }
    }

    fn abort_reconfiguration(&mut self, failure: SessionFailure, notify_peer: bool) {
        if let Some(prep_cfg) = self.prepared_config_id {
            let commit_attempted = self.pending_committed_stream.is_some();
            self.abort_prepared_configuration(prep_cfg, failure, notify_peer, commit_attempted);
            return;
        }
        if let (Some(pending), Some(prev)) = (
            self.pending_committed_stream.take(),
            self.previous_stream.take(),
        ) {
            if !self.rollback_called {
                self.boundary
                    .rollback_stream(pending.config_id, pending.video_stream_id);
                self.rollback_called = true;
            }
            self.reconfiguration = Some(ReconfigurationStatus {
                config_id: pending.config_id,
                phase: ReconfigurationPhase::Failed,
                failure: Some(failure),
                resuming: false,
            });
            self.awaiting_reconfiguration_idr = false;
            self.committed_stream_id = Some(prev.video_stream_id);
            self.core.retarget_decoder_stream(prev.video_stream_id);
            self.awaiting_rollback_idr = true;
            self.rolled_back_config_ids.insert(pending.config_id);
            let rollback_state = self
                .reconfiguration_previous_state
                .unwrap_or(SessionState::Streaming);
            self.core
                .transition(rollback_state, None, self.clock.now_ns());
            if notify_peer {
                self.queue_control(
                    ControlOpcode::ProtocolError,
                    0,
                    pending.config_id,
                    vec![failure as u8],
                    0,
                );
            }
            return;
        }
        if let Some(rollback_state) = self.reconfiguration_previous_state.take() {
            if self.core.negotiated_stream().is_some() {
                self.reconfiguration = Some(ReconfigurationStatus {
                    config_id: 0,
                    phase: ReconfigurationPhase::Failed,
                    failure: Some(failure),
                    resuming: false,
                });
                self.core
                    .transition(rollback_state, None, self.clock.now_ns());
                if notify_peer {
                    self.queue_control(ControlOpcode::ProtocolError, 0, 0, vec![failure as u8], 0);
                }
                return;
            }
        }
        self.fail_with(failure, notify_peer);
    }

    fn handle_stage_timeout(&mut self) {
        let failure = self
            .core
            .timeout_reason()
            .unwrap_or(SessionFailure::UnexpectedMessage);
        if self.core.state() == SessionState::Reconfiguring
            || (self.core.state() == SessionState::AwaitingFirstIdr
                && self.previous_stream.is_some())
        {
            self.abort_reconfiguration(failure, true);
            return;
        }
        if let Some(reason) = self.core.timeout_reason() {
            self.fail_with(reason, true);
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::io::{IoResult, SteadyClock};
    use crate::session::NoopDeviceBoundary;

    struct DummyIo;
    impl ByteIo for DummyIo {
        fn read(&mut self, _destination: &mut [u8]) -> IoResult {
            IoResult::would_block()
        }
        fn write(&mut self, data: &[u8]) -> IoResult {
            IoResult::ok(data.len())
        }
    }

    fn make_frame(seq: u32, keyframe: bool) -> ReceivedVideoFrame {
        ReceivedVideoFrame {
            header: Header {
                seq,
                flags: if keyframe { K_FLAG_KEY_FRAME } else { 0 },
                ..Header::default()
            },
            payload: vec![seq as u8],
            surface_generation: 0,
            recovery_id: None,
        }
    }

    #[test]
    fn received_frames_queue_is_bounded_and_preserves_keyframes() {
        let mut session = streaming_device_session(1, 10);
        // Single long GOP: overflow must NOT pluck P1 from the middle; it drops the
        // incoming P-frame and activates recovery gating instead.
        assert!(session.push_received_frame(make_frame(0, true)));
        for seq in 1..(K_MAX_QUEUED_VIDEO_FRAMES as u32) {
            assert!(session.push_received_frame(make_frame(seq, false)));
        }
        assert_eq!(session.received_frames.len(), K_MAX_QUEUED_VIDEO_FRAMES);
        assert!(!session.push_received_frame(make_frame(K_MAX_QUEUED_VIDEO_FRAMES as u32, false)));
        assert!(session.recovery_gated());
        assert_eq!(session.received_frames.len(), K_MAX_QUEUED_VIDEO_FRAMES);
        assert_eq!(session.received_frames.first().unwrap().header.seq, 0);
        assert_eq!(session.received_frames[1].header.seq, 1);

        // Incoming keyframe on overflow replaces stale queued frames with a fresh complete GOP.
        session.received_frames.clear();
        for seq in 0..(K_MAX_QUEUED_VIDEO_FRAMES as u32 + 10) {
            assert!(session.push_received_frame(make_frame(seq, true)));
        }
        // seq 64 triggers clear() -> [64], then seq 65..=73 append -> 10 frames starting at 64.
        assert_eq!(session.received_frames.len(), 10);
        assert_eq!(
            session.received_frames[0].header.seq,
            K_MAX_QUEUED_VIDEO_FRAMES as u32
        );
        assert_eq!(
            session.received_frames.last().unwrap().header.seq,
            K_MAX_QUEUED_VIDEO_FRAMES as u32 + 9
        );
    }

    #[test]
    fn overflow_with_newer_keyframe_drops_only_older_gop() {
        let mut session = streaming_device_session(1, 10);
        let split_idr = 31u32;
        assert!(session.push_received_frame(make_frame(0, true)));
        for seq in 1..split_idr {
            assert!(session.push_received_frame(make_frame(seq, false)));
        }
        assert!(session.push_received_frame(make_frame(split_idr, true)));
        for seq in (split_idr + 1)..(K_MAX_QUEUED_VIDEO_FRAMES as u32) {
            assert!(session.push_received_frame(make_frame(seq, false)));
        }
        assert_eq!(session.received_frames.len(), K_MAX_QUEUED_VIDEO_FRAMES);

        // Pushing P64 drops IDR0..P30 and preserves intact IDR31, P32..P64.
        let p64 = K_MAX_QUEUED_VIDEO_FRAMES as u32;
        assert!(session.push_received_frame(make_frame(p64, false)));
        assert!(!session.recovery_gated());
        let expected_len = (p64 - split_idr + 1) as usize;
        assert_eq!(session.received_frames.len(), expected_len);
        assert_eq!(session.received_frames[0].header.seq, split_idr);
        assert_ne!(
            session.received_frames[0].header.flags & K_FLAG_KEY_FRAME,
            0
        );
        for (offset, frame) in session.received_frames.iter().enumerate() {
            assert_eq!(frame.header.seq, split_idr + offset as u32);
        }
    }

    #[test]
    fn overflow_single_long_gop_drops_pframe_and_triggers_recovery_gate() {
        let mut session = streaming_device_session(1, 10);
        let make_header = |seq: u32, flags: u16| Header {
            msg_type: MessageType::Video as u8,
            flags,
            session_nonce: 1,
            video_stream_id: 10,
            seq,
            ..Header::default()
        };

        // Queue IDR0 + P1..P63 via real process_video() path.
        session.process_video(make_header(0, K_FLAG_KEY_FRAME), vec![0], None);
        for seq in 1..(K_MAX_QUEUED_VIDEO_FRAMES as u32) {
            session.process_video(make_header(seq, 0), vec![seq as u8], None);
        }
        assert_eq!(session.received_frames.len(), K_MAX_QUEUED_VIDEO_FRAMES);
        assert!(!session.recovery_gated());
        assert!(!session.core.has_outbound());

        // P64 overflows single GOP -> prefix IDR0..P63 intact, recovery gate activated,
        // RequestIdr queued, last_good_frame stays P63.
        let p64 = K_MAX_QUEUED_VIDEO_FRAMES as u32;
        session.process_video(make_header(p64, 0), vec![p64 as u8], None);
        assert_eq!(session.received_frames.len(), K_MAX_QUEUED_VIDEO_FRAMES);
        for (idx, frame) in session.received_frames.iter().enumerate() {
            assert_eq!(frame.header.seq, idx as u32);
        }
        assert!(session.recovery_gated());
        assert!(
            session.core.has_outbound(),
            "expected RequestIdr packet queued"
        );
        assert_eq!(
            session.last_good_frame().map(|f| f.header.seq),
            Some(p64 - 1)
        );
        let rid = session
            .recovery_id()
            .expect("recovery_id must be allocated");

        // Subsequent P65 is dropped by recovery_gate until matching recovery IDR arrives.
        session.process_video(make_header(p64 + 1, 0), vec![0x65], None);
        assert_eq!(session.received_frames.len(), K_MAX_QUEUED_VIDEO_FRAMES);
        assert_eq!(session.received_frames.last().unwrap().header.seq, p64 - 1);

        // Matching recovery IDR clears gate and starts a fresh intact GOP.
        session.process_video(
            make_header(p64 + 2, K_FLAG_KEY_FRAME | K_FLAG_RECOVERY_IDR),
            vec![0x66],
            Some(rid),
        );
        assert!(!session.recovery_gated());
        assert_eq!(session.received_frames.len(), 1);
        assert_eq!(session.received_frames[0].header.seq, p64 + 2);
    }

    #[test]
    fn overflow_with_incoming_keyframe_replaces_stale_gop() {
        let mut session = streaming_device_session(1, 10);
        assert!(session.push_received_frame(make_frame(0, true)));
        for seq in 1..(K_MAX_QUEUED_VIDEO_FRAMES as u32) {
            assert!(session.push_received_frame(make_frame(seq, false)));
        }
        let idr64 = K_MAX_QUEUED_VIDEO_FRAMES as u32;
        assert!(session.push_received_frame(make_frame(idr64, true)));
        assert!(!session.recovery_gated());
        assert_eq!(session.received_frames.len(), 1);
        assert_eq!(session.received_frames[0].header.seq, idr64);
    }

    fn streaming_device_session(
        config_id: u32,
        video_stream_id: u32,
    ) -> DeviceSession<DummyIo, SteadyClock, NoopDeviceBoundary> {
        use crate::protocol::{DisplayResolution, PixelFormat, VideoEncoder};

        let config = DeviceSessionConfig {
            session_nonce: 1,
            protocol_revision: 1,
            ..DeviceSessionConfig::default()
        };
        let mut session = DeviceSession::new(
            DummyIo,
            SteadyClock::new(),
            config,
            NoopDeviceBoundary,
            None,
        );
        let profile = StreamProfile {
            encoder: VideoEncoder::H264,
            pixel_format: PixelFormat::Nv12,
            resolution: DisplayResolution {
                width: 1280,
                height: 720,
                refresh_hz: 60,
            },
        };
        session.core.set_session_nonce(1, 0);
        session.core.set_negotiated_stream(NegotiatedStream {
            profile,
            config_id,
            video_stream_id,
        });
        session.core.transition(SessionState::Streaming, None, 0);
        session.last_commit_succeeded = true;
        session.last_committed_config_id = Some(config_id);
        session.last_committed_stream_id = Some(video_stream_id);
        session.committed_stream_id = Some(video_stream_id);
        session.highest_config_id = config_id;
        session
    }

    #[test]
    fn duplicate_stream_commit_for_active_stream_survives_aborted_higher_prepare() {
        use crate::protocol::MessageType;
        use crate::session::write_u32;

        let mut session = streaming_device_session(1, 10);
        // Simulate a newer StreamPrepare raising highest_config_id and later aborting.
        session.highest_config_id = 2;
        session.last_failed_config_id = Some(2);

        let header = Header {
            msg_type: MessageType::Control as u8,
            flags: 0,
            video_stream_id: 10,
            seq: 1,
            ..Header::default()
        };
        let msg = ControlMessage {
            opcode: ControlOpcode::StreamCommit,
            proto_rev: 0,
            config_id: 1,
            body: write_u32(10),
        };
        session.process_control(&header, &msg);

        assert_eq!(session.state(), SessionState::Streaming);
        assert_eq!(session.failure(), None);
        assert_eq!(
            session.core.negotiated_stream().map(|s| s.config_id),
            Some(1)
        );
    }

    #[test]
    fn abort_reconfiguration_without_prepared_config_leaves_last_failed_config_id_untouched() {
        let mut session = streaming_device_session(1, 10);
        session.last_failed_config_id = Some(99);
        session.reconfiguration_previous_state = Some(SessionState::Paused);
        session.core.transition(
            SessionState::Reconfiguring,
            Some(SessionFailure::PrepareTimeout),
            0,
        );

        session.abort_reconfiguration(SessionFailure::PrepareTimeout, true);

        assert_eq!(session.state(), SessionState::Paused);
        assert_eq!(session.last_failed_config_id, Some(99));
        assert_eq!(
            session
                .reconfiguration()
                .map(|r| (r.config_id, r.phase, r.failure)),
            Some((
                0,
                ReconfigurationPhase::Failed,
                Some(SessionFailure::PrepareTimeout)
            ))
        );
    }

    #[test]
    fn set_work_mode_ack_for_paused_mode_cancels_awaiting_first_idr_reconfiguration() {
        let mut session = streaming_device_session(1, 10);
        session.previous_stream = session.core.negotiated_stream().cloned();
        session.pending_committed_stream = Some(NegotiatedStream {
            profile: StreamProfile::default(),
            config_id: 2,
            video_stream_id: 11,
        });
        session.awaiting_reconfiguration_idr = true;
        session.reconfiguration = Some(ReconfigurationStatus {
            config_id: 2,
            phase: ReconfigurationPhase::AwaitingFirstIdr,
            failure: None,
            resuming: false,
        });
        session.core.transition(
            SessionState::AwaitingFirstIdr,
            Some(SessionFailure::InitialIdrTimeout),
            0,
        );

        // Client can request a video-paused mode while waiting for reconfiguration IDR.
        assert_eq!(
            session.request_work_mode(WorkMode::KeyboardTrackpad),
            SessionCommandStatus::Ok
        );
        // Video-bearing mode requests still wait for Streaming.
        assert_eq!(
            session.request_work_mode(WorkMode::ExtendedDisplay),
            SessionCommandStatus::InvalidState
        );

        let body = encode_set_work_mode(&SetWorkModeMessage {
            mode: WorkMode::KeyboardTrackpad,
            flags: crate::protocol::K_WORK_MODE_FLAG_ACK,
        })
        .unwrap();
        let header = Header {
            msg_type: MessageType::Control as u8,
            video_stream_id: 0,
            ..Header::default()
        };
        let msg = ControlMessage {
            opcode: ControlOpcode::SetWorkMode,
            proto_rev: 0,
            config_id: 1,
            body,
        };
        session.process_control(&header, &msg);

        assert_eq!(session.state(), SessionState::Streaming);
        assert_eq!(session.work_mode(), WorkMode::KeyboardTrackpad);
        assert!(session.reconfiguration().is_none());
        assert!(!session.awaiting_reconfiguration_idr);
        assert!(session.pending_committed_stream.is_none());
        assert!(session.previous_stream.is_none());
        assert!(session.rolled_back_config_ids.contains(&2));
    }
}
