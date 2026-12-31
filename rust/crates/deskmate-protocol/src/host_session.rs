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
    encode_stream_quality, encode_tablet_target_info, is_multi_touch_frame_commit,
    is_multi_touch_frame_event, is_pen_input_payload, is_stream_profile_compatible,
    is_touch_bar_opcode, is_touch_input_kind, AudioFrame, CapabilitySet, ClientPlatform,
    ColorProfileMessage, ControlMessage, ControlOpcode, Header, HostCapabilities, HostOs,
    InputEvent, InputKind, InputShareControlMessage, LanTransportFeedbackMessage,
    LanVideoConfigMessage, MessageType, MicControlMessage, Packet, PenInputEvent,
    SessionReadinessMessage, SetWorkModeMessage, StreamProfile, StreamQualityMessage,
    TabletTargetInfoMessage, TextInputMessage, TrackpadBackend, VideoFrameToSend, WorkMode,
    K_AUDIO_FLAG_UPLINK_MIC, K_FLAG_KEY_FRAME, K_INPUT_CAP_CLIPBOARD_SYNC, K_INPUT_CAP_INPUT_SHARE,
    K_INPUT_CAP_READINESS_FEEDBACK, K_INPUT_CAP_TEXT_INPUT, K_KEY_FLAG_DOWN,
    K_KEY_FLAG_RELEASE_ALL, K_MOUSE_ACTION_BUTTON_DOWN, K_MOUSE_ACTION_BUTTON_UP,
    K_MOUSE_ACTION_RELEASE_ALL, K_STREAM_QUALITY_FLAG_ACK, K_WORK_MODE_FLAG_ACK,
    K_WORK_MODE_FLAG_REJECTED,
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
const K_MAX_PENDING_OVERFLOW_MT_CONTACTS: usize = 32;
const K_INCOMPLETE_MT_TAIL_TIMEOUT_NS: u64 = 50_000_000;

const fn is_coalescable_input_kind(kind: InputKind) -> bool {
    matches!(kind, InputKind::TouchMove | InputKind::Scroll)
}

const fn is_keyboard_input_kind(kind: InputKind) -> bool {
    matches!(kind, InputKind::Key)
}

const fn is_mouse_input_kind(kind: InputKind) -> bool {
    matches!(kind, InputKind::Mouse)
}

const fn is_mouse_button_state_event(ev: &InputEvent) -> bool {
    is_mouse_input_kind(ev.kind)
        && matches!(
            ev.pointer_id,
            K_MOUSE_ACTION_BUTTON_DOWN | K_MOUSE_ACTION_BUTTON_UP | K_MOUSE_ACTION_RELEASE_ALL
        )
}

/// Returns `true` for events whose eviction could leave a touch contact, primary
/// button, mouse button, or keyboard key/modifier stuck down on the host.
const fn is_critical_release_event(ev: &InputEvent) -> bool {
    match ev.kind {
        InputKind::TouchUp | InputKind::TouchCancel => true,
        InputKind::Key => {
            (ev.flags & K_KEY_FLAG_DOWN) == 0 || (ev.flags & K_KEY_FLAG_RELEASE_ALL) != 0
        }
        InputKind::Mouse => matches!(
            ev.pointer_id,
            K_MOUSE_ACTION_BUTTON_UP | K_MOUSE_ACTION_RELEASE_ALL
        ),
        _ => false,
    }
}

fn find_input_frame_end(events: &[InputEvent], start: usize) -> usize {
    if start >= events.len() {
        return events.len();
    }
    if !is_multi_touch_frame_event(&events[start]) {
        return start + 1;
    }
    let mut idx = start;
    while idx < events.len() {
        if !is_multi_touch_frame_event(&events[idx]) {
            return idx;
        }
        if is_multi_touch_frame_commit(&events[idx]) {
            return idx + 1;
        }
        idx += 1;
    }
    events.len()
}

fn incomplete_tail_frame_start(events: &[InputEvent]) -> usize {
    if events.is_empty() {
        return 0;
    }
    let last = events.len() - 1;
    if !is_multi_touch_frame_event(&events[last]) || is_multi_touch_frame_commit(&events[last]) {
        return events.len();
    }
    let mut start = last;
    while start > 0
        && is_multi_touch_frame_event(&events[start - 1])
        && !is_multi_touch_frame_commit(&events[start - 1])
    {
        start -= 1;
    }
    start
}

fn frame_is_coalescable(events: &[InputEvent], start: usize, end: usize) -> bool {
    start < end
        && end <= events.len()
        && (start..end).all(|i| is_coalescable_input_kind(events[i].kind))
}

