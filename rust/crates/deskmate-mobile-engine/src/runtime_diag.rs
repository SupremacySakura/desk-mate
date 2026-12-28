//! Unified performance diagnostics and snapshot JSON serialization covering
//! both Android (`UiModels.java` / `jni_bridge.cpp::snapshot`) and HarmonyOS
//! (`UiModels.ets` / `device_engine.cpp::SnapshotJson` /
//! `harmony_performance_diagnostics.{hpp,cpp}`).

use deskmate_transport::performance_diagnostics::{
    make_performance_stage_snapshot, CounterWindow, CounterWindowSnapshot, PerformanceStage,
    RecentDisconnect, ReconnectTiming, RecoveryRequestSnapshot, RecoveryRequestSource,
    RecoveryRequestTracker, DEFAULT_PERFORMANCE_WINDOW_NS,
};

use crate::engine_snapshot::escape_json_string;
use crate::video_recovery_policy::DecoderJitterSnapshot;

const WINDOW_COUNT: usize = 14;
const IDX_RECEIVE: usize = 0;
const IDX_SUBMIT: usize = 1;
const IDX_RENDER: usize = 2;
const IDX_KEYFRAMES: usize = 3;
const IDX_MFT_CONGESTION: usize = 4;
const IDX_IDR_REJECT: usize = 5;
const IDX_UNRECOVERABLE: usize = 6;
const IDX_UDP_BYTES: usize = 7;
const IDX_UDP_DATA_BYTES: usize = 8;
const IDX_UDP_FEC_BYTES: usize = 9;
const IDX_TCP_VIDEO_BYTES: usize = 10;
const IDX_TCP_TOTAL_BYTES: usize = 11;
const IDX_TCP_FALLBACK_FRAMES: usize = 12;
const IDX_MEASURED_RX_BYTES: usize = 13;

fn window_bitrate_kbps(snapshot: &CounterWindowSnapshot) -> f64 {
    if snapshot.window_delta == 0 || snapshot.window_elapsed_ns == 0 {
        return 0.0;
    }
    (snapshot.window_delta as f64) * 8_000_000.0 / (snapshot.window_elapsed_ns as f64)
}

fn push_json_str(out: &mut String, key: &str, value: &str, first: bool) {
    if !first {
        out.push(',');
    }
    escape_json_string(out, key);
    out.push(':');
    escape_json_string(out, value);
}

fn push_json_u64(out: &mut String, key: &str, value: u64, first: bool) {
    if !first {
        out.push(',');
    }
    escape_json_string(out, key);
    out.push(':');
    out.push_str(&value.to_string());
}

fn push_json_i64(out: &mut String, key: &str, value: i64, first: bool) {
    if !first {
        out.push(',');
    }
    escape_json_string(out, key);
    out.push(':');
    out.push_str(&value.to_string());
}

fn push_json_bool(out: &mut String, key: &str, value: bool, first: bool) {
    if !first {
        out.push(',');
    }
    escape_json_string(out, key);
    out.push(':');
    out.push_str(if value { "true" } else { "false" });
}

fn push_json_f64_2(out: &mut String, key: &str, value: f64, first: bool) {
    if !first {
        out.push(',');
    }
    escape_json_string(out, key);
    out.push(':');
    let finite = if value.is_finite() { value } else { 0.0 };
    use std::fmt::Write;
    let _ = write!(out, "{finite:.2}");
}

fn push_json_f64_precise(out: &mut String, key: &str, value: f64, first: bool) {
    if !first {
        out.push(',');
    }
    escape_json_string(out, key);
    out.push(':');
    if !value.is_finite() {
        out.push('0');
    } else {
        use std::fmt::Write;
        let _ = write!(out, "{value}");
    }
}

macro_rules! json_fields {
    ($out:expr, $( $kind:ident : $key:expr => $value:expr ),+ $(,)?) => {
        $( json_fields!(@one $out, $kind, $key, $value); )+
    };
    (@one $out:expr, u64, $key:expr, $value:expr) => { push_json_u64($out, $key, $value, false) };
    (@one $out:expr, i64, $key:expr, $value:expr) => { push_json_i64($out, $key, $value, false) };
    (@one $out:expr, bool, $key:expr, $value:expr) => { push_json_bool($out, $key, $value, false) };
    (@one $out:expr, str, $key:expr, $value:expr) => { push_json_str($out, $key, $value, false) };
    (@one $out:expr, f64_2, $key:expr, $value:expr) => {
        push_json_f64_2($out, $key, $value, false)
    };
    (@one $out:expr, f64p, $key:expr, $value:expr) => {
        push_json_f64_precise($out, $key, $value, false)
    };
}

fn push_flat_stage_json(
    out: &mut String,
    prefix: &str,
    snap: &deskmate_transport::performance_diagnostics::PerformanceStageSnapshot,
) {
    json_fields!(out,
        u64: &format!("{prefix}Frames") => snap.frames,
        u64: &format!("{prefix}WindowFrames") => snap.window_frames,
        u64: &format!("{prefix}WindowElapsedNs") => snap.window_elapsed_ns,
        f64_2: &format!("{prefix}WindowFps") => snap.window_fps,
        u64: &format!("{prefix}Epoch") => snap.epoch,
        u64: &format!("{prefix}RollbackCount") => snap.rollback_count,
        bool: &format!("{prefix}RollbackDetected") => snap.rollback_detected,
    );
}

fn write_stage_json(out: &mut String, stage: PerformanceStage, counter: &CounterWindowSnapshot) {
    let snap = make_performance_stage_snapshot(stage, counter);
    out.push('{');

    push_json_str(out, "stage", &snap.stage_id, true);

    json_fields!(out,
        u64: "frames" => snap.frames,
        u64: "windowFrames" => snap.window_frames,
        u64: "windowElapsedNs" => snap.window_elapsed_ns,
        f64p: "windowFps" => snap.window_fps,
        u64: "epoch" => snap.epoch,
        u64: "rollbackCount" => snap.rollback_count,
        bool: "rollbackDetected" => snap.rollback_detected
    );

    out.push('}');
}

fn write_counter_json(out: &mut String, counter: &CounterWindowSnapshot) {
    out.push('{');

    push_json_u64(out, "cumulative", counter.cumulative, true);

    json_fields!(out,
        u64: "window" => counter.window_delta,
        u64: "lastCompletedWindow" => counter.last_completed_window_delta,
        u64: "epoch" => counter.epoch,
        u64: "rollbackCount" => counter.rollback_count,
        bool: "rollbackDetected" => counter.rollback_detected
    );

    out.push('}');
}

/// Rust port of `HarmonyPerformanceDiagnostics` (`harmony_performance_diagnostics.{hpp,cpp}`).
///
/// Observation-only aggregation over counters already produced by decoder,
/// transport, and session layers; never participates in scheduling or recovery
/// throttling.
#[derive(Debug, Clone)]
pub struct MobilePerformanceDiagnostics {
    video_stream_id: u64,
    generation: u64,
    now_ns: u64,

    receive: CounterWindow,
    submit: CounterWindow,
    render: CounterWindow,
    keyframes: CounterWindow,
    mft_congestion: CounterWindow,
    idr_reject: CounterWindow,
    unrecoverable: CounterWindow,
    udp_bytes: CounterWindow,
    udp_data_bytes: CounterWindow,
    udp_fec_bytes: CounterWindow,
    tcp_video_bytes: CounterWindow,
    tcp_total_bytes: CounterWindow,
    tcp_fallback_frames: CounterWindow,
    measured_rx_bytes: CounterWindow,

    udp_bytes_total: u64,
    udp_data_bytes_total: u64,
    udp_fec_bytes_total: u64,
    udp_datagrams_received: u64,
    udp_datagrams_accepted: u64,
    tcp_video_bytes_total: u64,
    tcp_total_bytes_total: u64,
    tcp_bytes_sent_total: u64,
    tcp_fallback_frames_total: u64,
    tcp_video_frames_total: u64,
    tcp_video_frames_window: CounterWindow,
    configured_max_bitrate_kbps: u64,
    target_bitrate_kbps: u64,
    lan_bitrate_kbps: u64,
    target_bitrate_source: String,
    mft_congestion_applicable: bool,
    decoder_idr_wait_rejects: u64,
    decoder_queue_overflow_drops: u64,
    decoder_keyframe_superseded_drops: u64,
    idr_cooldown_rejects: u64,
    decoder_jitter: DecoderJitterSnapshot,
    decoder_queue_wait_avg_ms: f64,
    decoder_queue_wait_max_ms: f64,
    decoder_queue_depth_max: u32,
    decoder_win_queue_wait_max_ms: f64,
    last_observed: [u64; WINDOW_COUNT],

