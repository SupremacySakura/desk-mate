//! Video queue recovery policy, stream-scoped LAN IDR coordinator, watchdogs,
//! jitter-aware frame pacer, and decoder jitter tracker.
//!
//! 1:1 Rust port of `apps/harmonyos-client/entry/src/main/cpp/video_recovery_policy.hpp`
//! and `DecoderJitterTracker` from `apps/android-client/app/src/main/cpp/video_decoder.hpp`.

use deskmate_transport::performance_diagnostics::RecoveryRequestSource;

pub const VIDEO_MAX_QUEUED_FRAMES: usize = 48;
pub const VIDEO_MIN_IDR_REQUEST_INTERVAL_NS: i64 = 2_000_000_000;
pub const LAN_RENDER_STALL_TIMEOUT_MS: i64 = 1500;
pub const LAN_WAITING_KEYFRAME_ESCALATION_MS: i64 = 2200;
pub const LAN_IDR_RESPONSE_WINDOW_MS: i64 = 800;
pub const LAN_KEYFRAME_DECODE_GRACE_MS: i64 = 300;
pub const DISPLAY_RENDER_DEAD_TIMEOUT_MS: i64 = 4000;
pub const DISPLAY_LOCAL_RECOVERY_GRACE_MS: i64 = 2500;
pub const DEFAULT_DECODER_JITTER_WINDOW_NS: i64 = 5_000_000_000;

#[repr(u8)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum IdrRequestResult {
    /// New `RequestIdr` queued by `DeviceSession`.
    Accepted = 0,
    /// `DeviceRecoveryGate` already active and retrying.
    Duplicate = 1,
    /// Session not `Streaming` / paused / no stream.
    #[default]
    InvalidState = 2,
    /// Suppressed by shared 2s new-request throttle.
    Throttled = 3,
    /// Same in-flight protocol recovery cycle already active.
    SuppressedInFlight = 4,
}

