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

fn write_stage_json(out: &mut String, stage: PerformanceStage, counter: &CounterWindowSnapshot) {
    let snap = make_performance_stage_snapshot(stage, counter);
    out.push('{');
    push_json_str(out, "stage", &snap.stage_id, true);
    push_json_u64(out, "frames", snap.frames, false);
    push_json_u64(out, "windowFrames", snap.window_frames, false);
    push_json_u64(out, "windowElapsedNs", snap.window_elapsed_ns, false);
    push_json_f64_precise(out, "windowFps", snap.window_fps, false);
    push_json_u64(out, "epoch", snap.epoch, false);
    push_json_u64(out, "rollbackCount", snap.rollback_count, false);
    push_json_bool(out, "rollbackDetected", snap.rollback_detected, false);
    out.push('}');
}

fn write_counter_json(out: &mut String, counter: &CounterWindowSnapshot) {
    out.push('{');
    push_json_u64(out, "cumulative", counter.cumulative, true);
    push_json_u64(out, "window", counter.window_delta, false);
    push_json_u64(
        out,
        "lastCompletedWindow",
        counter.last_completed_window_delta,
        false,
    );
    push_json_u64(out, "epoch", counter.epoch, false);
    push_json_u64(out, "rollbackCount", counter.rollback_count, false);
    push_json_bool(out, "rollbackDetected", counter.rollback_detected, false);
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
        self.receive.rebase(self.last_observed[IDX_RECEIVE], now_ns);
        self.submit.rebase(self.last_observed[IDX_SUBMIT], now_ns);
        self.render.rebase(self.last_observed[IDX_RENDER], now_ns);
        self.keyframes
            .rebase(self.last_observed[IDX_KEYFRAMES], now_ns);
        self.mft_congestion
            .rebase(self.last_observed[IDX_MFT_CONGESTION], now_ns);
        self.idr_reject
            .rebase(self.last_observed[IDX_IDR_REJECT], now_ns);
        self.unrecoverable
            .rebase(self.last_observed[IDX_UNRECOVERABLE], now_ns);
        self.udp_bytes
            .rebase(self.last_observed[IDX_UDP_BYTES], now_ns);
        self.udp_data_bytes
            .rebase(self.last_observed[IDX_UDP_DATA_BYTES], now_ns);
        self.udp_fec_bytes
            .rebase(self.last_observed[IDX_UDP_FEC_BYTES], now_ns);
        self.tcp_video_bytes
            .rebase(self.last_observed[IDX_TCP_VIDEO_BYTES], now_ns);
        self.tcp_total_bytes
            .rebase(self.last_observed[IDX_TCP_TOTAL_BYTES], now_ns);
        self.tcp_fallback_frames
            .rebase(self.last_observed[IDX_TCP_FALLBACK_FRAMES], now_ns);
        self.measured_rx_bytes
            .rebase(self.last_observed[IDX_MEASURED_RX_BYTES], now_ns);
        self.tcp_video_frames_window
            .rebase(self.tcp_video_frames_total, now_ns);
        self.recovery.reset(now_ns);
    }

    fn reset_for_new_generation(&mut self, now_ns: u64) {
        self.receive.rebase(0, now_ns);
        self.submit.rebase(0, now_ns);
        self.render.rebase(0, now_ns);
        self.keyframes.rebase(0, now_ns);
        self.mft_congestion.rebase(0, now_ns);
        self.idr_reject.rebase(0, now_ns);
        self.unrecoverable.rebase(0, now_ns);
        self.udp_bytes.rebase(0, now_ns);
        self.udp_data_bytes.rebase(0, now_ns);
        self.udp_fec_bytes.rebase(0, now_ns);
        self.tcp_video_bytes.rebase(0, now_ns);
        self.tcp_total_bytes.rebase(0, now_ns);
        self.tcp_fallback_frames.rebase(0, now_ns);
        self.measured_rx_bytes.rebase(0, now_ns);
        self.tcp_video_frames_window.rebase(0, now_ns);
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

    pub fn observe_receive(&mut self, frames: u64, now_ns: u64) {
        self.now_ns = now_ns;
        self.last_observed[IDX_RECEIVE] = frames;
        let _ = self.receive.observe(frames, now_ns);
    }

    pub fn observe_submit(&mut self, frames: u64, now_ns: u64) {
        self.now_ns = now_ns;
        self.last_observed[IDX_SUBMIT] = frames;
        let _ = self.submit.observe(frames, now_ns);
    }

    pub fn observe_render(&mut self, frames: u64, now_ns: u64) {
        self.now_ns = now_ns;
        self.last_observed[IDX_RENDER] = frames;
        let _ = self.render.observe(frames, now_ns);
    }

    pub fn observe_keyframes(&mut self, count: u64, now_ns: u64) {
        self.now_ns = now_ns;
        self.last_observed[IDX_KEYFRAMES] = count;
        let _ = self.keyframes.observe(count, now_ns);
    }

    pub fn observe_mft_congestion(&mut self, count: u64, now_ns: u64) {
        self.now_ns = now_ns;
        self.last_observed[IDX_MFT_CONGESTION] = count;
        let _ = self.mft_congestion.observe(count, now_ns);
    }

    pub fn observe_idr_reject(&mut self, count: u64, now_ns: u64) {
        self.now_ns = now_ns;
        self.last_observed[IDX_IDR_REJECT] = count;
        let _ = self.idr_reject.observe(count, now_ns);
    }

    pub fn observe_unrecoverable(&mut self, count: u64, now_ns: u64) {
        self.now_ns = now_ns;
        self.last_observed[IDX_UNRECOVERABLE] = count;
        let _ = self.unrecoverable.observe(count, now_ns);
    }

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

    pub fn observe_measured_rx_bytes(&mut self, bytes: u64, now_ns: u64) {
        self.now_ns = now_ns;
        self.last_observed[IDX_MEASURED_RX_BYTES] = bytes;
        let _ = self.measured_rx_bytes.observe(bytes, now_ns);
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
        push_json_u64(out, "generation", self.generation, false);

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

        push_json_u64(out, "udpBytes", udp_bytes.cumulative, false);
        push_json_u64(out, "udpDataBytes", udp_data.cumulative, false);
        push_json_u64(out, "udpFecBytes", udp_fec.cumulative, false);
        push_json_u64(out, "udpBytesWindow", udp_bytes.window_delta, false);
        push_json_u64(out, "udpDataBytesWindow", udp_data.window_delta, false);
        push_json_u64(out, "udpFecBytesWindow", udp_fec.window_delta, false);
        push_json_u64(
            out,
            "udpDatagramsReceived",
            self.udp_datagrams_received,
            false,
        );
        push_json_u64(
            out,
            "udpDatagramsAccepted",
            self.udp_datagrams_accepted,
            false,
        );
        push_json_u64(out, "tcpVideoBytes", tcp_video.cumulative, false);
        push_json_u64(out, "tcpVideoBytesWindow", tcp_video.window_delta, false);
        push_json_u64(out, "tcpTotalBytes", tcp_total.cumulative, false);
        push_json_u64(out, "tcpTotalBytesWindow", tcp_total.window_delta, false);
        push_json_u64(out, "tcpFallbackFrames", tcp_fallback.cumulative, false);
        push_json_u64(
            out,
            "tcpFallbackFramesWindow",
            tcp_fallback.window_delta,
            false,
        );
        push_json_u64(
            out,
            "configuredMaxBitrateKbps",
            self.configured_max_bitrate_kbps,
            false,
        );
        push_json_u64(out, "targetBitrateKbps", self.target_bitrate_kbps, false);
        push_json_str(
            out,
            "targetBitrateSource",
            &self.target_bitrate_source,
            false,
        );
        push_json_f64_precise(
            out,
            "measuredRxBitrateKbps",
            window_bitrate_kbps(&measured_rx),
            false,
        );
        push_json_u64(out, "lanBitrateKbps", self.lan_bitrate_kbps, false);

        out.push_str(",\"recovery\":{");
        push_json_u64(out, "requests", recovery.requests, true);
        push_json_u64(out, "peerRequests", recovery.peer_requests, false);
        push_json_u64(
            out,
            "congestionRequests",
            recovery.congestion_requests,
            false,
        );
        push_json_u64(out, "clientRequests", recovery.client_requests, false);
        push_json_u64(out, "completed", recovery.completed, false);
        push_json_u64(out, "superseded", recovery.superseded, false);
        push_json_u64(out, "pending", recovery.pending, false);
        push_json_u64(out, "lastWaitNs", recovery.last_wait_ns, false);
        push_json_u64(out, "maxWaitNs", recovery.max_wait_ns, false);
        push_json_u64(out, "epoch", recovery.epoch, false);
        push_json_str(out, "lastSource", &recovery.last_source, false);
        out.push('}');

        out.push_str(",\"lastDisconnect\":{");
        push_json_bool(out, "valid", self.last_disconnect.valid, true);
        push_json_str(out, "reason", &self.last_disconnect.reason, false);
        push_json_u64(out, "generation", self.last_disconnect.generation, false);
        push_json_u64(out, "linkId", self.last_disconnect.link_id, false);
        push_json_u64(out, "atUnixMs", self.last_disconnect.at_unix_ms, false);
        out.push('}');

        out.push_str(",\"reconnect\":{");
        push_json_u64(out, "attempts", self.reconnect.attempts, true);
        push_json_u64(out, "completed", self.reconnect.completed, false);
        push_json_u64(
            out,
            "lastDurationMs",
            self.reconnect.last_duration_ms,
            false,
        );
        push_json_u64(out, "maxDurationMs", self.reconnect.max_duration_ms, false);
        push_json_str(out, "lastSource", &self.reconnect.last_source, false);
        out.push('}');

        push_json_bool(
            out,
            "mftCongApplicable",
            self.mft_congestion_applicable,
            false,
        );
        push_json_u64(
            out,
            "decoderQueueOverflow",
            self.decoder_queue_overflow_drops,
            false,
        );
        push_json_u64(
            out,
            "decoderKeyframeSuperseded",
            self.decoder_keyframe_superseded_drops,
            false,
        );
        push_json_u64(
            out,
            "decoderIdrWaitRejects",
            self.decoder_idr_wait_rejects,
            false,
        );

        out.push_str(",\"decoderJitter\":{");
        push_json_f64_precise(out, "pushAvgGapMs", j.push_avg_gap_ms, true);
        push_json_f64_precise(out, "pushMaxGapMs", j.push_max_gap_ms, false);
        push_json_f64_precise(out, "outMinGapMs", j.out_min_gap_ms, false);
        push_json_f64_precise(out, "outAvgGapMs", j.out_avg_gap_ms, false);
        push_json_f64_precise(out, "outMaxGapMs", j.out_max_gap_ms, false);
        push_json_u64(out, "frames5s", j.frames_5s, false);
        push_json_u64(out, "pushJitter2x", j.push_jitter_2x_frames, false);
        push_json_u64(out, "pushJitter3x", j.push_jitter_3x_frames, false);
        push_json_u64(out, "outJitter2x", j.out_jitter_2x_frames, false);
        push_json_u64(out, "outJitter3x", j.out_jitter_3x_frames, false);
        push_json_f64_precise(out, "queueWaitAvgMs", self.decoder_queue_wait_avg_ms, false);
        push_json_f64_precise(out, "queueWaitMaxMs", self.decoder_queue_wait_max_ms, false);
        push_json_u64(
            out,
            "queueDepthMax",
            u64::from(self.decoder_queue_depth_max),
            false,
        );
        push_json_f64_precise(out, "winPushMaxGapMs", j.win_push_max_gap_ms, false);
        push_json_f64_precise(out, "winOutMinGapMs", j.win_out_min_gap_ms, false);
        push_json_f64_precise(out, "winOutAvgGapMs", j.win_out_avg_gap_ms, false);
        push_json_f64_precise(out, "winOutMaxGapMs", j.win_out_max_gap_ms, false);
        push_json_u64(out, "winFrames", j.win_frames, false);
        push_json_u64(out, "winPushJitter2x", j.win_push_jitter_2x_frames, false);
        push_json_u64(out, "winPushJitter3x", j.win_push_jitter_3x_frames, false);
        push_json_u64(out, "winOutJitter2x", j.win_out_jitter_2x_frames, false);
        push_json_u64(out, "winOutJitter3x", j.win_out_jitter_3x_frames, false);
        push_json_f64_precise(
            out,
            "winQueueWaitMaxMs",
            self.decoder_win_queue_wait_max_ms,
            false,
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
    push_json_str(&mut out, "state", &fields.state, false);
    push_json_str(&mut out, "failure", &fields.failure, false);
    push_json_str(&mut out, "profile", &fields.profile, false);
    push_json_str(&mut out, "codec", &fields.codec, false);
    push_json_str(&mut out, "resolution", &fields.resolution, false);
    push_json_str(&mut out, "preferredCodec", &fields.preferred_codec, false);
    push_json_u64(
        &mut out,
        "preferredRefreshHz",
        u64::from(fields.preferred_refresh_hz),
        false,
    );
    push_json_str(
        &mut out,
        "preferredRefreshLabel",
        &fields.preferred_refresh_label,
        false,
    );
    push_json_str(
        &mut out,
        "preferredResolution",
        &fields.preferred_resolution,
        false,
    );
    push_json_str(
        &mut out,
        "displayResolution",
        &fields.display_resolution,
        false,
    );
    push_json_u64(
        &mut out,
        "displayRefreshHz",
        u64::from(fields.display_refresh_hz),
        false,
    );
    push_json_str(&mut out, "lifecycle", &fields.lifecycle, false);
    push_json_str(&mut out, "surface", &fields.surface, false);
    push_json_u64(
        &mut out,
        "surface_generation",
        u64::from(fields.surface_generation),
        false,
    );
    push_json_str(&mut out, "error", &fields.error, false);

    push_json_u64(&mut out, "frames", fields.frames, false);
    push_json_u64(&mut out, "framesReceived", fields.frames_received, false);
    push_json_u64(&mut out, "framesDropped", fields.frames_dropped, false);
    push_json_u64(&mut out, "decoderRendered", fields.decoder_rendered, false);
    push_json_u64(
        &mut out,
        "decoderKeyframesRendered",
        fields.decoder_keyframes_rendered,
        false,
    );
    push_json_u64(
        &mut out,
        "decoderSubmitted",
        fields.decoder_submitted,
        false,
    );
    push_json_u64(&mut out, "decoderDropped", fields.decoder_dropped, false);
    push_json_u64(
        &mut out,
        "decoderWaitingKeyframeDrops",
        fields.decoder_waiting_keyframe_drops,
        false,
    );
    push_json_bool(
        &mut out,
        "decoderWaitingForKeyframe",
        fields.decoder_waiting_for_keyframe,
        false,
    );
    push_json_bool(
        &mut out,
        "decoderDeferredIdrPending",
        fields.decoder_deferred_idr_pending,
        false,
    );
    push_json_u64(&mut out, "decoderErrors", fields.decoder_errors, false);
    push_json_f64_2(&mut out, "decoderPushMaxGapMs", j.push_max_gap_ms, false);
    push_json_f64_2(&mut out, "decoderPushAvgGapMs", j.push_avg_gap_ms, false);
    push_json_f64_2(&mut out, "decoderOutMinGapMs", j.out_min_gap_ms, false);
    push_json_f64_2(&mut out, "decoderOutAvgGapMs", j.out_avg_gap_ms, false);
    push_json_f64_2(&mut out, "decoderOutMaxGapMs", j.out_max_gap_ms, false);
    push_json_u64(&mut out, "decoderFrames5s", j.frames_5s, false);
    push_json_u64(
        &mut out,
        "decoderPushJitter2x",
        j.push_jitter_2x_frames,
        false,
    );
    push_json_u64(
        &mut out,
        "decoderPushJitter3x",
        j.push_jitter_3x_frames,
        false,
    );
    push_json_u64(
        &mut out,
        "decoderOutJitter2x",
        j.out_jitter_2x_frames,
        false,
    );
    push_json_u64(
        &mut out,
        "decoderOutJitter3x",
        j.out_jitter_3x_frames,
        false,
    );
    push_json_u64(
        &mut out,
        "decoderWinPushJitter2x",
        j.win_push_jitter_2x_frames,
        false,
    );
    push_json_u64(
        &mut out,
        "decoderWinPushJitter3x",
        j.win_push_jitter_3x_frames,
        false,
    );
    push_json_u64(
        &mut out,
        "decoderWinOutJitter2x",
        j.win_out_jitter_2x_frames,
        false,
    );
    push_json_u64(
        &mut out,
        "decoderWinOutJitter3x",
        j.win_out_jitter_3x_frames,
        false,
    );
    push_json_f64_2(
        &mut out,
        "decoderQueueWaitAvgMs",
        diag.decoder_queue_wait_avg_ms,
        false,
    );
    push_json_f64_2(
        &mut out,
        "decoderQueueWaitMaxMs",
        diag.decoder_queue_wait_max_ms,
        false,
    );
    push_json_u64(
        &mut out,
        "decoderQueueDepthMax",
        u64::from(diag.decoder_queue_depth_max),
        false,
    );
    push_json_f64_2(
        &mut out,
        "decoderWinPushMaxGapMs",
        j.win_push_max_gap_ms,
        false,
    );
    push_json_f64_2(
        &mut out,
        "decoderWinOutMinGapMs",
        j.win_out_min_gap_ms,
        false,
    );
    push_json_f64_2(
        &mut out,
        "decoderWinOutAvgGapMs",
        j.win_out_avg_gap_ms,
        false,
    );
    push_json_f64_2(
        &mut out,
        "decoderWinOutMaxGapMs",
        j.win_out_max_gap_ms,
        false,
    );
    push_json_u64(&mut out, "decoderWinFrames", j.win_frames, false);
    push_json_u64(
        &mut out,
        "decoderRecoveries",
        fields.decoder_recoveries,
        false,
    );
    push_json_f64_2(&mut out, "decodeAvgMs", fields.decode_avg_ms, false);
    push_json_f64_2(&mut out, "linkRttMs", fields.link_rtt_ms, false);
    push_json_u64(&mut out, "decoderOpens", fields.decoder_opens, false);

    push_json_u64(&mut out, "inputSent", fields.input_events, false);
    push_json_u64(&mut out, "input", fields.input_events, false);
    push_json_u64(&mut out, "inputRejected", fields.input_rejected, false);
    push_json_u64(&mut out, "rxBytes", fields.rx_bytes, false);
    push_json_u64(&mut out, "rx", fields.rx_bytes, false);
    push_json_u64(&mut out, "txBytes", fields.tx_bytes, false);
    push_json_u64(&mut out, "tx", fields.tx_bytes, false);
    push_json_u64(&mut out, "sessions", fields.sessions_started, false);
    push_json_u64(&mut out, "workerExits", fields.worker_exits, false);

    push_json_u64(
        &mut out,
        "workMode",
        u64::from(fields.work_mode.max(1)),
        false,
    );
    push_json_u64(
        &mut out,
        "workModeRejectionCount",
        fields.work_mode_rejection_count,
        false,
    );
    push_json_u64(
        &mut out,
        "workModeAckRevision",
        fields.work_mode_ack_revision,
        false,
    );
    push_json_u64(
        &mut out,
        "streamQualityPreset",
        u64::from(fields.stream_quality_preset),
        false,
    );
    push_json_u64(
        &mut out,
        "maxBitrateMbps",
        u64::from(fields.max_bitrate_mbps),
        false,
    );
    push_json_u64(
        &mut out,
        "colorProfileMode",
        u64::from(fields.color_profile_mode),
        false,
    );
    push_json_u64(
        &mut out,
        "activeColorProfile",
        u64::from(fields.active_color_profile),
        false,
    );
    push_json_bool(
        &mut out,
        "clientSupportsHevcMain10",
        fields.client_supports_hevc_main10,
        false,
    );
    push_json_bool(
        &mut out,
        "clientSupportsHdr10Display",
        fields.client_supports_hdr10_display,
        false,
    );
    push_json_bool(
        &mut out,
        "clientSupportsHevc444",
        fields.client_supports_hevc_444,
        false,
    );
    push_json_u64(
        &mut out,
        "dynamicRangeMode",
        u64::from(fields.dynamic_range_mode),
        false,
    );
    push_json_u64(
        &mut out,
        "activeDynamicRange",
        u64::from(fields.active_dynamic_range),
        false,
    );
    push_json_str(
        &mut out,
        "activePixelFormat",
        &fields.active_pixel_format,
        false,
    );
    push_json_bool(&mut out, "hdrFallback8Bit", fields.hdr_fallback_8bit, false);
    push_json_bool(
        &mut out,
        "runtimeMain10Fallback",
        fields.runtime_main10_fallback,
        false,
    );
    push_json_bool(
        &mut out,
        "hostSupportsMirrorDisplay",
        fields.host_supports_mirror_display,
        false,
    );
    push_json_bool(
        &mut out,
        "hostSupportsStreamQuality",
        fields.host_supports_stream_quality,
        false,
    );
    push_json_bool(
        &mut out,
        "hostSupportsStylusPen",
        fields.host_supports_stylus_pen,
        false,
    );
    push_json_bool(
        &mut out,
        "hostSupportsCanvasNativeTouch",
        fields.host_supports_canvas_native_touch,
        false,
    );
    push_json_bool(
        &mut out,
        "hostSupportsColorProfile",
        fields.host_supports_color_profile,
        false,
    );
    push_json_bool(
        &mut out,
        "hostSupportsHdr10",
        fields.host_supports_hdr10,
        false,
    );
    push_json_bool(
        &mut out,
        "hostSupportsClipboardSync",
        fields.host_supports_clipboard_sync,
        false,
    );
    push_json_bool(
        &mut out,
        "hostSupportsTextInput",
        fields.host_supports_text_input,
        false,
    );
    push_json_bool(
        &mut out,
        "hostSupportsMicUplink",
        fields.host_supports_mic_uplink,
        false,
    );
    push_json_bool(&mut out, "micRequested", fields.mic_requested, false);
    push_json_bool(&mut out, "micActive", fields.mic_active, false);
    push_json_bool(&mut out, "micRemoteMuted", fields.mic_remote_muted, false);
    push_json_bool(
        &mut out,
        "micDriverUnavailable",
        fields.mic_driver_unavailable,
        false,
    );
    push_json_bool(&mut out, "micHostAck", fields.mic_host_ack, false);
    push_json_bool(&mut out, "micHotStandby", fields.mic_hot_standby, false);
    push_json_bool(&mut out, "micMuted", fields.mic_muted, false);
    push_json_bool(
        &mut out,
        "micAecNsEnabled",
        fields.mic_aec_ns_enabled,
        false,
    );
    push_json_u64(&mut out, "micControlSeq", fields.mic_control_seq, false);
    push_json_u64(&mut out, "micSessionGen", fields.mic_session_gen, false);
    push_json_u64(&mut out, "micRequestGen", fields.mic_request_gen, false);
    push_json_f64_2(
        &mut out,
        "micRmsLevel",
        f64::from(fields.mic_rms_level),
        false,
    );
    push_json_f64_precise(&mut out, "micRms", f64::from(fields.mic_rms_level), false);
    push_json_u64(
        &mut out,
        "tabletTargetWidth",
        u64::from(fields.tablet_target_width),
        false,
    );
    push_json_u64(
        &mut out,
        "tabletTargetHeight",
        u64::from(fields.tablet_target_height),
        false,
    );
    push_json_str(&mut out, "hostOs", &fields.host_os, false);
    push_json_str(&mut out, "trackpadBackend", &fields.trackpad_backend, false);
    push_json_u64(
        &mut out,
        "inputCapabilities",
        u64::from(fields.input_capabilities),
        false,
    );
    push_json_bool(&mut out, "audioActive", fields.audio_active, false);
    push_json_f64_2(&mut out, "audioFillMs", fields.audio_fill_ms, false);
    push_json_f64_2(&mut out, "audioTargetMs", fields.audio_target_ms, false);
    push_json_f64_2(&mut out, "audioRatePpm", fields.audio_rate_ppm, false);
    push_json_u64(&mut out, "audioUnderruns", fields.audio_underruns, false);
    push_json_u64(&mut out, "audioTrims", fields.audio_trims, false);
    push_json_str(&mut out, "audioMode", &fields.audio_mode, false);

    push_json_str(&mut out, "transport", &fields.transport, false);
    push_json_bool(&mut out, "lanIsUsbIp", fields.lan_is_usb_ip, false);
    push_json_str(&mut out, "lanIp", &fields.lan_ip, false);
    push_json_str(&mut out, "lanHostName", &fields.lan_host_name, false);
    push_json_str(&mut out, "lanFingerprint", &fields.lan_fingerprint, false);
    push_json_f64_2(&mut out, "lanRttMs", fields.lan_rtt_ms, false);
    push_json_f64_2(&mut out, "lanLossPct", fields.lan_loss_pct, false);
    push_json_u64(&mut out, "lanFecRecovered", fields.lan_fec_recovered, false);
    push_json_u64(
        &mut out,
        "lanUnrecoverable",
        fields.lan_unrecoverable,
        false,
    );
    push_json_u64(
        &mut out,
        "lanBitrateKbps",
        u64::from(fields.lan_bitrate_kbps),
        false,
    );
    push_json_str(&mut out, "lanError", &fields.lan_error, false);

    push_json_u64(&mut out, "streamId", fields.stream_id, false);
    push_json_u64(
        &mut out,
        "sessionGeneration",
        fields.session_generation,
        false,
    );
    push_json_i64(
        &mut out,
        "consecutiveRenderStalls",
        i64::from(fields.consecutive_render_stalls),
        false,
    );

    // Flat Android performance fields (UiModels.java)
    push_json_u64(&mut out, "clientReceiveFrames", receive_snap.frames, false);
    push_json_u64(
        &mut out,
        "clientReceiveWindowFrames",
        receive_snap.window_frames,
        false,
    );
    push_json_u64(
        &mut out,
        "clientReceiveWindowElapsedNs",
        receive_snap.window_elapsed_ns,
        false,
    );
    push_json_f64_2(
        &mut out,
        "clientReceiveWindowFps",
        receive_snap.window_fps,
        false,
    );
    push_json_u64(&mut out, "clientReceiveEpoch", receive_snap.epoch, false);
    push_json_u64(
        &mut out,
        "clientReceiveRollbackCount",
        receive_snap.rollback_count,
        false,
    );
    push_json_bool(
        &mut out,
        "clientReceiveRollbackDetected",
        receive_snap.rollback_detected,
        false,
    );

    push_json_u64(&mut out, "clientSubmitFrames", submit_snap.frames, false);
    push_json_u64(
        &mut out,
        "clientSubmitWindowFrames",
        submit_snap.window_frames,
        false,
    );
    push_json_u64(
        &mut out,
        "clientSubmitWindowElapsedNs",
        submit_snap.window_elapsed_ns,
        false,
    );
    push_json_f64_2(
        &mut out,
        "clientSubmitWindowFps",
        submit_snap.window_fps,
        false,
    );
    push_json_u64(&mut out, "clientSubmitEpoch", submit_snap.epoch, false);
    push_json_u64(
        &mut out,
        "clientSubmitRollbackCount",
        submit_snap.rollback_count,
        false,
    );
    push_json_bool(
        &mut out,
        "clientSubmitRollbackDetected",
        submit_snap.rollback_detected,
        false,
    );

    push_json_u64(&mut out, "clientRenderFrames", render_snap.frames, false);
    push_json_u64(
        &mut out,
        "clientRenderWindowFrames",
        render_snap.window_frames,
        false,
    );
    push_json_u64(
        &mut out,
        "clientRenderWindowElapsedNs",
        render_snap.window_elapsed_ns,
        false,
    );
    push_json_f64_2(
        &mut out,
        "clientRenderWindowFps",
        render_snap.window_fps,
        false,
    );
    push_json_u64(&mut out, "clientRenderEpoch", render_snap.epoch, false);
    push_json_u64(
        &mut out,
        "clientRenderRollbackCount",
        render_snap.rollback_count,
        false,
    );
    push_json_bool(
        &mut out,
        "clientRenderRollbackDetected",
        render_snap.rollback_detected,
        false,
    );

    push_json_u64(&mut out, "keyframeCount", keyframes.cumulative, false);
    push_json_u64(&mut out, "keyframeWindow", keyframes.window_delta, false);
    push_json_u64(&mut out, "keyframeEpoch", keyframes.epoch, false);
    push_json_u64(
        &mut out,
        "keyframeRollbackCount",
        keyframes.rollback_count,
        false,
    );
    push_json_bool(
        &mut out,
        "keyframeRollbackDetected",
        keyframes.rollback_detected,
        false,
    );

    push_json_u64(&mut out, "mftCongestion", mft_cong.cumulative, false);
    push_json_u64(
        &mut out,
        "mftCongestionWindow",
        mft_cong.window_delta,
        false,
    );
    push_json_u64(&mut out, "idrReject", idr_reject.cumulative, false);
    push_json_u64(&mut out, "idrRejectWindow", idr_reject.window_delta, false);
    push_json_u64(&mut out, "idrRejectEpoch", idr_reject.epoch, false);
    push_json_u64(
        &mut out,
        "idrRejectRollbackCount",
        idr_reject.rollback_count,
        false,
    );
    push_json_bool(
        &mut out,
        "idrRejectRollbackDetected",
        idr_reject.rollback_detected,
        false,
    );

    push_json_u64(&mut out, "unrecoverable", unrec.cumulative, false);
    push_json_u64(&mut out, "unrecoverableWindow", unrec.window_delta, false);
    push_json_u64(&mut out, "unrecoverableEpoch", unrec.epoch, false);
    push_json_u64(
        &mut out,
        "unrecoverableRollbackCount",
        unrec.rollback_count,
        false,
    );
    push_json_bool(
        &mut out,
        "unrecoverableRollbackDetected",
        unrec.rollback_detected,
        false,
    );

    push_json_u64(&mut out, "udpBytesReceived", udp_bytes.cumulative, false);
    push_json_u64(&mut out, "udpDataBytesReceived", udp_data.cumulative, false);
    push_json_u64(&mut out, "udpFecBytesReceived", udp_fec.cumulative, false);
    push_json_u64(&mut out, "udpBytesWindow", udp_bytes.window_delta, false);
    push_json_u64(&mut out, "udpDataBytesWindow", udp_data.window_delta, false);
    push_json_u64(&mut out, "udpFecBytesWindow", udp_fec.window_delta, false);

    push_json_u64(&mut out, "tcpBytesReceived", tcp_total.cumulative, false);
    push_json_u64(&mut out, "tcpBytesSent", diag.tcp_bytes_sent_total, false);
    push_json_u64(&mut out, "tcpBytesWindow", tcp_total.window_delta, false);
    push_json_u64(
        &mut out,
        "tcpFallbackFrames",
        tcp_fallback.cumulative,
        false,
    );
    push_json_u64(
        &mut out,
        "tcpFallbackFramesWindow",
        tcp_fallback.window_delta,
        false,
    );
    push_json_u64(
        &mut out,
        "tcpVideoFrames",
        tcp_video_frames.cumulative,
        false,
    );
    push_json_u64(
        &mut out,
        "tcpVideoFramesWindow",
        tcp_video_frames.window_delta,
        false,
    );

    push_json_f64_2(
        &mut out,
        "measuredBitrateKbps",
        window_bitrate_kbps(&measured_rx),
        false,
    );
    push_json_u64(
        &mut out,
        "targetBitrateKbps",
        diag.target_bitrate_kbps,
        false,
    );
    push_json_str(
        &mut out,
        "targetBitrateSource",
        &diag.target_bitrate_source,
        false,
    );

    push_json_u64(&mut out, "recoveryRequests", recovery.requests, false);
    push_json_u64(
        &mut out,
        "recoveryPeerRequests",
        recovery.peer_requests,
        false,
    );
    push_json_u64(
        &mut out,
        "recoveryCongestionRequests",
        recovery.congestion_requests,
        false,
    );
    push_json_u64(
        &mut out,
        "recoveryClientRequests",
        recovery.client_requests,
        false,
    );
    push_json_u64(&mut out, "recoveryCompleted", recovery.completed, false);
    push_json_u64(&mut out, "recoverySuperseded", recovery.superseded, false);
    push_json_u64(&mut out, "recoveryPending", recovery.pending, false);
    push_json_u64(&mut out, "recoveryLastWaitNs", recovery.last_wait_ns, false);
    push_json_u64(&mut out, "recoveryMaxWaitNs", recovery.max_wait_ns, false);
    push_json_u64(&mut out, "recoveryEpoch", recovery.epoch, false);
    push_json_str(&mut out, "recoveryLastSource", &recovery.last_source, false);
    push_json_u64(
        &mut out,
        "idrCooldownRejects",
        diag.idr_cooldown_rejects,
        false,
    );

    push_json_bool(
        &mut out,
        "lastDisconnectValid",
        diag.last_disconnect.valid,
        false,
    );
    push_json_str(
        &mut out,
        "lastDisconnectReason",
        &diag.last_disconnect.reason,
        false,
    );
    push_json_u64(
        &mut out,
        "lastDisconnectGeneration",
        diag.last_disconnect.generation,
        false,
    );
    push_json_u64(
        &mut out,
        "lastDisconnectLinkId",
        diag.last_disconnect.link_id,
        false,
    );
    push_json_u64(
        &mut out,
        "lastDisconnectAtUnixMs",
        diag.last_disconnect.at_unix_ms,
        false,
    );

    push_json_u64(
        &mut out,
        "reconnectAttempts",
        diag.reconnect.attempts,
        false,
    );
    push_json_u64(
        &mut out,
        "reconnectCompleted",
        diag.reconnect.completed,
        false,
    );
    push_json_u64(
        &mut out,
        "reconnectLastDurationMs",
        diag.reconnect.last_duration_ms,
        false,
    );
    push_json_u64(
        &mut out,
        "reconnectMaxDurationMs",
        diag.reconnect.max_duration_ms,
        false,
    );
    push_json_str(
        &mut out,
        "reconnectLastSource",
        &diag.reconnect.last_source,
        false,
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
}