    recovery: RecoveryRequestTracker,
    last_disconnect: RecentDisconnect,
    reconnect: ReconnectTiming,
    reconnect_started_ns: Option<u64>,
}

macro_rules! for_each_stream_window {
    ($m:ident) => {
        $m!(receive, IDX_RECEIVE);
        $m!(submit, IDX_SUBMIT);
        $m!(render, IDX_RENDER);
        $m!(keyframes, IDX_KEYFRAMES);
        $m!(mft_congestion, IDX_MFT_CONGESTION);
        $m!(idr_reject, IDX_IDR_REJECT);
        $m!(unrecoverable, IDX_UNRECOVERABLE);
        $m!(udp_bytes, IDX_UDP_BYTES);
        $m!(udp_data_bytes, IDX_UDP_DATA_BYTES);
        $m!(udp_fec_bytes, IDX_UDP_FEC_BYTES);
        $m!(tcp_video_bytes, IDX_TCP_VIDEO_BYTES);
        $m!(tcp_total_bytes, IDX_TCP_TOTAL_BYTES);
        $m!(tcp_fallback_frames, IDX_TCP_FALLBACK_FRAMES);
        $m!(measured_rx_bytes, IDX_MEASURED_RX_BYTES);
    };
}

macro_rules! rebase_stream_one {
    ($self:ident, $field:ident, $idx:ident, $now:expr) => {
        $self.$field.rebase($self.last_observed[$idx], $now);
    };
}

macro_rules! zero_stream_one {
    ($self:ident, $field:ident, $_idx:ident, $now:expr) => {
        $self.$field.rebase(0, $now);
    };
}

macro_rules! diag_counter_observers {
    ($( $name:ident, $field:ident, $idx:ident; )*) => {
        $(
            pub fn $name(&mut self, value: u64, now_ns: u64) {
                self.now_ns = now_ns;
                self.last_observed[$idx] = value;
                let _ = self.$field.observe(value, now_ns);
            }
        )*
    };
}

impl Default for MobilePerformanceDiagnostics {
    fn default() -> Self {
        Self::new(DEFAULT_PERFORMANCE_WINDOW_NS)
    }
}

impl MobilePerformanceDiagnostics {
    #[must_use]
    pub fn new(window_ns: u64) -> Self {
        let win = if window_ns > 0 {
            window_ns
        } else {
            DEFAULT_PERFORMANCE_WINDOW_NS
        };
        Self {
            video_stream_id: 0,
            generation: 0,
            now_ns: 0,
            receive: CounterWindow::new(win),
            submit: CounterWindow::new(win),
            render: CounterWindow::new(win),
            keyframes: CounterWindow::new(win),
            mft_congestion: CounterWindow::new(win),
            idr_reject: CounterWindow::new(win),
            unrecoverable: CounterWindow::new(win),
            udp_bytes: CounterWindow::new(win),
            udp_data_bytes: CounterWindow::new(win),
            udp_fec_bytes: CounterWindow::new(win),
            tcp_video_bytes: CounterWindow::new(win),
            tcp_total_bytes: CounterWindow::new(win),
            tcp_fallback_frames: CounterWindow::new(win),
            measured_rx_bytes: CounterWindow::new(win),
            udp_bytes_total: 0,
            udp_data_bytes_total: 0,
            udp_fec_bytes_total: 0,
            udp_datagrams_received: 0,
            udp_datagrams_accepted: 0,
            tcp_video_bytes_total: 0,
            tcp_total_bytes_total: 0,
            tcp_bytes_sent_total: 0,
            tcp_fallback_frames_total: 0,
            tcp_video_frames_total: 0,
            tcp_video_frames_window: CounterWindow::new(win),
            configured_max_bitrate_kbps: 0,
            target_bitrate_kbps: 0,
            lan_bitrate_kbps: 0,
            target_bitrate_source: "auto".to_owned(),
            mft_congestion_applicable: false,
            decoder_idr_wait_rejects: 0,
            decoder_queue_overflow_drops: 0,
            decoder_keyframe_superseded_drops: 0,
            idr_cooldown_rejects: 0,
            decoder_jitter: DecoderJitterSnapshot::default(),
            decoder_queue_wait_avg_ms: 0.0,
            decoder_queue_wait_max_ms: 0.0,
            decoder_queue_depth_max: 0,
            decoder_win_queue_wait_max_ms: 0.0,
            last_observed: [0; WINDOW_COUNT],
            recovery: RecoveryRequestTracker::new(),
            last_disconnect: RecentDisconnect::default(),
            reconnect: ReconnectTiming::default(),
            reconnect_started_ns: None,
        }
    }

    pub fn observe_stream(&mut self, video_stream_id: u64, now_ns: u64) {
        self.now_ns = now_ns;
        if video_stream_id == self.video_stream_id {
            return;
        }
        self.video_stream_id = video_stream_id;
        self.rebase_stream_windows(now_ns);
    }

    pub fn observe_generation(&mut self, generation: u64, now_ns: u64) {
        self.now_ns = now_ns;
        if generation == self.generation {
            return;
        }
        self.generation = generation;
        self.video_stream_id = 0;
        self.reset_for_new_generation(now_ns);
    }

    pub fn observe_decoder_rebuild(&mut self, session_idr_rejects: u64, now_ns: u64) {
        self.now_ns = now_ns;
        self.submit.rebase(0, now_ns);
        self.render.rebase(0, now_ns);
        self.keyframes.rebase(0, now_ns);
        self.idr_reject.rebase(session_idr_rejects, now_ns);
        self.last_observed[IDX_SUBMIT] = 0;
        self.last_observed[IDX_RENDER] = 0;
        self.last_observed[IDX_KEYFRAMES] = 0;
        self.last_observed[IDX_IDR_REJECT] = session_idr_rejects;
        self.decoder_idr_wait_rejects = 0;
        self.decoder_queue_overflow_drops = 0;
        self.decoder_keyframe_superseded_drops = 0;
        self.decoder_jitter = DecoderJitterSnapshot::default();
        self.decoder_queue_wait_avg_ms = 0.0;
        self.decoder_queue_wait_max_ms = 0.0;
        self.decoder_queue_depth_max = 0;
        self.decoder_win_queue_wait_max_ms = 0.0;
    }

    pub fn reset_for_new_stream(&mut self, now_ns: u64) {
        self.now_ns = now_ns;
        self.rebase_stream_windows(now_ns);
    }

    fn rebase_stream_windows(&mut self, now_ns: u64) {
        macro_rules! rebase {
            ($field:ident, $idx:ident) => {
                rebase_stream_one!(self, $field, $idx, now_ns)
            };
        }
        for_each_stream_window!(rebase);
        self.tcp_video_frames_window
            .rebase(self.tcp_video_frames_total, now_ns);
        self.recovery.reset(now_ns);
    }

    fn reset_for_new_generation(&mut self, now_ns: u64) {
        macro_rules! zero_rebase {
            ($field:ident, $idx:ident) => {
                zero_stream_one!(self, $field, $idx, now_ns)
            };
        }
        for_each_stream_window!(zero_rebase);
        self.last_observed = [0; WINDOW_COUNT];
        self.udp_bytes_total = 0;
        self.udp_data_bytes_total = 0;
        self.udp_fec_bytes_total = 0;
        self.udp_datagrams_received = 0;
        self.udp_datagrams_accepted = 0;
        self.tcp_video_bytes_total = 0;
        self.tcp_total_bytes_total = 0;
        self.tcp_bytes_sent_total = 0;
        self.tcp_fallback_frames_total = 0;
        self.tcp_video_frames_total = 0;
        self.configured_max_bitrate_kbps = 0;
        self.target_bitrate_kbps = 0;
        self.target_bitrate_source = "auto".to_owned();
        self.lan_bitrate_kbps = 0;
        self.mft_congestion_applicable = false;
        self.decoder_idr_wait_rejects = 0;
        self.decoder_queue_overflow_drops = 0;
        self.decoder_keyframe_superseded_drops = 0;
        self.idr_cooldown_rejects = 0;
        self.decoder_jitter = DecoderJitterSnapshot::default();
        self.recovery.reset(now_ns);
    }

    diag_counter_observers!(
        observe_receive, receive, IDX_RECEIVE;
        observe_submit, submit, IDX_SUBMIT;
        observe_render, render, IDX_RENDER;
        observe_keyframes, keyframes, IDX_KEYFRAMES;
        observe_mft_congestion, mft_congestion, IDX_MFT_CONGESTION;
        observe_idr_reject, idr_reject, IDX_IDR_REJECT;
        observe_unrecoverable, unrecoverable, IDX_UNRECOVERABLE;
        observe_measured_rx_bytes, measured_rx_bytes, IDX_MEASURED_RX_BYTES;
    );