#[repr(u8)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum VideoPushDecision {
    #[default]
    Enqueue = 0,
    DropWaitingKeyframe = 1,
    DropOverflow = 2,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct VideoPushOutcome {
    pub decision: VideoPushDecision,
    pub clear_stale_queue: bool,
    pub stale_dropped: u64,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct VideoQueueRecoveryStats {
    pub frames_received: u64,
    pub frames_dropped_waiting_keyframe: u64,
    pub frames_dropped_superseded: u64,
    pub frames_submitted: u64,
    pub frames_rendered: u64,
    pub idr_requests_emitted: u64,
    pub waiting_for_keyframe: bool,
    pub deferred_idr_pending: bool,
}

/// Pure state machine for video decoder queue overflow, keyframe-wait dropping,
/// 2s IDR cooldown with deferred re-issuance, cancellation on recovery, and
/// IDR storm prevention.
#[derive(Debug, Clone)]
pub struct VideoQueueRecoveryPolicy {
    stats: VideoQueueRecoveryStats,
    last_idr_request_ns: i64,
    idr_request_ready: bool,
    lan_mode: bool,
    pending_idr_source: Option<RecoveryRequestSource>,
}

impl Default for VideoQueueRecoveryPolicy {
    fn default() -> Self {
        Self::new()
    }
}

impl VideoQueueRecoveryPolicy {
    #[must_use]
    pub const fn new() -> Self {
        Self {
            stats: VideoQueueRecoveryStats {
                frames_received: 0,
                frames_dropped_waiting_keyframe: 0,
                frames_dropped_superseded: 0,
                frames_submitted: 0,
                frames_rendered: 0,
                idr_requests_emitted: 0,
                waiting_for_keyframe: false,
                deferred_idr_pending: false,
            },
            last_idr_request_ns: 0,
            idr_request_ready: false,
            lan_mode: true,
            pending_idr_source: None,
        }
    }

    pub fn reset(
        &mut self,
        initial_waiting_for_keyframe: bool,
        initial_idr_request_ns: i64,
        lan_mode: bool,
        initial_source: RecoveryRequestSource,
    ) {
        self.stats = VideoQueueRecoveryStats {
            waiting_for_keyframe: initial_waiting_for_keyframe,
            ..VideoQueueRecoveryStats::default()
        };
        self.lan_mode = lan_mode;
        self.last_idr_request_ns = if lan_mode { initial_idr_request_ns } else { 0 };
        self.idr_request_ready = false;
        self.pending_idr_source = if initial_waiting_for_keyframe {
            Some(initial_source)
        } else {
            None
        };
    }

    pub fn sync_throttle_anchor(&mut self, anchor_ns: i64) {
        if self.lan_mode && anchor_ns > 0 {
            self.last_idr_request_ns = anchor_ns;
        }
    }

    /// Re-enter keyframe-wait state without clearing cumulative push counters.
    pub fn enter_waiting_for_keyframe(&mut self, now_ns: i64, source: RecoveryRequestSource) {
        self.stats.waiting_for_keyframe = true;
        if self.pending_idr_source.is_none() {
            self.pending_idr_source = Some(source);
        }
        if self.lan_mode {
            self.schedule_or_emit_idr(now_ns);
        } else if self.last_idr_request_ns == 0
            || now_ns - self.last_idr_request_ns >= VIDEO_MIN_IDR_REQUEST_INTERVAL_NS
        {
            self.last_idr_request_ns = now_ns;
            self.idr_request_ready = true;
        }
    }

    pub fn on_push(&mut self, queued_size: usize, now_ns: i64, keyframe: bool) -> VideoPushOutcome {
        let mut out = VideoPushOutcome::default();
        self.stats.frames_received += 1;
        if keyframe {
            self.stats.waiting_for_keyframe = false;
            self.pending_idr_source = None;
            if self.lan_mode {
                self.stats.deferred_idr_pending = false;
                self.idr_request_ready = false;
            }
            if queued_size > 0 {
                out.clear_stale_queue = true;
                out.stale_dropped = queued_size as u64;
                self.stats.frames_dropped_superseded += queued_size as u64;
            }
            self.stats.frames_submitted += 1;
            out.decision = VideoPushDecision::Enqueue;
            return out;
        }
        if self.stats.waiting_for_keyframe {
            self.stats.frames_dropped_waiting_keyframe += 1;
            if self.lan_mode {
                self.schedule_or_emit_idr(now_ns);
            }
            out.decision = VideoPushDecision::DropWaitingKeyframe;
            return out;
        }
        if queued_size >= VIDEO_MAX_QUEUED_FRAMES {
            self.stats.waiting_for_keyframe = true;
            self.stats.frames_dropped_waiting_keyframe += 1;
            self.pending_idr_source = Some(RecoveryRequestSource::QueueOverflow);
            if self.lan_mode {
                self.schedule_or_emit_idr(now_ns);
            } else if self.last_idr_request_ns == 0
                || now_ns - self.last_idr_request_ns >= VIDEO_MIN_IDR_REQUEST_INTERVAL_NS
            {
                self.last_idr_request_ns = now_ns;
                self.idr_request_ready = true;
            }
            out.decision = VideoPushDecision::DropOverflow;
            return out;
        }
        self.stats.frames_submitted += 1;
        out.decision = VideoPushDecision::Enqueue;
        out
    }

    #[must_use]
    pub fn has_pending_keyframe_request(&self, now_ns: i64, external_last_idr_ns: i64) -> bool {
        if !self.lan_mode {
            return self.idr_request_ready;
        }
        if !self.idr_request_ready && !self.stats.waiting_for_keyframe {
            return false;
        }
        self.cooldown_elapsed(now_ns, external_last_idr_ns)
    }

    #[must_use]
    pub const fn pending_keyframe_request_source(&self) -> RecoveryRequestSource {
        match self.pending_idr_source {
            Some(src) => src,
            None => RecoveryRequestSource::FirstFrame,
        }
    }

    #[must_use]
    pub const fn pending_idr_source(&self) -> Option<RecoveryRequestSource> {
        self.pending_idr_source
    }

    pub fn complete_keyframe_request(
        &mut self,
        now_ns: i64,
        result: IdrRequestResult,
        source: Option<RecoveryRequestSource>,
    ) {
        if let Some(src) = source {
            if self.stats.waiting_for_keyframe {
                self.pending_idr_source = Some(src);
            }
        }
        match result {
            IdrRequestResult::Accepted => {
                self.last_idr_request_ns = now_ns;
                self.idr_request_ready = false;
                self.stats.deferred_idr_pending = false;
                self.stats.idr_requests_emitted += 1;
            }
            IdrRequestResult::Duplicate | IdrRequestResult::SuppressedInFlight => {
                self.idr_request_ready = false;
                self.stats.deferred_idr_pending = false;
            }
            IdrRequestResult::InvalidState => {}
            IdrRequestResult::Throttled => {
                self.idr_request_ready = false;
                if self.stats.waiting_for_keyframe {
                    self.stats.deferred_idr_pending = true;
                }
            }
        }
    }

    /// Legacy single-step API preserved for USB `DrainVideo()`.
    pub fn consume_keyframe_request(&mut self, now_ns: i64) -> bool {
        if !self.lan_mode {
            if !self.idr_request_ready {
                return false;
            }
            self.idr_request_ready = false;
            self.stats.idr_requests_emitted += 1;
            return true;
        }
        if !self.has_pending_keyframe_request(now_ns, 0) {
            return false;
        }
        self.complete_keyframe_request(now_ns, IdrRequestResult::Accepted, None);
        true
    }

    pub fn on_frame_rendered(&mut self) {
        self.stats.frames_rendered += 1;
    }

    #[must_use]
    pub const fn stats(&self) -> VideoQueueRecoveryStats {
        self.stats
    }

    #[must_use]
    pub const fn last_idr_request_ns(&self) -> i64 {
        self.last_idr_request_ns
    }

    fn cooldown_elapsed(&self, now_ns: i64, external_last_idr_ns: i64) -> bool {
        let anchor_ns = if external_last_idr_ns > self.last_idr_request_ns {
            external_last_idr_ns
        } else {
            self.last_idr_request_ns
        };
        anchor_ns == 0 || now_ns - anchor_ns >= VIDEO_MIN_IDR_REQUEST_INTERVAL_NS
    }

    fn schedule_or_emit_idr(&mut self, now_ns: i64) {
        if self.idr_request_ready {
            return;
        }
        if self.cooldown_elapsed(now_ns, 0) {
            self.idr_request_ready = true;
            self.stats.deferred_idr_pending = false;
        } else {
            self.stats.deferred_idr_pending = true;
        }
    }
}

/// Shared cumulative decoder push counters + per-open waiting/deferred state.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct VideoDecoderPushCounters {
    pub frames_received: u64,
    pub frames_submitted: u64,
    pub frames_dropped: u64,
    pub idr_wait_rejects: u64,
    pub idr_cooldown_rejects: u64,
    pub queue_overflow_drops: u64,
    pub keyframe_superseded_drops: u64,
    pub frames_dropped_waiting_keyframe: u64,
    pub waiting_for_keyframe: bool,
    pub deferred_idr_pending: bool,
}

pub fn apply_video_decoder_push(
    policy: &mut VideoQueueRecoveryPolicy,
    counters: &mut VideoDecoderPushCounters,
    queued_size: usize,
    now_ns: i64,
    keyframe: bool,
    lan_mode: bool,
) -> VideoPushOutcome {
    let outcome = policy.on_push(queued_size, now_ns, keyframe);
    let policy_stats = policy.stats();
    counters.frames_received += 1;
    counters.waiting_for_keyframe = policy_stats.waiting_for_keyframe;
    counters.deferred_idr_pending = policy_stats.deferred_idr_pending;
    if outcome.clear_stale_queue && queued_size > 0 {
        let superseded = queued_size as u64;
        counters.frames_dropped += superseded;
        counters.keyframe_superseded_drops += superseded;
    }
    match outcome.decision {
        VideoPushDecision::DropWaitingKeyframe => {
            counters.frames_dropped += 1;
            counters.frames_dropped_waiting_keyframe += 1;
            counters.idr_wait_rejects += 1;
        }
        VideoPushDecision::DropOverflow => {
            counters.frames_dropped += 1;
            counters.frames_dropped_waiting_keyframe += 1;
            counters.queue_overflow_drops += 1;
            if !lan_mode && !policy.has_pending_keyframe_request(now_ns, 0) {
                counters.idr_cooldown_rejects += 1;
            }
        }
        VideoPushDecision::Enqueue => {
            counters.frames_submitted += 1;
        }
    }
    outcome
}

