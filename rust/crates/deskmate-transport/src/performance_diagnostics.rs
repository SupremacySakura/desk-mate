//! Fixed-window counters, recovery tracking, and staged performance diagnostics
//! with nearest-rank P95/P99 frame interval percentiles.

use std::fmt::Write as _;

pub const DEFAULT_PERFORMANCE_WINDOW_NS: u64 = 5_000_000_000;
pub const DEFAULT_FRAME_INTERVAL_WINDOW_CAPACITY: usize = 256;

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
#[repr(u8)]
pub enum PerformanceStage {
    #[default]
    Capture = 0,
    Encode = 1,
    HostSend = 2,
    LanUdp = 3,
    LanTcp = 4,
    ClientReceive = 5,
    ClientSubmit = 6,
    ClientRender = 7,
}

#[must_use]
pub const fn performance_stage_id(stage: PerformanceStage) -> &'static str {
    match stage {
        PerformanceStage::Capture => "capture",
        PerformanceStage::Encode => "encode",
        PerformanceStage::HostSend => "host_send",
        PerformanceStage::LanUdp => "lan_udp",
        PerformanceStage::LanTcp => "lan_tcp",
        PerformanceStage::ClientReceive => "client_receive",
        PerformanceStage::ClientSubmit => "client_submit",
        PerformanceStage::ClientRender => "client_render",
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct CounterWindowSnapshot {
    pub cumulative: u64,
    pub window_delta: u64,
    pub last_completed_window_delta: u64,
    pub epoch: u64,
    pub rollback_count: u64,
    pub window_started_ns: u64,
    pub window_elapsed_ns: u64,
    pub last_completed_window_elapsed_ns: u64,
    pub rollback_detected: bool,
}

const fn elapsed_between(start_ns: u64, now_ns: u64) -> u64 {
    now_ns.saturating_sub(start_ns)
}

/// Fixed-window delta tracker for cumulative counters. A counter decrease is
/// treated as a producer reset: it never underflows and advances `epoch`.
#[derive(Debug, Clone, Copy)]
pub struct CounterWindow {
    window_ns: u64,
    cumulative: u64,
    last_cumulative: u64,
    window_started_ns: u64,
    window_coverage_started_ns: u64,
    last_observation_ns: u64,
    window_delta: u64,
    last_completed_window_delta: u64,
    last_completed_window_elapsed_ns: u64,
    epoch: u64,
    rollback_count: u64,
    initialized: bool,
    rollback_detected: bool,
}

impl Default for CounterWindow {
    fn default() -> Self {
        Self::new(DEFAULT_PERFORMANCE_WINDOW_NS)
    }
}

impl CounterWindow {
    #[must_use]
    pub const fn new(window_ns: u64) -> Self {
        Self {
            window_ns,
            cumulative: 0,
            last_cumulative: 0,
            window_started_ns: 0,
            window_coverage_started_ns: 0,
            last_observation_ns: 0,
            window_delta: 0,
            last_completed_window_delta: 0,
            last_completed_window_elapsed_ns: 0,
            epoch: 0,
            rollback_count: 0,
            initialized: false,
            rollback_detected: false,
        }
    }

    fn snapshot(&self, now_ns: u64) -> CounterWindowSnapshot {
        let window_elapsed_ns = if !self.initialized {
            0
        } else if self.window_delta == 0 {
            elapsed_between(self.window_started_ns, now_ns)
        } else {
            elapsed_between(self.window_coverage_started_ns, now_ns)
        };
        CounterWindowSnapshot {
            cumulative: self.cumulative,
            window_delta: self.window_delta,
            last_completed_window_delta: self.last_completed_window_delta,
            epoch: self.epoch,
            rollback_count: self.rollback_count,
            window_started_ns: self.window_started_ns,
            window_elapsed_ns,
            last_completed_window_elapsed_ns: self.last_completed_window_elapsed_ns,
            rollback_detected: self.rollback_detected,
        }
    }

    fn roll_if_due(&mut self, now_ns: u64) {
        if !self.initialized || self.window_ns == 0 || now_ns < self.window_started_ns {
            return;
        }
        let elapsed_ns = now_ns - self.window_started_ns;
        if elapsed_ns < self.window_ns {
            return;
        }

        let completed_windows = elapsed_ns / self.window_ns;
        if completed_windows < 2 {
            self.last_completed_window_delta = self.window_delta;
            self.last_completed_window_elapsed_ns = if self.window_delta == 0 {
                0
            } else {
                elapsed_between(self.window_coverage_started_ns, self.last_observation_ns)
            };
        } else {
            self.last_completed_window_delta = 0;
            self.last_completed_window_elapsed_ns = 0;
        }

        self.window_started_ns += completed_windows * self.window_ns;
        self.window_coverage_started_ns = self.window_started_ns;
        self.window_delta = 0;
        self.rollback_detected = false;
    }

    pub fn observe(&mut self, cumulative: u64, now_ns: u64) -> CounterWindowSnapshot {
        if !self.initialized {
            self.initialized = true;
            self.cumulative = cumulative;
            self.last_cumulative = cumulative;
            self.window_started_ns = now_ns;
            self.window_coverage_started_ns = now_ns;
            self.last_observation_ns = now_ns;
            self.window_delta = cumulative;
            self.rollback_detected = false;
            return self.snapshot(now_ns);
        }

        if cumulative < self.last_cumulative {
            self.epoch += 1;
            self.rollback_count += 1;
            self.rollback_detected = true;
            self.cumulative = cumulative;
            self.last_cumulative = cumulative;
            self.window_delta = 0;
            self.last_completed_window_delta = 0;
            self.last_completed_window_elapsed_ns = 0;
            self.window_started_ns = now_ns;
            self.window_coverage_started_ns = now_ns;
            self.last_observation_ns = now_ns;
            return self.snapshot(now_ns);
        }

        let previous_observation_ns = self.last_observation_ns;
        let delta = cumulative - self.last_cumulative;
        let elapsed_ns = elapsed_between(self.window_started_ns, now_ns);
        let exact_boundary = self.initialized
            && self.window_ns != 0
            && now_ns >= self.window_started_ns
            && elapsed_ns >= self.window_ns
            && elapsed_ns.is_multiple_of(self.window_ns);
        if exact_boundary {
            self.cumulative = cumulative;
            self.last_cumulative = cumulative;
            if elapsed_ns == self.window_ns {
                if delta != 0 && self.window_delta == 0 {
                    self.window_coverage_started_ns =
                        self.window_coverage_started_ns.min(previous_observation_ns);
                }
                self.window_delta += delta;
                self.last_completed_window_delta = self.window_delta;
                self.last_completed_window_elapsed_ns = if self.window_delta == 0 {
                    0
                } else {
                    elapsed_between(self.window_coverage_started_ns, now_ns)
                };
            } else {
                self.last_completed_window_delta = delta;
                self.last_completed_window_elapsed_ns = if delta == 0 {
                    0
                } else {
                    elapsed_between(previous_observation_ns, now_ns)
                };
            }
            self.last_observation_ns = now_ns;
            self.window_started_ns = now_ns;
            self.window_coverage_started_ns = now_ns;
            self.window_delta = 0;
            self.rollback_detected = false;
            return self.snapshot(now_ns);
        }

        self.roll_if_due(now_ns);
        if delta != 0 && self.window_delta == 0 {
            self.window_coverage_started_ns =
                self.window_coverage_started_ns.min(previous_observation_ns);
        }
        self.cumulative = cumulative;
        self.last_cumulative = cumulative;
        self.window_delta += delta;
        self.last_observation_ns = now_ns;
        self.snapshot(now_ns)
    }

    #[must_use]
    pub fn sample(&self, now_ns: u64) -> CounterWindowSnapshot {
        let mut copy = *self;
        copy.roll_if_due(now_ns);
        copy.snapshot(now_ns)
    }

    pub fn reset(&mut self, now_ns: u64) {
        self.epoch += 1;
        self.cumulative = 0;
        self.last_cumulative = 0;
        self.window_started_ns = now_ns;
        self.window_coverage_started_ns = now_ns;
        self.last_observation_ns = now_ns;
        self.window_delta = 0;
        self.last_completed_window_delta = 0;
        self.last_completed_window_elapsed_ns = 0;
        self.initialized = false;
        self.rollback_detected = false;
    }

    pub fn rebase(&mut self, cumulative: u64, now_ns: u64) {
        self.epoch += 1;
        self.cumulative = cumulative;
        self.last_cumulative = cumulative;
        self.window_started_ns = now_ns;
        self.window_coverage_started_ns = now_ns;
        self.last_observation_ns = now_ns;
        self.window_delta = 0;
        self.last_completed_window_delta = 0;
        self.last_completed_window_elapsed_ns = 0;
        self.initialized = true;
        self.rollback_detected = false;
    }
}

#[derive(Debug, Clone, PartialEq)]
pub struct PerformanceStageSnapshot {
    pub stage: PerformanceStage,
    pub stage_id: String,
    pub frames: u64,
    pub window_frames: u64,
    pub window_elapsed_ns: u64,
    pub window_fps: f64,
    pub epoch: u64,
    pub rollback_count: u64,
    pub rollback_detected: bool,
}

impl Default for PerformanceStageSnapshot {
    fn default() -> Self {
        Self {
            stage: PerformanceStage::Capture,
            stage_id: "capture".to_string(),
            frames: 0,
            window_frames: 0,
            window_elapsed_ns: 0,
            window_fps: 0.0,
            epoch: 0,
            rollback_count: 0,
            rollback_detected: false,
        }
    }
}

#[must_use]
pub fn compute_window_fps(frames: u64, elapsed_ns: u64) -> f64 {
    if frames == 0 || elapsed_ns == 0 {
        return 0.0;
    }
    (frames as f64) * 1_000_000_000.0 / (elapsed_ns as f64)
}

#[must_use]
pub fn make_performance_stage_snapshot(
    stage: PerformanceStage,
    counter: &CounterWindowSnapshot,
) -> PerformanceStageSnapshot {
    PerformanceStageSnapshot {
        stage,
        stage_id: performance_stage_id(stage).to_string(),
        frames: counter.cumulative,
        window_frames: counter.window_delta,
        window_elapsed_ns: counter.window_elapsed_ns,
        window_fps: compute_window_fps(counter.window_delta, counter.window_elapsed_ns),
        epoch: counter.epoch,
        rollback_count: counter.rollback_count,
        rollback_detected: counter.rollback_detected,
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
#[repr(u8)]
pub enum RecoveryRequestSource {
    #[default]
    Unknown = 0,
    PeerRequest = 1,
    Congestion = 2,
    FirstFrame = 3,
    QueueOverflow = 4,
    InputFailure = 5,
    RenderStall = 6,
    ForegroundResume = 7,
    DecoderError = 8,
    StreamChange = 9,
}

#[must_use]
pub const fn recovery_request_source_id(source: RecoveryRequestSource) -> &'static str {
    match source {
        RecoveryRequestSource::Unknown => "unknown",
        RecoveryRequestSource::PeerRequest => "peer_request",
        RecoveryRequestSource::Congestion => "congestion",
        RecoveryRequestSource::FirstFrame => "first_frame",
        RecoveryRequestSource::QueueOverflow => "queue_overflow",
        RecoveryRequestSource::InputFailure => "input_failure",
        RecoveryRequestSource::RenderStall => "render_stall",
        RecoveryRequestSource::ForegroundResume => "foreground_resume",
        RecoveryRequestSource::DecoderError => "decoder_error",
        RecoveryRequestSource::StreamChange => "stream_change",
    }
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct RecoveryRequestSnapshot {
    pub requests: u64,
    pub peer_requests: u64,
    pub congestion_requests: u64,
    pub client_requests: u64,
    pub completed: u64,
    pub superseded: u64,
    pub pending: u64,
    pub last_wait_ns: u64,
    pub max_wait_ns: u64,
    pub epoch: u64,
    pub last_source: String,
}

impl Default for RecoveryRequestSnapshot {
    fn default() -> Self {
        Self {
            requests: 0,
            peer_requests: 0,
            congestion_requests: 0,
            client_requests: 0,
            completed: 0,
            superseded: 0,
            pending: 0,
            last_wait_ns: 0,
            max_wait_ns: 0,
            epoch: 0,
            last_source: "none".to_string(),
        }
    }
}

#[derive(Debug, Clone, Copy)]
struct PendingRequest {
    recovery_id: u32,
    requested_at_ns: u64,
}

/// Tracks IDR/recovery requests without affecting throttling or scheduling.
#[derive(Debug, Clone, Default)]
pub struct RecoveryRequestTracker {
    snapshot: RecoveryRequestSnapshot,
    pending: Option<PendingRequest>,
    epoch: u64,
}

impl RecoveryRequestTracker {
    #[must_use]
    pub fn new() -> Self {
        Self::default()
    }

    pub fn observe_request(
        &mut self,
        source: RecoveryRequestSource,
        recovery_id: u32,
        now_ns: u64,
    ) {
        if let Some(pending) = self.pending {
            if pending.recovery_id == recovery_id {
                return;
            }
            self.snapshot.superseded += 1;
        }
        self.snapshot.requests += 1;
        match source {
            RecoveryRequestSource::PeerRequest => self.snapshot.peer_requests += 1,
            RecoveryRequestSource::Congestion => self.snapshot.congestion_requests += 1,
            RecoveryRequestSource::Unknown => {}
            _ => self.snapshot.client_requests += 1,
        }
        self.snapshot.last_source = recovery_request_source_id(source).to_string();
        self.snapshot.pending = 1;
        self.epoch += 1;
        self.snapshot.epoch = self.epoch;
        self.pending = Some(PendingRequest {
            recovery_id,
            requested_at_ns: now_ns,
        });
    }

    pub fn observe_completion(&mut self, recovery_id: u32, now_ns: u64) {
        let Some(pending) = self.pending else {
            return;
        };
        if pending.recovery_id != recovery_id {
            return;
        }
        let wait_ns = elapsed_between(pending.requested_at_ns, now_ns);
        self.snapshot.last_wait_ns = wait_ns;
        self.snapshot.max_wait_ns = self.snapshot.max_wait_ns.max(wait_ns);
        self.snapshot.completed += 1;
        self.snapshot.pending = 0;
        self.pending = None;
    }

    pub fn reset(&mut self, _now_ns: u64) {
        self.snapshot = RecoveryRequestSnapshot::default();
        self.pending = None;
        self.epoch += 1;
        self.snapshot.epoch = self.epoch;
    }

    pub fn reset_default(&mut self) {
        self.reset(0);
    }

    #[must_use]
    pub fn snapshot(&self) -> RecoveryRequestSnapshot {
        self.snapshot.clone()
    }
}

#[derive(Debug, Clone, PartialEq, Eq, Default)]
pub struct RecentDisconnect {
    pub valid: bool,
    pub reason: String,
    pub generation: u64,
    pub link_id: u64,
    pub at_unix_ms: u64,
}

#[derive(Debug, Clone, PartialEq, Eq, Default)]
pub struct ReconnectTiming {
    pub attempts: u64,
    pub completed: u64,
    pub last_duration_ms: u64,
    pub max_duration_ms: u64,
    pub last_source: String,
}

#[derive(Debug, Clone, PartialEq, Default)]
pub struct PerformanceDiagnosticSummary {
    pub stream_id: u64,
    pub generation: u64,
    pub capture: PerformanceStageSnapshot,
    pub encode: PerformanceStageSnapshot,
    pub host_send: PerformanceStageSnapshot,
    pub client_receive: PerformanceStageSnapshot,
    pub client_submit: PerformanceStageSnapshot,
    pub client_render: PerformanceStageSnapshot,
    pub udp_bytes: u64,
    pub udp_data_bytes: u64,
    pub udp_fec_bytes: u64,
    pub tcp_video_bytes: u64,
    pub tcp_fallback_frames: u64,
    pub tcp_total_bytes: u64,
    pub recovery: RecoveryRequestSnapshot,
    pub last_disconnect: RecentDisconnect,
    pub reconnect: ReconnectTiming,
}

#[must_use]
pub fn format_performance_stage(stage: &PerformanceStageSnapshot) -> String {
    let mut out = String::new();
    let _ = write!(
        out,
        "{} frames={} win={}/{}ns fps={} epoch={}",
        stage.stage_id,
        stage.frames,
        stage.window_frames,
        stage.window_elapsed_ns,
        stage.window_fps,
        stage.epoch
    );
    if stage.rollback_detected || stage.rollback_count != 0 {
        let _ = write!(
            out,
            " rollback={}{}",
            stage.rollback_count,
            if stage.rollback_detected {
                " current"
            } else {
                ""
            }
        );
    }
    out
}

// --- Staged Performance Diagnostics (v2.5.0 / T27 / D01) ---

/// Independent staged snapshot where every optional metric distinguishes
/// uncollected/missing (`None`) from an explicit measured zero (`Some(0)`).
#[derive(Debug, Clone, PartialEq)]
pub struct StagedPerformanceSnapshot {
    pub target_refresh_hz: Option<f64>,

    // Independent frame-rate stages (never alias one stage onto another).
    pub capture_new_fps: Option<f64>,
    pub capture_idle_repeat_fps: Option<f64>,
    pub encode_fps: Option<f64>,
    pub send_fps: Option<f64>,
    pub receive_fps: Option<f64>,
    pub decode_output_fps: Option<f64>,
    pub render_commit_fps: Option<f64>,
    pub system_present_fps: Option<f64>,

    // Separate nearest-rank frame interval percentiles for active vs static.
    pub active_frame_interval_p95_ms: Option<f64>,
    pub active_frame_interval_p99_ms: Option<f64>,
    pub static_frame_interval_p95_ms: Option<f64>,
    pub static_frame_interval_p99_ms: Option<f64>,

    // Bitrate breakdown (Mbps).
    pub user_bitrate_cap_mbps: Option<f64>,
    pub encoder_target_mbps: Option<f64>,
    pub source_bitrate_mbps: Option<f64>,
    pub wire_bitrate_mbps: Option<f64>,
    pub wire_includes_fec: bool,

    // Queueing & per-stage latency (ms).
    pub send_queue_depth: Option<u32>,
    pub send_queue_wait_ms: Option<f64>,
    pub link_rtt_ms: Option<f64>,
    pub encode_ms: Option<f64>,
    pub decode_ms: Option<f64>,

    // Loss ratio numerator/denominator (missing denominator => None loss %).
    pub packets_lost: Option<u64>,
    pub packets_total: Option<u64>,

    // Stream / window provenance & mode flags.
    pub video_stream_id: u64,
    pub session_generation: u64,
    pub sample_window_ms: u64,
    pub sample_count: u64,
    pub is_idle_paced: bool,
    pub is_video_mode: bool,
}

impl Default for StagedPerformanceSnapshot {
    fn default() -> Self {
        Self {
            target_refresh_hz: None,
            capture_new_fps: None,
            capture_idle_repeat_fps: None,
            encode_fps: None,
            send_fps: None,
            receive_fps: None,
            decode_output_fps: None,
            render_commit_fps: None,
            system_present_fps: None,
            active_frame_interval_p95_ms: None,
            active_frame_interval_p99_ms: None,
            static_frame_interval_p95_ms: None,
            static_frame_interval_p99_ms: None,
            user_bitrate_cap_mbps: None,
            encoder_target_mbps: None,
            source_bitrate_mbps: None,
            wire_bitrate_mbps: None,
            wire_includes_fec: false,
            send_queue_depth: None,
            send_queue_wait_ms: None,
            link_rtt_ms: None,
            encode_ms: None,
            decode_ms: None,
            packets_lost: None,
            packets_total: None,
            video_stream_id: 0,
            session_generation: 0,
            sample_window_ms: 0,
            sample_count: 0,
            is_idle_paced: false,
            is_video_mode: true,
        }
    }
}

/// Returns packet loss percentage in `[0.0, 100.0]`, or `None` when `total == 0`.
#[must_use]
pub fn compute_loss_pct(lost: u64, total: u64) -> Option<f64> {
    if total == 0 {
        return None;
    }
    let clamped_lost = lost.min(total);
    Some((clamped_lost as f64) * 100.0 / (total as f64))
}

/// Optional-aware packet loss percentage; missing numerator/denominator or
/// zero denominator yields `None`.
#[must_use]
pub fn compute_loss_pct_opt(lost: Option<u64>, total: Option<u64>) -> Option<f64> {
    let (Some(lost), Some(total)) = (lost, total) else {
        return None;
    };
    compute_loss_pct(lost, total)
}

/// Labels presentation evidence without conflating render commit or RTT with
/// verified optical display presentation.
#[must_use]
pub const fn staged_presentation_label(snapshot: &StagedPerformanceSnapshot) -> &'static str {
    if snapshot.system_present_fps.is_some() {
        "system_presented"
    } else if snapshot.render_commit_fps.is_some() {
        "render_committed"
    } else {
        "unconfirmed"
    }
}

/// Bounded monotonic ring buffer computing nearest-rank P95 & P99 separately
/// for active vs static frame intervals. Clears cleanly on stream generation
/// or device switch.
#[derive(Debug, Clone)]
pub struct FrameIntervalWindow {
    capacity: usize,
    active_ring: Vec<f64>,
    active_head: usize,
    active_count: usize,
    static_ring: Vec<f64>,
    static_head: usize,
    static_count: usize,
    has_last_timestamp: bool,
    last_timestamp_ns: u64,
    video_stream_id: u64,
    session_generation: u64,
    device_id: String,
}

impl Default for FrameIntervalWindow {
    fn default() -> Self {
        Self::new(DEFAULT_FRAME_INTERVAL_WINDOW_CAPACITY)
    }
}

impl FrameIntervalWindow {
    #[must_use]
    pub fn new(capacity: usize) -> Self {
        let cap = if capacity > 0 { capacity } else { 1 };
        Self {
            capacity: cap,
            active_ring: vec![0.0; cap],
            active_head: 0,
            active_count: 0,
            static_ring: vec![0.0; cap],
            static_head: 0,
            static_count: 0,
            has_last_timestamp: false,
            last_timestamp_ns: 0,
            video_stream_id: 0,
            session_generation: 0,
            device_id: String::new(),
        }
    }

    pub fn reset(&mut self, video_stream_id: u64, session_generation: u64, device_id: &str) {
        self.active_head = 0;
        self.active_count = 0;
        self.static_head = 0;
        self.static_count = 0;
        self.has_last_timestamp = false;
        self.last_timestamp_ns = 0;
        self.video_stream_id = video_stream_id;
        self.session_generation = session_generation;
        self.device_id.clear();
        self.device_id.push_str(device_id);
    }

    /// Clears accumulated samples if stream ID, session generation, or device ID
    /// changed. Returns `true` when a reset occurred.
    pub fn sync_stream(
        &mut self,
        video_stream_id: u64,
        session_generation: u64,
        device_id: &str,
    ) -> bool {
        if self.video_stream_id != video_stream_id
            || self.session_generation != session_generation
            || self.device_id != device_id
        {
            self.reset(video_stream_id, session_generation, device_id);
            return true;
        }
        false
    }

    /// Records a monotonic frame timestamp in nanoseconds. Non-monotonic jumps
    /// reset the baseline without inserting negative or bogus intervals.
    pub fn record_frame(&mut self, timestamp_ns: u64, is_static_frame: bool) {
        if !self.has_last_timestamp {
            self.has_last_timestamp = true;
            self.last_timestamp_ns = timestamp_ns;
            return;
        }
        if timestamp_ns < self.last_timestamp_ns {
            self.last_timestamp_ns = timestamp_ns;
            return;
        }
        if timestamp_ns == self.last_timestamp_ns {
            return;
        }
        let interval_ms = (timestamp_ns - self.last_timestamp_ns) as f64 / 1_000_000.0;
        self.last_timestamp_ns = timestamp_ns;
        self.push_interval(interval_ms, is_static_frame);
    }

    pub fn record_frame_for_stream(
        &mut self,
        timestamp_ns: u64,
        is_static_frame: bool,
        video_stream_id: u64,
        session_generation: u64,
        device_id: &str,
    ) {
        let _ = self.sync_stream(video_stream_id, session_generation, device_id);
        self.record_frame(timestamp_ns, is_static_frame);
    }

    pub fn record_interval_ms(&mut self, interval_ms: f64, is_static_frame: bool) {
        if !interval_ms.is_finite() || interval_ms <= 0.0 {
            return;
        }
        self.push_interval(interval_ms, is_static_frame);
    }

    #[must_use]
    pub fn active_p95_ms(&self) -> Option<f64> {
        nearest_rank_percentile(&self.active_ring, self.active_count, 95.0)
    }

    #[must_use]
    pub fn active_p99_ms(&self) -> Option<f64> {
        nearest_rank_percentile(&self.active_ring, self.active_count, 99.0)
    }

    #[must_use]
    pub fn static_p95_ms(&self) -> Option<f64> {
        nearest_rank_percentile(&self.static_ring, self.static_count, 95.0)
    }

    #[must_use]
    pub fn static_p99_ms(&self) -> Option<f64> {
        nearest_rank_percentile(&self.static_ring, self.static_count, 99.0)
    }

    #[must_use]
    pub const fn active_sample_count(&self) -> usize {
        self.active_count
    }

    #[must_use]
    pub const fn static_sample_count(&self) -> usize {
        self.static_count
    }

    #[must_use]
    pub const fn total_sample_count(&self) -> usize {
        self.active_count + self.static_count
    }

    #[must_use]
    pub const fn capacity(&self) -> usize {
        self.capacity
    }

    #[must_use]
    pub const fn video_stream_id(&self) -> u64 {
        self.video_stream_id
    }

    #[must_use]
    pub const fn session_generation(&self) -> u64 {
        self.session_generation
    }

    #[must_use]
    pub fn device_id(&self) -> &str {
        &self.device_id
    }

    pub fn apply_to(&self, snapshot: &mut StagedPerformanceSnapshot) {
        snapshot.active_frame_interval_p95_ms = self.active_p95_ms();
        snapshot.active_frame_interval_p99_ms = self.active_p99_ms();
        snapshot.static_frame_interval_p95_ms = self.static_p95_ms();
        snapshot.static_frame_interval_p99_ms = self.static_p99_ms();
        snapshot.video_stream_id = self.video_stream_id;
        snapshot.session_generation = self.session_generation;
        snapshot.sample_count = self.total_sample_count() as u64;
    }

    fn push_interval(&mut self, interval_ms: f64, is_static_frame: bool) {
        let (ring, head, count) = if is_static_frame {
            (
                &mut self.static_ring,
                &mut self.static_head,
                &mut self.static_count,
            )
        } else {
            (
                &mut self.active_ring,
                &mut self.active_head,
                &mut self.active_count,
            )
        };
        ring[*head] = interval_ms;
        *head = (*head + 1) % self.capacity;
        if *count < self.capacity {
            *count += 1;
        }
    }
}

fn nearest_rank_percentile(ring: &[f64], count: usize, pct: f64) -> Option<f64> {
    if count == 0 {
        return None;
    }
    let mut sorted = ring[..count].to_vec();
    sorted.sort_by(f64::total_cmp);
    let raw_rank = ((pct / 100.0) * (count as f64)).ceil() as usize;
    let rank = raw_rank.clamp(1, count);
    Some(sorted[rank - 1])
}