    pub fn observe_udp_bytes(
        &mut self,
        total_bytes: u64,
        data_bytes: u64,
        fec_bytes: u64,
        now_ns: u64,
    ) {
        self.now_ns = now_ns;
        self.udp_bytes_total = total_bytes;
        self.udp_data_bytes_total = data_bytes;
        self.udp_fec_bytes_total = fec_bytes;
        self.last_observed[IDX_UDP_BYTES] = total_bytes;
        self.last_observed[IDX_UDP_DATA_BYTES] = data_bytes;
        self.last_observed[IDX_UDP_FEC_BYTES] = fec_bytes;
        let _ = self.udp_bytes.observe(total_bytes, now_ns);
        let _ = self.udp_data_bytes.observe(data_bytes, now_ns);
        let _ = self.udp_fec_bytes.observe(fec_bytes, now_ns);
    }

    pub fn observe_udp_datagrams(&mut self, received: u64, accepted: u64) {
        self.udp_datagrams_received = received;
        self.udp_datagrams_accepted = accepted;
    }

    pub fn observe_tcp_bytes(
        &mut self,
        video_bytes: u64,
        total_bytes: u64,
        fallback_frames: u64,
        now_ns: u64,
    ) {
        self.now_ns = now_ns;
        self.tcp_video_bytes_total = video_bytes;
        self.tcp_total_bytes_total = total_bytes;
        self.tcp_fallback_frames_total = fallback_frames;
        self.last_observed[IDX_TCP_VIDEO_BYTES] = video_bytes;
        self.last_observed[IDX_TCP_TOTAL_BYTES] = total_bytes;
        self.last_observed[IDX_TCP_FALLBACK_FRAMES] = fallback_frames;
        let _ = self.tcp_video_bytes.observe(video_bytes, now_ns);
        let _ = self.tcp_total_bytes.observe(total_bytes, now_ns);
        let _ = self.tcp_fallback_frames.observe(fallback_frames, now_ns);
    }

    pub fn observe_tcp_extra(&mut self, sent_bytes: u64, video_frames: u64, now_ns: u64) {
        self.now_ns = now_ns;
        self.tcp_bytes_sent_total = sent_bytes;
        self.tcp_video_frames_total = video_frames;
        let _ = self.tcp_video_frames_window.observe(video_frames, now_ns);
    }

    pub fn observe_target_bitrate_kbps(&mut self, configured_max_kbps: u32) {
        self.configured_max_bitrate_kbps = u64::from(configured_max_kbps);
        self.target_bitrate_kbps = u64::from(configured_max_kbps);
        self.target_bitrate_source = if configured_max_kbps > 0 {
            "configured_max".to_owned()
        } else {
            "auto".to_owned()
        };
    }

    pub fn observe_lan_bitrate_kbps(&mut self, rx_kbps: u32) {
        self.lan_bitrate_kbps = u64::from(rx_kbps);
    }

    pub fn observe_decoder_observation_counters(
        &mut self,
        idr_wait_rejects: u64,
        queue_overflow_drops: u64,
        keyframe_superseded_drops: u64,
        now_ns: u64,
    ) {
        self.now_ns = now_ns;
        self.decoder_idr_wait_rejects = idr_wait_rejects;
        self.decoder_queue_overflow_drops = queue_overflow_drops;
        self.decoder_keyframe_superseded_drops = keyframe_superseded_drops;
    }

    pub fn note_idr_cooldown_reject(&mut self) {
        self.idr_cooldown_rejects = self.idr_cooldown_rejects.saturating_add(1);
    }

    pub fn observe_decoder_jitter(&mut self, jitter: DecoderJitterSnapshot) {
        self.decoder_jitter = jitter;
    }

    pub fn observe_decoder_queue_metrics(
        &mut self,
        queue_wait_avg_ms: f64,
        queue_wait_max_ms: f64,
        queue_depth_max: u32,
        win_queue_wait_max_ms: f64,
    ) {
        self.decoder_queue_wait_avg_ms = queue_wait_avg_ms;
        self.decoder_queue_wait_max_ms = queue_wait_max_ms;
        self.decoder_queue_depth_max = queue_depth_max;
        self.decoder_win_queue_wait_max_ms = win_queue_wait_max_ms;
    }

    pub fn set_mft_congestion_applicable(&mut self, applicable: bool) {
        self.mft_congestion_applicable = applicable;
    }

    pub fn observe_recovery_request(
        &mut self,
        source: RecoveryRequestSource,
        recovery_id: u32,
        now_ns: u64,
    ) {
        self.now_ns = now_ns;
        self.recovery.observe_request(source, recovery_id, now_ns);
    }

    pub fn observe_recovery_completion(&mut self, recovery_id: u32, now_ns: u64) {
        self.now_ns = now_ns;
        self.recovery.observe_completion(recovery_id, now_ns);
    }

    pub fn note_disconnect(
        &mut self,
        reason: impl Into<String>,
        generation: u64,
        link_id: u64,
        at_unix_ms: u64,
    ) {
        self.last_disconnect.valid = true;
        self.last_disconnect.reason = reason.into();
        self.last_disconnect.generation = generation;
        self.last_disconnect.link_id = link_id;
        self.last_disconnect.at_unix_ms = at_unix_ms;
    }

    pub fn note_reconnect_attempt(&mut self, source: impl Into<String>, now_ns: u64) {
        self.now_ns = now_ns;
        self.reconnect.attempts = self.reconnect.attempts.saturating_add(1);
        self.reconnect.last_source = source.into();
        self.reconnect_started_ns = Some(now_ns);
    }

    pub fn note_reconnect_completed(&mut self, now_ns: u64) {
        self.now_ns = now_ns;
        let Some(started) = self.reconnect_started_ns.take() else {
            return;
        };
        let duration_ms = now_ns.saturating_sub(started) / 1_000_000;
        self.reconnect.completed = self.reconnect.completed.saturating_add(1);
        self.reconnect.last_duration_ms = duration_ms;
        self.reconnect.max_duration_ms = self.reconnect.max_duration_ms.max(duration_ms);
    }

    #[must_use]
    pub const fn video_stream_id(&self) -> u64 {
        self.video_stream_id
    }

    #[must_use]
    pub const fn generation(&self) -> u64 {
        self.generation
    }

    #[must_use]
    pub fn measured_rx_bitrate_kbps(&self) -> f64 {
        window_bitrate_kbps(&self.measured_rx_bytes.sample(self.now_ns))
    }

    #[must_use]
    pub fn recovery(&self) -> RecoveryRequestSnapshot {
        self.recovery.snapshot()
    }

    #[must_use]
    pub const fn last_disconnect(&self) -> &RecentDisconnect {
        &self.last_disconnect
    }

    #[must_use]
    pub const fn reconnect(&self) -> &ReconnectTiming {
        &self.reconnect
    }

    #[must_use]
    pub const fn decoder_jitter(&self) -> &DecoderJitterSnapshot {
        &self.decoder_jitter
    }

    pub fn set_now_ns(&mut self, now_ns: u64) {
        self.now_ns = now_ns;
    }

    /// Serializes the HarmonyOS `performance` sub-object JSON matching
    /// `HarmonyPerformanceDiagnostics::ToJson(now_ns)` 1:1.
    #[must_use]
    pub fn to_performance_json(&self, now_ns: u64) -> String {
        let mut out = String::with_capacity(1536);
        self.write_performance_json(&mut out, now_ns);
        out
    }