fn frame_has_critical_release(events: &[InputEvent], start: usize, end: usize) -> bool {
    (start..end.min(events.len())).any(|i| is_critical_release_event(&events[i]))
}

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
    input_resync_seq: Option<u64>,
    key_resync_seq: Option<u64>,
    mouse_resync_seq: Option<u64>,
    incomplete_mt_tail_since_ns: Option<u64>,
    pending_overflow_mt_frame: Vec<InputEvent>,
    pending_overflow_mt_since_ns: Option<u64>,
    pending_overflow_mt_gate_seq: Option<u64>,
    discarding_expired_mt_frame: bool,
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
            input_resync_seq: None,
            key_resync_seq: None,
            mouse_resync_seq: None,
            incomplete_mt_tail_since_ns: None,
            pending_overflow_mt_frame: Vec::new(),
            pending_overflow_mt_since_ns: None,
            pending_overflow_mt_gate_seq: None,
            discarding_expired_mt_frame: false,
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

    fn refresh_incomplete_mt_tail_clock(&mut self) {
        if incomplete_tail_frame_start(&self.input_events) < self.input_events.len() {
            if self.incomplete_mt_tail_since_ns.is_none() {
                self.incomplete_mt_tail_since_ns = Some(self.clock.now_ns());
            }
        } else {
            self.incomplete_mt_tail_since_ns = None;
        }
    }

    fn expire_stale_incomplete_mt_tail(&mut self, enforce_contact_cap: bool) {
        let now_ns = self.clock.now_ns();
        if !self.pending_overflow_mt_frame.is_empty() {
            let overflow_len = self.pending_overflow_mt_frame.len();
            let overflow_timed_out = self.pending_overflow_mt_since_ns.is_some_and(|since| {
                now_ns.saturating_sub(since) >= K_INCOMPLETE_MT_TAIL_TIMEOUT_NS
            });
            if (enforce_contact_cap && overflow_len > K_MAX_PENDING_OVERFLOW_MT_CONTACTS)
                || overflow_timed_out
            {
                self.pending_overflow_mt_frame.clear();
                self.pending_overflow_mt_since_ns = None;
                let resync_seq = self.pending_overflow_mt_gate_seq.take().unwrap_or_else(|| {
                    self.next_input_rx_seq += 1;
                    self.next_input_rx_seq
                });
                self.input_events_dropped = self
                    .input_events_dropped
                    .saturating_add(overflow_len as u64);
                self.record_input_resync_seq(resync_seq);
                self.discarding_expired_mt_frame = true;
            }
        }
        let complete_end = incomplete_tail_frame_start(&self.input_events);
        if complete_end >= self.input_events.len() {
            self.incomplete_mt_tail_since_ns = None;
            return;
        }
        let tail_len = self.input_events.len() - complete_end;
        let timed_out = self
            .incomplete_mt_tail_since_ns
            .is_some_and(|since| now_ns.saturating_sub(since) >= K_INCOMPLETE_MT_TAIL_TIMEOUT_NS);
        if (enforce_contact_cap && tail_len > K_MAX_PENDING_OVERFLOW_MT_CONTACTS) || timed_out {
            let last_seq = self.input_event_seqs.last().copied().unwrap_or_else(|| {
                self.next_input_rx_seq += 1;
                self.next_input_rx_seq
            });
            self.input_events.truncate(complete_end);
            self.input_event_seqs.truncate(complete_end);
            self.input_events_dropped = self.input_events_dropped.saturating_add(tail_len as u64);
            self.record_input_resync_seq(last_seq);
            self.incomplete_mt_tail_since_ns = None;
            self.discarding_expired_mt_frame = true;
        }
    }

    fn held_incomplete_tail_first_seq(&self, complete_end: usize) -> Option<u64> {
        let normal_seq = if complete_end < self.input_events.len() {
            self.input_event_seqs.get(complete_end).copied()
        } else {
            None
        };
        match (normal_seq, self.pending_overflow_mt_gate_seq) {
            (Some(a), Some(b)) => Some(a.min(b)),
            (Some(a), None) => Some(a),
            (None, Some(b)) => Some(b),
            (None, None) => None,
        }
    }

    pub fn take_input_events(&mut self) -> Vec<InputEvent> {
        self.expire_stale_incomplete_mt_tail(true);
        let complete_end = incomplete_tail_frame_start(&self.input_events);
        let tail_first_seq = self.held_incomplete_tail_first_seq(complete_end);
        let touch_resync = match (self.input_resync_seq, tail_first_seq) {
            (Some(seq), Some(limit)) if seq >= limit => false,
            (Some(_), _) => {
                self.input_resync_seq = None;
                true
            }
            (None, _) => false,
        };
        let key_resync = match (self.key_resync_seq, tail_first_seq) {
            (Some(seq), Some(limit)) if seq >= limit => false,
            (Some(_), _) => {
                self.key_resync_seq = None;
                true
            }
            (None, _) => false,
        };
        let mouse_resync = match (self.mouse_resync_seq, tail_first_seq) {
            (Some(seq), Some(limit)) if seq >= limit => false,
            (Some(_), _) => {
                self.mouse_resync_seq = None;
                true
            }
            (None, _) => false,
        };
        let mut events = if complete_end < self.input_events.len() {
            let remaining_events = self.input_events.split_off(complete_end);
            let remaining_seqs = self.input_event_seqs.split_off(complete_end);
            let ready = std::mem::replace(&mut self.input_events, remaining_events);
            self.input_event_seqs = remaining_seqs;
            ready
        } else {
            self.input_event_seqs.clear();
            self.incomplete_mt_tail_since_ns = None;
            std::mem::take(&mut self.input_events)
        };
        if mouse_resync {
            events.insert(0, self.make_mouse_resync_event());
        }
        if key_resync {
            events.insert(0, self.make_key_resync_event());
        }
        if touch_resync {
            events.insert(0, self.make_input_resync_event());
        }
        events
    }

    pub fn take_pen_input_events(&mut self) -> Vec<PenInputEvent> {
        std::mem::take(&mut self.pen_input_events)
    }

    pub fn take_text_input_messages(&mut self) -> Vec<TextInputMessage> {
        self.text_input_seqs.clear();
        std::mem::take(&mut self.text_input_messages)
    }

    pub fn take_ordered_input_and_text(&mut self) -> Vec<OrderedHostInputItem> {
        self.expire_stale_incomplete_mt_tail(true);
        let complete_end = incomplete_tail_frame_start(&self.input_events);
        let tail_first_seq = self.held_incomplete_tail_first_seq(complete_end);
        let mut resync_items = Vec::with_capacity(3);
        if let Some(seq) = self.input_resync_seq {
            if tail_first_seq.is_none_or(|limit| seq < limit) {
                self.input_resync_seq = None;
                resync_items.push(OrderedHostInputItem {
                    seq,
                    is_text: false,
                    input: self.make_input_resync_event(),
                    text: TextInputMessage::default(),
                });
            }
        }
        if let Some(seq) = self.key_resync_seq {
            if tail_first_seq.is_none_or(|limit| seq < limit) {
                self.key_resync_seq = None;
                resync_items.push(OrderedHostInputItem {
                    seq,
                    is_text: false,
                    input: self.make_key_resync_event(),
                    text: TextInputMessage::default(),
                });
            }
        }
        if let Some(seq) = self.mouse_resync_seq {
            if tail_first_seq.is_none_or(|limit| seq < limit) {
                self.mouse_resync_seq = None;
                resync_items.push(OrderedHostInputItem {
                    seq,
                    is_text: false,
                    input: self.make_mouse_resync_event(),
                    text: TextInputMessage::default(),
                });
            }
        }
        resync_items.sort_by_key(|item| item.seq);

        let (inputs, in_seqs) = if complete_end < self.input_events.len() {
            let remaining_events = self.input_events.split_off(complete_end);
            let remaining_seqs = self.input_event_seqs.split_off(complete_end);
            let ready_events = std::mem::replace(&mut self.input_events, remaining_events);
            let ready_seqs = std::mem::replace(&mut self.input_event_seqs, remaining_seqs);
            (ready_events, ready_seqs)
        } else {
            self.incomplete_mt_tail_since_ns = None;
            (
                std::mem::take(&mut self.input_events),
                std::mem::take(&mut self.input_event_seqs),
            )
        };
        let (texts, tx_seqs) = if let Some(limit) = tail_first_seq {
            let text_end = self.text_input_seqs.partition_point(|&s| s < limit);
            if text_end < self.text_input_messages.len() {
                let remaining_texts = self.text_input_messages.split_off(text_end);
                let remaining_tseqs = self.text_input_seqs.split_off(text_end);
                let ready_texts = std::mem::replace(&mut self.text_input_messages, remaining_texts);
                let ready_tseqs = std::mem::replace(&mut self.text_input_seqs, remaining_tseqs);
                (ready_texts, ready_tseqs)
            } else {
                (
                    std::mem::take(&mut self.text_input_messages),
                    std::mem::take(&mut self.text_input_seqs),
                )
            }
        } else {
            (
                std::mem::take(&mut self.text_input_messages),
                std::mem::take(&mut self.text_input_seqs),
            )
        };
        let mut out = Vec::with_capacity(inputs.len() + texts.len() + resync_items.len());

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
        for item in resync_items {
            let idx = out.partition_point(|existing| existing.seq < item.seq);
            out.insert(idx, item);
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
        self.expire_stale_incomplete_mt_tail(false);
        if self.discarding_expired_mt_frame {
            if is_multi_touch_frame_event(&event) {
                self.input_events_dropped = self.input_events_dropped.saturating_add(1);
                if is_multi_touch_frame_commit(&event) {
                    self.discarding_expired_mt_frame = false;
                }
                return;
            }
            self.discarding_expired_mt_frame = false;
        }
        if !self.pending_overflow_mt_frame.is_empty() && !is_multi_touch_frame_event(&event) {
            self.flush_pending_overflow_mt_frame();
        }
        if !self.pending_overflow_mt_frame.is_empty() {
            let is_commit = is_multi_touch_frame_commit(&event);
            if self.pending_overflow_mt_frame.len() >= K_MAX_PENDING_OVERFLOW_MT_CONTACTS {
                let had_critical = self
                    .pending_overflow_mt_frame
                    .iter()
                    .any(|e| !is_coalescable_input_kind(e.kind));
                let dropped = self.pending_overflow_mt_frame.len() as u64 + 1;
                self.pending_overflow_mt_frame.clear();
                self.pending_overflow_mt_since_ns = None;
                let resync_seq = self.pending_overflow_mt_gate_seq.take();
                self.input_events_dropped = self.input_events_dropped.saturating_add(dropped);
                if had_critical || !is_coalescable_input_kind(event.kind) {
                    let seq = resync_seq.unwrap_or_else(|| {
                        self.next_input_rx_seq += 1;
                        self.next_input_rx_seq
                    });
                    self.record_input_resync_seq(seq);
                }
                self.discarding_expired_mt_frame = !is_commit;
                return;
            }
            self.pending_overflow_mt_frame.push(event);
            if is_commit {
                self.flush_pending_overflow_mt_frame();
            }
            return;
        }
        if self.input_events.len() >= K_MAX_QUEUED_INPUT_EVENTS
            && is_multi_touch_frame_event(&event)
        {
            let complete_end = incomplete_tail_frame_start(&self.input_events);
            let tail_is_empty_or_coalescable = complete_end == self.input_events.len()
                || frame_is_coalescable(&self.input_events, complete_end, self.input_events.len());
            if complete_end > 0
                && !self.has_complete_coalescable_frame(complete_end)
                && is_coalescable_input_kind(event.kind)
                && tail_is_empty_or_coalescable
            {
                let carried_since = self.incomplete_mt_tail_since_ns.take();
                let mut carried_gate_seq = None;
                if complete_end < self.input_events.len() {
                    let tail: Vec<InputEvent> = self.input_events.drain(complete_end..).collect();
                    let tail_seqs: Vec<u64> = self.input_event_seqs.drain(complete_end..).collect();
                    carried_gate_seq = tail_seqs.first().copied();
                    self.pending_overflow_mt_frame.extend(tail);
                }
                let is_commit = is_multi_touch_frame_commit(&event);
                self.pending_overflow_mt_frame.push(event);
                if is_commit {
                    self.pending_overflow_mt_since_ns = None;
                    self.pending_overflow_mt_gate_seq = None;
                    self.flush_pending_overflow_mt_frame();
                } else {
                    if self.pending_overflow_mt_since_ns.is_none() {
                        self.pending_overflow_mt_since_ns =
                            Some(carried_since.unwrap_or_else(|| self.clock.now_ns()));
                    }
                    if self.pending_overflow_mt_gate_seq.is_none() {
                        self.pending_overflow_mt_gate_seq =
                            Some(carried_gate_seq.unwrap_or_else(|| {
                                self.next_input_rx_seq += 1;
                                self.next_input_rx_seq
                            }));
                    }
                }
                return;
            }
        }
        while self.input_events.len() >= K_MAX_QUEUED_INPUT_EVENTS {
            if !self.evict_one_input_frame(&event) {
                return;
            }
        }
        self.push_input_event_direct(event);
    }

    fn push_input_event_direct(&mut self, event: InputEvent) {
        self.next_input_rx_seq += 1;
        self.input_events.push(event);
        self.input_event_seqs.push(self.next_input_rx_seq);
        self.refresh_incomplete_mt_tail_clock();
        debug_assert_eq!(self.input_events.len(), self.input_event_seqs.len());
    }

    fn make_input_resync_event(&self) -> InputEvent {
        InputEvent {
            kind: InputKind::TouchCancel,
            pointer_id: 0,
            flags: 0,
            x: 0.0,
            y: 0.0,
            dx: 0.0,
            dy: 0.0,
            keycode: 0,
            timestamp_us: self.clock.now_ns() / 1_000,
        }
    }

    fn make_key_resync_event(&self) -> InputEvent {
        InputEvent {
            kind: InputKind::Key,
            pointer_id: 0,
            flags: K_KEY_FLAG_RELEASE_ALL,
            x: 0.0,
            y: 0.0,
            dx: 0.0,
            dy: 0.0,
            keycode: 0,
            timestamp_us: self.clock.now_ns() / 1_000,
        }
    }

    fn make_mouse_resync_event(&self) -> InputEvent {
        InputEvent {
            kind: InputKind::Mouse,
            pointer_id: K_MOUSE_ACTION_RELEASE_ALL,
            flags: 0,
            x: 0.0,
            y: 0.0,
            dx: 0.0,
            dy: 0.0,
            keycode: 0,
            timestamp_us: self.clock.now_ns() / 1_000,
        }
    }

    fn record_input_resync_seq(&mut self, evicted_last_seq: u64) {
        self.input_resync_seq = Some(match self.input_resync_seq {
            Some(existing) => existing.max(evicted_last_seq),
            None => evicted_last_seq,
        });
    }

    fn record_key_resync_seq(&mut self, evicted_last_seq: u64) {
        self.key_resync_seq = Some(match self.key_resync_seq {
            Some(existing) => existing.max(evicted_last_seq),
            None => evicted_last_seq,
        });
    }

    fn record_mouse_resync_seq(&mut self, evicted_last_seq: u64) {
        self.mouse_resync_seq = Some(match self.mouse_resync_seq {
            Some(existing) => existing.max(evicted_last_seq),
            None => evicted_last_seq,
        });
    }

    fn has_complete_coalescable_frame(&self, complete_end: usize) -> bool {
        let mut pos = 0;
        while pos < complete_end {
            let end = find_input_frame_end(&self.input_events, pos).min(complete_end);
            if frame_is_coalescable(&self.input_events, pos, end) {
                return true;
            }
            pos = end;
        }
        false
    }

    fn count_complete_coalescable_slots(&self, complete_end: usize) -> usize {
        let mut total = 0usize;
        let mut pos = 0;
        while pos < complete_end {
            let end = find_input_frame_end(&self.input_events, pos).min(complete_end);
            if frame_is_coalescable(&self.input_events, pos, end) {
                total = total.saturating_add(end - pos);
            }
            pos = end;
        }
        total
    }

    fn evict_one_coalescable_frame(&mut self, complete_end: usize) -> bool {
        let mut pos = 0;
        while pos < complete_end {
            let end = find_input_frame_end(&self.input_events, pos).min(complete_end);
            if frame_is_coalescable(&self.input_events, pos, end) {
                self.evict_input_frame_range(pos, end, false);
                return true;
            }
            pos = end;
        }
        false
    }

    fn flush_pending_overflow_mt_frame(&mut self) {
        let carried_since = self.pending_overflow_mt_since_ns.take();
        self.pending_overflow_mt_gate_seq = None;
        let frame = std::mem::take(&mut self.pending_overflow_mt_frame);
        if frame.is_empty() {
            return;
        }
        let all_coalescable = frame.iter().all(|e| is_coalescable_input_kind(e.kind));
        let complete_end = incomplete_tail_frame_start(&self.input_events);
        if all_coalescable {
            let available = K_MAX_QUEUED_INPUT_EVENTS.saturating_sub(self.input_events.len());
            let coalescable_slots = self.count_complete_coalescable_slots(complete_end);
            if available.saturating_add(coalescable_slots) < frame.len() {
                self.input_events_dropped =
                    self.input_events_dropped.saturating_add(frame.len() as u64);
                return;
            }
            while self.input_events.len().saturating_add(frame.len()) > K_MAX_QUEUED_INPUT_EVENTS {
                let end = incomplete_tail_frame_start(&self.input_events);
                if !self.evict_one_coalescable_frame(end) {
                    self.input_events_dropped =
                        self.input_events_dropped.saturating_add(frame.len() as u64);
                    return;
                }
            }
            for ev in frame {
                self.push_input_event_direct(ev);
            }
            if incomplete_tail_frame_start(&self.input_events) < self.input_events.len() {
                if let Some(since) = carried_since {
                    self.incomplete_mt_tail_since_ns = Some(since);
                }
            }
            return;
        }

        if frame.len() > K_MAX_QUEUED_INPUT_EVENTS {
            self.input_events_dropped =
                self.input_events_dropped.saturating_add(frame.len() as u64);
            self.next_input_rx_seq += 1;
            let seq = self.next_input_rx_seq;
            self.record_input_resync_seq(seq);
            return;
        }
        while self.input_events.len().saturating_add(frame.len()) > K_MAX_QUEUED_INPUT_EVENTS {
            if !self.evict_one_input_frame(&frame[0]) {
                self.input_events_dropped =
                    self.input_events_dropped.saturating_add(frame.len() as u64);
                self.next_input_rx_seq += 1;
                let seq = self.next_input_rx_seq;
                self.record_input_resync_seq(seq);
                return;
            }
        }
        for ev in frame {
            self.push_input_event_direct(ev);
        }
        if incomplete_tail_frame_start(&self.input_events) < self.input_events.len() {
            if let Some(since) = carried_since {
                self.incomplete_mt_tail_since_ns = Some(since);
            }
        }
    }

    fn evict_input_frame_range(&mut self, start: usize, end: usize, non_coalescable: bool) {
        let count = end.saturating_sub(start);
        if count == 0 {
            return;
        }
        let mut last_touch_seq = None;
        let mut last_key_seq = None;
        let mut last_mouse_seq = None;
        if non_coalescable {
            for idx in start..end {
                let ev = &self.input_events[idx];
                let seq = self.input_event_seqs[idx];
                if is_keyboard_input_kind(ev.kind) {
                    last_key_seq = Some(seq);
                } else if is_mouse_button_state_event(ev) {
                    last_mouse_seq = Some(seq);
                } else if is_touch_input_kind(ev.kind) {
                    last_touch_seq = Some(seq);
                }
            }
        }
        self.input_events.drain(start..end);
        self.input_event_seqs.drain(start..end);
        self.input_events_dropped = self.input_events_dropped.saturating_add(count as u64);
        if let Some(seq) = last_touch_seq {
            self.record_input_resync_seq(seq);
        }
        if let Some(seq) = last_key_seq {
            self.record_key_resync_seq(seq);
        }
        if let Some(seq) = last_mouse_seq {
            self.record_mouse_resync_seq(seq);
        }
        debug_assert_eq!(self.input_events.len(), self.input_event_seqs.len());
    }

    fn evict_one_input_frame(&mut self, incoming: &InputEvent) -> bool {
        let incoming_is_mt = is_multi_touch_frame_event(incoming);
        let incoming_is_coalescable = is_coalescable_input_kind(incoming.kind);
        let complete_end = if incoming_is_mt {
            incomplete_tail_frame_start(&self.input_events)
        } else {
            // A non-MT packet implicitly terminates any prior un-committed MT frame.
            self.input_events.len()
        };

        if complete_end == 0 {
            if !self.input_events.is_empty() {
                // Entire queue is a single stalled un-committed MT frame.
                let stalled = self.input_events.len();
                let stalled_last_seq = self.input_event_seqs[stalled - 1];
                let had_key = self
                    .input_events
                    .iter()
                    .any(|e| is_keyboard_input_kind(e.kind));
                let had_mouse = self.input_events.iter().any(is_mouse_button_state_event);
                self.input_events.clear();
                self.input_event_seqs.clear();
                self.incomplete_mt_tail_since_ns = None;
                self.input_events_dropped =
                    self.input_events_dropped.saturating_add(stalled as u64);
                self.record_input_resync_seq(stalled_last_seq);
                if had_key {
                    self.next_input_rx_seq += 1;
                    let seq = self.next_input_rx_seq;
                    self.record_key_resync_seq(seq);
                }
                if had_mouse {
                    self.next_input_rx_seq += 1;
                    let seq = self.next_input_rx_seq;
                    self.record_mouse_resync_seq(seq);
                }
                if incoming_is_mt {
                    self.input_events_dropped = self.input_events_dropped.saturating_add(1);
                    return false;
                }
            }
            return true;
        }

        // Pass 1: evict the oldest complete coalescable (TouchMove / Scroll) frame.
        if self.evict_one_coalescable_frame(complete_end) {
            return true;
        }

        // Preserve queued critical lifecycle frames when a standalone coalescable
        // event arrives and no coalescable frame exists to replace.
        if !incoming_is_mt && incoming_is_coalescable {
            self.input_events_dropped = self.input_events_dropped.saturating_add(1);
            return false;
        }

        // Pass 2: evict the oldest complete frame without critical release events
        // (TouchUp, TouchCancel, KeyUp, ReleaseAll).
        let mut pos = 0;
        while pos < complete_end {
            let end = find_input_frame_end(&self.input_events, pos).min(complete_end);
            if !frame_has_critical_release(&self.input_events, pos, end) {
                self.evict_input_frame_range(pos, end, true);
                return true;
            }
            pos = end;
        }

        // Pass 3: every complete queued frame contains critical release events;
        // evict the oldest complete whole frame and emit matching resync event(s).
        let first_end = find_input_frame_end(&self.input_events, 0).min(complete_end);
        if first_end > 0 {
            self.evict_input_frame_range(0, first_end, true);
            return true;
        }
        false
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
        // Expire any stale uncommitted MT frame before enqueuing text, and do NOT
        // force-flush an active uncommitted overflow MT frame (which would reset its
        // timeout origin or split its contacts across the text event).
        self.expire_stale_incomplete_mt_tail(false);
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
        let state = self.core.state();
        if state != SessionState::Streaming || self.core.negotiated_stream().is_none() {
            if state == SessionState::Paused || self.core.negotiated_stream().is_none() {
                if state == SessionState::Paused {
                    return;
                }
                self.fail_with(SessionFailure::UnexpectedMessage, true);
                return;
            }
            if state == SessionState::Reconfiguring {
                let next_mode = decoded.mode;
                if !is_video_paused_work_mode(next_mode) {
                    return;
                }
                let config_id = self.core.negotiated_stream().unwrap().config_id;
                let needs_physical_display =
                    matches!(next_mode, WorkMode::MirrorDisplay | WorkMode::DrawingTablet);
                let needs_input_share = next_mode == WorkMode::InputShare;
                if (needs_physical_display && !self.mirror_available)
                    || (needs_input_share
                        && !(self.input_share_available && self.input_share_negotiated()))
                {
                    if let Ok(rejected) = encode_set_work_mode(&SetWorkModeMessage {
                        mode: self.work_mode,
                        flags: K_WORK_MODE_FLAG_ACK | K_WORK_MODE_FLAG_REJECTED,
                    }) {
                        self.queue_control(ControlOpcode::SetWorkMode, 0, config_id, rejected, 0);
                    }
                    return;
                }
                // Cancel pending video reconfiguration cleanly because video capture stops
                // in paused-video modes and no IDR will arrive to complete AwaitingFirstIdr.
                self.clear_reconfiguration_commit_retry();
                if let Some(pending_cfg) = self.pending_config_id.take() {
                    self.retired_config_ids.insert(pending_cfg);
                }
                if let Some(pending_sid) = self.pending_video_stream_id.take() {
                    self.retired_video_stream_ids.insert(pending_sid);
                }
                self.pending_profile = None;
                self.pending_committed_stream = None;
                self.reconfiguration = None;
                self.resuming = false;
                self.pause_after_reconfiguration = false;
                self.scheduler.discard_pending_video_frames();
                if let Some(stream_id) = self.core.negotiated_stream().map(|s| s.video_stream_id) {
                    self.core.update_decoder_stream(stream_id);
                    self.sent_initial_idr = false;
                }
                let now = self.clock.now_ns();
                self.core.transition(SessionState::Streaming, None, now);
                self.core.begin_liveness(now);
                self.pause_deadline_ns = None;
                self.resume_required = false;
                self.apply_work_mode_transition(next_mode);
                self.set_input_intent(!self.accessibility_revoked && !self.display_error);
                self.refresh_states();
                if let Ok(ack) = encode_set_work_mode(&SetWorkModeMessage {
                    mode: self.work_mode,
                    flags: K_WORK_MODE_FLAG_ACK,
                }) {
                    self.queue_control(ControlOpcode::SetWorkMode, 0, config_id, ack, 0);
                }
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
        self.input_resync_seq = None;
        self.key_resync_seq = None;
        self.mouse_resync_seq = None;
        self.incomplete_mt_tail_since_ns = None;
        self.pending_overflow_mt_frame.clear();
        self.pending_overflow_mt_since_ns = None;
        self.pending_overflow_mt_gate_seq = None;
        self.discarding_expired_mt_frame = false;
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

    fn streaming_host() -> HostSession<ScriptedIo, Arc<ManualClock>, NoopHostBoundary> {
        let clock = Arc::new(ManualClock::default());
        let profile = base_profile(1280, 720);
        let caps = CapabilitySet {
            encoders: vec![VideoEncoder::H264],
            pixel_formats: vec![PixelFormat::Nv12],
            resolutions: vec![profile.resolution],
        };
        let mut config = HostSessionConfig {
            capabilities: caps.clone(),
            video_stream_id: 1,
            initial_config_id: 1,
            ..HostSessionConfig::default()
        };
        config.host_capabilities.input_capabilities = K_INPUT_CAP_TEXT_INPUT;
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
        host.io.push_control(
            ControlOpcode::StreamReady,
            1,
            0,
            encode_stream_profile(&profile).unwrap(),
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
        host
    }

    fn push_wire_input(
        host: &mut HostSession<ScriptedIo, Arc<ManualClock>, NoopHostBoundary>,
        event: &InputEvent,
    ) {
        let payload = crate::protocol::encode_input_payload(event).unwrap();
        let hdr = Header {
            msg_type: MessageType::Input as u8,
            video_stream_id: 1,
            timestamp_us: event.timestamp_us,
            payload_len: payload.len() as u32,
            ..Header::default()
        };
        host.process_input(&hdr, &payload);
    }

    fn push_wire_text(
        host: &mut HostSession<ScriptedIo, Arc<ManualClock>, NoopHostBoundary>,
        text: &str,
    ) {
        let body = crate::protocol::encode_text_input(&TextInputMessage {
            text: text.to_owned(),
        })
        .unwrap();
        host.handle_text_input(&ControlMessage {
            opcode: ControlOpcode::TextInput,
            proto_rev: 0,
            config_id: 1,
            body,
        });
    }

    fn mt_event(kind: InputKind, pointer_id: u8, commit: bool, ts: u64) -> InputEvent {
        use crate::protocol::{K_INPUT_FLAG_FRAME_COMMIT, K_INPUT_FLAG_MULTI_TOUCH_FRAME};
        let mut flags = K_INPUT_FLAG_MULTI_TOUCH_FRAME;
        if commit {
            flags |= K_INPUT_FLAG_FRAME_COMMIT;
        }
        InputEvent {
            kind,
            pointer_id,
            flags,
            x: 0.25 + pointer_id as f32 * 0.1,
            y: 0.5,
            timestamp_us: ts,
            ..InputEvent::default()
        }
    }

    fn assert_no_split_multitouch_frames(events: &[InputEvent]) {
        let mut in_mt_frame = false;
        let mut frame_ts = 0u64;
        for ev in events {
            let is_mt = is_multi_touch_frame_event(ev);
            let is_commit = is_multi_touch_frame_commit(ev);
            if is_mt {
                if !in_mt_frame {
                    in_mt_frame = true;
                    frame_ts = ev.timestamp_us;
                    assert_eq!(
                        ev.pointer_id, 0,
                        "multi-touch frame must begin at pointer_id 0 (orphan head detected), got ts={}",
                        ev.timestamp_us
                    );
                } else {
                    assert_eq!(
                        ev.timestamp_us, frame_ts,
                        "multi-touch frame mixed timestamps {frame_ts} and {}",
                        ev.timestamp_us
                    );
                }
                if is_commit {
                    in_mt_frame = false;
                }
            } else {
                assert!(
                    !in_mt_frame,
                    "non-MT event {:?} arrived inside unfinished MT frame ts={frame_ts}",
                    ev.kind
                );
            }
        }
        assert!(
            !in_mt_frame,
            "event stream ended inside unfinished MT frame ts={frame_ts}"
        );
    }

    #[test]
    fn input_overflow_evicts_whole_2_finger_move_frame_without_splitting() {
        let mut host = streaming_host();
        for frame_idx in 0..128u64 {
            let ts = 1_000 + frame_idx;
            push_wire_input(&mut host, &mt_event(InputKind::TouchMove, 0, false, ts));
            push_wire_input(&mut host, &mt_event(InputKind::TouchMove, 1, true, ts));
        }
        assert_eq!(host.input_events.len(), K_MAX_QUEUED_INPUT_EVENTS);
        assert_eq!(host.input_event_seqs.len(), K_MAX_QUEUED_INPUT_EVENTS);

        // 129th 2-finger frame overflows the 256-event queue.
        push_wire_input(&mut host, &mt_event(InputKind::TouchMove, 0, false, 2_000));
        push_wire_input(&mut host, &mt_event(InputKind::TouchMove, 1, true, 2_000));

        assert_eq!(host.input_events.len(), K_MAX_QUEUED_INPUT_EVENTS);
        assert_eq!(host.input_event_seqs.len(), K_MAX_QUEUED_INPUT_EVENTS);
        assert_eq!(host.input_events_dropped, 2);
        assert!(host.input_resync_seq.is_none());

        let events = host.take_input_events();
        assert_eq!(events.len(), K_MAX_QUEUED_INPUT_EVENTS);
        assert!(events.iter().all(|e| e.kind != InputKind::TouchCancel));
        assert_no_split_multitouch_frames(&events);
        assert!(events.iter().all(|e| e.timestamp_us != 1_000));
        assert_eq!(events[0].timestamp_us, 1_001);
        assert_eq!(events[events.len() - 1].timestamp_us, 2_000);
        assert_eq!(host.input_events.len(), host.input_event_seqs.len());
    }

    #[test]
    fn input_overflow_evicts_coalescable_before_critical_frames() {
        let mut host = streaming_host();
        push_wire_input(
            &mut host,
            &InputEvent {
                kind: InputKind::TouchDown,
                pointer_id: 1,
                timestamp_us: 100,
                ..InputEvent::default()
            },
        );
        push_wire_input(
            &mut host,
            &InputEvent {
                kind: InputKind::TouchUp,
                pointer_id: 1,
                timestamp_us: 101,
                ..InputEvent::default()
            },
        );
        // Coalescable 2-finger move frame sitting behind critical head events.
        push_wire_input(&mut host, &mt_event(InputKind::TouchMove, 0, false, 200));
        push_wire_input(&mut host, &mt_event(InputKind::TouchMove, 1, true, 200));
        for i in 0..252u64 {
            push_wire_input(
                &mut host,
                &InputEvent {
                    kind: InputKind::Key,
                    keycode: 0x04 + (i as u32 % 20),
                    timestamp_us: 300 + i,
                    ..InputEvent::default()
                },
            );
        }
        assert_eq!(host.input_events.len(), K_MAX_QUEUED_INPUT_EVENTS);

        // Critical TouchUp must evict the coalescable 2-finger frame (2 events), not TouchDown/TouchUp.
        push_wire_input(
            &mut host,
            &InputEvent {
                kind: InputKind::TouchUp,
                pointer_id: 9,
                timestamp_us: 999,
                ..InputEvent::default()
            },
        );
        assert_eq!(host.input_events.len(), K_MAX_QUEUED_INPUT_EVENTS - 1);
        assert_eq!(host.input_events_dropped, 2);
        assert!(host.input_resync_seq.is_none());

        let events = host.take_input_events();
        assert_no_split_multitouch_frames(&events);
        assert_eq!(events[0].timestamp_us, 100);
        assert_eq!(events[1].timestamp_us, 101);
        assert!(events.iter().all(|e| e.timestamp_us != 200));
        assert_eq!(events.last().unwrap().timestamp_us, 999);

        // Standalone coalescable event against 256 critical frames drops incoming without resync.
        let mut critical_host = streaming_host();
        for i in 0..256u64 {
            push_wire_input(
                &mut critical_host,
                &InputEvent {
                    kind: InputKind::Key,
                    keycode: 0x04 + (i as u32 % 20),
                    timestamp_us: 10 + i,
                    ..InputEvent::default()
                },
            );
        }
        push_wire_input(
            &mut critical_host,
            &InputEvent {
                kind: InputKind::Scroll,
                dy: 1.0,
                timestamp_us: 5_000,
                ..InputEvent::default()
            },
        );
        assert_eq!(critical_host.input_events.len(), K_MAX_QUEUED_INPUT_EVENTS);
        assert_eq!(critical_host.input_events_dropped, 1);
        assert!(critical_host.input_resync_seq.is_none());
        let crit_events = critical_host.take_input_events();
        assert!(crit_events.iter().all(|e| e.timestamp_us != 5_000));
        assert_eq!(crit_events.len(), K_MAX_QUEUED_INPUT_EVENTS);
    }

    #[test]
    fn input_overflow_non_coalescable_eviction_emits_touch_cancel_resync() {
        let mut host = streaming_host();
        for frame_idx in 0..128u64 {
            let ts = 2_000 + frame_idx;
            push_wire_input(&mut host, &mt_event(InputKind::TouchDown, 0, false, ts));
            push_wire_input(&mut host, &mt_event(InputKind::TouchMove, 1, true, ts));
        }
        push_wire_input(&mut host, &mt_event(InputKind::TouchDown, 0, false, 9_000));
        push_wire_input(&mut host, &mt_event(InputKind::TouchMove, 1, true, 9_000));

        assert_eq!(host.input_events.len(), K_MAX_QUEUED_INPUT_EVENTS);
        assert_eq!(host.input_event_seqs.len(), K_MAX_QUEUED_INPUT_EVENTS);
        assert_eq!(host.input_events_dropped, 2);
        assert!(host.input_resync_seq.is_some());

        let events = host.take_input_events();
        assert_eq!(events.len(), K_MAX_QUEUED_INPUT_EVENTS + 1);
        assert_eq!(events[0].kind, InputKind::TouchCancel);
        assert_no_split_multitouch_frames(&events);
        assert!(events[1..].iter().all(|e| e.timestamp_us != 2_000));
        assert_eq!(events[1].timestamp_us, 2_001);
        assert_eq!(events.last().unwrap().timestamp_us, 9_000);
        // Second drain must not repeat TouchCancel.
        assert!(host.take_input_events().is_empty());

        // Also check take_ordered_input_and_text preserves strict monotonic seqs when Pass 2 skips
        // a terminal frame and evicts a non-terminal frame after a text event.
        let mut ordered_host = streaming_host();
        push_wire_input(
            &mut ordered_host,
            &mt_event(InputKind::TouchDown, 0, false, 1),
        );
        push_wire_input(&mut ordered_host, &mt_event(InputKind::TouchUp, 1, true, 1));
        push_wire_text(&mut ordered_host, "ok");
        push_wire_input(
            &mut ordered_host,
            &mt_event(InputKind::TouchDown, 0, false, 2),
        );
        push_wire_input(
            &mut ordered_host,
            &mt_event(InputKind::TouchMove, 1, true, 2),
        );
        for i in 0..252u64 {
            push_wire_input(
                &mut ordered_host,
                &InputEvent {
                    kind: InputKind::Key,
                    keycode: 0x04 + (i as u32 % 20),
                    timestamp_us: 100 + i,
                    ..InputEvent::default()
                },
            );
        }
        push_wire_input(
            &mut ordered_host,
            &InputEvent {
                kind: InputKind::Key,
                keycode: 0x2a,
                timestamp_us: 999,
                ..InputEvent::default()
            },
        );
        let ordered = ordered_host.take_ordered_input_and_text();
        for w in ordered.windows(2) {
            assert!(
                w[0].seq < w[1].seq,
                "ordered seq must be strictly increasing: {} !< {}",
                w[0].seq,
                w[1].seq
            );
        }
        let resync_pos = ordered
            .iter()
            .position(|item| !item.is_text && item.input.kind == InputKind::TouchCancel)
            .expect("TouchCancel resync must be emitted");
        assert_eq!(
            resync_pos, 3,
            "TouchCancel should land right where frame 2 was evicted"
        );
        let input_only: Vec<InputEvent> = ordered
            .iter()
            .filter(|item| !item.is_text)
            .map(|item| item.input)
            .collect();
        assert_no_split_multitouch_frames(&input_only);
        assert!(ordered_host.take_ordered_input_and_text().is_empty());
    }

    #[test]
    fn input_overflow_255_plus_2_protects_incomplete_tail_frame() {
        let mut host = streaming_host();
        for frame_idx in 0..127u64 {
            let ts = 500 + frame_idx;
            push_wire_input(&mut host, &mt_event(InputKind::TouchMove, 0, false, ts));
            push_wire_input(&mut host, &mt_event(InputKind::TouchMove, 1, true, ts));
        }
        push_wire_input(
            &mut host,
            &InputEvent {
                kind: InputKind::Key,
                keycode: 0x04,
                timestamp_us: 900,
                ..InputEvent::default()
            },
        );
        assert_eq!(host.input_events.len(), 255);

        // First finger fits at slot 256; second finger must evict whole frame 500, not slot 255.
        push_wire_input(&mut host, &mt_event(InputKind::TouchDown, 0, false, 7_777));
        push_wire_input(&mut host, &mt_event(InputKind::TouchMove, 1, true, 7_777));

        assert_eq!(host.input_events.len(), 255);
        assert_eq!(host.input_event_seqs.len(), 255);
        assert_eq!(host.input_events_dropped, 2);
        let events = host.take_input_events();
        assert_no_split_multitouch_frames(&events);
        assert!(events.iter().all(|e| e.timestamp_us != 500));
        let added: Vec<_> = events.iter().filter(|e| e.timestamp_us == 7_777).collect();
        assert_eq!(added.len(), 2);
    }

    #[test]
    fn input_overflow_sustained_mixed_backlog_preserves_atomicity_and_seqs() {
        let mut host = streaming_host();
        for step in 0..500u64 {
            let ts = 10_000 + step;
            match step % 5 {
                0 => {
                    push_wire_input(&mut host, &mt_event(InputKind::TouchMove, 0, false, ts));
                    push_wire_input(&mut host, &mt_event(InputKind::TouchMove, 1, true, ts));
                }
                1 => {
                    push_wire_input(&mut host, &mt_event(InputKind::TouchDown, 0, false, ts));
                    push_wire_input(&mut host, &mt_event(InputKind::TouchMove, 1, false, ts));
                    push_wire_input(&mut host, &mt_event(InputKind::TouchMove, 2, true, ts));
                }
                2 => {
                    push_wire_input(&mut host, &mt_event(InputKind::TouchDown, 0, false, ts));
                    push_wire_input(&mut host, &mt_event(InputKind::TouchUp, 1, true, ts));
                }
                3 => {
                    push_wire_input(
                        &mut host,
                        &InputEvent {
                            kind: InputKind::Key,
                            keycode: 0x04 + (step as u32 % 26),
                            timestamp_us: ts,
                            ..InputEvent::default()
                        },
                    );
                    if step % 15 == 3 {
                        push_wire_text(&mut host, "x");
                    }
                }
                _ => {
                    push_wire_input(
                        &mut host,
                        &InputEvent {
                            kind: InputKind::Scroll,
                            dy: 0.5,
                            timestamp_us: ts,
                            ..InputEvent::default()
                        },
                    );
                }
            }
            assert_eq!(host.input_events.len(), host.input_event_seqs.len());
            assert!(host.input_events.len() <= K_MAX_QUEUED_INPUT_EVENTS);
        }
        assert!(host.input_events_dropped > 0);
        let ordered = host.take_ordered_input_and_text();
        for w in ordered.windows(2) {
            assert!(
                w[0].seq < w[1].seq,
                "seq must stay strictly monotonic: {} !< {}",
                w[0].seq,
                w[1].seq
            );
        }
        let inputs: Vec<InputEvent> = ordered
            .iter()
            .filter(|item| !item.is_text)
            .map(|item| item.input)
            .collect();
        assert_no_split_multitouch_frames(&inputs);
        assert!(
            inputs.iter().any(|e| e.kind == InputKind::TouchCancel),
            "sustained critical backlog overflow must emit TouchCancel resync"
        );
    }

    #[test]
    fn stalled_uncommitted_multitouch_frame_bounds_queue_and_resyncs() {
        let mut host = streaming_host();
        for i in 0..K_MAX_QUEUED_INPUT_EVENTS {
            push_wire_input(
                &mut host,
                &mt_event(InputKind::TouchMove, (i % 10) as u8, false, 40_000),
            );
        }
        assert_eq!(host.input_events.len(), K_MAX_QUEUED_INPUT_EVENTS);

        // Belated commit arrives after the stalled frame hit capacity -> drop whole stalled frame + commit.
        push_wire_input(&mut host, &mt_event(InputKind::TouchMove, 1, true, 40_000));
        assert!(host.input_events.is_empty());
        assert!(host.input_event_seqs.is_empty());
        assert_eq!(
            host.input_events_dropped,
            (K_MAX_QUEUED_INPUT_EVENTS + 1) as u64
        );
        assert!(host.input_resync_seq.is_some());

        let events = host.take_input_events();
        assert_eq!(events.len(), 1);
        assert_eq!(events[0].kind, InputKind::TouchCancel);

        // Verify set_input_intent(false) clears any pending resync flag.
        host.record_input_resync_seq(999);
        host.record_key_resync_seq(1000);
        host.set_input_intent(false);
        assert!(host.input_resync_seq.is_none());
        assert!(host.key_resync_seq.is_none());
        assert!(host.pending_overflow_mt_frame.is_empty());
    }

    #[test]
    fn p1_03_critical_key_queue_drops_incoming_pure_move_mt_frame_without_evicting_key_up() {
        let mut host = streaming_host();
        // Fill queue with 256 critical keyboard events including a single KeyUp(A).
        push_wire_input(
            &mut host,
            &InputEvent {
                kind: InputKind::Key,
                flags: 0, // KeyUp(A)
                keycode: 0x04,
                timestamp_us: 1_000,
                ..InputEvent::default()
            },
        );
        for i in 1..K_MAX_QUEUED_INPUT_EVENTS {
            push_wire_input(
                &mut host,
                &InputEvent {
                    kind: InputKind::Key,
                    flags: K_KEY_FLAG_DOWN,
                    keycode: 0x05 + (i as u32 % 20),
                    timestamp_us: 1_000 + i as u64,
                    ..InputEvent::default()
                },
            );
        }
        assert_eq!(host.input_events.len(), K_MAX_QUEUED_INPUT_EVENTS);

        // Incoming 2-finger pure TouchMove frame must be dropped whole without evicting KeyUp(A) or any KeyDown.
        push_wire_input(&mut host, &mt_event(InputKind::TouchMove, 0, false, 9_000));
        push_wire_input(&mut host, &mt_event(InputKind::TouchMove, 1, true, 9_000));

        assert_eq!(host.input_events.len(), K_MAX_QUEUED_INPUT_EVENTS);
        assert_eq!(host.input_events_dropped, 2);
        assert!(host.input_resync_seq.is_none());
        assert!(host.key_resync_seq.is_none());
        assert!(host.pending_overflow_mt_frame.is_empty());

        let events = host.take_input_events();
        assert_no_split_multitouch_frames(&events);
        assert_eq!(events.len(), K_MAX_QUEUED_INPUT_EVENTS);
        let key_up_a = events
            .iter()
            .filter(|e| {
                e.kind == InputKind::Key && (e.flags & K_KEY_FLAG_DOWN) == 0 && e.keycode == 0x04
            })
            .count();
        assert_eq!(key_up_a, 1, "KeyUp(A) must remain intact");
        let moves = events
            .iter()
            .filter(|e| e.kind == InputKind::TouchMove)
            .count();
        assert_eq!(
            moves, 0,
            "incoming pure TouchMove MT frame must be dropped whole"
        );

        // Also verify 255 critical events + 2-finger pure TouchMove frame drops the MT frame whole.
        let mut host_255 = streaming_host();
        for i in 0..K_MAX_QUEUED_INPUT_EVENTS - 1 {
            push_wire_input(
                &mut host_255,
                &InputEvent {
                    kind: InputKind::Key,
                    flags: if i == 0 { 0 } else { K_KEY_FLAG_DOWN },
                    keycode: 0x04 + (i as u32 % 20),
                    timestamp_us: 2_000 + i as u64,
                    ..InputEvent::default()
                },
            );
        }
        push_wire_input(
            &mut host_255,
            &mt_event(InputKind::TouchMove, 0, false, 8_888),
        );
        push_wire_input(
            &mut host_255,
            &mt_event(InputKind::TouchMove, 1, true, 8_888),
        );
        assert_eq!(host_255.input_events.len(), K_MAX_QUEUED_INPUT_EVENTS - 1);
        assert_eq!(host_255.input_events_dropped, 2);
        assert!(host_255.input_resync_seq.is_none());
        assert!(host_255.key_resync_seq.is_none());
        let events_255 = host_255.take_input_events();
        assert_no_split_multitouch_frames(&events_255);
        assert!(events_255.iter().all(|e| e.kind != InputKind::TouchMove));
    }

    #[test]
    fn p1_03_mixed_mt_frame_preserves_touch_up_and_protects_key_up() {
        let mut host = streaming_host();
        // Queue starts with KeyUp(A), followed by 255 KeyDown events.
        push_wire_input(
            &mut host,
            &InputEvent {
                kind: InputKind::Key,
                flags: 0, // KeyUp(A)
                keycode: 0x04,
                timestamp_us: 100,
                ..InputEvent::default()
            },
        );
        for i in 1..K_MAX_QUEUED_INPUT_EVENTS {
            push_wire_input(
                &mut host,
                &InputEvent {
                    kind: InputKind::Key,
                    flags: K_KEY_FLAG_DOWN,
                    keycode: 0x05 + (i as u32 % 20),
                    timestamp_us: 100 + i as u64,
                    ..InputEvent::default()
                },
            );
        }
        // Mixed MT frame: [TouchMove, TouchUp(COMMIT)] must be admitted atomically,
        // skipping KeyUp(A) in Pass 2 and evicting 2 KeyDown events with ReleaseAll resync.
        push_wire_input(&mut host, &mt_event(InputKind::TouchMove, 0, false, 9_500));
        push_wire_input(&mut host, &mt_event(InputKind::TouchUp, 1, true, 9_500));

        assert_eq!(host.input_events.len(), K_MAX_QUEUED_INPUT_EVENTS);
        assert_eq!(host.input_events_dropped, 2);
        assert!(host.key_resync_seq.is_some());
        assert!(host.input_resync_seq.is_none());

        let events = host.take_input_events();
        assert!(events
            .iter()
            .any(|e| e.kind == InputKind::Key && (e.flags & K_KEY_FLAG_RELEASE_ALL) != 0));
        assert!(events.iter().any(|e| e.kind == InputKind::Key
            && (e.flags & K_KEY_FLAG_DOWN) == 0
            && e.keycode == 0x04));
        assert_eq!(events.iter().filter(|e| e.timestamp_us == 9_500).count(), 2);
        assert_no_split_multitouch_frames(&events);
    }

    #[test]
    fn p1_03_evicting_keyboard_lifecycle_protects_key_up_and_emits_release_all() {
        let mut host = streaming_host();
        // Put KeyUp(A) at slot 0, ReleaseAll at slot 1, and KeyDown events after.
        push_wire_input(
            &mut host,
            &InputEvent {
                kind: InputKind::Key,
                flags: 0, // KeyUp(A)
                keycode: 0x04,
                timestamp_us: 1,
                ..InputEvent::default()
            },
        );
        push_wire_input(
            &mut host,
            &InputEvent {
                kind: InputKind::Key,
                flags: K_KEY_FLAG_RELEASE_ALL,
                keycode: 0,
                timestamp_us: 2,
                ..InputEvent::default()
            },
        );
        push_wire_text(&mut host, "mid");
        for i in 2..K_MAX_QUEUED_INPUT_EVENTS {
            push_wire_input(
                &mut host,
                &InputEvent {
                    kind: InputKind::Key,
                    flags: K_KEY_FLAG_DOWN,
                    keycode: 0x05 + (i as u32 % 20),
                    timestamp_us: 100 + i as u64,
                    ..InputEvent::default()
                },
            );
        }
        // Incoming critical KeyDown forces Pass 2 eviction -> must skip KeyUp(A) & ReleaseAll,
        // evict the oldest KeyDown (ts=102), and emit ReleaseAll resync.
        push_wire_input(
            &mut host,
            &InputEvent {
                kind: InputKind::Key,
                flags: K_KEY_FLAG_DOWN,
                keycode: 0x1e,
                timestamp_us: 9_999,
                ..InputEvent::default()
            },
        );
        assert_eq!(host.input_events_dropped, 1);
        assert!(host.key_resync_seq.is_some());

        let ordered = host.take_ordered_input_and_text();
        for w in ordered.windows(2) {
            assert!(
                w[0].seq < w[1].seq,
                "ordered seq must be strictly increasing: {} !< {}",
                w[0].seq,
                w[1].seq
            );
        }
        // Original KeyUp(A), original ReleaseAll, text "mid", then synthesized ReleaseAll at evicted slot.
        assert_eq!(ordered[0].input.timestamp_us, 1);
        assert_eq!(ordered[1].input.timestamp_us, 2);
        assert!(ordered[2].is_text);
        assert_eq!(ordered[3].input.kind, InputKind::Key);
        assert_ne!(ordered[3].input.flags & K_KEY_FLAG_RELEASE_ALL, 0);
        assert!(ordered
            .iter()
            .all(|item| item.is_text || item.input.timestamp_us != 102));
        assert!(host.take_ordered_input_and_text().is_empty());

        // Also verify take_input_events() emits ReleaseAll when all queued events are KeyUp (Pass 3).
        let mut all_keyup_host = streaming_host();
        for i in 0..K_MAX_QUEUED_INPUT_EVENTS {
            push_wire_input(
                &mut all_keyup_host,
                &InputEvent {
                    kind: InputKind::Key,
                    flags: 0, // KeyUp
                    keycode: 0x04 + (i as u32 % 20),
                    timestamp_us: 500 + i as u64,
                    ..InputEvent::default()
                },
            );
        }
        push_wire_input(
            &mut all_keyup_host,
            &InputEvent {
                kind: InputKind::Key,
                flags: K_KEY_FLAG_DOWN,
                keycode: 0x04,
                timestamp_us: 8_000,
                ..InputEvent::default()
            },
        );
        let events = all_keyup_host.take_input_events();
        assert_eq!(events.len(), K_MAX_QUEUED_INPUT_EVENTS + 1);
        assert_eq!(events[0].kind, InputKind::Key);
        assert_ne!(events[0].flags & K_KEY_FLAG_RELEASE_ALL, 0);
        assert!(all_keyup_host.take_input_events().is_empty());
    }

    #[test]
    fn p1_04_key_repeat_and_consumer_flags_not_misclassified_as_multitouch_frame() {
        use crate::protocol::{K_KEY_FLAG_CONSUMER_PAGE, K_KEY_FLAG_REPEAT};

        for (label, flag) in [
            ("K_KEY_FLAG_REPEAT", K_KEY_FLAG_REPEAT),
            ("K_KEY_FLAG_CONSUMER_PAGE", K_KEY_FLAG_CONSUMER_PAGE),
        ] {
            let mut host = streaming_host();
            for i in 0..K_MAX_QUEUED_INPUT_EVENTS {
                push_wire_input(
                    &mut host,
                    &InputEvent {
                        kind: InputKind::Key,
                        flags: K_KEY_FLAG_DOWN | flag,
                        keycode: 0x04 + (i as u32 % 20),
                        timestamp_us: 1_000 + i as u64,
                        ..InputEvent::default()
                    },
                );
            }
            assert_eq!(host.input_events.len(), K_MAX_QUEUED_INPUT_EVENTS);

            // Push a 2-finger TouchMove frame: must NOT wipe the 256 keyboard events as one stalled MT frame.
            push_wire_input(&mut host, &mt_event(InputKind::TouchMove, 0, false, 9_000));
            push_wire_input(&mut host, &mt_event(InputKind::TouchMove, 1, true, 9_000));

            assert_eq!(
                host.input_events.len(),
                K_MAX_QUEUED_INPUT_EVENTS,
                "{label}: keyboard queue must not be wiped as an uncommitted MT frame"
            );
            assert_eq!(
                host.input_events_dropped, 2,
                "{label}: only the 2 incoming TouchMove contacts should be dropped"
            );
            assert!(
                host.input_resync_seq.is_none(),
                "{label}: unexpected touch resync"
            );
            assert!(
                host.key_resync_seq.is_none(),
                "{label}: unexpected key resync"
            );

            let events = host.take_input_events();
            assert_no_split_multitouch_frames(&events);
            assert_eq!(events.len(), K_MAX_QUEUED_INPUT_EVENTS);
            assert!(
                events.iter().all(|e| e.kind == InputKind::Key),
                "{label}: all 256 key events must survive intact"
            );
        }
    }

    #[test]
    fn p1_02_incomplete_multitouch_tail_preserved_across_pumps_and_expires_on_timeout() {
        let mut host = streaming_host();

        // Pump 1: deliver only the first contact (TouchUp, MT, no FRAME_COMMIT).
        push_wire_input(&mut host, &mt_event(InputKind::TouchUp, 0, false, 10_000));
        // Even if a text input arrives right after the uncommitted contact, it must
        // wait behind the held MT tail so ordered delivery never reorders events.
        push_wire_text(&mut host, "after_mt");

        let first_batch = host.take_ordered_input_and_text();
        assert!(
            first_batch.is_empty(),
            "uncommitted MT tail must NOT be delivered prematurely across pumps: {first_batch:?}"
        );
        assert_eq!(host.input_events.len(), 1);
        assert_eq!(host.text_input_messages.len(), 1);

        // Pump 2: deliver the committing second contact (TouchMove, MT | COMMIT),
        // followed by 254 critical key events filling the queue to capacity 256,
        // plus 2 extra pure TouchMove events that must not evict the committed
        // [TouchUp, TouchMove|COMMIT] critical frame.
        push_wire_input(&mut host, &mt_event(InputKind::TouchMove, 1, true, 10_000));
        for i in 0..(K_MAX_QUEUED_INPUT_EVENTS - 2) {
            push_wire_input(
                &mut host,
                &InputEvent {
                    kind: InputKind::Key,
                    flags: K_KEY_FLAG_DOWN,
                    keycode: 0x04 + (i as u32 % 26),
                    timestamp_us: 10_100 + i as u64,
                    ..InputEvent::default()
                },
            );
        }
        // Now queue holds 256 events: [TouchUp(2), TouchMove(1|COMMIT)] + 254 keys.
        // Push an overflowing 2-finger pure TouchMove frame -> must drop the incoming
        // pure move frame rather than evicting our committed TouchUp frame.
        push_wire_input(&mut host, &mt_event(InputKind::TouchMove, 0, false, 20_000));
        push_wire_input(&mut host, &mt_event(InputKind::TouchMove, 1, true, 20_000));

        let second_batch = host.take_ordered_input_and_text();
        let input_only: Vec<InputEvent> = second_batch
            .iter()
            .filter(|item| !item.is_text)
            .map(|item| item.input)
            .collect();
        assert_no_split_multitouch_frames(&input_only);
        assert_eq!(input_only.len(), K_MAX_QUEUED_INPUT_EVENTS);
        assert_eq!(input_only[0].kind, InputKind::TouchUp);
        assert_eq!(input_only[0].pointer_id, 0);
        assert!(!is_multi_touch_frame_commit(&input_only[0]));
        assert_eq!(input_only[1].kind, InputKind::TouchMove);
        assert_eq!(input_only[1].pointer_id, 1);
        assert!(is_multi_touch_frame_commit(&input_only[1]));
        let text_pos = second_batch
            .iter()
            .position(|item| item.is_text && item.text.text == "after_mt")
            .expect("held text input delivered after MT frame commits");
        assert!(text_pos >= 1);
        for pair in second_batch.windows(2) {
            assert!(
                pair[0].seq < pair[1].seq,
                "ordered seqs must stay monotonic"
            );
        }

        // Timeout recovery: an uncommitted MT tail stalled >= 50ms must be dropped
        // with a TouchCancel resync instead of hanging forever, AND its late suffix
        // (up to FRAME_COMMIT) must be discarded rather than re-injected.
        push_wire_input(&mut host, &mt_event(InputKind::TouchDown, 0, false, 30_000));
        assert!(host.take_input_events().is_empty());
        host.clock.advance_ns(K_INCOMPLETE_MT_TAIL_TIMEOUT_NS);
        let recovered = host.take_input_events();
        assert_eq!(recovered.len(), 1);
        assert_eq!(recovered[0].kind, InputKind::TouchCancel);
        assert!(host.input_events.is_empty());
        // Late suffix of the cancelled frame must NOT re-enter host injection queue.
        push_wire_input(&mut host, &mt_event(InputKind::TouchMove, 1, true, 30_000));
        assert!(
            host.take_input_events().is_empty(),
            "late suffix of timed-out MT frame must be discarded"
        );
        // Subsequent fresh complete 2-finger frame delivers normally.
        push_wire_input(&mut host, &mt_event(InputKind::TouchDown, 0, false, 31_000));
        push_wire_input(&mut host, &mt_event(InputKind::TouchMove, 1, true, 31_000));
        let fresh = host.take_input_events();
        assert_no_split_multitouch_frames(&fresh);
        assert_eq!(fresh.len(), 2);

        // Overflow staging timeout: fill queue with 256 critical keys so incoming MT
        // TouchMove enters `pending_overflow_mt_frame`, stall 500ms, verify timeout
        // cancels and discards the late committing contact too.
        let mut full_host = streaming_host();
        for i in 0..K_MAX_QUEUED_INPUT_EVENTS {
            push_wire_input(
                &mut full_host,
                &InputEvent {
                    kind: InputKind::Key,
                    flags: K_KEY_FLAG_DOWN,
                    keycode: 0x04 + (i as u32 % 26),
                    timestamp_us: 40_000 + i as u64,
                    ..InputEvent::default()
                },
            );
        }
        push_wire_input(
            &mut full_host,
            &mt_event(InputKind::TouchMove, 0, false, 50_000),
        );
        push_wire_input(
            &mut full_host,
            &mt_event(InputKind::TouchDown, 1, false, 50_000),
        );
        assert_eq!(full_host.pending_overflow_mt_frame.len(), 2);
        full_host.clock.advance_ns(500_000_000);
        let after_500ms = full_host.take_ordered_input_and_text();
        assert!(
            full_host.pending_overflow_mt_frame.is_empty(),
            "overflow staged MT frame must expire after 500ms"
        );
        assert!(
            after_500ms
                .iter()
                .any(|item| !item.is_text && item.input.kind == InputKind::TouchCancel),
            "expired overflow MT frame must emit TouchCancel"
        );
        // Late commit arriving after overflow expiration must be discarded cleanly.
        push_wire_input(
            &mut full_host,
            &mt_event(InputKind::TouchMove, 1, true, 50_000),
        );
        assert!(
            full_host.take_ordered_input_and_text().is_empty(),
            "late suffix of expired overflow MT frame must be discarded"
        );
    }

    #[test]
    fn p1_01_text_input_does_not_bypass_overflow_mt_timeout_or_split_uncommitted_frame() {
        // Scenario 1: 256 keys fill queue -> 2 uncommitted MT contacts enter overflow staging ->
        // drain keys -> wait 500ms -> insert text -> send late commit at 520ms ->
        // must emit TouchCancel + text, drop all 3 stale contacts, and deliver 0 stale touch events.
        let mut host = streaming_host();
        for i in 0..K_MAX_QUEUED_INPUT_EVENTS {
            push_wire_input(
                &mut host,
                &InputEvent {
                    kind: InputKind::Key,
                    flags: K_KEY_FLAG_DOWN,
                    keycode: 0x04 + (i as u32 % 26),
                    timestamp_us: 1_000 + i as u64,
                    ..InputEvent::default()
                },
            );
        }
        push_wire_input(&mut host, &mt_event(InputKind::TouchMove, 0, false, 2_000));
        push_wire_input(&mut host, &mt_event(InputKind::TouchDown, 1, false, 2_000));
        assert_eq!(host.pending_overflow_mt_frame.len(), 2);

        let drained_keys = host.take_ordered_input_and_text();
        assert_eq!(drained_keys.len(), K_MAX_QUEUED_INPUT_EVENTS);
        assert_eq!(host.pending_overflow_mt_frame.len(), 2);

        host.clock.advance_ns(500_000_000);
        push_wire_text(&mut host, "late_text");
        host.clock.advance_ns(20_000_000);
        push_wire_input(&mut host, &mt_event(InputKind::TouchMove, 1, true, 2_000));

        assert_eq!(
            host.input_events_dropped, 3,
            "all 3 contacts of expired overflow MT frame must be dropped even with interleaved text"
        );
        let out = host.take_ordered_input_and_text();
        assert_eq!(out.len(), 2, "expected TouchCancel + Text only: {out:?}");
        assert!(!out[0].is_text && out[0].input.kind == InputKind::TouchCancel);
        assert!(out[1].is_text && out[1].text.text == "late_text");
        assert!(out[0].seq < out[1].seq);

        // Scenario 2: Keep queue full -> uncommitted TouchMove enters overflow staging ->
        // insert text before timeout -> send committing TouchDown at 21ms ->
        // both TouchMove and TouchDown MUST be delivered intact as a whole 2-contact MT frame
        // (zero split, text does NOT overtake uncommitted MT frame).
        let mut host2 = streaming_host();
        for i in 0..K_MAX_QUEUED_INPUT_EVENTS {
            push_wire_input(
                &mut host2,
                &InputEvent {
                    kind: InputKind::Key,
                    flags: K_KEY_FLAG_DOWN,
                    keycode: 0x04 + (i as u32 % 26),
                    timestamp_us: 10_000 + i as u64,
                    ..InputEvent::default()
                },
            );
        }
        push_wire_input(
            &mut host2,
            &mt_event(InputKind::TouchMove, 0, false, 20_000),
        );
        assert_eq!(host2.pending_overflow_mt_frame.len(), 1);
        host2.clock.advance_ns(10_000_000);
        push_wire_text(&mut host2, "mid_text");
        assert_eq!(
            host2.pending_overflow_mt_frame.len(),
            1,
            "text arrival must NOT force-flush or drop uncommitted overflow MT contact"
        );
        assert_eq!(host2.input_events_dropped, 0);

        host2.clock.advance_ns(11_000_000);
        push_wire_input(&mut host2, &mt_event(InputKind::TouchDown, 1, true, 20_000));
        assert!(host2.pending_overflow_mt_frame.is_empty());

        let out2 = host2.take_ordered_input_and_text();
        let touch_events: Vec<InputEvent> = out2
            .iter()
            .filter(|item| !item.is_text && is_touch_input_kind(item.input.kind))
            .map(|item| item.input)
            .collect();
        assert_no_split_multitouch_frames(&touch_events);
        assert_eq!(
            touch_events.len(),
            2,
            "both TouchMove(0) and TouchDown(1|COMMIT) must survive intact: {touch_events:?}"
        );
        assert_eq!(touch_events[0].kind, InputKind::TouchMove);
        assert_eq!(touch_events[0].pointer_id, 0);
        assert_eq!(touch_events[1].kind, InputKind::TouchDown);
        assert_eq!(touch_events[1].pointer_id, 1);
        assert!(is_multi_touch_frame_commit(&touch_events[1]));
        assert!(out2
            .iter()
            .any(|item| item.is_text && item.text.text == "mid_text"));
        for pair in out2.windows(2) {
            assert!(
                pair[0].seq < pair[1].seq,
                "ordered seqs must stay strictly monotonic"
            );
        }
    }

    #[test]
    fn reconfiguring_awaiting_first_idr_accepts_video_paused_work_mode_immediately() {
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

        // Advance into Reconfiguring::AwaitingFirstIdr.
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
        host.io.drain_outbound_controls();

        // Switch to KeyboardTrackpad while awaiting IDR.
        let body = encode_set_work_mode(&SetWorkModeMessage {
            mode: WorkMode::KeyboardTrackpad,
            flags: 0,
        })
        .unwrap();
        host.io.push_control(ControlOpcode::SetWorkMode, 1, 0, body);
        host.pump();

        assert_eq!(host.state(), SessionState::Streaming);
        assert_eq!(host.work_mode(), WorkMode::KeyboardTrackpad);
        assert!(!host.capture_encoding_intent);
        assert!(host.pending_config_id.is_none());
        assert!(host.reconfiguration().is_none());
        assert!(host.retired_config_ids.contains(&2));
        let outbound = host.io.drain_outbound_controls();
        let ack = outbound
            .iter()
            .find(|(_, m)| m.opcode == ControlOpcode::SetWorkMode)
            .expect("SetWorkMode ACK must be sent");
        let decoded = decode_set_work_mode(&ack.1.body).unwrap();
        assert_eq!(decoded.mode, WorkMode::KeyboardTrackpad);
        assert_eq!(decoded.flags, K_WORK_MODE_FLAG_ACK);

        // Advancing well past the old IDR timeout must keep the session in Streaming
        // without aborting or retrying StreamCommit.
        clock.advance_ns(5_000_000_000);
        host.io
            .push_control(ControlOpcode::Heartbeat, 0, 0, Vec::new());
        host.pump();
        assert_eq!(host.state(), SessionState::Streaming);
        assert_eq!(host.work_mode(), WorkMode::KeyboardTrackpad);
        let late_outbound = host.io.drain_outbound_controls();
        assert!(late_outbound
            .iter()
            .all(|(_, m)| m.opcode != ControlOpcode::StreamCommit));
    }

    #[test]
    fn mouse_button_up_protected_and_button_down_eviction_emits_release_all_resync() {
        let mut host = streaming_host();
        // Fill queue with 1 ButtonDown, 1 ButtonUp, and remaining ButtonDown events.
        push_wire_input(
            &mut host,
            &InputEvent {
                kind: InputKind::Mouse,
                pointer_id: K_MOUSE_ACTION_BUTTON_DOWN,
                keycode: 1,
                ..InputEvent::default()
            },
        );
        push_wire_input(
            &mut host,
            &InputEvent {
                kind: InputKind::Mouse,
                pointer_id: K_MOUSE_ACTION_BUTTON_UP,
                keycode: 1,
                ..InputEvent::default()
            },
        );
        for i in 2..K_MAX_QUEUED_INPUT_EVENTS {
            push_wire_input(
                &mut host,
                &InputEvent {
                    kind: InputKind::Mouse,
                    pointer_id: K_MOUSE_ACTION_BUTTON_DOWN,
                    keycode: ((i % 5) + 1) as u32,
                    ..InputEvent::default()
                },
            );
        }
        assert_eq!(host.input_events.len(), K_MAX_QUEUED_INPUT_EVENTS);

        // Incoming ButtonDown must evict the oldest ButtonDown (Pass 2), protect ButtonUp,
        // and schedule a Mouse ReleaseAll resync event.
        push_wire_input(
            &mut host,
            &InputEvent {
                kind: InputKind::Mouse,
                pointer_id: K_MOUSE_ACTION_BUTTON_DOWN,
                keycode: 2,
                ..InputEvent::default()
            },
        );
        assert_eq!(host.input_events.len(), K_MAX_QUEUED_INPUT_EVENTS);
        assert!(host.mouse_resync_seq.is_some());
        assert!(host
            .input_events
            .iter()
            .any(|e| e.kind == InputKind::Mouse && e.pointer_id == K_MOUSE_ACTION_BUTTON_UP));

        let events = host.take_input_events();
        assert!(events
            .iter()
            .any(|e| e.kind == InputKind::Mouse && e.pointer_id == K_MOUSE_ACTION_RELEASE_ALL));
        assert!(host.mouse_resync_seq.is_none());
    }
}
