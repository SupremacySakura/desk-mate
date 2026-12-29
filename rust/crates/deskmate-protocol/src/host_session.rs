//! Host-side DeskMate session state machine.
//!
//! 1:1 port of `core/src/host_session.cpp`.

use std::collections::BTreeSet;

use crate::io::{ByteIo, IoStatus, MonotonicClock};
use crate::lifecycle::{
    decode_clock_message, ClockMessage, ClockMessageKind, ClockSample, ClockSyncEstimator,
};
use crate::protocol::{
    client_supports_clipboard_sync, client_supports_extended_prepare, client_supports_input_share,
    client_supports_readiness_feedback, decode_audio_payload, decode_capabilities,
    decode_client_platform, decode_input_payload, decode_input_share_control,
    decode_pen_input_payload, decode_session_readiness, decode_set_work_mode,
    decode_stream_profile, decode_stream_quality, decode_text_input, encode_audio_payload,
    encode_packet, encode_set_work_mode, encode_stream_prepare_body, encode_stream_profile,
    encode_stream_quality, encode_tablet_target_info, is_pen_input_payload,
    is_stream_profile_compatible, is_touch_bar_opcode, AudioFrame, CapabilitySet, ClientPlatform,
    ColorProfileMessage, ControlMessage, ControlOpcode, Header, HostCapabilities, HostOs,
    InputEvent, InputShareControlMessage, LanTransportFeedbackMessage, LanVideoConfigMessage,
    MessageType, MicControlMessage, Packet, PenInputEvent, SessionReadinessMessage,
    SetWorkModeMessage, StreamProfile, StreamQualityMessage, TabletTargetInfoMessage,
    TextInputMessage, TrackpadBackend, VideoFrameToSend, WorkMode, K_AUDIO_FLAG_UPLINK_MIC,
    K_FLAG_KEY_FRAME, K_INPUT_CAP_CLIPBOARD_SYNC, K_INPUT_CAP_INPUT_SHARE,
    K_INPUT_CAP_READINESS_FEEDBACK, K_INPUT_CAP_TEXT_INPUT, K_STREAM_QUALITY_FLAG_ACK,
    K_WORK_MODE_FLAG_ACK, K_WORK_MODE_FLAG_REJECTED,
};
use crate::recovery::decode_recovery_id;
use crate::scheduler::{
    HostSendScheduler, SchedulerIdrRequest, SchedulerOutputStats, SchedulerQueueStatus,
    SchedulerRecoveryCompletion, SchedulerRecoveryRecord, SchedulerRecoveryStats,
};
use crate::session::{
    decode_failure_body, decode_stream_id_body, decode_stream_id_prefix, intersect_capabilities,
    is_video_paused_work_mode, supports_mirror_profile, supports_profile,
    validate_capabilities_for_start, validate_limits, write_u32, AudioSendStatus,
    ClipboardSendStatus, DecodedEndpointEvent, EndpointCore, HostBoundary, HostEvent,
    HostInputState, HostSessionConfig, HostVideoState, NegotiatedStream, OrderedHostInputItem,
    ReceivedAudioFrame, ReceivedTouchBarMessage, ReconfigurationPhase, ReconfigurationStatus,
    SessionCommandStatus, SessionFailure, SessionState, VideoSendStatus,
    K_COMMIT_ACK_FIRST_IDR_STAGE, K_HEARTBEAT_INTERVAL_NS,
    K_KEYBOARD_TRACKPAD_KEEPALIVE_INTERVAL_NS, K_MAX_QUEUED_AUDIO_FRAMES,
    K_MAX_QUEUED_INPUT_EVENTS, K_MAX_QUEUED_INPUT_SHARE_CONTROL_MESSAGES,
    K_MAX_QUEUED_READINESS_MESSAGES, K_MAX_QUEUED_TEXT_INPUT_MESSAGES, K_PEER_SILENCE_TIMEOUT_NS,
};
use crate::session_shared_methods::{
    dm_common_session_methods, dm_core_getters, dm_io_boundary_accessors,
};

struct PendingClockRequest {
    seq: u32,
    t0_ns: u64,
}

const K_MAX_QUEUED_TOUCH_BAR_MESSAGES: usize = 64;

const K_MAX_RECONFIGURATION_COMMIT_RETRIES: u32 = 12;

/// Host-side session driving handshake, liveness, reconfiguration, pause/resume,
/// recovery IDR, and extension control messages.
pub struct HostSession<I: ByteIo, C: MonotonicClock + Clone, B: HostBoundary> {
    io: I,
    clock: C,
    boundary: B,
    core: EndpointCore,
    config: HostSessionConfig,
    scheduler: HostSendScheduler<C>,

    host_capabilities: HostCapabilities,
    peer_supports_extended_prepare: bool,
    peer_supports_clipboard_sync: bool,
    peer_supports_readiness_feedback: bool,
    peer_supports_input_share: bool,
    work_mode: WorkMode,
    mirror_available: bool,
    input_share_available: bool,
    stream_quality: StreamQualityMessage,
    stream_quality_revision: u64,
    peer_capabilities: Option<CapabilitySet>,
    peer_platform: ClientPlatform,
    prepared_profile: Option<StreamProfile>,
    pending_profile: Option<StreamProfile>,
    pending_config_id: Option<u32>,
    pending_video_stream_id: Option<u32>,
    last_attempt_profile: Option<StreamProfile>,
    last_attempt_video_stream_id: u32,
    reconfiguration: Option<ReconfigurationStatus>,
    pending_committed_stream: Option<NegotiatedStream>,
    pending_clock_requests: Vec<PendingClockRequest>,
    clock_estimator: ClockSyncEstimator,
    next_clock_seq: u32,
    highest_config_id: u32,
    sent_initial_idr: bool,
    capture_encoding_intent: bool,
    input_injection_intent: bool,
    pause_acknowledged: bool,
    resuming: bool,
    reconfiguration_return_state: SessionState,
    video_state: HostVideoState,
    input_state: HostInputState,
    pause_deadline_ns: Option<u64>,
    extended_display_present: bool,
    screen_locked: bool,
    screen_recording_revoked: bool,
    accessibility_revoked: bool,
    display_error: bool,
    sleeping: bool,
    resume_required: bool,
    pause_after_reconfiguration: bool,
    reconfiguration_ack_retry_ns: Option<u64>,
    reconfiguration_ack_retries: u32,
    retired_config_ids: BTreeSet<u32>,
    retired_video_stream_ids: BTreeSet<u32>,
    next_input_rx_seq: u64,
    input_events: Vec<InputEvent>,
    input_event_seqs: Vec<u64>,
    input_events_dropped: u64,
    pen_input_events: Vec<PenInputEvent>,
    pen_input_events_dropped: u64,
    text_input_messages: Vec<TextInputMessage>,
    text_input_seqs: Vec<u64>,
    text_input_messages_dropped: u64,
    readiness_messages: Vec<SessionReadinessMessage>,
    input_share_control_messages: Vec<InputShareControlMessage>,
    tablet_target_info: Option<TabletTargetInfoMessage>,
    received_touch_bar_messages: Vec<ReceivedTouchBarMessage>,
    received_uplink_audio_frames: Vec<ReceivedAudioFrame>,
}

impl<I: ByteIo, C: MonotonicClock + Clone, B: HostBoundary> HostSession<I, C, B> {
    #[must_use]
    pub fn new(io: I, clock: C, config: HostSessionConfig, boundary: B) -> Self {
        let host_capabilities = config.host_capabilities;
        let highest_config_id = config.initial_config_id;
        let scheduler = HostSendScheduler::new(clock.clone(), config.scheduler);
        let core = EndpointCore::new(config.limits, 0);
        Self {
            io,
            clock,
            boundary,
            core,
            config,
            scheduler,
            host_capabilities,
            peer_supports_extended_prepare: false,
            peer_supports_clipboard_sync: false,
            peer_supports_readiness_feedback: false,
            peer_supports_input_share: false,
            work_mode: WorkMode::ExtendedDisplay,
            mirror_available: true,
            input_share_available: false,
            stream_quality: StreamQualityMessage::default(),
            stream_quality_revision: 0,
            peer_capabilities: None,
            peer_platform: ClientPlatform::Unknown,
            prepared_profile: None,
            pending_profile: None,
            pending_config_id: None,
            pending_video_stream_id: None,
            last_attempt_profile: None,
            last_attempt_video_stream_id: 0,
            reconfiguration: None,
            pending_committed_stream: None,
            pending_clock_requests: Vec::new(),
            clock_estimator: ClockSyncEstimator::new(),
            next_clock_seq: 1,
            highest_config_id,
            sent_initial_idr: false,
            capture_encoding_intent: false,
            input_injection_intent: false,
            pause_acknowledged: false,
            resuming: false,
            reconfiguration_return_state: SessionState::Streaming,
            video_state: HostVideoState::Inactive,
            input_state: HostInputState::Inactive,
            pause_deadline_ns: None,
            extended_display_present: true,
            screen_locked: false,
            screen_recording_revoked: false,
            accessibility_revoked: false,
            display_error: false,
            sleeping: false,
            resume_required: false,
            pause_after_reconfiguration: false,
            reconfiguration_ack_retry_ns: None,
            reconfiguration_ack_retries: 0,
            retired_config_ids: BTreeSet::new(),
            retired_video_stream_ids: BTreeSet::new(),
            next_input_rx_seq: 0,
            input_events: Vec::new(),
            input_event_seqs: Vec::new(),
            input_events_dropped: 0,
            pen_input_events: Vec::new(),
            pen_input_events_dropped: 0,
            text_input_messages: Vec::new(),
            text_input_seqs: Vec::new(),
            text_input_messages_dropped: 0,
            readiness_messages: Vec::new(),
            input_share_control_messages: Vec::new(),
            tablet_target_info: None,
            received_touch_bar_messages: Vec::new(),
            received_uplink_audio_frames: Vec::new(),
        }
    }