    fn write_performance_json(&self, out: &mut String, now_ns: u64) {
        let receive = self.receive.sample(now_ns);
        let submit = self.submit.sample(now_ns);
        let render = self.render.sample(now_ns);
        let keyframes = self.keyframes.sample(now_ns);
        let mft_cong = self.mft_congestion.sample(now_ns);
        let idr_reject = self.idr_reject.sample(now_ns);
        let unrec = self.unrecoverable.sample(now_ns);
        let udp_bytes = self.udp_bytes.sample(now_ns);
        let udp_data = self.udp_data_bytes.sample(now_ns);
        let udp_fec = self.udp_fec_bytes.sample(now_ns);
        let tcp_video = self.tcp_video_bytes.sample(now_ns);
        let tcp_total = self.tcp_total_bytes.sample(now_ns);
        let tcp_fallback = self.tcp_fallback_frames.sample(now_ns);
        let measured_rx = self.measured_rx_bytes.sample(now_ns);
        let recovery = self.recovery.snapshot();
        let j = &self.decoder_jitter;

        out.push('{');

        push_json_u64(out, "streamId", self.video_stream_id, true);

        json_fields!(out,
            u64: "generation" => self.generation
        );

        out.push_str(",\"clientReceive\":");
        write_stage_json(out, PerformanceStage::ClientReceive, &receive);
        out.push_str(",\"clientSubmit\":");
        write_stage_json(out, PerformanceStage::ClientSubmit, &submit);
        out.push_str(",\"clientRender\":");
        write_stage_json(out, PerformanceStage::ClientRender, &render);

        out.push_str(",\"kf\":");
        write_counter_json(out, &keyframes);
        out.push_str(",\"mftCong\":");
        write_counter_json(out, &mft_cong);
        out.push_str(",\"idrReject\":");
        write_counter_json(out, &idr_reject);
        out.push_str(",\"unrec\":");
        write_counter_json(out, &unrec);

        json_fields!(out,
            u64: "udpBytes" => udp_bytes.cumulative,
            u64: "udpDataBytes" => udp_data.cumulative,
            u64: "udpFecBytes" => udp_fec.cumulative,
            u64: "udpBytesWindow" => udp_bytes.window_delta,
            u64: "udpDataBytesWindow" => udp_data.window_delta,
            u64: "udpFecBytesWindow" => udp_fec.window_delta,
            u64: "udpDatagramsReceived" => self.udp_datagrams_received,
            u64: "udpDatagramsAccepted" => self.udp_datagrams_accepted,
            u64: "tcpVideoBytes" => tcp_video.cumulative,
            u64: "tcpVideoBytesWindow" => tcp_video.window_delta,
            u64: "tcpTotalBytes" => tcp_total.cumulative,
            u64: "tcpTotalBytesWindow" => tcp_total.window_delta,
            u64: "tcpFallbackFrames" => tcp_fallback.cumulative,
            u64: "tcpFallbackFramesWindow" => tcp_fallback.window_delta,
            u64: "configuredMaxBitrateKbps" => self.configured_max_bitrate_kbps,
            u64: "targetBitrateKbps" => self.target_bitrate_kbps,
            str: "targetBitrateSource" => &self.target_bitrate_source,
            f64p: "measuredRxBitrateKbps" => window_bitrate_kbps(&measured_rx),
            u64: "lanBitrateKbps" => self.lan_bitrate_kbps
        );

        out.push_str(",\"recovery\":{");

        push_json_u64(out, "requests", recovery.requests, true);

        json_fields!(out,
            u64: "peerRequests" => recovery.peer_requests,
            u64: "congestionRequests" => recovery.congestion_requests,
            u64: "clientRequests" => recovery.client_requests,
            u64: "completed" => recovery.completed,
            u64: "superseded" => recovery.superseded,
            u64: "pending" => recovery.pending,
            u64: "lastWaitNs" => recovery.last_wait_ns,
            u64: "maxWaitNs" => recovery.max_wait_ns,
            u64: "epoch" => recovery.epoch,
            str: "lastSource" => &recovery.last_source
        );

        out.push('}');

        out.push_str(",\"lastDisconnect\":{");

        push_json_bool(out, "valid", self.last_disconnect.valid, true);

        json_fields!(out,
            str: "reason" => &self.last_disconnect.reason,
            u64: "generation" => self.last_disconnect.generation,
            u64: "linkId" => self.last_disconnect.link_id,
            u64: "atUnixMs" => self.last_disconnect.at_unix_ms
        );

        out.push('}');

        out.push_str(",\"reconnect\":{");

        push_json_u64(out, "attempts", self.reconnect.attempts, true);

        json_fields!(out,
            u64: "completed" => self.reconnect.completed,
            u64: "lastDurationMs" => self.reconnect.last_duration_ms,
            u64: "maxDurationMs" => self.reconnect.max_duration_ms,
            str: "lastSource" => &self.reconnect.last_source
        );

        out.push('}');

        json_fields!(out,
            bool: "mftCongApplicable" => self.mft_congestion_applicable,
            u64: "decoderQueueOverflow" => self.decoder_queue_overflow_drops,
            u64: "decoderKeyframeSuperseded" => self.decoder_keyframe_superseded_drops,
            u64: "decoderIdrWaitRejects" => self.decoder_idr_wait_rejects
        );

        out.push_str(",\"decoderJitter\":{");

        push_json_f64_precise(out, "pushAvgGapMs", j.push_avg_gap_ms, true);

        json_fields!(out,
            f64p: "pushMaxGapMs" => j.push_max_gap_ms,
            f64p: "outMinGapMs" => j.out_min_gap_ms,
            f64p: "outAvgGapMs" => j.out_avg_gap_ms,
            f64p: "outMaxGapMs" => j.out_max_gap_ms,
            u64: "frames5s" => j.frames_5s,
            u64: "pushJitter2x" => j.push_jitter_2x_frames,
            u64: "pushJitter3x" => j.push_jitter_3x_frames,
            u64: "outJitter2x" => j.out_jitter_2x_frames,
            u64: "outJitter3x" => j.out_jitter_3x_frames,
            f64p: "queueWaitAvgMs" => self.decoder_queue_wait_avg_ms,
            f64p: "queueWaitMaxMs" => self.decoder_queue_wait_max_ms,
            u64: "queueDepthMax" => u64::from(self.decoder_queue_depth_max),
            f64p: "winPushMaxGapMs" => j.win_push_max_gap_ms,
            f64p: "winOutMinGapMs" => j.win_out_min_gap_ms,
            f64p: "winOutAvgGapMs" => j.win_out_avg_gap_ms,
            f64p: "winOutMaxGapMs" => j.win_out_max_gap_ms,
            u64: "winFrames" => j.win_frames,
            u64: "winPushJitter2x" => j.win_push_jitter_2x_frames,
            u64: "winPushJitter3x" => j.win_push_jitter_3x_frames,
            u64: "winOutJitter2x" => j.win_out_jitter_2x_frames,
            u64: "winOutJitter3x" => j.win_out_jitter_3x_frames,
            f64p: "winQueueWaitMaxMs" => self.decoder_win_queue_wait_max_ms
        );

        out.push('}');

        out.push('}');
    }
}

/// Complete snapshot payload emitted by [`crate::MobileSessionRuntime::snapshot_json`].
/// Contains the union of all Android (`UiModels.java`) and HarmonyOS (`UiModels.ets`)
/// fields, plus the nested HarmonyOS `performance` object.
#[derive(Debug, Clone)]
pub struct RuntimeSnapshotFields {
    pub state: String,
    pub failure: String,
    pub profile: String,
    pub codec: String,
    pub resolution: String,
    pub preferred_codec: String,
    pub preferred_refresh_hz: u32,
    pub preferred_refresh_label: String,
    pub preferred_resolution: String,
    pub display_resolution: String,
    pub display_refresh_hz: u32,
    pub lifecycle: String,
    pub surface: String,
    pub surface_generation: u32,
    pub error: String,
    pub frames: u64,
    pub frames_received: u64,
    pub frames_dropped: u64,
    pub decoder_rendered: u64,
    pub decoder_keyframes_rendered: u64,
    pub decoder_submitted: u64,
    pub decoder_dropped: u64,
    pub decoder_waiting_keyframe_drops: u64,
    pub decoder_waiting_for_keyframe: bool,
    pub decoder_deferred_idr_pending: bool,
    pub decoder_errors: u64,
    pub decode_avg_ms: f64,
    pub link_rtt_ms: f64,
    pub decoder_opens: u64,
    pub decoder_recoveries: u64,
    pub input_events: u64,
    pub input_rejected: u64,
    pub rx_bytes: u64,
    pub tx_bytes: u64,
    pub sessions_started: u64,
    pub worker_exits: u64,
    pub work_mode: u8,
    pub work_mode_rejection_count: u64,
    pub work_mode_ack_revision: u64,
    pub stream_quality_preset: u8,
    pub max_bitrate_mbps: u16,
    pub color_profile_mode: u8,
    pub active_color_profile: u8,
    pub client_supports_hevc_main10: bool,
    pub client_supports_hdr10_display: bool,
    pub client_supports_hevc_444: bool,
    pub dynamic_range_mode: u8,
    pub active_dynamic_range: u8,
    pub active_pixel_format: String,
    pub hdr_fallback_8bit: bool,
    pub runtime_main10_fallback: bool,
    pub host_supports_mirror_display: bool,
    pub host_supports_stream_quality: bool,
    pub host_supports_stylus_pen: bool,
    pub host_supports_canvas_native_touch: bool,
    pub host_supports_color_profile: bool,
    pub host_supports_hdr10: bool,
    pub host_supports_clipboard_sync: bool,
    pub host_supports_text_input: bool,
    pub host_supports_mic_uplink: bool,
    pub mic_requested: bool,
    pub mic_active: bool,
    pub mic_remote_muted: bool,
    pub mic_driver_unavailable: bool,
    pub mic_host_ack: bool,
    pub mic_hot_standby: bool,
    pub mic_muted: bool,
    pub mic_aec_ns_enabled: bool,
    pub mic_control_seq: u64,
    pub mic_session_gen: u64,
    pub mic_request_gen: u64,
    pub mic_rms_level: f32,
    pub tablet_target_width: u32,
    pub tablet_target_height: u32,
    pub host_os: String,
    pub trackpad_backend: String,
    pub input_capabilities: u32,
    pub audio_active: bool,
    pub audio_fill_ms: f64,
    pub audio_target_ms: f64,
    pub audio_rate_ppm: f64,
    pub audio_underruns: u64,
    pub audio_trims: u64,
    pub audio_mode: String,
    pub transport: String,
    pub lan_is_usb_ip: bool,
    pub lan_ip: String,
    pub lan_host_name: String,
    pub lan_fingerprint: String,
    pub lan_rtt_ms: f64,
    pub lan_loss_pct: f64,
    pub lan_fec_recovered: u64,
    pub lan_unrecoverable: u64,
    pub lan_bitrate_kbps: u32,
    pub lan_error: String,
    pub stream_id: u64,
    pub session_generation: u64,
    pub consecutive_render_stalls: i32,
}