#[must_use]
pub fn map_decoder_recovery_reason(reason: Option<&str>) -> RecoveryRequestSource {
    match reason {
        Some("render_stall") | Some("lan_render_stall") => RecoveryRequestSource::RenderStall,
        Some("foreground_resume") => RecoveryRequestSource::ForegroundResume,
        _ => RecoveryRequestSource::DecoderError,
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct LanRecoveryCoordinatorStats {
    pub stream_id: u32,
    pub throttle_anchor_ns: i64,
    pub last_accepted_idr_ns: i64,
    pub response_window_until_ms: i64,
    pub protocol_recovery_in_flight: bool,
    pub active_recovery_id: Option<u32>,
    pub accepted_idr_requests: u64,
    pub duplicate_idr_requests: u64,
    pub invalid_state_idr_requests: u64,
    pub throttled_idr_requests: u64,
    pub suppressed_in_flight_checks: u64,
}

/// Stream-scoped LAN IDR coordinator surviving decoder rebuilds on the same stream.
#[derive(Debug, Clone, Default)]
pub struct LanVideoRecoveryCoordinator {
    stream_id: u32,
    throttle_anchor_ns: i64,
    last_accepted_idr_ns: i64,
    response_window_until_ms: i64,
    protocol_recovery_in_flight: bool,
    protocol_recovery_latched: bool,
    in_flight_grace_granted: bool,
    active_recovery_id: Option<u32>,
    keyframe_decode_grace_granted: bool,
    accepted_idr_requests: u64,
    duplicate_idr_requests: u64,
    invalid_state_idr_requests: u64,
    throttled_idr_requests: u64,
    suppressed_in_flight_checks: u64,
}

impl LanVideoRecoveryCoordinator {
    #[must_use]
    pub const fn new() -> Self {
        Self {
            stream_id: 0,
            throttle_anchor_ns: 0,
            last_accepted_idr_ns: 0,
            response_window_until_ms: 0,
            protocol_recovery_in_flight: false,
            protocol_recovery_latched: false,
            in_flight_grace_granted: false,
            active_recovery_id: None,
            keyframe_decode_grace_granted: false,
            accepted_idr_requests: 0,
            duplicate_idr_requests: 0,
            invalid_state_idr_requests: 0,
            throttled_idr_requests: 0,
            suppressed_in_flight_checks: 0,
        }
    }

    pub fn reset(&mut self) {
        *self = Self::new();
    }

    pub fn on_decoder_opened(&mut self, stream_id: u32, open_now_ns: i64) {
        if stream_id != self.stream_id || stream_id == 0 {
            self.stream_id = stream_id;
            self.throttle_anchor_ns = open_now_ns;
            self.last_accepted_idr_ns = 0;
            self.response_window_until_ms = 0;
            self.protocol_recovery_in_flight = false;
            self.protocol_recovery_latched = false;
            self.in_flight_grace_granted = false;
            self.active_recovery_id = None;
            self.keyframe_decode_grace_granted = false;
            return;
        }
        if self.throttle_anchor_ns == 0 {
            self.throttle_anchor_ns = open_now_ns;
        }
        self.keyframe_decode_grace_granted = false;
    }

    pub fn sync_protocol_recovery_state(&mut self, recovery_gated: bool, recovery_id: Option<u32>) {
        if !recovery_gated {
            self.protocol_recovery_in_flight = false;
            self.protocol_recovery_latched = false;
            self.in_flight_grace_granted = false;
            self.active_recovery_id = None;
            return;
        }
        self.protocol_recovery_in_flight = true;
        if let (Some(active), Some(incoming)) = (self.active_recovery_id, recovery_id) {
            if active != incoming {
                self.protocol_recovery_latched = false;
                self.in_flight_grace_granted = false;
                self.active_recovery_id = Some(incoming);
            }
        }
    }

    pub fn bind_accepted_recovery_id(&mut self, recovery_id: Option<u32>) {
        self.protocol_recovery_in_flight = true;
        self.protocol_recovery_latched = true;
        self.in_flight_grace_granted = true;
        self.active_recovery_id = recovery_id;
    }

    /// Observes an active protocol recovery gate. Returns `true` ONLY on the first
    /// observation of this recovery cycle so the caller logs once.
    pub fn observe_active_protocol_recovery(
        &mut self,
        recovery_id: Option<u32>,
        now_ns: i64,
    ) -> bool {
        self.sync_protocol_recovery_state(true, recovery_id);
        self.suppressed_in_flight_checks += 1;
        if self.protocol_recovery_latched {
            return false;
        }
        self.protocol_recovery_latched = true;
        self.active_recovery_id = recovery_id;
        let now_ms = now_ns / 1_000_000;
        if !self.in_flight_grace_granted
            && (self.response_window_until_ms == 0 || now_ms >= self.response_window_until_ms)
        {
            self.in_flight_grace_granted = true;
            self.response_window_until_ms = now_ms + LAN_IDR_RESPONSE_WINDOW_MS;
        }
        true
    }

    #[must_use]
    pub const fn can_request_new_idr(&self, now_ns: i64) -> bool {
        self.throttle_anchor_ns == 0
            || now_ns - self.throttle_anchor_ns >= VIDEO_MIN_IDR_REQUEST_INTERVAL_NS
    }

    pub fn record_idr_attempt(&mut self, now_ns: i64, result: IdrRequestResult) {
        let now_ms = now_ns / 1_000_000;
        match result {
            IdrRequestResult::Accepted => {
                self.throttle_anchor_ns = now_ns;
                self.last_accepted_idr_ns = now_ns;
                self.response_window_until_ms = now_ms + LAN_IDR_RESPONSE_WINDOW_MS;
                self.protocol_recovery_in_flight = true;
                self.protocol_recovery_latched = true;
                self.in_flight_grace_granted = true;
                self.keyframe_decode_grace_granted = false;
                self.accepted_idr_requests += 1;
            }
            IdrRequestResult::Duplicate => {
                self.protocol_recovery_in_flight = true;
                self.protocol_recovery_latched = true;
                self.duplicate_idr_requests += 1;
                if !self.in_flight_grace_granted
                    && (self.response_window_until_ms == 0
                        || now_ms >= self.response_window_until_ms)
                {
                    self.in_flight_grace_granted = true;
                    self.response_window_until_ms = now_ms + LAN_IDR_RESPONSE_WINDOW_MS;
                }
            }
            IdrRequestResult::InvalidState => {
                self.invalid_state_idr_requests += 1;
            }
            IdrRequestResult::Throttled => {
                self.throttled_idr_requests += 1;
            }
            IdrRequestResult::SuppressedInFlight => {
                self.suppressed_in_flight_checks += 1;
            }
        }
    }

    pub fn on_keyframe_enqueued(&mut self, now_ms: i64, was_waiting_for_keyframe: bool) {
        if was_waiting_for_keyframe && !self.keyframe_decode_grace_granted {
            self.keyframe_decode_grace_granted = true;
            let decode_until = now_ms + LAN_KEYFRAME_DECODE_GRACE_MS;
            if decode_until > self.response_window_until_ms {
                self.response_window_until_ms = decode_until;
            }
        }
    }

    pub fn on_frame_rendered(&mut self) {
        self.response_window_until_ms = 0;
        self.keyframe_decode_grace_granted = false;
    }

    #[must_use]
    pub const fn throttle_anchor_ns(&self) -> i64 {
        self.throttle_anchor_ns
    }

    #[must_use]
    pub const fn response_window_until_ms(&self) -> i64 {
        self.response_window_until_ms
    }

    #[must_use]
    pub const fn protocol_recovery_in_flight(&self) -> bool {
        self.protocol_recovery_in_flight
    }

    #[must_use]
    pub const fn stats(&self) -> LanRecoveryCoordinatorStats {
        LanRecoveryCoordinatorStats {
            stream_id: self.stream_id,
            throttle_anchor_ns: self.throttle_anchor_ns,
            last_accepted_idr_ns: self.last_accepted_idr_ns,
            response_window_until_ms: self.response_window_until_ms,
            protocol_recovery_in_flight: self.protocol_recovery_in_flight,
            active_recovery_id: self.active_recovery_id,
            accepted_idr_requests: self.accepted_idr_requests,
            duplicate_idr_requests: self.duplicate_idr_requests,
            invalid_state_idr_requests: self.invalid_state_idr_requests,
            throttled_idr_requests: self.throttled_idr_requests,
            suppressed_in_flight_checks: self.suppressed_in_flight_checks,
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct LanIdrRequestOutcome {
    pub result: IdrRequestResult,
    pub called_session: bool,
    pub should_log: bool,
}

pub fn execute_lan_idr_request<F, R>(
    coordinator: &mut LanVideoRecoveryCoordinator,
    now_ns: i64,
    is_streaming: bool,
    recovery_gated: bool,
    recovery_id: Option<u32>,
    mut request_idr_fn: F,
    mut read_recovery_id_fn: R,
) -> LanIdrRequestOutcome
where
    F: FnMut() -> IdrRequestResult,
    R: FnMut() -> Option<u32>,
{
    coordinator.sync_protocol_recovery_state(recovery_gated, recovery_id);
    if !is_streaming {
        coordinator.record_idr_attempt(now_ns, IdrRequestResult::InvalidState);
        return LanIdrRequestOutcome {
            result: IdrRequestResult::InvalidState,
            called_session: false,
            should_log: false,
        };
    }
    if recovery_gated {
        let first_observation = coordinator.observe_active_protocol_recovery(recovery_id, now_ns);
        return LanIdrRequestOutcome {
            result: IdrRequestResult::SuppressedInFlight,
            called_session: false,
            should_log: first_observation,
        };
    }
    if !coordinator.can_request_new_idr(now_ns) {
        coordinator.record_idr_attempt(now_ns, IdrRequestResult::Throttled);
        return LanIdrRequestOutcome {
            result: IdrRequestResult::Throttled,
            called_session: false,
            should_log: false,
        };
    }
    let result = request_idr_fn();
    coordinator.record_idr_attempt(now_ns, result);
    if matches!(
        result,
        IdrRequestResult::Accepted | IdrRequestResult::Duplicate
    ) {
        coordinator.bind_accepted_recovery_id(read_recovery_id_fn());
    }
    LanIdrRequestOutcome {
        result,
        called_session: true,
        should_log: true,
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct LanIdrAccountingOutcome {
    pub request: LanIdrRequestOutcome,
    pub observed_recovery: bool,
    pub counted_session_reject: bool,
    pub observed_recovery_id: u32,
}

#[allow(clippy::too_many_arguments)]
pub fn execute_lan_idr_request_with_accounting<F, R, O, I>(
    coordinator: &mut LanVideoRecoveryCoordinator,
    now_ns: i64,
    is_streaming: bool,
    recovery_gated: bool,
    recovery_id: Option<u32>,
    obs_source: RecoveryRequestSource,
    request_idr_fn: F,
    mut read_recovery_id_fn: R,
    mut observe_recovery_fn: O,
    mut increment_reject_fn: I,
) -> LanIdrAccountingOutcome
where
    F: FnMut() -> IdrRequestResult,
    R: FnMut() -> Option<u32>,
    O: FnMut(RecoveryRequestSource, u32, u64) -> bool,
    I: FnMut(),
{
    let mut out = LanIdrAccountingOutcome {
        request: execute_lan_idr_request(
            coordinator,
            now_ns,
            is_streaming,
            recovery_gated,
            recovery_id,
            request_idr_fn,
            &mut read_recovery_id_fn,
        ),
        ..LanIdrAccountingOutcome::default()
    };
    if out.request.called_session {
        if out.request.result == IdrRequestResult::Accepted {
            if let Some(accepted_id) = read_recovery_id_fn() {
                if accepted_id != 0 {
                    out.observed_recovery =
                        observe_recovery_fn(obs_source, accepted_id, now_ns as u64);
                    if out.observed_recovery {
                        out.observed_recovery_id = accepted_id;
                    }
                }
            }
        } else if matches!(
            out.request.result,
            IdrRequestResult::Duplicate | IdrRequestResult::InvalidState
        ) {
            increment_reject_fn();
            out.counted_session_reject = true;
        }
    }
    out
}

#[repr(u8)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum LanRecoveryAction {
    #[default]
    None = 0,
    RequestIdr = 1,
    RecoverDecoder = 2,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct LanWatchdogSample {
    pub now_ms: i64,
    pub is_streaming: bool,
    pub is_video_work_mode: bool,
    pub surface_attached: bool,
    pub is_background: bool,
    pub work_mode: i32,
    pub stream_id: u32,
    pub frames_received: u64,
    pub frames_dropped_waiting_keyframe: u64,
    pub frames_submitted: u64,
    pub frames_rendered: u64,
    pub lan_unrecoverable: u64,
    pub waiting_for_keyframe: bool,
    pub deferred_idr_pending: bool,
    pub idr_response_window_until_ms: i64,
}

impl Default for LanWatchdogSample {
    fn default() -> Self {
        Self {
            now_ms: 0,
            is_streaming: false,
            is_video_work_mode: true,
            surface_attached: false,
            is_background: false,
            work_mode: 1,
            stream_id: 1,
            frames_received: 0,
            frames_dropped_waiting_keyframe: 0,
            frames_submitted: 0,
            frames_rendered: 0,
            lan_unrecoverable: 0,
            waiting_for_keyframe: false,
            deferred_idr_pending: false,
            idr_response_window_until_ms: 0,
        }
    }
}

/// Progress-aware LAN local recovery watchdog.
#[derive(Debug, Clone, Copy, Default)]
pub struct LanStallRecoveryWatchdog {
    initialized: bool,
    stall_since_ms: i64,
    last_work_mode: i32,
    last_stream_id: u32,
    last_rendered: u64,
    last_received: u64,
    last_submitted: u64,
    last_waiting_drops: u64,
    last_unrecoverable: u64,
}

impl LanStallRecoveryWatchdog {
    #[must_use]
    pub const fn new() -> Self {
        Self {
            initialized: false,
            stall_since_ms: 0,
            last_work_mode: 0,
            last_stream_id: 0,
            last_rendered: 0,
            last_received: 0,
            last_submitted: 0,
            last_waiting_drops: 0,
            last_unrecoverable: 0,
        }
    }

    pub fn reset(&mut self, now_ms: i64) {
        self.initialized = false;
        self.stall_since_ms = now_ms;
        self.last_work_mode = 0;
        self.last_stream_id = 0;
        self.last_rendered = 0;
        self.last_received = 0;
        self.last_submitted = 0;
        self.last_waiting_drops = 0;
        self.last_unrecoverable = 0;
    }

    pub fn evaluate(&mut self, sample: &LanWatchdogSample) -> LanRecoveryAction {
        let eligible = sample.is_streaming
            && sample.is_video_work_mode
            && sample.surface_attached
            && !sample.is_background;
        if !self.initialized
            || !eligible
            || sample.work_mode != self.last_work_mode
            || sample.stream_id != self.last_stream_id
        {
            self.sync_baseline(sample);
            return LanRecoveryAction::None;
        }

        if sample.frames_rendered != self.last_rendered {
            self.sync_baseline(sample);
            return LanRecoveryAction::None;
        }

        if sample.frames_received < self.last_received {
            self.last_received = sample.frames_received;
        }
        if sample.frames_submitted < self.last_submitted {
            self.last_submitted = sample.frames_submitted;
        }
        if sample.frames_dropped_waiting_keyframe < self.last_waiting_drops {
            self.last_waiting_drops = sample.frames_dropped_waiting_keyframe;
        }
        if sample.lan_unrecoverable < self.last_unrecoverable {
            self.last_unrecoverable = sample.lan_unrecoverable;
        }

        let has_activity = sample.frames_submitted > self.last_submitted
            || sample.frames_received > self.last_received
            || sample.frames_dropped_waiting_keyframe > self.last_waiting_drops
            || sample.lan_unrecoverable > self.last_unrecoverable;
        if !has_activity {
            self.stall_since_ms = sample.now_ms;
            return LanRecoveryAction::None;
        }

        if sample.idr_response_window_until_ms > 0
            && sample.now_ms < sample.idr_response_window_until_ms
        {
            return LanRecoveryAction::None;
        }

        let stalled_ms = sample.now_ms - self.stall_since_ms;
        if sample.waiting_for_keyframe && sample.deferred_idr_pending {
            if stalled_ms >= LAN_WAITING_KEYFRAME_ESCALATION_MS {
                self.sync_baseline(sample);
                return LanRecoveryAction::RecoverDecoder;
            }
            return LanRecoveryAction::None;
        }

        if stalled_ms >= LAN_RENDER_STALL_TIMEOUT_MS {
            self.sync_baseline(sample);
            return LanRecoveryAction::RecoverDecoder;
        }
        LanRecoveryAction::None
    }

    fn sync_baseline(&mut self, sample: &LanWatchdogSample) {
        self.initialized = true;
        self.stall_since_ms = sample.now_ms;
        self.last_work_mode = sample.work_mode;
        self.last_stream_id = sample.stream_id;
        self.last_rendered = sample.frames_rendered;
        self.last_received = sample.frames_received;
        self.last_submitted = sample.frames_submitted;
        self.last_waiting_drops = sample.frames_dropped_waiting_keyframe;
        self.last_unrecoverable = sample.lan_unrecoverable;
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct LanDecoderRebuildOutcome {
    pub reopened: bool,
    pub idr_request_time_ns: i64,
    pub idr_result: IdrRequestResult,
}

pub fn execute_lan_decoder_rebuild<C, R, S, I, Q>(
    watchdog: &mut LanStallRecoveryWatchdog,
    mut clock_ns_fn: C,
    mut reopen_decoder_fn: R,
    mut is_streaming_fn: S,
    mut request_idr_fn: I,
    mut complete_queue_fn: Q,
) -> LanDecoderRebuildOutcome
where
    C: FnMut() -> i64,
    R: FnMut() -> bool,
    S: FnMut() -> bool,
    I: FnMut(i64) -> IdrRequestResult,
    Q: FnMut(i64, IdrRequestResult),
{
    let reopened = reopen_decoder_fn();
    let post_reopen_now_ns = clock_ns_fn();
    let mut out = LanDecoderRebuildOutcome {
        reopened,
        idr_request_time_ns: post_reopen_now_ns,
        idr_result: IdrRequestResult::InvalidState,
    };
    watchdog.reset(post_reopen_now_ns / 1_000_000);
    if out.reopened && is_streaming_fn() {
        out.idr_result = request_idr_fn(post_reopen_now_ns);
        complete_queue_fn(post_reopen_now_ns, out.idr_result);
    }
    out
}

#[repr(u8)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum DisplayWatchdogAction {
    #[default]
    None = 0,
    TriggerReconnect = 1,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct DisplayWatchdogSample {
    pub now_ms: i64,
    pub is_lan_transport: bool,
    pub is_streaming: bool,
    pub in_foreground_with_surface: bool,
    pub work_mode: i32,
    pub fps: i32,
    pub frames_received: u64,
    pub frames_dropped_waiting_keyframe: u64,
    pub frames_submitted: u64,
    pub frames_rendered: u64,
    pub lan_unrecoverable: u64,
    pub decoder_recoveries: u64,
    pub waiting_for_keyframe: bool,
}

impl Default for DisplayWatchdogSample {
    fn default() -> Self {
        Self {
            now_ms: 0,
            is_lan_transport: true,
            is_streaming: false,
            in_foreground_with_surface: false,
            work_mode: 1,
            fps: 0,
            frames_received: 0,
            frames_dropped_waiting_keyframe: 0,
            frames_submitted: 0,
            frames_rendered: 0,
            lan_unrecoverable: 0,
            decoder_recoveries: 0,
            waiting_for_keyframe: false,
        }
    }
}

/// Mirrors `DisplayRecoveryWatchdog` policy prioritizing bounded local recovery on LAN.
#[derive(Debug, Clone, Copy, Default)]
pub struct DisplayRecoveryWatchdog {
    last_rendered: u64,
    last_received: u64,
    last_submitted: u64,
    last_waiting_drops: u64,
    last_unrecoverable: u64,
    last_work_mode: i32,
    last_decoder_recoveries: u64,
    last_render_progress_at_ms: i64,
    local_recovery_grace_until_ms: i64,
    local_recovery_grace_used: bool,
}

impl DisplayRecoveryWatchdog {
    #[must_use]
    pub const fn new() -> Self {
        Self {
            last_rendered: 0,
            last_received: 0,
            last_submitted: 0,
            last_waiting_drops: 0,
            last_unrecoverable: 0,
            last_work_mode: 0,
            last_decoder_recoveries: 0,
            last_render_progress_at_ms: 0,
            local_recovery_grace_until_ms: 0,
            local_recovery_grace_used: false,
        }
    }

    pub fn reset(&mut self, now_ms: i64) {
        *self = Self {
            last_render_progress_at_ms: now_ms,
            ..Self::new()
        };
    }

    pub fn evaluate(&mut self, sample: &DisplayWatchdogSample) -> DisplayWatchdogAction {
        let is_video_mode = sample.work_mode != 2 && sample.work_mode != 4;
        let mode_changed = self.last_work_mode != 0 && sample.work_mode != self.last_work_mode;
        self.last_work_mode = sample.work_mode;

        if sample.decoder_recoveries > self.last_decoder_recoveries {
            self.last_decoder_recoveries = sample.decoder_recoveries;
            if sample.is_lan_transport && sample.is_streaming && !self.local_recovery_grace_used {
                self.local_recovery_grace_used = true;
                self.local_recovery_grace_until_ms =
                    sample.now_ms + DISPLAY_LOCAL_RECOVERY_GRACE_MS;
            }
        } else if sample.decoder_recoveries < self.last_decoder_recoveries {
            self.last_decoder_recoveries = sample.decoder_recoveries;
        }

        if sample.frames_rendered > 0 && sample.frames_rendered != self.last_rendered {
            self.sync_progress(sample, true);
            return DisplayWatchdogAction::None;
        }

        if self.last_render_progress_at_ms == 0
            || !sample.in_foreground_with_surface
            || !sample.is_streaming
            || !is_video_mode
            || mode_changed
        {
            self.sync_progress(sample, !sample.is_streaming);
            return DisplayWatchdogAction::None;
        }

        if sample.frames_received < self.last_received {
            self.last_received = sample.frames_received;
        }
        if sample.frames_submitted < self.last_submitted {
            self.last_submitted = sample.frames_submitted;
        }
        if sample.frames_dropped_waiting_keyframe < self.last_waiting_drops {
            self.last_waiting_drops = sample.frames_dropped_waiting_keyframe;
        }
        if sample.lan_unrecoverable < self.last_unrecoverable {
            self.last_unrecoverable = sample.lan_unrecoverable;
        }

        let has_activity = sample.frames_received > self.last_received
            || (sample.is_lan_transport
                && (sample.frames_submitted > self.last_submitted
                    || sample.frames_dropped_waiting_keyframe > self.last_waiting_drops
                    || sample.lan_unrecoverable > self.last_unrecoverable));
        if !has_activity {
            self.last_render_progress_at_ms = sample.now_ms;
            return DisplayWatchdogAction::None;
        }

        let in_local_recovery_grace = sample.is_lan_transport
            && self.local_recovery_grace_until_ms > 0
            && sample.now_ms < self.local_recovery_grace_until_ms;
        if sample.fps == 0
            && !in_local_recovery_grace
            && (sample.now_ms - self.last_render_progress_at_ms) >= DISPLAY_RENDER_DEAD_TIMEOUT_MS
        {
            return DisplayWatchdogAction::TriggerReconnect;
        }
        DisplayWatchdogAction::None
    }

    fn sync_progress(&mut self, sample: &DisplayWatchdogSample, clear_grace: bool) {
        self.last_rendered = sample.frames_rendered;
        self.last_received = sample.frames_received;
        self.last_submitted = sample.frames_submitted;
        self.last_waiting_drops = sample.frames_dropped_waiting_keyframe;
        self.last_unrecoverable = sample.lan_unrecoverable;
        self.last_render_progress_at_ms = sample.now_ms;
        if clear_grace {
            self.local_recovery_grace_until_ms = 0;
            self.local_recovery_grace_used = false;
        }
    }
}

/// Lightweight jitter-aware frame pacer for scheduled decoder output presentation.
/// - USB mode (`!lan_mode`): exact 30% anti-collapse spacing, capped at <= 0.5 period ahead.
/// - LAN/Wireless mode (`lan_mode`):
///   - `queued_depth <= 2`: smooth step = 75% * period, capped at <= 1.0 period ahead.
///   - `queued_depth >= 3`: catch-up step = 45% * period, capped at <= 0.5 period ahead.
///   - Stale target (`> 4 * period` elapsed) resets cleanly to `now_ns`.
#[derive(Debug, Clone, Copy, Default)]
pub struct LanFramePacer {
    last_render_target_ns: i64,
}

impl LanFramePacer {
    #[must_use]
    pub const fn new() -> Self {
        Self {
            last_render_target_ns: 0,
        }
    }

    pub fn reset(&mut self) {
        self.last_render_target_ns = 0;
    }

    pub fn next_render_target_ns(
        &mut self,
        now_ns: i64,
        frame_rate_hz: f64,
        lan_mode: bool,
        queued_depth: usize,
    ) -> i64 {
        let period_ns = (1_000_000_000.0 / frame_rate_hz.max(30.0)).round() as i64;

        if !lan_mode {
            let min_step_ns = (period_ns * 30) / 100;
            let mut target_ns = now_ns;
            if self.last_render_target_ns > 0
                && target_ns < self.last_render_target_ns + min_step_ns
            {
                target_ns = (self.last_render_target_ns + min_step_ns).min(now_ns + period_ns / 2);
            }
            self.last_render_target_ns = target_ns;
            return target_ns;
        }

        if self.last_render_target_ns <= 0 || now_ns - self.last_render_target_ns > 4 * period_ns {
            self.last_render_target_ns = now_ns;
            return now_ns;
        }

        let catch_up = queued_depth >= 3;
        let step_ns = if catch_up {
            (period_ns * 45) / 100
        } else {
            (period_ns * 75) / 100
        };
        let max_ahead_ns = if catch_up { period_ns / 2 } else { period_ns };

        let mut target_ns = now_ns;
        if now_ns < self.last_render_target_ns + step_ns {
            target_ns = (self.last_render_target_ns + step_ns).min(now_ns + max_ahead_ns);
        }
        if target_ns < now_ns {
            target_ns = now_ns;
        }
        self.last_render_target_ns = target_ns;
        target_ns
    }

    #[must_use]
    pub const fn last_render_target_ns(&self) -> i64 {
        self.last_render_target_ns
    }
}

/// Snapshot emitted by [`DecoderJitterTracker`].
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct DecoderJitterSnapshot {
    pub target_frame_rate: f64,
    pub fps_5s: f64,
    pub push_max_gap_ms: f64,
    pub push_avg_gap_ms: f64,
    pub out_min_gap_ms: f64,
    pub out_avg_gap_ms: f64,
    pub out_max_gap_ms: f64,
    pub frames_5s: u64,
    pub push_jitter_2x_frames: u64,
    pub push_jitter_3x_frames: u64,
    pub out_jitter_2x_frames: u64,
    pub out_jitter_3x_frames: u64,
    pub win_push_max_gap_ms: f64,
    pub win_out_min_gap_ms: f64,
    pub win_out_avg_gap_ms: f64,
    pub win_out_max_gap_ms: f64,
    pub win_frames: u64,
    pub win_push_jitter_2x_frames: u64,
    pub win_push_jitter_3x_frames: u64,
    pub win_out_jitter_2x_frames: u64,
    pub win_out_jitter_3x_frames: u64,
}

impl Default for DecoderJitterSnapshot {
    fn default() -> Self {
        Self {
            target_frame_rate: 60.0,
            fps_5s: 0.0,
            push_max_gap_ms: 0.0,
            push_avg_gap_ms: 0.0,
            out_min_gap_ms: 0.0,
            out_avg_gap_ms: 0.0,
            out_max_gap_ms: 0.0,
            frames_5s: 0,
            push_jitter_2x_frames: 0,
            push_jitter_3x_frames: 0,
            out_jitter_2x_frames: 0,
            out_jitter_3x_frames: 0,
            win_push_max_gap_ms: 0.0,
            win_out_min_gap_ms: 0.0,
            win_out_avg_gap_ms: 0.0,
            win_out_max_gap_ms: 0.0,
            win_frames: 0,
            win_push_jitter_2x_frames: 0,
            win_push_jitter_3x_frames: 0,
            win_out_jitter_2x_frames: 0,
            win_out_jitter_3x_frames: 0,
        }
    }
}

/// Pure observation tracker for decoder push/output frame-interval jitter
/// (5s completed window + current active window).
#[derive(Debug, Clone, Copy)]
pub struct DecoderJitterTracker {
    window_ns: i64,
    target_frame_rate: f64,
    target_interval_ns: i64,
    last_push_ns: i64,
    last_out_ns: i64,
    win_start_ns: i64,
    win_frames: u64,
    win_push_sum_ns: i64,
    win_push_gap_count: u64,
    win_push_max_ns: i64,
    win_push_jitter_2x: u64,
    win_push_jitter_3x: u64,
    win_out_min_ns: i64,
    win_out_max_ns: i64,
    win_out_sum_ns: i64,
    win_out_gap_count: u64,
    win_out_jitter_2x: u64,
    win_out_jitter_3x: u64,
    completed: DecoderJitterSnapshot,
}

impl Default for DecoderJitterTracker {
    fn default() -> Self {
        Self::new(DEFAULT_DECODER_JITTER_WINDOW_NS)
    }
}

impl DecoderJitterTracker {
    #[must_use]
    pub const fn new(window_ns: i64) -> Self {
        Self {
            window_ns: if window_ns > 0 {
                window_ns
            } else {
                DEFAULT_DECODER_JITTER_WINDOW_NS
            },
            target_frame_rate: 60.0,
            target_interval_ns: 16_666_667,
            last_push_ns: 0,
            last_out_ns: 0,
            win_start_ns: 0,
            win_frames: 0,
            win_push_sum_ns: 0,
            win_push_gap_count: 0,
            win_push_max_ns: 0,
            win_push_jitter_2x: 0,
            win_push_jitter_3x: 0,
            win_out_min_ns: 0,
            win_out_max_ns: 0,
            win_out_sum_ns: 0,
            win_out_gap_count: 0,
            win_out_jitter_2x: 0,
            win_out_jitter_3x: 0,
            completed: DecoderJitterSnapshot {
                target_frame_rate: 60.0,
                fps_5s: 0.0,
                push_max_gap_ms: 0.0,
                push_avg_gap_ms: 0.0,
                out_min_gap_ms: 0.0,
                out_avg_gap_ms: 0.0,
                out_max_gap_ms: 0.0,
                frames_5s: 0,
                push_jitter_2x_frames: 0,
                push_jitter_3x_frames: 0,
                out_jitter_2x_frames: 0,
                out_jitter_3x_frames: 0,
                win_push_max_gap_ms: 0.0,
                win_out_min_gap_ms: 0.0,
                win_out_avg_gap_ms: 0.0,
                win_out_max_gap_ms: 0.0,
                win_frames: 0,
                win_push_jitter_2x_frames: 0,
                win_push_jitter_3x_frames: 0,
                win_out_jitter_2x_frames: 0,
                win_out_jitter_3x_frames: 0,
            },
        }
    }

    pub fn reset(&mut self, target_frame_rate: f64) {
        self.target_frame_rate = if target_frame_rate > 1.0 {
            target_frame_rate
        } else {
            60.0
        };
        self.target_interval_ns = (1_000_000_000.0 / self.target_frame_rate).round() as i64;
        self.last_push_ns = 0;
        self.last_out_ns = 0;
        self.win_start_ns = 0;
        self.reset_window_accumulators();
        self.completed = DecoderJitterSnapshot {
            target_frame_rate: self.target_frame_rate,
            ..DecoderJitterSnapshot::default()
        };
    }

    pub fn on_push(&mut self, now_ns: i64) {
        if self.last_push_ns > 0 && now_ns > self.last_push_ns {
            let gap = now_ns - self.last_push_ns;
            self.win_push_sum_ns += gap;
            self.win_push_gap_count += 1;
            if gap > self.win_push_max_ns {
                self.win_push_max_ns = gap;
            }
            if self.target_interval_ns > 0 {
                if gap >= self.target_interval_ns * 3 {
                    self.win_push_jitter_3x += 1;
                    self.win_push_jitter_2x += 1;
                } else if gap >= self.target_interval_ns * 2 {
                    self.win_push_jitter_2x += 1;
                }
            }
        }
        self.last_push_ns = now_ns;
    }

    pub fn on_output(&mut self, now_ns: i64) -> bool {
        if self.win_start_ns == 0 {
            self.win_start_ns = now_ns;
        }
        if self.last_out_ns > 0 && now_ns > self.last_out_ns {
            let gap = now_ns - self.last_out_ns;
            self.win_out_sum_ns += gap;
            self.win_out_gap_count += 1;
            if self.win_out_min_ns == 0 || gap < self.win_out_min_ns {
                self.win_out_min_ns = gap;
            }
            if gap > self.win_out_max_ns {
                self.win_out_max_ns = gap;
            }
            if self.target_interval_ns > 0 {
                if gap >= self.target_interval_ns * 3 {
                    self.win_out_jitter_3x += 1;
                    self.win_out_jitter_2x += 1;
                } else if gap >= self.target_interval_ns * 2 {
                    self.win_out_jitter_2x += 1;
                }
            }
        }
        self.last_out_ns = now_ns;
        self.win_frames += 1;
        let elapsed_ns = now_ns - self.win_start_ns;
        if elapsed_ns < self.window_ns {
            return false;
        }
        self.completed.target_frame_rate = self.target_frame_rate;
        self.completed.fps_5s = if elapsed_ns > 0 {
            self.win_frames as f64 * 1_000_000_000.0 / elapsed_ns as f64
        } else {
            0.0
        };
        self.completed.push_max_gap_ms = ns_to_ms(self.win_push_max_ns);
        self.completed.push_avg_gap_ms = if self.win_push_gap_count > 0 {
            ns_to_ms(self.win_push_sum_ns) / self.win_push_gap_count as f64
        } else {
            0.0
        };
        self.completed.out_min_gap_ms = ns_to_ms(self.win_out_min_ns);
        self.completed.out_avg_gap_ms = if self.win_out_gap_count > 0 {
            ns_to_ms(self.win_out_sum_ns) / self.win_out_gap_count as f64
        } else {
            0.0
        };
        self.completed.out_max_gap_ms = ns_to_ms(self.win_out_max_ns);
        self.completed.frames_5s = self.win_frames;
        self.completed.push_jitter_2x_frames = self.win_push_jitter_2x;
        self.completed.push_jitter_3x_frames = self.win_push_jitter_3x;
        self.completed.out_jitter_2x_frames = self.win_out_jitter_2x;
        self.completed.out_jitter_3x_frames = self.win_out_jitter_3x;
        self.win_start_ns = now_ns;
        self.reset_window_accumulators();
        true
    }

    #[must_use]
    pub fn snapshot(&self) -> DecoderJitterSnapshot {
        let mut out = self.completed;
        out.win_push_max_gap_ms = ns_to_ms(self.win_push_max_ns);
        out.win_out_min_gap_ms = ns_to_ms(self.win_out_min_ns);
        out.win_out_avg_gap_ms = if self.win_out_gap_count > 0 {
            ns_to_ms(self.win_out_sum_ns) / self.win_out_gap_count as f64
        } else {
            0.0
        };
        out.win_out_max_gap_ms = ns_to_ms(self.win_out_max_ns);
        out.win_frames = self.win_frames;
        out.win_push_jitter_2x_frames = self.win_push_jitter_2x;
        out.win_push_jitter_3x_frames = self.win_push_jitter_3x;
        out.win_out_jitter_2x_frames = self.win_out_jitter_2x;
        out.win_out_jitter_3x_frames = self.win_out_jitter_3x;
        out
    }

    fn reset_window_accumulators(&mut self) {
        self.win_frames = 0;
        self.win_push_sum_ns = 0;
        self.win_push_gap_count = 0;
        self.win_push_max_ns = 0;
        self.win_push_jitter_2x = 0;
        self.win_push_jitter_3x = 0;
        self.win_out_min_ns = 0;
        self.win_out_max_ns = 0;
        self.win_out_sum_ns = 0;
        self.win_out_gap_count = 0;
        self.win_out_jitter_2x = 0;
        self.win_out_jitter_3x = 0;
    }
}

#[inline]
fn ns_to_ms(ns: i64) -> f64 {
    ns as f64 / 1_000_000.0
}