    pub fn start(&mut self) {
        if self.core.started() {
            return;
        }
        if !validate_limits(&self.config.limits)
            || self.config.video_stream_id == 0
            || self.config.initial_config_id == 0
            || self.config.protocol_revision == 0
            || !validate_capabilities_for_start(&self.config.capabilities)
        {
            self.fail_with(SessionFailure::InvalidConfiguration, false);
            return;
        }
        self.core.mark_started(
            SessionState::AwaitingClientHello,
            SessionFailure::HelloTimeout,
            self.clock.now_ns(),
        );
    }

    pub fn pump(&mut self) {
        if let Some(deadline) = self.pause_deadline_ns {
            if self.clock.now_ns() >= deadline {
                self.expire_pause_grace();
                return;
            }
        }
        self.retry_reconfiguration_commit_if_due();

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
                self.scheduler.pump_priority(&mut self.io);
            } else {
                self.core.clear_outbound();
                self.scheduler.begin_stopping();
            }
            return;
        }

        self.scheduler.pump_priority(&mut self.io);
        if matches!(
            self.core.state(),
            SessionState::Failed | SessionState::Stopping | SessionState::Stopped
        ) {
            self.core.clear_outbound();
            self.scheduler.begin_stopping();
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
                    DecodedEndpointEvent::Ignore | DecodedEndpointEvent::Recovery(_) => {}
                    DecodedEndpointEvent::StreamError => {
                        self.fail_with(SessionFailure::InvalidWireData, false);
                    }
                    DecodedEndpointEvent::Video { .. } => {
                        self.fail_with(SessionFailure::UnexpectedMessage, true);
                    }
                    DecodedEndpointEvent::Clock { header, payload } => {
                        self.process_clock(&header, &payload);
                    }
                    DecodedEndpointEvent::Input { header, payload } => {
                        self.process_input(&header, &payload);
                    }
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

        if matches!(
            self.core.state(),
            SessionState::Failed | SessionState::Stopping | SessionState::Stopped
        ) {
            self.core.clear_outbound();
            self.maybe_stop_scheduler();
            return;
        }

        if let Some(deadline) = self.core.deadline_ns() {
            if self.clock.now_ns() >= deadline {
                self.handle_stage_timeout();
                self.scheduler.pump_priority(&mut self.io);
                if matches!(
                    self.core.state(),
                    SessionState::Failed | SessionState::Stopping | SessionState::Stopped
                ) {
                    self.core.clear_outbound();
                    self.maybe_stop_scheduler();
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
            self.maybe_stop_scheduler();
            return;
        }

        let hb_interval = self.heartbeat_interval_ns();
        if let Some(hb) = self
            .core
            .maybe_build_heartbeat(self.clock.now_ns(), hb_interval)
        {
            self.scheduler.enqueue_priority(hb);
        }
        self.scheduler.pump_priority(&mut self.io);

        if self.core.is_terminal()
            || matches!(
                self.core.state(),
                SessionState::Stopping | SessionState::Stopped
            )
        {
            self.maybe_stop_scheduler();
        } else {
            self.scheduler.pump(&mut self.io);
            if self.scheduler.stopping() {
                self.fail_with(SessionFailure::IoError, false);
            }
        }
    }

    fn maybe_stop_scheduler(&mut self) {
        if !(self.core.state() == SessionState::Failed
            && matches!(
                self.core.failure(),
                Some(SessionFailure::PeerDisconnected | SessionFailure::PeerReconnect)
            ))
        {
            self.scheduler.begin_stopping();
        }
    }

    fn heartbeat_interval_ns(&self) -> u64 {
        if self.core.state() == SessionState::Streaming && is_video_paused_work_mode(self.work_mode)
        {
            K_KEYBOARD_TRACKPAD_KEEPALIVE_INTERVAL_NS
        } else {
            K_HEARTBEAT_INTERVAL_NS
        }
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
    pub const fn active_video_stream(&self) -> Option<&NegotiatedStream> {
        if self.pending_committed_stream.is_some() {
            self.pending_committed_stream.as_ref()
        } else {
            self.core.negotiated_stream()
        }
    }

    #[must_use]
    pub const fn peer_capabilities(&self) -> Option<&CapabilitySet> {
        self.peer_capabilities.as_ref()
    }

    #[must_use]
    pub const fn peer_platform(&self) -> ClientPlatform {
        self.peer_platform
    }

    #[must_use]
    pub const fn pending_idr_request(&self) -> Option<SchedulerIdrRequest> {
        self.scheduler.idr_request()
    }

    pub fn acknowledge_external_recovery_idr(&mut self, recovery_id: u32) -> bool {
        if self.core.is_terminal() || self.core.state() != SessionState::Streaming {
            return false;
        }
        self.scheduler.acknowledge_external_idr(recovery_id)
    }

    #[must_use]
    pub fn last_recovery_completion(&self) -> Option<SchedulerRecoveryCompletion> {
        self.scheduler.last_recovery_completion()
    }

    #[must_use]
    pub fn recovery_stats(&self) -> SchedulerRecoveryStats {
        self.scheduler.recovery_stats()
    }

    #[must_use]
    pub fn output_stats(&self) -> SchedulerOutputStats {
        self.scheduler.output_stats()
    }

    #[must_use]
    pub fn pending_recovery_count(&self) -> usize {
        self.scheduler.pending_recovery_count()
    }

    #[must_use]
    pub fn recovery_records(&self) -> Vec<SchedulerRecoveryRecord> {
        self.scheduler.recovery_records()
    }

    #[must_use]
    pub fn has_pending_output(&self) -> bool {
        !self.scheduler.idle()
    }

    #[must_use]
    pub fn pending_video_bytes(&self) -> usize {
        self.scheduler.pending_video_bytes()
    }

    #[must_use]
    pub const fn capture_encoding_intent(&self) -> bool {
        self.capture_encoding_intent
    }

    #[must_use]
    pub const fn input_injection_intent(&self) -> bool {
        self.input_injection_intent
    }

    #[must_use]
    pub const fn pause_acknowledged(&self) -> bool {
        self.pause_acknowledged
    }

    #[must_use]
    pub const fn extended_display_present(&self) -> bool {
        self.extended_display_present
    }

    pub fn set_mirror_available(&mut self, available: bool) {
        self.mirror_available = available;
    }

    #[must_use]
    pub const fn mirror_available(&self) -> bool {
        self.mirror_available
    }

    pub fn set_input_share_available(&mut self, available: bool) {
        self.input_share_available = available;
    }

    #[must_use]
    pub const fn input_share_available(&self) -> bool {
        self.input_share_available
    }

    #[must_use]
    pub const fn stream_quality_revision(&self) -> u64 {
        self.stream_quality_revision
    }

    pub fn set_host_capabilities(&mut self, capabilities: HostCapabilities) {
        self.host_capabilities = capabilities;
    }

    #[must_use]
    pub const fn video_state(&self) -> HostVideoState {
        self.video_state
    }

    #[must_use]
    pub const fn input_state(&self) -> HostInputState {
        self.input_state
    }

    #[must_use]
    pub const fn peer_supports_clipboard_sync(&self) -> bool {
        self.peer_supports_clipboard_sync
    }

    #[must_use]
    pub const fn clipboard_sync_negotiated(&self) -> bool {
        self.peer_supports_clipboard_sync
            && (self.host_capabilities.input_capabilities & K_INPUT_CAP_CLIPBOARD_SYNC) != 0
    }

    #[must_use]
    pub const fn peer_supports_readiness_feedback(&self) -> bool {
        self.peer_supports_readiness_feedback
    }

    #[must_use]
    pub const fn readiness_feedback_negotiated(&self) -> bool {
        self.peer_supports_readiness_feedback
            && (self.host_capabilities.input_capabilities & K_INPUT_CAP_READINESS_FEEDBACK) != 0
    }

    #[must_use]
    pub const fn peer_supports_input_share(&self) -> bool {
        self.peer_supports_input_share
    }

    #[must_use]
    pub const fn input_share_negotiated(&self) -> bool {
        self.peer_supports_input_share
            && (self.host_capabilities.input_capabilities & K_INPUT_CAP_INPUT_SHARE) != 0
    }

    #[must_use]
    pub const fn text_input_messages_dropped(&self) -> u64 {
        self.text_input_messages_dropped
    }

    // --- Commands ---

    pub fn set_work_mode(&mut self, mode: WorkMode) -> SessionCommandStatus {
        if self.core.is_terminal()
            || self.core.state() != SessionState::Streaming
            || self.core.negotiated_stream().is_none()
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
        if matches!(mode, WorkMode::MirrorDisplay | WorkMode::DrawingTablet)
            && !self.mirror_available
        {
            return SessionCommandStatus::DisplayUnavailable;
        }
        if mode == WorkMode::InputShare
            && !(self.input_share_available && self.input_share_negotiated())
        {
            return SessionCommandStatus::InvalidState;
        }
        if mode == self.work_mode {
            return SessionCommandStatus::Duplicate;
        }
        self.apply_work_mode_transition(mode);
        let config_id = self.core.negotiated_stream().unwrap().config_id;
        if let Ok(ack) = encode_set_work_mode(&SetWorkModeMessage {
            mode: self.work_mode,
            flags: K_WORK_MODE_FLAG_ACK,
        }) {
            self.queue_control(ControlOpcode::SetWorkMode, 0, config_id, ack, 0);
        }
        SessionCommandStatus::Ok
    }

    pub fn handle_host_event(&mut self, event: HostEvent) -> SessionCommandStatus {
        match event {
            HostEvent::ScreenLocked => {
                if self.screen_locked {
                    return SessionCommandStatus::Duplicate;
                }
                self.screen_locked = true;
                self.pause_deadline_ns = None;
                self.set_capture_intent(false);
                self.set_input_intent(false);
                self.begin_pause(false);
                self.refresh_states();
                SessionCommandStatus::Ok
            }
            HostEvent::ScreenUnlocked => {
                if !self.screen_locked {
                    return SessionCommandStatus::Duplicate;
                }
                self.screen_locked = false;
                self.resume_required = self.core.state() == SessionState::Paused;
                self.refresh_states();
                SessionCommandStatus::Ok
            }
            HostEvent::AccessibilityPermissionRevoked => {
                if self.accessibility_revoked {
                    return SessionCommandStatus::Duplicate;
                }
                self.accessibility_revoked = true;
                self.set_input_intent(false);
                self.refresh_states();
                SessionCommandStatus::Ok
            }
            HostEvent::ScreenRecordingPermissionRevoked => {
                if self.screen_recording_revoked {
                    return SessionCommandStatus::Duplicate;
                }
                self.screen_recording_revoked = true;
                self.set_capture_intent(false);
                self.refresh_states();
                SessionCommandStatus::Ok
            }
            HostEvent::DisplayError => {
                if self.display_error {
                    return SessionCommandStatus::Duplicate;
                }
                self.display_error = true;
                self.pause_deadline_ns = None;
                self.set_capture_intent(false);
                self.set_input_intent(false);
                self.destroy_extended_display();
                if matches!(
                    self.core.state(),
                    SessionState::Streaming | SessionState::Reconfiguring
                ) {
                    if self.core.state() == SessionState::Reconfiguring {
                        if self.can_defer_reconfiguration_pause() {
                            self.pause_after_reconfiguration = true;
                            self.scheduler.discard_unstarted_video_frames();
                            self.refresh_states();
                        } else {
                            self.abort_reconfiguration(SessionFailure::DisplayError, false);
                        }
                    }
                    if self.core.state() == SessionState::Streaming
                        && self.core.negotiated_stream().is_some()
                    {
                        self.begin_pause(false);
                    }
                }
                self.refresh_states();
                SessionCommandStatus::Ok
            }
            HostEvent::WillSleep => {
                if self.sleeping {
                    return SessionCommandStatus::Duplicate;
                }
                self.sleeping = true;
                self.pause_deadline_ns = None;
                self.set_capture_intent(false);
                self.set_input_intent(false);
                self.refresh_states();
                self.request_stop();
                self.complete_stop();
                self.core.record_failure(SessionFailure::SystemSleep);
                SessionCommandStatus::Ok
            }
        }
    }

    pub fn request_disconnect(&mut self) {
        if self.core.is_terminal() || self.core.state() == SessionState::Stopping {
            return;
        }
        self.received_uplink_audio_frames.clear();
        self.core.clear_v120_control_state();
        self.scheduler.discard_pending_video_frames();
        self.scheduler.discard_pending_audio_packets();
        self.scheduler.discard_pending_low_priority_packets();
        self.fail_with(SessionFailure::PeerDisconnected, true);
    }

    pub fn request_stop(&mut self) {
        if self.core.is_terminal() || self.core.state() == SessionState::Stopping {
            return;
        }
        self.core
            .transition(SessionState::Stopping, None, self.clock.now_ns());
        self.core.end_liveness();
        self.pause_deadline_ns = None;
        self.clear_reconfiguration_commit_retry();
        self.set_capture_intent(false);
        self.set_input_intent(false);
        self.scheduler.begin_stopping();
        self.io.cancel();
        self.refresh_states();
    }

    pub fn complete_stop(&mut self) {
        if self.core.state() != SessionState::Stopping {
            return;
        }
        self.boundary.drain_callbacks();
        if let Some(cfg_id) = self.pending_config_id.take() {
            self.reconfiguration = Some(ReconfigurationStatus {
                config_id: cfg_id,
                phase: ReconfigurationPhase::Failed,
                failure: Some(SessionFailure::UnexpectedMessage),
                resuming: self.resuming,
            });
            self.pending_video_stream_id = None;
            self.pending_profile = None;
            self.resuming = false;
        }
        self.clear_reconfiguration_commit_retry();
        self.destroy_extended_display();
        self.received_uplink_audio_frames.clear();
        self.core.clear_clipboard_state();
        self.core.clear_v120_control_state();
        self.core
            .transition(SessionState::Stopped, None, self.clock.now_ns());
        self.refresh_states();
    }

    pub fn pause(&mut self) -> SessionCommandStatus {
        if self.core.state() != SessionState::Streaming || self.core.negotiated_stream().is_none() {
            return if self.core.state() == SessionState::Paused {
                SessionCommandStatus::Duplicate
            } else {
                SessionCommandStatus::InvalidState
            };
        }
        self.begin_pause(true);
        SessionCommandStatus::Ok
    }

    pub fn resume(
        &mut self,
        profile: StreamProfile,
        config_id: u32,
        video_stream_id: u32,
    ) -> SessionCommandStatus {
        if self
            .reconfiguration
            .is_some_and(|r| r.config_id == config_id)
        {
            if self.last_attempt_profile.as_ref() == Some(&profile)
                && self.last_attempt_video_stream_id == video_stream_id
            {
                return SessionCommandStatus::Duplicate;
            }
            return SessionCommandStatus::InvalidArgument;
        }
        let Some(active) = self.core.negotiated_stream().cloned() else {
            return SessionCommandStatus::InvalidState;
        };
        if self.core.state() != SessionState::Paused {
            return SessionCommandStatus::InvalidState;
        }
        if self.display_error
            || self.screen_locked
            || matches!(
                self.video_state,
                HostVideoState::RecordingPermissionRevoked | HostVideoState::Sleeping
            )
        {
            return SessionCommandStatus::DisplayUnavailable;
        }
        if config_id == 0
            || video_stream_id == 0
            || config_id <= self.highest_config_id
            || video_stream_id == active.video_stream_id
            || !self.host_allows_profile(&profile)
        {
            return SessionCommandStatus::InvalidArgument;
        }

        self.pending_profile = Some(profile);
        self.pending_config_id = Some(config_id);
        self.pending_video_stream_id = Some(video_stream_id);
        self.scheduler.clear_started_video_streams();
        self.clear_reconfiguration_commit_retry();
        self.last_attempt_profile = Some(profile);
        self.last_attempt_video_stream_id = video_stream_id;
        self.resuming = true;
        self.pause_after_reconfiguration = false;
        self.reconfiguration_return_state = SessionState::Paused;
        self.pause_acknowledged = false;
        self.highest_config_id = config_id;
        self.reconfiguration = Some(ReconfigurationStatus {
            config_id,
            phase: ReconfigurationPhase::AwaitingReady,
            failure: None,
            resuming: true,
        });
        self.core.transition(
            SessionState::Reconfiguring,
            Some(SessionFailure::ReadyTimeout),
            self.clock.now_ns(),
        );
        self.queue_control(ControlOpcode::Resume, 0, config_id, Vec::new(), 0);
        let Ok(body) = encode_stream_profile(&profile) else {
            self.fail_with(SessionFailure::InvalidConfiguration, true);
            return SessionCommandStatus::InvalidArgument;
        };
        self.queue_control(
            ControlOpcode::StreamPrepare,
            self.config.protocol_revision,
            config_id,
            body,
            0,
        );
        SessionCommandStatus::Ok
    }

    pub fn reconfigure(
        &mut self,
        profile: StreamProfile,
        config_id: u32,
        video_stream_id: u32,
    ) -> SessionCommandStatus {
        if self
            .reconfiguration
            .is_some_and(|r| r.config_id == config_id)
        {
            if self.last_attempt_profile.as_ref() == Some(&profile)
                && self.last_attempt_video_stream_id == video_stream_id
            {
                return SessionCommandStatus::Duplicate;
            }
            return SessionCommandStatus::InvalidArgument;
        }
        if self.core.state() == SessionState::Reconfiguring {
            if self.pending_config_id == Some(config_id)
                && self.pending_video_stream_id == Some(video_stream_id)
                && self.pending_profile.as_ref() == Some(&profile)
            {
                return SessionCommandStatus::Duplicate;
            }
            return SessionCommandStatus::InvalidState;
        }
        let Some(active) = self.core.negotiated_stream().cloned() else {
            return SessionCommandStatus::InvalidState;
        };
        if self.core.state() != SessionState::Streaming {
            return SessionCommandStatus::InvalidState;
        }
        if config_id == active.config_id
            && video_stream_id == active.video_stream_id
            && profile == active.profile
        {
            return SessionCommandStatus::Duplicate;
        }
        if config_id == 0
            || video_stream_id == 0
            || config_id <= self.highest_config_id
            || video_stream_id == active.video_stream_id
            || !self.host_allows_profile(&profile)
        {
            return SessionCommandStatus::InvalidArgument;
        }

        self.pending_profile = Some(profile);
        self.pending_config_id = Some(config_id);
        self.pending_video_stream_id = Some(video_stream_id);
        self.scheduler.clear_started_video_streams();
        self.clear_reconfiguration_commit_retry();
        self.last_attempt_profile = Some(profile);
        self.last_attempt_video_stream_id = video_stream_id;
        self.resuming = false;
        self.pause_after_reconfiguration = false;
        self.reconfiguration_return_state = SessionState::Streaming;
        self.highest_config_id = config_id;
        self.reconfiguration = Some(ReconfigurationStatus {
            config_id,
            phase: ReconfigurationPhase::AwaitingReady,
            failure: None,
            resuming: false,
        });
        self.core.transition(
            SessionState::Reconfiguring,
            Some(SessionFailure::ReadyTimeout),
            self.clock.now_ns(),
        );
        let Ok(body) = encode_stream_profile(&profile) else {
            self.abort_reconfiguration(SessionFailure::InvalidConfiguration, false);
            return SessionCommandStatus::InvalidArgument;
        };
        self.queue_control(
            ControlOpcode::StreamPrepare,
            self.config.protocol_revision,
            config_id,
            body,
            0,
        );
        SessionCommandStatus::Ok
    }

    pub fn cancel_pending_reconfiguration(&mut self) -> bool {
        if self.core.state() != SessionState::Reconfiguring
            || self
                .reconfiguration
                .is_none_or(|r| r.phase != ReconfigurationPhase::AwaitingFirstIdr)
            || self.pending_config_id.is_none()
        {
            return false;
        }
        self.abort_reconfiguration(SessionFailure::PrepareFailed, true);
        self.core.state() == SessionState::Streaming
    }

    pub fn request_clock_sync(&mut self) -> SessionCommandStatus {
        if self.core.session_nonce() == 0
            || self.core.is_terminal()
            || matches!(
                self.core.state(),
                SessionState::Stopping | SessionState::Idle | SessionState::AwaitingClientHello
            )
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
            self.scheduler.enqueue_priority(pkt);
        }
        SessionCommandStatus::Ok
    }

    pub fn send_video_frame(
        &mut self,
        payload: &[u8],
        timestamp_us: u64,
        keyframe: bool,
    ) -> VideoSendStatus {
        if self.core.is_terminal() {
            return VideoSendStatus::SessionFailed;
        }
        if self.core.state() == SessionState::Stopping {
            return VideoSendStatus::Stopping;
        }
        if matches!(
            self.video_state,
            HostVideoState::RecordingPermissionRevoked
                | HostVideoState::DisplayError
                | HostVideoState::Sleeping
        ) {
            return VideoSendStatus::VideoUnavailable;
        }
        if self.core.state() == SessionState::Paused || is_video_paused_work_mode(self.work_mode) {
            return VideoSendStatus::Paused;
        }
        if self.pause_after_reconfiguration {
            return VideoSendStatus::Paused;
        }
        if self.core.state() == SessionState::Reconfiguring
            && self.resuming
            && self.pending_committed_stream.is_none()
        {
            return VideoSendStatus::Paused;
        }
        if !matches!(
            self.core.state(),
            SessionState::Streaming | SessionState::Reconfiguring
        ) || self.core.negotiated_stream().is_none()
        {
            return VideoSendStatus::NotStreaming;
        }
        if payload.is_empty() {
            return VideoSendStatus::EmptyPayload;
        }
        if !self.sent_initial_idr && !keyframe {
            return VideoSendStatus::IdrRequired;
        }

        let stream_id = self
            .pending_committed_stream
            .as_ref()
            .or_else(|| self.core.negotiated_stream())
            .unwrap()
            .video_stream_id;
        let frame = VideoFrameToSend {
            session_nonce: self.core.session_nonce(),
            video_stream_id: stream_id,
            seq: self.core.next_video_seq(),
            timestamp_us,
            flags: if keyframe { K_FLAG_KEY_FRAME } else { 0 },
            recovery_id: None,
            payload: payload.to_vec(),
        };
        match self
            .scheduler
            .enqueue_raw_video_frame(frame, self.config.limits.video_fragment_payload)
        {
            SchedulerQueueStatus::Queued => {
                if keyframe {
                    self.sent_initial_idr = true;
                }
                VideoSendStatus::Sent
            }
            SchedulerQueueStatus::IdrRequired => VideoSendStatus::IdrRequired,
            SchedulerQueueStatus::InvalidArgument => VideoSendStatus::InvalidArgument,
            SchedulerQueueStatus::Stopped => {
                if self.core.state() == SessionState::Stopping {
                    VideoSendStatus::Stopping
                } else {
                    VideoSendStatus::SessionFailed
                }
            }
        }
    }

    pub fn send_audio_frame(&mut self, frame: &AudioFrame, timestamp_us: u64) -> AudioSendStatus {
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
        if (frame.flags & K_AUDIO_FLAG_UPLINK_MIC) != 0 {
            return AudioSendStatus::InvalidArgument;
        }
        let Ok(payload) = encode_audio_payload(frame) else {
            return AudioSendStatus::InvalidArgument;
        };
        let packet = Packet {
            header: Header {
                msg_type: MessageType::Audio as u8,
                session_nonce: self.core.session_nonce(),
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
        self.scheduler.enqueue_audio_packet(encoded);
        AudioSendStatus::Sent
    }

    pub fn take_uplink_audio_frames(&mut self) -> Vec<ReceivedAudioFrame> {
        std::mem::take(&mut self.received_uplink_audio_frames)
    }

    pub fn take_input_events(&mut self) -> Vec<InputEvent> {
        self.input_event_seqs.clear();
        std::mem::take(&mut self.input_events)
    }

    pub fn take_pen_input_events(&mut self) -> Vec<PenInputEvent> {
        std::mem::take(&mut self.pen_input_events)
    }

    pub fn take_text_input_messages(&mut self) -> Vec<TextInputMessage> {
        self.text_input_seqs.clear();
        std::mem::take(&mut self.text_input_messages)
    }

    pub fn take_ordered_input_and_text(&mut self) -> Vec<OrderedHostInputItem> {
        let mut out = Vec::with_capacity(self.input_events.len() + self.text_input_messages.len());
        let inputs = std::mem::take(&mut self.input_events);
        let in_seqs = std::mem::take(&mut self.input_event_seqs);
        let texts = std::mem::take(&mut self.text_input_messages);
        let tx_seqs = std::mem::take(&mut self.text_input_seqs);

        let mut in_iter = inputs.into_iter().enumerate().peekable();
        let mut tx_iter = texts.into_iter().enumerate().peekable();
        loop {
            match (in_iter.peek(), tx_iter.peek()) {
                (Some((ii, _)), Some((ti, _))) => {
                    let iseq = in_seqs.get(*ii).copied().unwrap_or(0);
                    let tseq = tx_seqs.get(*ti).copied().unwrap_or(0);
                    if iseq <= tseq {
                        let (_, input) = in_iter.next().unwrap();
                        out.push(OrderedHostInputItem {
                            seq: iseq,
                            is_text: false,
                            input,
                            text: TextInputMessage::default(),
                        });
                    } else {
                        let (_, text) = tx_iter.next().unwrap();
                        out.push(OrderedHostInputItem {
                            seq: tseq,
                            is_text: true,
                            input: InputEvent::default(),
                            text,
                        });
                    }
                }
                (Some((ii, _)), None) => {
                    let iseq = in_seqs.get(*ii).copied().unwrap_or(0);
                    let (_, input) = in_iter.next().unwrap();
                    out.push(OrderedHostInputItem {
                        seq: iseq,
                        is_text: false,
                        input,
                        text: TextInputMessage::default(),
                    });
                }
                (None, Some((ti, _))) => {
                    let tseq = tx_seqs.get(*ti).copied().unwrap_or(0);
                    let (_, text) = tx_iter.next().unwrap();
                    out.push(OrderedHostInputItem {
                        seq: tseq,
                        is_text: true,
                        input: InputEvent::default(),
                        text,
                    });
                }
                (None, None) => break,
            }
        }
        out
    }

    pub fn send_tablet_target_info(
        &mut self,
        info: &TabletTargetInfoMessage,
    ) -> SessionCommandStatus {
        let Some(config_id) = self.core.negotiated_stream().map(|s| s.config_id) else {
            return SessionCommandStatus::InvalidState;
        };
        if self.core.is_terminal() || self.core.state() != SessionState::Streaming {
            return SessionCommandStatus::InvalidState;
        }
        let Ok(body) = encode_tablet_target_info(info) else {
            return SessionCommandStatus::InvalidArgument;
        };
        self.tablet_target_info = Some(*info);
        self.queue_control(ControlOpcode::TabletTargetInfo, 0, config_id, body, 0);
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
                    self.scheduler.enqueue_low_priority(pkt);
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
                self.scheduler.enqueue_priority(pkt);
                SessionCommandStatus::Ok
            }
            Err(status) => status,
        }
    }

    pub fn send_mic_control(&mut self, message: &MicControlMessage) -> SessionCommandStatus {
        let config_id = self.core.negotiated_stream().map_or(0, |s| s.config_id);
        match self.core.build_mic_control_packet(message, config_id) {
            Ok(pkt) => {
                self.scheduler.enqueue_priority(pkt);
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
                self.scheduler.enqueue_priority(pkt);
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
                self.scheduler.enqueue_priority(pkt);
                SessionCommandStatus::Ok
            }
            Err(status) => status,
        }
    }

    // --- Internal protocol handlers ---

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
                self.scheduler.enqueue_priority(pkt);
            }
            self.scheduler.pump_priority(&mut self.io);
            for _ in 0..3 {
                if self.scheduler.idle() {
                    break;
                }
                self.scheduler.pump_priority(&mut self.io);
            }
        }
        self.core.end_liveness();
        self.pause_deadline_ns = None;
        self.clear_reconfiguration_commit_retry();
        self.set_capture_intent(false);
        self.set_input_intent(false);
        self.received_uplink_audio_frames.clear();
        if failure != SessionFailure::PeerDisconnected {
            self.scheduler.begin_stopping();
        }
        if !(send_wire_error && failure == SessionFailure::PeerDisconnected) {
            self.io.cancel();
        }
        self.boundary.drain_callbacks();
        self.destroy_extended_display();
        self.received_uplink_audio_frames.clear();
        self.core.clear_clipboard_state();
        self.core.clear_v120_control_state();
        self.refresh_states();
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
            self.scheduler.enqueue_priority(pkt);
        } else {
            self.fail_with(SessionFailure::InvalidConfiguration, false);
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
                } else if self.core.state() == SessionState::Reconfiguring {
                    self.abort_reconfiguration(failure, false);
                } else if self.reconfiguration.is_some_and(|r| {
                    r.phase == ReconfigurationPhase::Failed && message.config_id == r.config_id
                }) {
                } else {
                    self.fail_with(failure, false);
                }
                return;
            }
            ControlOpcode::Heartbeat => return,
            ControlOpcode::PauseAck => {
                if self.core.state() == SessionState::Paused
                    && self
                        .core
                        .negotiated_stream()
                        .is_some_and(|s| message.config_id == s.config_id)
                {
                    self.pause_acknowledged = true;
                } else {
                    self.fail_with(SessionFailure::UnexpectedMessage, true);
                }
                return;
            }
            ControlOpcode::SetWorkMode => {
                self.handle_set_work_mode(header, message);
                return;
            }
            ControlOpcode::SetStreamQuality => {
                self.handle_set_stream_quality(header, message);
                return;
            }
            op if is_touch_bar_opcode(op) => {
                if self.core.state() == SessionState::Streaming {
                    if self.received_touch_bar_messages.len() >= K_MAX_QUEUED_TOUCH_BAR_MESSAGES {
                        self.received_touch_bar_messages.remove(0);
                    }
                    self.received_touch_bar_messages
                        .push(ReceivedTouchBarMessage {
                            opcode: message.opcode,
                            body: message.body.clone(),
                        });
                }
                return;
            }
            ControlOpcode::ClipboardSync => {
                let config_id = self.core.negotiated_stream().map_or(0, |s| s.config_id);
                let negotiated = self.clipboard_sync_negotiated();
                if let Some(ack) = self
                    .core
                    .handle_clipboard_sync_inner(message, negotiated, config_id)
                {
                    self.scheduler.enqueue_low_priority(ack);
                }
                return;
            }
            ControlOpcode::MicControl => {
                self.core.handle_mic_control_inner(header, message);
                return;
            }
            ControlOpcode::SetColorProfile => {
                self.core.handle_set_color_profile_inner(header, message);
                return;
            }
            ControlOpcode::LanVideoConfig => {
                self.core.handle_lan_video_config_inner(header, message);
                return;
            }
            ControlOpcode::LanTransportFeedback => {
                self.core
                    .handle_lan_transport_feedback_inner(header, message);
                return;
            }
            ControlOpcode::TextInput => {
                self.handle_text_input(message);
                return;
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
                return;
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
                return;
            }
            ControlOpcode::RequestIdr => {
                let Ok(recovery_id) = decode_recovery_id(&message.body) else {
                    self.fail_with(SessionFailure::UnexpectedMessage, true);
                    return;
                };
                if header.video_stream_id == 0 {
                    self.fail_with(SessionFailure::UnexpectedMessage, true);
                    return;
                }
                let matches_current = self
                    .core
                    .negotiated_stream()
                    .is_some_and(|s| header.video_stream_id == s.video_stream_id);
                let matches_retired = self
                    .retired_video_stream_ids
                    .contains(&header.video_stream_id);
                let matches_pending = self.pending_video_stream_id == Some(header.video_stream_id);
                if matches!(
                    self.core.state(),
                    SessionState::Reconfiguring | SessionState::Paused
                ) {
                    if matches_current || matches_retired || matches_pending {
                        return;
                    }
                    self.fail_with(SessionFailure::UnexpectedMessage, true);
                    return;
                }
                if self.core.state() == SessionState::Streaming && matches_retired {
                    return;
                }
                if self.core.state() != SessionState::Streaming || !matches_current {
                    self.fail_with(SessionFailure::UnexpectedMessage, true);
                    return;
                }
                self.scheduler.request_idr_from_peer(recovery_id);
                return;
            }
            _ => {}
        }

        if message.opcode == ControlOpcode::StreamCommitted {
            if let Some(stream) = self.core.negotiated_stream() {
                if message.config_id == stream.config_id
                    && header.video_stream_id == stream.video_stream_id
                    && decode_stream_id_prefix(&message.body) == Some(stream.video_stream_id)
                {
                    return;
                }
            }
        }
        if self.reconfiguration.is_some_and(|r| {
            r.phase == ReconfigurationPhase::Failed && message.config_id == r.config_id
        }) && matches!(
            message.opcode,
            ControlOpcode::StreamReady | ControlOpcode::StreamCommitted
        ) {
            return;
        }
        if self.reconfiguration.is_some_and(|r| {
            r.phase == ReconfigurationPhase::Completed && message.config_id == r.config_id
        }) && message.opcode == ControlOpcode::StreamReady
        {
            return;
        }
        if message.opcode == ControlOpcode::StreamReady
            && self.core.state() == SessionState::AwaitingCommitted
        {
            let ok = header.video_stream_id == 0
                && message.config_id == self.config.initial_config_id
                && self.prepared_profile.is_some()
                && decode_stream_profile(&message.body).ok().as_ref()
                    == self.prepared_profile.as_ref();
            if !ok {
                self.fail_with(SessionFailure::UnexpectedMessage, true);
            }
            return;
        }
        if self.core.state() == SessionState::Reconfiguring {
            match message.opcode {
                ControlOpcode::StreamReady => self.handle_reconfiguration_ready(header, message),
                ControlOpcode::StreamCommitted => {
                    self.handle_reconfiguration_committed(header, message)
                }
                _ => self.fail_with(SessionFailure::UnexpectedMessage, true),
            }
            return;
        }
        match self.core.state() {
            SessionState::AwaitingClientHello => self.handle_client_hello(header, message),
            SessionState::AwaitingReady => self.handle_stream_ready(header, message),
            SessionState::AwaitingCommitted => self.handle_stream_committed(header, message),
            _ => self.fail_with(SessionFailure::UnexpectedMessage, true),
        }
    }

    fn process_input(&mut self, header: &Header, payload: &[u8]) {
        if self.core.state() != SessionState::Streaming || !self.input_injection_intent {
            return;
        }
        if !self
            .core
            .negotiated_stream()
            .is_some_and(|s| header.video_stream_id == s.video_stream_id)
        {
            return;
        }
        if is_pen_input_payload(payload) {
            let Ok(mut event) = decode_pen_input_payload(payload) else {
                return;
            };
            event.timestamp_us = header.timestamp_us;
            self.pen_input_events.push(event);
            if self.pen_input_events.len() > K_MAX_QUEUED_INPUT_EVENTS {
                self.pen_input_events.remove(0);
                self.pen_input_events_dropped += 1;
            }
            return;
        }
        let Ok(mut event) = decode_input_payload(payload) else {
            return;
        };
        event.timestamp_us = header.timestamp_us;
        self.next_input_rx_seq += 1;
        self.input_events.push(event);
        self.input_event_seqs.push(self.next_input_rx_seq);
        if self.input_events.len() > K_MAX_QUEUED_INPUT_EVENTS {
            self.input_events.remove(0);
            self.input_event_seqs.remove(0);
            self.input_events_dropped += 1;
        }
    }

    fn handle_text_input(&mut self, message: &ControlMessage) {
        if self.core.state() != SessionState::Streaming
            || !self.input_injection_intent
            || (self.host_capabilities.input_capabilities & K_INPUT_CAP_TEXT_INPUT) == 0
        {
            return;
        }
        let Ok(decoded) = decode_text_input(&message.body) else {
            return;
        };
        if self.text_input_messages.len() >= K_MAX_QUEUED_TEXT_INPUT_MESSAGES {
            self.text_input_messages.remove(0);
            self.text_input_seqs.remove(0);
            self.text_input_messages_dropped += 1;
        }
        self.next_input_rx_seq += 1;
        self.text_input_messages.push(decoded);
        self.text_input_seqs.push(self.next_input_rx_seq);
    }

    fn process_audio(&mut self, header: &Header, payload: &[u8]) {
        if !matches!(
            self.core.state(),
            SessionState::Streaming | SessionState::Reconfiguring
        ) {
            return;
        }
        if self.core.session_nonce() == 0 || header.session_nonce != self.core.session_nonce() {
            return;
        }
        let Ok(decoded) = decode_audio_payload(payload) else {
            return;
        };
        if (decoded.flags & K_AUDIO_FLAG_UPLINK_MIC) == 0 {
            return;
        }
        if self.received_uplink_audio_frames.len() >= K_MAX_QUEUED_AUDIO_FRAMES {
            self.received_uplink_audio_frames.remove(0);
        }
        self.received_uplink_audio_frames.push(ReceivedAudioFrame {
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
                self.scheduler.enqueue_priority(pkt);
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

    fn handle_client_hello(&mut self, header: &Header, message: &ControlMessage) {
        if message.opcode != ControlOpcode::ClientHello || header.video_stream_id != 0 {
            self.fail_with(SessionFailure::UnexpectedMessage, true);
            return;
        }
        if message.proto_rev != self.config.protocol_revision {
            self.core.set_session_nonce(header.session_nonce, 0);
            self.fail_with(SessionFailure::UnsupportedProtocolRevision, true);
            return;
        }
        let Ok(device_capabilities) = decode_capabilities(&message.body) else {
            self.core.set_session_nonce(header.session_nonce, 0);
            self.fail_with(SessionFailure::MalformedControlMessage, true);
            return;
        };
        self.peer_platform = decode_client_platform(message.config_id);
        self.peer_supports_extended_prepare = client_supports_extended_prepare(message.config_id);
        self.peer_supports_clipboard_sync = client_supports_clipboard_sync(message.config_id);
        self.peer_supports_readiness_feedback =
            client_supports_readiness_feedback(message.config_id);
        self.peer_supports_input_share = client_supports_input_share(message.config_id);
        let selected = intersect_capabilities(
            &self.config.capabilities,
            &device_capabilities,
            self.config.accept_device_resolution,
        );
        self.peer_capabilities = Some(device_capabilities);
        self.core.set_session_nonce(header.session_nonce, 0);
        let Some(selected) = selected else {
            self.fail_with(SessionFailure::NoCommonCapabilities, true);
            return;
        };

        self.prepared_profile = Some(selected);
        let attach_caps = self.peer_supports_extended_prepare
            && (self.host_capabilities.host_os != HostOs::Unknown
                || self.host_capabilities.trackpad_backend != TrackpadBackend::Unknown
                || self.host_capabilities.input_capabilities != 0);
        let Ok(body) = encode_stream_prepare_body(
            &selected,
            if attach_caps {
                Some(&self.host_capabilities)
            } else {
                None
            },
        ) else {
            self.fail_with(SessionFailure::InvalidConfiguration, true);
            return;
        };
        self.core.transition(
            SessionState::AwaitingReady,
            Some(SessionFailure::ReadyTimeout),
            self.clock.now_ns(),
        );
        self.queue_control(
            ControlOpcode::StreamPrepare,
            self.config.protocol_revision,
            self.config.initial_config_id,
            body,
            0,
        );
    }

    fn handle_stream_ready(&mut self, header: &Header, message: &ControlMessage) {
        if message.opcode != ControlOpcode::StreamReady
            || header.video_stream_id != 0
            || message.config_id != self.config.initial_config_id
        {
            self.fail_with(SessionFailure::UnexpectedMessage, true);
            return;
        }
        let Ok(ready_profile) = decode_stream_profile(&message.body) else {
            self.fail_with(SessionFailure::MalformedControlMessage, true);
            return;
        };
        if self.prepared_profile.as_ref() != Some(&ready_profile) {
            self.fail_with(SessionFailure::MalformedControlMessage, true);
            return;
        }
        self.core.transition(
            SessionState::AwaitingCommitted,
            Some(SessionFailure::CommittedTimeout),
            self.clock.now_ns(),
        );
        self.queue_control(
            ControlOpcode::StreamCommit,
            0,
            self.config.initial_config_id,
            write_u32(self.config.video_stream_id),
            self.config.video_stream_id,
        );
    }

    fn handle_stream_committed(&mut self, header: &Header, message: &ControlMessage) {
        let stream_id = decode_stream_id_body(&message.body);
        if message.opcode != ControlOpcode::StreamCommitted
            || message.config_id != self.config.initial_config_id
            || header.video_stream_id != self.config.video_stream_id
            || stream_id != Some(self.config.video_stream_id)
            || self.prepared_profile.is_none()
        {
            self.fail_with(SessionFailure::UnexpectedMessage, true);
            return;
        }
        let profile = self.prepared_profile.unwrap();
        self.core.set_negotiated_stream(NegotiatedStream {
            profile,
            config_id: self.config.initial_config_id,
            video_stream_id: self.config.video_stream_id,
        });
        self.core.update_decoder_stream(self.config.video_stream_id);
        let now = self.clock.now_ns();
        self.core.transition(SessionState::Streaming, None, now);
        self.core.begin_liveness(now);
        self.pause_deadline_ns = None;
        self.resume_required = false;
        if self.screen_locked {
            self.begin_pause(false);
        } else {
            self.set_capture_intent(
                !self.screen_recording_revoked
                    && !self.display_error
                    && !is_video_paused_work_mode(self.work_mode),
            );
            self.set_input_intent(!self.accessibility_revoked && !self.display_error);
            self.refresh_states();
        }
    }

    fn apply_work_mode_transition(&mut self, next_mode: WorkMode) {
        let prev_mode = self.work_mode;
        self.work_mode = next_mode;
        if is_video_paused_work_mode(next_mode) {
            self.set_capture_intent(false);
            self.scheduler.discard_unstarted_video_frames();
        } else if next_mode != prev_mode {
            self.sent_initial_idr = false;
            self.scheduler.discard_unstarted_video_frames();
            self.scheduler.request_idr_local_mode_recovery();
            self.set_capture_intent(!self.screen_recording_revoked && !self.display_error);
        }
    }

    fn handle_set_work_mode(&mut self, header: &Header, message: &ControlMessage) {
        if header.video_stream_id != 0 {
            self.fail_with(SessionFailure::UnexpectedMessage, true);
            return;
        }
        let Ok(decoded) = decode_set_work_mode(&message.body) else {
            if message.body.len() == 2 && self.core.state() == SessionState::Streaming {
                if let Some(config_id) = self.core.negotiated_stream().map(|s| s.config_id) {
                    if let Ok(rejected) = encode_set_work_mode(&SetWorkModeMessage {
                        mode: self.work_mode,
                        flags: K_WORK_MODE_FLAG_ACK | K_WORK_MODE_FLAG_REJECTED,
                    }) {
                        self.queue_control(ControlOpcode::SetWorkMode, 0, config_id, rejected, 0);
                    }
                    return;
                }
            }
            self.fail_with(SessionFailure::MalformedControlMessage, true);
            return;
        };
        if self.core.state() != SessionState::Streaming || self.core.negotiated_stream().is_none() {
            if matches!(
                self.core.state(),
                SessionState::Paused | SessionState::Reconfiguring
            ) {
                return;
            }
            self.fail_with(SessionFailure::UnexpectedMessage, true);
            return;
        }
        let config_id = self.core.negotiated_stream().unwrap().config_id;
        let next_mode = decoded.mode;
        let needs_physical_display =
            matches!(next_mode, WorkMode::MirrorDisplay | WorkMode::DrawingTablet);
        let needs_input_share = next_mode == WorkMode::InputShare;
        if (needs_physical_display && !self.mirror_available)
            || (needs_input_share && !(self.input_share_available && self.input_share_negotiated()))
        {
            if let Ok(rejected) = encode_set_work_mode(&SetWorkModeMessage {
                mode: self.work_mode,
                flags: K_WORK_MODE_FLAG_ACK | K_WORK_MODE_FLAG_REJECTED,
            }) {
                self.queue_control(ControlOpcode::SetWorkMode, 0, config_id, rejected, 0);
            }
            return;
        }
        self.apply_work_mode_transition(next_mode);
        if let Ok(ack) = encode_set_work_mode(&SetWorkModeMessage {
            mode: self.work_mode,
            flags: K_WORK_MODE_FLAG_ACK,
        }) {
            self.queue_control(ControlOpcode::SetWorkMode, 0, config_id, ack, 0);
        }
    }

    fn handle_set_stream_quality(&mut self, header: &Header, message: &ControlMessage) {
        if header.video_stream_id != 0 || self.core.state() != SessionState::Streaming {
            return;
        }
        let Some(config_id) = self.core.negotiated_stream().map(|s| s.config_id) else {
            return;
        };
        let Ok(mut next) = decode_stream_quality(&message.body) else {
            return;
        };
        next.flags = 0;
        if next != self.stream_quality {
            self.stream_quality = next;
            self.stream_quality_revision += 1;
        }
        let mut ack = self.stream_quality;
        ack.flags = K_STREAM_QUALITY_FLAG_ACK;
        if let Ok(encoded) = encode_stream_quality(&ack) {
            self.queue_control(ControlOpcode::SetStreamQuality, 0, config_id, encoded, 0);
        }
    }

    fn handle_reconfiguration_ready(&mut self, header: &Header, message: &ControlMessage) {
        if message.opcode == ControlOpcode::StreamReady
            && self.reconfiguration.is_some_and(|r| {
                r.config_id == message.config_id
                    && matches!(
                        r.phase,
                        ReconfigurationPhase::AwaitingFirstIdr | ReconfigurationPhase::Completed
                    )
            })
        {
            return;
        }
        if message.opcode != ControlOpcode::StreamReady
            || header.video_stream_id != 0
            || self.pending_config_id != Some(message.config_id)
            || self.pending_profile.is_none()
        {
            if self.retired_config_ids.contains(&message.config_id) {
                return;
            }
            self.fail_with(SessionFailure::UnexpectedMessage, true);
            return;
        }
        let Ok(ready_profile) = decode_stream_profile(&message.body) else {
            self.fail_with(SessionFailure::MalformedControlMessage, true);
            return;
        };
        if self.pending_profile.as_ref() != Some(&ready_profile) {
            self.fail_with(SessionFailure::MalformedControlMessage, true);
            return;
        }
        self.core.transition(
            SessionState::Reconfiguring,
            Some(SessionFailure::CommittedTimeout),
            self.clock.now_ns(),
        );
        if let Some(ref mut r) = self.reconfiguration {
            r.phase = ReconfigurationPhase::AwaitingCommitted;
        }
        self.clear_reconfiguration_commit_retry();
        let cfg_id = self.pending_config_id.unwrap();
        let stream_id = self.pending_video_stream_id.unwrap();
        self.queue_control(
            ControlOpcode::StreamCommit,
            0,
            cfg_id,
            write_u32(stream_id),
            stream_id,
        );
        self.schedule_reconfiguration_commit_retry();
    }

    fn handle_reconfiguration_committed(&mut self, header: &Header, message: &ControlMessage) {
        let stream_id = decode_stream_id_prefix(&message.body);
        if self.retired_config_ids.contains(&message.config_id) {
            return;
        }
        let (Some(pending_cfg), Some(pending_sid), Some(pending_prof), Some(phase)) = (
            self.pending_config_id,
            self.pending_video_stream_id,
            self.pending_profile,
            self.reconfiguration.map(|r| r.phase),
        ) else {
            self.fail_with(SessionFailure::UnexpectedMessage, true);
            return;
        };
        if message.opcode != ControlOpcode::StreamCommitted
            || message.config_id != pending_cfg
            || header.video_stream_id != pending_sid
            || stream_id != Some(pending_sid)
        {
            self.fail_with(SessionFailure::UnexpectedMessage, true);
            return;
        }

        if phase == ReconfigurationPhase::AwaitingFirstIdr {
            if message.body.len() == 4 {
                return;
            }
            if message.body.len() != 5 || message.body[4] != K_COMMIT_ACK_FIRST_IDR_STAGE {
                self.fail_with(SessionFailure::UnexpectedMessage, true);
                return;
            }
            let pause_after = std::mem::take(&mut self.pause_after_reconfiguration);
            let committed = self.pending_committed_stream.take().unwrap();
            if let Some(prev) = self.core.negotiated_stream() {
                if prev.video_stream_id != committed.video_stream_id {
                    self.retired_video_stream_ids.insert(prev.video_stream_id);
                }
            }
            self.core.set_negotiated_stream(committed);
            self.core.update_decoder_stream(pending_sid);
            let now = self.clock.now_ns();
            self.core.transition(SessionState::Streaming, None, now);
            self.core.begin_liveness(now);
            self.pause_deadline_ns = None;
            self.resume_required = false;
            if self.screen_locked || pause_after {
                self.begin_pause(false);
            } else {
                self.set_capture_intent(
                    !self.screen_recording_revoked
                        && !self.display_error
                        && !is_video_paused_work_mode(self.work_mode),
                );
                self.set_input_intent(!self.accessibility_revoked && !self.display_error);
                self.refresh_states();
            }
            let was_resuming = self.resuming;
            self.reconfiguration = Some(ReconfigurationStatus {
                config_id: pending_cfg,
                phase: ReconfigurationPhase::Completed,
                failure: None,
                resuming: was_resuming,
            });
            self.resuming = false;
            self.highest_config_id = pending_cfg;
            self.pending_config_id = None;
            self.pending_video_stream_id = None;
            self.pending_profile = None;
            self.clear_reconfiguration_commit_retry();
            return;
        }

        if phase != ReconfigurationPhase::AwaitingCommitted || message.body.len() != 4 {
            self.fail_with(SessionFailure::UnexpectedMessage, true);
            return;
        }

        self.pending_committed_stream = Some(NegotiatedStream {
            profile: pending_prof,
            config_id: pending_cfg,
            video_stream_id: pending_sid,
        });
        if let Some(ref mut r) = self.reconfiguration {
            r.phase = ReconfigurationPhase::AwaitingFirstIdr;
        }
        self.sent_initial_idr = false;
        // Wait up to 2x the device IDR timeout before aborting unilaterally so
        // the device's own InitialIdrTimeout rollback arrives first in the normal case,
        // while still bounding AwaitingFirstIdr if the peer only sends Heartbeats.
        let base_idr_timeout_ns = if self.config.limits.initial_idr_timeout_ns != 0 {
            self.config.limits.initial_idr_timeout_ns
        } else {
            self.config.limits.stage_timeout_ns
        };
        self.core.transition_with_timeout(
            SessionState::Reconfiguring,
            SessionFailure::InitialIdrTimeout,
            base_idr_timeout_ns.saturating_mul(2),
            self.clock.now_ns(),
        );
        self.clear_reconfiguration_commit_retry();
        self.schedule_reconfiguration_commit_retry();
        self.refresh_states();
    }

    fn clear_reconfiguration_commit_retry(&mut self) {
        self.reconfiguration_ack_retry_ns = None;
        self.reconfiguration_ack_retries = 0;
    }

    fn schedule_reconfiguration_commit_retry(&mut self) {
        if self.reconfiguration_ack_retries >= K_MAX_RECONFIGURATION_COMMIT_RETRIES {
            self.reconfiguration_ack_retry_ns = None;
            return;
        }
        let retry_ns = self.config.scheduler.recovery_retry_ns.max(1);
        self.reconfiguration_ack_retry_ns = Some(self.clock.now_ns().saturating_add(retry_ns));
    }

    fn retry_reconfiguration_commit_if_due(&mut self) {
        let (Some(retry_at), Some(cfg_id), Some(sid), Some(reconf)) = (
            self.reconfiguration_ack_retry_ns,
            self.pending_config_id,
            self.pending_video_stream_id,
            self.reconfiguration,
        ) else {
            return;
        };
        if self.core.state() != SessionState::Reconfiguring {
            return;
        }
        if !matches!(
            reconf.phase,
            ReconfigurationPhase::AwaitingCommitted | ReconfigurationPhase::AwaitingFirstIdr
        ) {
            return;
        }
        if self.clock.now_ns() < retry_at {
            return;
        }
        if self.reconfiguration_ack_retries >= K_MAX_RECONFIGURATION_COMMIT_RETRIES {
            self.reconfiguration_ack_retry_ns = None;
            return;
        }
        self.reconfiguration_ack_retries += 1;
        self.queue_control(ControlOpcode::StreamCommit, 0, cfg_id, write_u32(sid), sid);
        self.schedule_reconfiguration_commit_retry();
    }

    fn abort_reconfiguration(&mut self, failure: SessionFailure, notify_peer: bool) {
        self.clear_reconfiguration_commit_retry();
        let Some(failed_config_id) = self.pending_config_id.take() else {
            if self.core.state() != SessionState::Failed {
                self.fail_with(failure, false);
            }
            return;
        };
        self.retired_config_ids.insert(failed_config_id);
        let was_resuming = self.resuming;
        let pause_after = std::mem::take(&mut self.pause_after_reconfiguration);
        self.reconfiguration = Some(ReconfigurationStatus {
            config_id: failed_config_id,
            phase: ReconfigurationPhase::Failed,
            failure: Some(failure),
            resuming: was_resuming,
        });
        self.resuming = false;
        self.pending_video_stream_id = None;
        self.pending_profile = None;
        self.pending_committed_stream = None;
        self.scheduler.discard_pending_video_frames();
        if let Some(stream_id) = self.core.negotiated_stream().map(|s| s.video_stream_id) {
            self.core.update_decoder_stream(stream_id);
            self.sent_initial_idr = false;
        }
        let return_state = self.reconfiguration_return_state;
        self.core
            .transition(return_state, None, self.clock.now_ns());
        if return_state == SessionState::Paused {
            self.set_capture_intent(false);
            self.set_input_intent(false);
        }
        self.refresh_states();
        if notify_peer {
            self.queue_control(
                ControlOpcode::ProtocolError,
                0,
                failed_config_id,
                vec![failure as u8],
                0,
            );
        }
        if self.core.state() == SessionState::Streaming && (self.screen_locked || pause_after) {
            self.begin_pause(false);
        }
    }

    fn handle_stage_timeout(&mut self) {
        let failure = self
            .core
            .timeout_reason()
            .unwrap_or(SessionFailure::UnexpectedMessage);
        if self.core.state() == SessionState::Reconfiguring && self.pending_config_id.is_some() {
            self.abort_reconfiguration(failure, true);
            return;
        }
        if let Some(reason) = self.core.timeout_reason() {
            self.fail_with(reason, true);
        }
    }

    fn begin_pause(&mut self, with_grace: bool) {
        if self.core.state() == SessionState::Reconfiguring {
            if self.can_defer_reconfiguration_pause() {
                self.pause_after_reconfiguration = true;
                self.set_capture_intent(false);
                self.set_input_intent(false);
                self.scheduler.discard_unstarted_video_frames();
                self.refresh_states();
                return;
            }
            self.abort_reconfiguration(SessionFailure::UnexpectedMessage, true);
        }
        let Some(config_id) = self.core.negotiated_stream().map(|s| s.config_id) else {
            return;
        };
        if self.core.state() != SessionState::Streaming {
            return;
        }
        self.set_capture_intent(false);
        self.set_input_intent(false);
        self.received_uplink_audio_frames.clear();
        self.pause_acknowledged = false;
        self.resume_required = false;
        let now = self.clock.now_ns();
        self.core.transition(SessionState::Paused, None, now);
        self.queue_control(ControlOpcode::Pause, 0, config_id, Vec::new(), 0);
        self.pause_deadline_ns = if with_grace {
            Some(now.saturating_add(self.config.limits.pause_grace_timeout_ns))
        } else {
            None
        };
        self.refresh_states();
    }

    fn can_defer_reconfiguration_pause(&self) -> bool {
        self.reconfiguration
            .is_some_and(|r| r.phase == ReconfigurationPhase::AwaitingFirstIdr)
            && self
                .pending_video_stream_id
                .is_some_and(|sid| self.scheduler.has_started_video_stream(sid))
    }

    fn refresh_states(&mut self) {
        if self.sleeping {
            self.video_state = HostVideoState::Sleeping;
            self.input_state = HostInputState::Sleeping;
            return;
        }
        match self.core.state() {
            SessionState::Stopping => {
                self.video_state = HostVideoState::Stopping;
                self.input_state = HostInputState::Stopping;
                return;
            }
            SessionState::Stopped => {
                self.video_state = HostVideoState::Stopped;
                self.input_state = HostInputState::Stopped;
                return;
            }
            _ => {}
        }
        if self.screen_locked {
            self.video_state = HostVideoState::ScreenLocked;
            self.input_state = HostInputState::ScreenLocked;
            return;
        }
        if self.display_error {
            self.video_state = HostVideoState::DisplayError;
            self.input_state = HostInputState::DisplayError;
            return;
        }
        if self.core.state() == SessionState::Paused {
            self.video_state = if self.screen_recording_revoked {
                HostVideoState::RecordingPermissionRevoked
            } else if self.resume_required {
                HostVideoState::AwaitingResume
            } else {
                HostVideoState::Paused
            };
            self.input_state = if self.accessibility_revoked {
                HostInputState::AccessibilityPermissionRevoked
            } else if self.resume_required {
                HostInputState::AwaitingResume
            } else {
                HostInputState::Paused
            };
            return;
        }
        self.video_state = if self.screen_recording_revoked {
            HostVideoState::RecordingPermissionRevoked
        } else if matches!(
            self.core.state(),
            SessionState::Streaming | SessionState::Reconfiguring
        ) {
            HostVideoState::Active
        } else {
            HostVideoState::Inactive
        };
        self.input_state = if self.accessibility_revoked {
            HostInputState::AccessibilityPermissionRevoked
        } else if matches!(
            self.core.state(),
            SessionState::Streaming | SessionState::Reconfiguring
        ) {
            HostInputState::Active
        } else {
            HostInputState::Inactive
        };
    }

    fn destroy_extended_display(&mut self) {
        if !self.extended_display_present {
            return;
        }
        self.extended_display_present = false;
        self.boundary.destroy_extended_display();
    }

    fn expire_pause_grace(&mut self) {
        if self.core.is_terminal() {
            return;
        }
        self.pause_deadline_ns = None;
        self.set_capture_intent(false);
        self.set_input_intent(false);
        self.destroy_extended_display();
        self.fail_with(SessionFailure::PauseGraceExpired, true);
        self.refresh_states();
    }

    fn set_capture_intent(&mut self, enabled: bool) {
        let enabled = enabled && !self.screen_locked;
        if self.capture_encoding_intent == enabled {
            return;
        }
        self.capture_encoding_intent = enabled;
        self.boundary.set_capture_encoding_intent(enabled);
    }

    fn set_input_intent(&mut self, enabled: bool) {
        let enabled = enabled && !self.screen_locked;
        if self.input_injection_intent == enabled {
            return;
        }
        self.input_injection_intent = enabled;
        self.input_events.clear();
        self.input_event_seqs.clear();
        self.pen_input_events.clear();
        self.text_input_messages.clear();
        self.text_input_seqs.clear();
        self.boundary.set_input_injection_intent(enabled);
    }

    fn host_allows_profile(&self, profile: &StreamProfile) -> bool {
        if !is_stream_profile_compatible(profile) {
            return false;
        }
        if !self.config.accept_device_resolution {
            return if self.work_mode == WorkMode::MirrorDisplay {
                supports_mirror_profile(&self.config.capabilities, profile)
            } else {
                supports_profile(&self.config.capabilities, profile)
            };
        }
        if !self.config.capabilities.encoders.contains(&profile.encoder)
            || !self
                .config
                .capabilities
                .pixel_formats
                .contains(&profile.pixel_format)
            || profile.resolution.width == 0
            || profile.resolution.height == 0
            || profile.resolution.refresh_hz == 0
        {
            return false;
        }
        if let Some(ref peer_caps) = self.peer_capabilities {
            return if self.work_mode == WorkMode::MirrorDisplay {
                supports_mirror_profile(peer_caps, profile)
            } else {
                supports_profile(peer_caps, profile)
            };
        }
        true
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::io::{IoResult, ManualClock};
    use crate::protocol::{
        decode_control_payload, decode_header, encode_capabilities, encode_control_payload,
        encode_header, encode_stream_profile, CapabilitySet, DisplayResolution, MessageType,
        PixelFormat, VideoEncoder, K_WIRE_HEADER_SIZE,
    };
    use crate::session::NoopHostBoundary;
    use std::collections::VecDeque;
    use std::sync::Arc;

    #[derive(Default)]
    struct ScriptedIo {
        inbound: VecDeque<u8>,
        outbound: Vec<u8>,
    }

    impl ScriptedIo {
        fn push_control(&mut self, opcode: ControlOpcode, cfg_id: u32, sid: u32, body: Vec<u8>) {
            let proto_rev = if matches!(
                opcode,
                ControlOpcode::ClientHello | ControlOpcode::StreamPrepare
            ) {
                1
            } else {
                0
            };
            let payload = encode_control_payload(&ControlMessage {
                opcode,
                proto_rev,
                config_id: cfg_id,
                body,
            })
            .unwrap();
            let hdr = encode_header(&Header {
                msg_type: MessageType::Control as u8,
                flags: 0,
                video_stream_id: sid,
                seq: 0,
                fragment_index: 0,
                fragment_total: 1,
                session_nonce: 0xaabb_ccdd,
                payload_len: payload.len() as u32,
                ..Header::default()
            });
            self.inbound.extend(hdr);
            self.inbound.extend(payload);
        }

        fn drain_outbound_controls(&mut self) -> Vec<(Header, ControlMessage)> {
            let mut out = Vec::new();
            let mut offset = 0;
            while offset + K_WIRE_HEADER_SIZE <= self.outbound.len() {
                let Ok(hdr) = decode_header(&self.outbound[offset..offset + K_WIRE_HEADER_SIZE])
                else {
                    break;
                };
                let total = K_WIRE_HEADER_SIZE + hdr.payload_len as usize;
                if offset + total > self.outbound.len() {
                    break;
                }
                if hdr.msg_type == MessageType::Control as u8 {
                    let payload = &self.outbound[offset + K_WIRE_HEADER_SIZE..offset + total];
                    if let Ok(msg) = decode_control_payload(payload) {
                        out.push((hdr, msg));
                    }
                }
                offset += total;
            }
            self.outbound.drain(..offset);
            out
        }
    }

    impl ByteIo for ScriptedIo {
        fn read(&mut self, destination: &mut [u8]) -> IoResult {
            if self.inbound.is_empty() {
                return IoResult::would_block();
            }
            let n = destination.len().min(self.inbound.len());
            for dst in &mut destination[..n] {
                *dst = self.inbound.pop_front().unwrap();
            }
            IoResult::ok(n)
        }

        fn write(&mut self, source: &[u8]) -> IoResult {
            self.outbound.extend_from_slice(source);
            IoResult::ok(source.len())
        }
    }

    fn base_profile(width: u16, height: u16) -> StreamProfile {
        StreamProfile {
            encoder: VideoEncoder::H264,
            pixel_format: PixelFormat::Nv12,
            resolution: DisplayResolution {
                width,
                height,
                refresh_hz: 60,
            },
        }
    }

    #[test]
    fn awaiting_first_idr_reconfiguration_times_out_and_caps_commit_retries() {
        let clock = Arc::new(ManualClock::default());
        let profile1 = base_profile(1280, 720);
        let profile2 = base_profile(1920, 1080);
        let caps = CapabilitySet {
            encoders: vec![VideoEncoder::H264],
            pixel_formats: vec![PixelFormat::Nv12],
            resolutions: vec![profile1.resolution, profile2.resolution],
        };
        let mut config = HostSessionConfig {
            capabilities: caps.clone(),
            video_stream_id: 1,
            initial_config_id: 1,
            ..HostSessionConfig::default()
        };
        config.limits.stage_timeout_ns = 1_000_000_000;
        config.limits.initial_idr_timeout_ns = 1_000_000_000;
        config.scheduler.recovery_retry_ns = 50_000_000;

        let mut host = HostSession::new(
            ScriptedIo::default(),
            Arc::clone(&clock),
            config,
            NoopHostBoundary,
        );
        host.start();
        host.io.push_control(
            ControlOpcode::ClientHello,
            0,
            0,
            encode_capabilities(&caps).unwrap(),
        );
        host.pump();
        host.io.drain_outbound_controls();

        // Complete initial StreamReady / StreamCommitted / first IDR flow.
        host.io.push_control(
            ControlOpcode::StreamReady,
            1,
            0,
            encode_stream_profile(&profile1).unwrap(),
        );
        host.pump();
        host.io
            .push_control(ControlOpcode::StreamCommitted, 1, 1, write_u32(1));
        host.pump();
        assert_eq!(
            host.send_video_frame(&[0xAA; 16], 1_000, true),
            VideoSendStatus::Sent
        );
        host.pump();
        assert_eq!(host.state(), SessionState::Streaming);
        host.io.drain_outbound_controls();

        // Start reconfiguration and advance into AwaitingFirstIdr (stage-1 ACK only).
        assert_eq!(host.reconfigure(profile2, 2, 2), SessionCommandStatus::Ok);
        host.pump();
        host.io.push_control(
            ControlOpcode::StreamReady,
            2,
            0,
            encode_stream_profile(&profile2).unwrap(),
        );
        host.pump();
        host.io
            .push_control(ControlOpcode::StreamCommitted, 2, 2, write_u32(2));
        host.pump();
        assert_eq!(host.state(), SessionState::Reconfiguring);
        assert_eq!(
            host.reconfiguration().map(|r| r.phase),
            Some(ReconfigurationPhase::AwaitingFirstIdr)
        );
        // Drain initial StreamCommit so we count only retries.
        let _ = host.io.drain_outbound_controls();

        let mut commit_retries = 0usize;
        let mut timed_out = false;
        for step in 1..=50 {
            clock.advance_ns(50_000_000);
            // Peer stays alive with heartbeats but never sends stage-2 StreamCommitted ACK.
            host.io
                .push_control(ControlOpcode::Heartbeat, 0, 0, Vec::new());
            host.pump();
            for (_, msg) in host.io.drain_outbound_controls() {
                if msg.opcode == ControlOpcode::StreamCommit {
                    commit_retries += 1;
                }
            }
            if step == 20 {
                // At 1x initial_idr_timeout_ns (1s), host must still be waiting for device rollback.
                assert_eq!(host.state(), SessionState::Reconfiguring);
            }
            if host.state() == SessionState::Streaming {
                timed_out = true;
                break;
            }
        }
        assert!(
            timed_out,
            "reconfiguration should abort back to Streaming on timeout"
        );
        assert!(
            commit_retries <= K_MAX_RECONFIGURATION_COMMIT_RETRIES as usize,
            "commit retries must be capped, got {commit_retries}"
        );
        assert_eq!(
            host.reconfiguration().map(|r| (r.phase, r.failure)),
            Some((
                ReconfigurationPhase::Failed,
                Some(SessionFailure::InitialIdrTimeout)
            ))
        );
    }
}