impl Default for RuntimeSnapshotFields {
    fn default() -> Self {
        Self {
            state: "idle".to_owned(),
            failure: String::new(),
            profile: "none".to_owned(),
            codec: String::new(),
            resolution: String::new(),
            preferred_codec: "auto".to_owned(),
            preferred_refresh_hz: 0,
            preferred_refresh_label: "自动".to_owned(),
            preferred_resolution: "auto".to_owned(),
            display_resolution: String::new(),
            display_refresh_hz: 60,
            lifecycle: "unknown".to_owned(),
            surface: "none".to_owned(),
            surface_generation: 0,
            error: String::new(),
            frames: 0,
            frames_received: 0,
            frames_dropped: 0,
            decoder_rendered: 0,
            decoder_keyframes_rendered: 0,
            decoder_submitted: 0,
            decoder_dropped: 0,
            decoder_waiting_keyframe_drops: 0,
            decoder_waiting_for_keyframe: false,
            decoder_deferred_idr_pending: false,
            decoder_errors: 0,
            decode_avg_ms: -1.0,
            link_rtt_ms: -1.0,
            decoder_opens: 0,
            decoder_recoveries: 0,
            input_events: 0,
            input_rejected: 0,
            rx_bytes: 0,
            tx_bytes: 0,
            sessions_started: 0,
            worker_exits: 0,
            work_mode: 1,
            work_mode_rejection_count: 0,
            work_mode_ack_revision: 0,
            stream_quality_preset: 0,
            max_bitrate_mbps: 0,
            color_profile_mode: 0,
            active_color_profile: 0,
            client_supports_hevc_main10: false,
            client_supports_hdr10_display: false,
            client_supports_hevc_444: false,
            dynamic_range_mode: 0,
            active_dynamic_range: 0,
            active_pixel_format: String::new(),
            hdr_fallback_8bit: false,
            runtime_main10_fallback: false,
            host_supports_mirror_display: false,
            host_supports_stream_quality: false,
            host_supports_stylus_pen: false,
            host_supports_canvas_native_touch: false,
            host_supports_color_profile: false,
            host_supports_hdr10: false,
            host_supports_clipboard_sync: false,
            host_supports_text_input: false,
            host_supports_mic_uplink: false,
            mic_requested: false,
            mic_active: false,
            mic_remote_muted: false,
            mic_driver_unavailable: false,
            mic_host_ack: false,
            mic_hot_standby: false,
            mic_muted: true,
            mic_aec_ns_enabled: true,
            mic_control_seq: 0,
            mic_session_gen: 0,
            mic_request_gen: 0,
            mic_rms_level: 0.0,
            tablet_target_width: 0,
            tablet_target_height: 0,
            host_os: "unknown".to_owned(),
            trackpad_backend: "unknown".to_owned(),
            input_capabilities: 0,
            audio_active: false,
            audio_fill_ms: 0.0,
            audio_target_ms: 0.0,
            audio_rate_ppm: 0.0,
            audio_underruns: 0,
            audio_trims: 0,
            audio_mode: "未启用".to_owned(),
            transport: "none".to_owned(),
            lan_is_usb_ip: false,
            lan_ip: String::new(),
            lan_host_name: String::new(),
            lan_fingerprint: String::new(),
            lan_rtt_ms: -1.0,
            lan_loss_pct: 0.0,
            lan_fec_recovered: 0,
            lan_unrecoverable: 0,
            lan_bitrate_kbps: 0,
            lan_error: String::new(),
            stream_id: 0,
            session_generation: 0,
            consecutive_render_stalls: 0,
        }
    }
}

/// Serializes the unified Android + HarmonyOS snapshot JSON.
#[must_use]
pub fn serialize_unified_snapshot_json(
    fields: &RuntimeSnapshotFields,
    diag: &MobilePerformanceDiagnostics,
    now_ns: u64,
) -> String {
    let receive = diag.receive.sample(now_ns);
    let submit = diag.submit.sample(now_ns);
    let render = diag.render.sample(now_ns);
    let keyframes = diag.keyframes.sample(now_ns);
    let mft_cong = diag.mft_congestion.sample(now_ns);
    let idr_reject = diag.idr_reject.sample(now_ns);
    let unrec = diag.unrecoverable.sample(now_ns);
    let udp_bytes = diag.udp_bytes.sample(now_ns);
    let udp_data = diag.udp_data_bytes.sample(now_ns);
    let udp_fec = diag.udp_fec_bytes.sample(now_ns);
    let tcp_total = diag.tcp_total_bytes.sample(now_ns);
    let tcp_fallback = diag.tcp_fallback_frames.sample(now_ns);
    let tcp_video_frames = diag.tcp_video_frames_window.sample(now_ns);
    let measured_rx = diag.measured_rx_bytes.sample(now_ns);
    let recovery = diag.recovery.snapshot();
    let j = &diag.decoder_jitter;

    let receive_snap = make_performance_stage_snapshot(PerformanceStage::ClientReceive, &receive);
    let submit_snap = make_performance_stage_snapshot(PerformanceStage::ClientSubmit, &submit);
    let render_snap = make_performance_stage_snapshot(PerformanceStage::ClientRender, &render);

    let mut out = String::with_capacity(4096);
    out.push('{');

    push_json_str(&mut out, "session", &fields.state, true);

    json_fields!(&mut out,
        str: "state" => &fields.state,
        str: "failure" => &fields.failure,
        str: "profile" => &fields.profile,
        str: "codec" => &fields.codec,
        str: "resolution" => &fields.resolution,
        str: "preferredCodec" => &fields.preferred_codec,
        u64: "preferredRefreshHz" => u64::from(fields.preferred_refresh_hz),
        str: "preferredRefreshLabel" => &fields.preferred_refresh_label,
        str: "preferredResolution" => &fields.preferred_resolution,
        str: "displayResolution" => &fields.display_resolution,
        u64: "displayRefreshHz" => u64::from(fields.display_refresh_hz),
        str: "lifecycle" => &fields.lifecycle,
        str: "surface" => &fields.surface,
        u64: "surface_generation" => u64::from(fields.surface_generation),
        str: "error" => &fields.error,
        u64: "frames" => fields.frames,
        u64: "framesReceived" => fields.frames_received,
        u64: "framesDropped" => fields.frames_dropped,
        u64: "decoderRendered" => fields.decoder_rendered,
        u64: "decoderKeyframesRendered" => fields.decoder_keyframes_rendered,
        u64: "decoderSubmitted" => fields.decoder_submitted,
        u64: "decoderDropped" => fields.decoder_dropped,
        u64: "decoderWaitingKeyframeDrops" => fields.decoder_waiting_keyframe_drops,
        bool: "decoderWaitingForKeyframe" => fields.decoder_waiting_for_keyframe,
        bool: "decoderDeferredIdrPending" => fields.decoder_deferred_idr_pending,
        u64: "decoderErrors" => fields.decoder_errors,
        f64_2: "decoderPushMaxGapMs" => j.push_max_gap_ms,
        f64_2: "decoderPushAvgGapMs" => j.push_avg_gap_ms,
        f64_2: "decoderOutMinGapMs" => j.out_min_gap_ms,
        f64_2: "decoderOutAvgGapMs" => j.out_avg_gap_ms,
        f64_2: "decoderOutMaxGapMs" => j.out_max_gap_ms,
        u64: "decoderFrames5s" => j.frames_5s,
        u64: "decoderPushJitter2x" => j.push_jitter_2x_frames,
        u64: "decoderPushJitter3x" => j.push_jitter_3x_frames,
        u64: "decoderOutJitter2x" => j.out_jitter_2x_frames,
        u64: "decoderOutJitter3x" => j.out_jitter_3x_frames,
        u64: "decoderWinPushJitter2x" => j.win_push_jitter_2x_frames,
        u64: "decoderWinPushJitter3x" => j.win_push_jitter_3x_frames,
        u64: "decoderWinOutJitter2x" => j.win_out_jitter_2x_frames,
        u64: "decoderWinOutJitter3x" => j.win_out_jitter_3x_frames,
        f64_2: "decoderQueueWaitAvgMs" => diag.decoder_queue_wait_avg_ms,
        f64_2: "decoderQueueWaitMaxMs" => diag.decoder_queue_wait_max_ms,
        u64: "decoderQueueDepthMax" => u64::from(diag.decoder_queue_depth_max),
        f64_2: "decoderWinPushMaxGapMs" => j.win_push_max_gap_ms,
        f64_2: "decoderWinOutMinGapMs" => j.win_out_min_gap_ms,
        f64_2: "decoderWinOutAvgGapMs" => j.win_out_avg_gap_ms,
        f64_2: "decoderWinOutMaxGapMs" => j.win_out_max_gap_ms,
        u64: "decoderWinFrames" => j.win_frames,
        u64: "decoderRecoveries" => fields.decoder_recoveries,
        f64_2: "decodeAvgMs" => fields.decode_avg_ms,
        f64_2: "linkRttMs" => fields.link_rtt_ms,
        u64: "decoderOpens" => fields.decoder_opens,
        u64: "inputSent" => fields.input_events,
        u64: "input" => fields.input_events,
        u64: "inputRejected" => fields.input_rejected,
        u64: "rxBytes" => fields.rx_bytes,
        u64: "rx" => fields.rx_bytes,
        u64: "txBytes" => fields.tx_bytes,
        u64: "tx" => fields.tx_bytes,
        u64: "sessions" => fields.sessions_started,
        u64: "workerExits" => fields.worker_exits,
        u64: "workMode" => u64::from(fields.work_mode.max(1)),
        u64: "workModeRejectionCount" => fields.work_mode_rejection_count,
        u64: "workModeAckRevision" => fields.work_mode_ack_revision,
        u64: "streamQualityPreset" => u64::from(fields.stream_quality_preset),
        u64: "maxBitrateMbps" => u64::from(fields.max_bitrate_mbps),
        u64: "colorProfileMode" => u64::from(fields.color_profile_mode),
        u64: "activeColorProfile" => u64::from(fields.active_color_profile),
        bool: "clientSupportsHevcMain10" => fields.client_supports_hevc_main10,
        bool: "clientSupportsHdr10Display" => fields.client_supports_hdr10_display,
        bool: "clientSupportsHevc444" => fields.client_supports_hevc_444,
        u64: "dynamicRangeMode" => u64::from(fields.dynamic_range_mode),
        u64: "activeDynamicRange" => u64::from(fields.active_dynamic_range),
        str: "activePixelFormat" => &fields.active_pixel_format,
        bool: "hdrFallback8Bit" => fields.hdr_fallback_8bit,
        bool: "runtimeMain10Fallback" => fields.runtime_main10_fallback,
        bool: "hostSupportsMirrorDisplay" => fields.host_supports_mirror_display,
        bool: "hostSupportsStreamQuality" => fields.host_supports_stream_quality,
        bool: "hostSupportsStylusPen" => fields.host_supports_stylus_pen,
        bool: "hostSupportsCanvasNativeTouch" => fields.host_supports_canvas_native_touch,
        bool: "hostSupportsColorProfile" => fields.host_supports_color_profile,
        bool: "hostSupportsHdr10" => fields.host_supports_hdr10,
        bool: "hostSupportsClipboardSync" => fields.host_supports_clipboard_sync,
        bool: "hostSupportsTextInput" => fields.host_supports_text_input,
        bool: "hostSupportsMicUplink" => fields.host_supports_mic_uplink,
        bool: "micRequested" => fields.mic_requested,
        bool: "micActive" => fields.mic_active,
        bool: "micRemoteMuted" => fields.mic_remote_muted,
        bool: "micDriverUnavailable" => fields.mic_driver_unavailable,
        bool: "micHostAck" => fields.mic_host_ack,
        bool: "micHotStandby" => fields.mic_hot_standby,
        bool: "micMuted" => fields.mic_muted,
        bool: "micAecNsEnabled" => fields.mic_aec_ns_enabled,
        u64: "micControlSeq" => fields.mic_control_seq,
        u64: "micSessionGen" => fields.mic_session_gen,
        u64: "micRequestGen" => fields.mic_request_gen,
        f64_2: "micRmsLevel" => f64::from(fields.mic_rms_level),
        f64p: "micRms" => f64::from(fields.mic_rms_level),
        u64: "tabletTargetWidth" => u64::from(fields.tablet_target_width),
        u64: "tabletTargetHeight" => u64::from(fields.tablet_target_height),
        str: "hostOs" => &fields.host_os,
        str: "trackpadBackend" => &fields.trackpad_backend,
        u64: "inputCapabilities" => u64::from(fields.input_capabilities),
        bool: "audioActive" => fields.audio_active,
        f64_2: "audioFillMs" => fields.audio_fill_ms,
        f64_2: "audioTargetMs" => fields.audio_target_ms,
        f64_2: "audioRatePpm" => fields.audio_rate_ppm,
        u64: "audioUnderruns" => fields.audio_underruns,
        u64: "audioTrims" => fields.audio_trims,
        str: "audioMode" => &fields.audio_mode,
        str: "transport" => &fields.transport,
        bool: "lanIsUsbIp" => fields.lan_is_usb_ip,
        str: "lanIp" => &fields.lan_ip,
        str: "lanHostName" => &fields.lan_host_name,
        str: "lanFingerprint" => &fields.lan_fingerprint,
        f64_2: "lanRttMs" => fields.lan_rtt_ms,
        f64_2: "lanLossPct" => fields.lan_loss_pct,
        u64: "lanFecRecovered" => fields.lan_fec_recovered,
        u64: "lanUnrecoverable" => fields.lan_unrecoverable,
        u64: "lanBitrateKbps" => u64::from(fields.lan_bitrate_kbps),
        str: "lanError" => &fields.lan_error,
        u64: "streamId" => fields.stream_id,
        u64: "sessionGeneration" => fields.session_generation,
        i64: "consecutiveRenderStalls" => i64::from(fields.consecutive_render_stalls)
    );

    // Flat Android performance fields (UiModels.java)
    push_flat_stage_json(&mut out, "clientReceive", &receive_snap);

    push_flat_stage_json(&mut out, "clientSubmit", &submit_snap);

    push_flat_stage_json(&mut out, "clientRender", &render_snap);

    json_fields!(&mut out,
        u64: "keyframeCount" => keyframes.cumulative,
        u64: "keyframeWindow" => keyframes.window_delta,
        u64: "keyframeEpoch" => keyframes.epoch,
        u64: "keyframeRollbackCount" => keyframes.rollback_count,
        bool: "keyframeRollbackDetected" => keyframes.rollback_detected,
        u64: "mftCongestion" => mft_cong.cumulative,
        u64: "mftCongestionWindow" => mft_cong.window_delta,
        u64: "idrReject" => idr_reject.cumulative,
        u64: "idrRejectWindow" => idr_reject.window_delta,
        u64: "idrRejectEpoch" => idr_reject.epoch,
        u64: "idrRejectRollbackCount" => idr_reject.rollback_count,
        bool: "idrRejectRollbackDetected" => idr_reject.rollback_detected,
        u64: "unrecoverable" => unrec.cumulative,
        u64: "unrecoverableWindow" => unrec.window_delta,
        u64: "unrecoverableEpoch" => unrec.epoch,
        u64: "unrecoverableRollbackCount" => unrec.rollback_count,
        bool: "unrecoverableRollbackDetected" => unrec.rollback_detected,
        u64: "udpBytesReceived" => udp_bytes.cumulative,
        u64: "udpDataBytesReceived" => udp_data.cumulative,
        u64: "udpFecBytesReceived" => udp_fec.cumulative,
        u64: "udpBytesWindow" => udp_bytes.window_delta,
        u64: "udpDataBytesWindow" => udp_data.window_delta,
        u64: "udpFecBytesWindow" => udp_fec.window_delta,
        u64: "tcpBytesReceived" => tcp_total.cumulative,
        u64: "tcpBytesSent" => diag.tcp_bytes_sent_total,
        u64: "tcpBytesWindow" => tcp_total.window_delta,
        u64: "tcpFallbackFrames" => tcp_fallback.cumulative,
        u64: "tcpFallbackFramesWindow" => tcp_fallback.window_delta,
        u64: "tcpVideoFrames" => tcp_video_frames.cumulative,
        u64: "tcpVideoFramesWindow" => tcp_video_frames.window_delta,
        f64_2: "measuredBitrateKbps" => window_bitrate_kbps(&measured_rx),
        u64: "targetBitrateKbps" => diag.target_bitrate_kbps,
        str: "targetBitrateSource" => &diag.target_bitrate_source,
        u64: "recoveryRequests" => recovery.requests,
        u64: "recoveryPeerRequests" => recovery.peer_requests,
        u64: "recoveryCongestionRequests" => recovery.congestion_requests,
        u64: "recoveryClientRequests" => recovery.client_requests,
        u64: "recoveryCompleted" => recovery.completed,
        u64: "recoverySuperseded" => recovery.superseded,
        u64: "recoveryPending" => recovery.pending,
        u64: "recoveryLastWaitNs" => recovery.last_wait_ns,
        u64: "recoveryMaxWaitNs" => recovery.max_wait_ns,
        u64: "recoveryEpoch" => recovery.epoch,
        str: "recoveryLastSource" => &recovery.last_source,
        u64: "idrCooldownRejects" => diag.idr_cooldown_rejects,
        bool: "lastDisconnectValid" => diag.last_disconnect.valid,
        str: "lastDisconnectReason" => &diag.last_disconnect.reason,
        u64: "lastDisconnectGeneration" => diag.last_disconnect.generation,
        u64: "lastDisconnectLinkId" => diag.last_disconnect.link_id,
        u64: "lastDisconnectAtUnixMs" => diag.last_disconnect.at_unix_ms,
        u64: "reconnectAttempts" => diag.reconnect.attempts,
        u64: "reconnectCompleted" => diag.reconnect.completed,
        u64: "reconnectLastDurationMs" => diag.reconnect.last_duration_ms,
        u64: "reconnectMaxDurationMs" => diag.reconnect.max_duration_ms,
        str: "reconnectLastSource" => &diag.reconnect.last_source
    );

    // Nested HarmonyOS performance object (UiModels.ets)
    out.push_str(",\"performance\":");
    diag.write_performance_json(&mut out, now_ns);

    out.push('}');
    out
}

#[cfg(test)]
mod harmony_perf_diag_parity_tests {
    use super::*;
    use crate::video_recovery_policy::DecoderJitterTracker;
    use deskmate_transport::performance_diagnostics::compute_window_fps;

    #[test]
    fn synthetic_windows_and_idle_zero() {
        let mut diagnostics = MobilePerformanceDiagnostics::new(1000);
        diagnostics.observe_generation(1, 100);
        diagnostics.observe_stream(7, 100);
        diagnostics.observe_receive(2, 100);
        diagnostics.observe_submit(1, 100);
        diagnostics.observe_render(0, 100);
        diagnostics.observe_keyframes(1, 100);
        diagnostics.observe_mft_congestion(0, 100);
        diagnostics.observe_idr_reject(0, 100);
        diagnostics.observe_unrecoverable(0, 100);

        let receive = diagnostics.receive.sample(100);
        assert_eq!(receive.cumulative, 2);
        assert_eq!(receive.window_delta, 2);
        assert_eq!(receive.window_elapsed_ns, 0);

        diagnostics.observe_receive(2, 1100);
        let boundary = diagnostics.receive.sample(1100);
        assert_eq!(boundary.window_delta, 0);
        assert_eq!(boundary.last_completed_window_delta, 2);
        assert_eq!(boundary.window_started_ns, 1100);
        assert_eq!(boundary.window_elapsed_ns, 0);

        diagnostics.observe_receive(3, 1600);
        diagnostics.observe_receive(3, 2600);
        let crossed = diagnostics.receive.sample(2600);
        assert_eq!(crossed.window_delta, 0);
        assert_eq!(crossed.last_completed_window_delta, 1);
        assert_eq!(crossed.window_started_ns, 2100);

        diagnostics.observe_receive(3, 3600);
        let idle = diagnostics.receive.sample(3600);
        assert_eq!(idle.window_delta, 0);
        assert_eq!(idle.last_completed_window_delta, 0);
        assert_eq!(
            compute_window_fps(diagnostics.render.sample(3600).window_delta, 0),
            0.0
        );
    }

    #[test]
    fn rollback_and_stream_reset() {
        let mut diagnostics = MobilePerformanceDiagnostics::new(1000);
        diagnostics.observe_generation(1, 100);
        diagnostics.observe_stream(3, 100);
        diagnostics.observe_receive(10, 100);
        diagnostics.observe_udp_bytes(1000, 800, 200, 100);

        diagnostics.observe_receive(8, 500);
        let rollback = diagnostics.receive.sample(500);
        assert_eq!(rollback.cumulative, 8);
        assert_eq!(rollback.window_delta, 0);
        assert!(rollback.rollback_detected);
        assert_eq!(rollback.rollback_count, 1);
        assert_eq!(rollback.epoch, 3);

        diagnostics.observe_receive(12, 700);
        diagnostics.observe_stream(4, 800);
        let stream = diagnostics.receive.sample(800);
        assert_eq!(stream.cumulative, 12);
        assert_eq!(stream.window_delta, 0);
        assert_eq!(stream.window_started_ns, 800);
        assert_eq!(stream.epoch, 4);
        let udp = diagnostics.udp_bytes.sample(800);
        assert_eq!(udp.cumulative, 1000);
        assert_eq!(udp.window_delta, 0);

        diagnostics.observe_generation(2, 900);
        let generation = diagnostics.receive.sample(900);
        assert_eq!(generation.cumulative, 0);
        assert_eq!(generation.window_delta, 0);
        assert_eq!(diagnostics.udp_bytes_total, 0);
    }

    #[test]
    fn transport_accounting_and_json() {
        let mut diagnostics = MobilePerformanceDiagnostics::new(1000);
        diagnostics.observe_generation(4, 100);
        diagnostics.observe_stream(9, 100);
        diagnostics.observe_udp_bytes(1500, 1200, 300, 100);
        diagnostics.observe_udp_datagrams(8, 7);
        diagnostics.observe_tcp_bytes(2400, 3200, 3, 100);
        diagnostics.observe_target_bitrate_kbps(25_000);
        diagnostics.observe_measured_rx_bytes(4700, 100);
        diagnostics.observe_measured_rx_bytes(4700, 600);
        diagnostics.observe_lan_bitrate_kbps(18_800);
        diagnostics.observe_keyframes(2, 600);
        diagnostics.observe_idr_reject(4, 600);
        diagnostics.observe_unrecoverable(1, 600);

        assert_eq!(
            diagnostics.udp_bytes_total,
            diagnostics.udp_data_bytes_total + diagnostics.udp_fec_bytes_total
        );
        assert_eq!(diagnostics.udp_bytes_total, 1500);
        assert_eq!(diagnostics.tcp_video_bytes_total, 2400);
        assert_eq!(diagnostics.tcp_total_bytes_total, 3200);
        assert_eq!(diagnostics.tcp_fallback_frames_total, 3);
        assert_eq!(diagnostics.target_bitrate_kbps, 25_000);
        assert_eq!(diagnostics.target_bitrate_source, "configured_max");
        assert!(diagnostics.measured_rx_bitrate_kbps() > 0.0);

        diagnostics.observe_recovery_request(RecoveryRequestSource::PeerRequest, 11, 200);
        diagnostics.observe_recovery_completion(11, 250);
        diagnostics.observe_recovery_request(RecoveryRequestSource::Congestion, 12, 300);
        diagnostics.observe_recovery_request(RecoveryRequestSource::QueueOverflow, 13, 400);
        diagnostics.observe_recovery_completion(13, 550);
        diagnostics.note_disconnect("lan_poll_error", 4, 4, 123_456_789);
        diagnostics.note_reconnect_attempt("lan_user", 600_000_000);
        diagnostics.note_reconnect_completed(1_100_000_000);

        let json = diagnostics.to_performance_json(1100);
        for token in [
            "\"streamId\":9",
            "\"generation\":4",
            "\"udpBytes\":1500",
            "\"udpDataBytes\":1200",
            "\"udpFecBytes\":300",
            "\"tcpVideoBytes\":2400",
            "\"tcpTotalBytes\":3200",
            "\"tcpFallbackFrames\":3",
            "\"targetBitrateKbps\":25000",
            "\"targetBitrateSource\":\"configured_max\"",
            "\"idrReject\":{\"cumulative\":4",
            "\"unrec\":{\"cumulative\":1",
            "\"requests\":3",
            "\"peerRequests\":1",
            "\"congestionRequests\":1",
            "\"clientRequests\":1",
            "\"completed\":2",
            "\"superseded\":1",
            "\"lastWaitNs\":150",
            "\"reason\":\"lan_poll_error\"",
            "\"generation\":4,\"linkId\":4",
            "\"attempts\":1,\"completed\":1,\"lastDurationMs\":500",
            "\"lastSource\":\"lan_user\"",
        ] {
            assert!(json.contains(token), "missing {token} in {json}");
        }
    }

    #[test]
    fn known_decoder_rebuild_vs_genuine_rollback() {
        let mut diagnostics = MobilePerformanceDiagnostics::new(1000);
        diagnostics.observe_generation(1, 100);
        diagnostics.observe_stream(7, 100);
        diagnostics.observe_submit(300, 200);
        diagnostics.observe_render(298, 200);
        diagnostics.observe_keyframes(5, 200);
        diagnostics.observe_idr_reject(2, 200);

        diagnostics.observe_decoder_rebuild(2, 500);
        diagnostics.observe_submit(0, 500);
        diagnostics.observe_render(0, 500);
        diagnostics.observe_keyframes(0, 500);
        diagnostics.observe_idr_reject(2, 500);
        diagnostics.observe_submit(1, 600);
        diagnostics.observe_render(1, 600);
        diagnostics.observe_keyframes(1, 600);
        let submit = diagnostics.submit.sample(600);
        assert!(!submit.rollback_detected && submit.rollback_count == 0);
        assert_eq!(submit.window_delta, 1);
        let render = diagnostics.render.sample(600);
        assert!(!render.rollback_detected && render.rollback_count == 0);
        assert_eq!(render.window_delta, 1);
        let kf = diagnostics.keyframes.sample(600);
        assert!(!kf.rollback_detected && kf.rollback_count == 0);
        let idr = diagnostics.idr_reject.sample(600);
        assert!(!idr.rollback_detected && idr.rollback_count == 0);

        diagnostics.observe_submit(10, 700);
        diagnostics.observe_submit(3, 800);
        let submit = diagnostics.submit.sample(800);
        assert!(submit.rollback_detected);
        assert_eq!(submit.rollback_count, 1);
    }

    #[test]
    fn decoder_jitter_tracker_and_json() {
        let mut tracker = DecoderJitterTracker::new(5_000_000_000);
        tracker.reset(90.0);

        tracker.on_push(1_000_000_000);
        tracker.on_push(1_011_000_000);
        tracker.on_push(1_036_000_000);
        tracker.on_push(1_088_330_000);
        tracker.on_push(1_099_330_000);

        assert!(!tracker.on_output(1_000_000_000));
        assert!(!tracker.on_output(1_011_000_000));
        assert!(!tracker.on_output(1_059_760_000));
        let live = tracker.snapshot();
        assert_eq!(live.win_frames, 3);
        assert!((live.win_push_max_gap_ms - 52.33).abs() < 0.01);
        assert!((live.win_out_max_gap_ms - 48.76).abs() < 0.01);
        assert_eq!(live.win_push_jitter_2x_frames, 2);
        assert_eq!(live.win_push_jitter_3x_frames, 1);
        assert_eq!(live.win_out_jitter_2x_frames, 1);
        assert_eq!(live.win_out_jitter_3x_frames, 1);

        assert!(tracker.on_output(6_000_000_000));
        let done = tracker.snapshot();
        assert_eq!(done.frames_5s, 4);
        assert_eq!(done.win_frames, 0);
        assert!((done.push_max_gap_ms - 52.33).abs() < 0.01);
        assert!((done.push_avg_gap_ms - (11.0 + 25.0 + 52.33 + 11.0) / 4.0).abs() < 0.01);
        assert!((done.out_min_gap_ms - 11.0).abs() < 0.01);
        assert!((done.out_max_gap_ms - 4940.24).abs() < 0.02);
        assert_eq!(done.push_jitter_2x_frames, 2);
        assert_eq!(done.push_jitter_3x_frames, 1);
        assert_eq!(done.out_jitter_2x_frames, 2);
        assert_eq!(done.out_jitter_3x_frames, 2);

        let mut diagnostics = MobilePerformanceDiagnostics::new(1000);
        diagnostics.observe_generation(1, 100);
        diagnostics.observe_stream(1, 100);
        diagnostics.observe_decoder_jitter(done);
        diagnostics.observe_decoder_queue_metrics(5.0, 8.0, 3, 8.0);
        let json = diagnostics.to_performance_json(200);
        for token in [
            "\"decoderJitter\":{",
            "\"pushMaxGapMs\":52.33",
            "\"pushJitter2x\":2",
            "\"pushJitter3x\":1",
            "\"outJitter2x\":2",
            "\"outJitter3x\":2",
            "\"queueWaitAvgMs\":5",
            "\"queueWaitMaxMs\":8",
            "\"queueDepthMax\":3",
            "\"decoderQueueOverflow\":0",
        ] {
            assert!(json.contains(token), "missing {token} in {json}");
        }
    }

    #[test]
    fn unified_and_performance_json_exact_fingerprint() {
        fn fnv1a(text: &str) -> u64 {
            let mut hash: u64 = 0xcbf29ce484222325;
            for &b in text.as_bytes() {
                hash ^= u64::from(b);
                hash = hash.wrapping_mul(0x100000001b3);
            }
            hash
        }

        let mut diagnostics = MobilePerformanceDiagnostics::new(1000);
        diagnostics.observe_generation(2, 1000);
        diagnostics.observe_stream(42, 1000);
        diagnostics.observe_receive(120, 1000);
        diagnostics.observe_submit(118, 1100);
        diagnostics.observe_render(117, 1200);
        diagnostics.observe_keyframes(5, 1300);
        diagnostics.observe_mft_congestion(2, 1400);
        diagnostics.observe_idr_reject(1, 1500);
        diagnostics.observe_unrecoverable(1, 1600);
        diagnostics.observe_udp_bytes(9000, 7000, 2000, 1700);
        diagnostics.observe_udp_datagrams(60, 55);
        diagnostics.observe_tcp_bytes(4000, 8000, 3, 1800);
        diagnostics.observe_target_bitrate_kbps(20_000);
        diagnostics.observe_measured_rx_bytes(120_000, 2000);
        diagnostics.observe_measured_rx_bytes(150_000, 600_000_000);
        diagnostics.observe_lan_bitrate_kbps(12_500);
        diagnostics.observe_recovery_request(RecoveryRequestSource::PeerRequest, 1, 2000);
        diagnostics.note_disconnect("test \"reason\",\n换行", 3, 7, 999_888);
        diagnostics.note_reconnect_attempt("manual", 123_456);
        diagnostics.observe_decoder_jitter(DecoderJitterTracker::new(5_000_000_000).snapshot());
        diagnostics.observe_decoder_queue_metrics(1.25, 4.5, 3, 2.75);

        let fields = RuntimeSnapshotFields {
            state: "streaming \"ok\" 中文".to_owned(),
            frames: 1234,
            work_mode: 2,
            mic_rms_level: 0.1234,
            audio_fill_ms: 15.678,
            lan_rtt_ms: 3.456,
            consecutive_render_stalls: -3,
            ..RuntimeSnapshotFields::default()
        };
        let now_ns = 700_000_000;
        let perf_json = diagnostics.to_performance_json(now_ns);
        let snap_json = serialize_unified_snapshot_json(&fields, &diagnostics, now_ns);
        assert_eq!(perf_json.len(), 2365);
        assert_eq!(fnv1a(&perf_json), 0xa89c75f52782bbb);
        assert_eq!(snap_json.len(), 7191);
        assert_eq!(fnv1a(&snap_json), 0xd484b10fe72c6d55);
    }
}
