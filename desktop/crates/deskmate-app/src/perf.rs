use serde::{Deserialize, Serialize};
use std::collections::VecDeque;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum StabilityLevel {
    Excellent,
    Good,
    Fluctuating,
    Offline,
}

impl StabilityLevel {
    pub fn label(self) -> &'static str {
        match self {
            Self::Excellent => "极佳",
            Self::Good => "良好",
            Self::Fluctuating => "波动",
            Self::Offline => "离线",
        }
    }

    pub fn consumer_headline(self) -> &'static str {
        match self {
            Self::Excellent => "连接非常稳定",
            Self::Good => "连接状态良好",
            Self::Fluctuating => "连接略有波动",
            Self::Offline => "等待设备连接",
        }
    }
}

fn default_video_active() -> bool {
    true
}

/// Returns honest presentation stage label: `"呈现"` only when verified system
/// present feedback exists, `"提交"` when only render-commit evidence exists,
/// and `None` when neither is available.
pub fn presentation_stage_label(
    present_fps: Option<f32>,
    commit_fps: Option<f32>,
) -> Option<&'static str> {
    if present_fps.is_some() {
        Some("呈现")
    } else if commit_fps.is_some() {
        Some("提交")
    } else {
        None
    }
}

/// Active vs static adjacent monotonic frame-interval percentiles (ms).
/// Buckets with zero valid samples stay `None` — never fabricated as `0.0`.
#[derive(Debug, Clone, Copy, PartialEq, Default, Serialize, Deserialize)]
pub struct FrameIntervalPercentiles {
    pub active_p95_ms: Option<f32>,
    pub active_p99_ms: Option<f32>,
    pub active_sample_count: usize,
    pub static_p95_ms: Option<f32>,
    pub static_p99_ms: Option<f32>,
    pub static_sample_count: usize,
}

fn percentile_nearest_rank(sorted: &[f32], pct: f32) -> Option<f32> {
    if sorted.is_empty() {
        return None;
    }
    let n = sorted.len();
    let rank = ((pct / 100.0) * n as f32).ceil().max(1.0) as usize;
    let idx = (rank - 1).min(n - 1);
    Some(sorted[idx])
}

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
pub struct PerfSample {
    pub timestamp_ms: u64,
    pub fps: f32,
    pub bitrate_mbps: f32,
    pub encode_ms: f32,
    pub rtt_ms: f32,
    pub loss_pct: f32,
    #[serde(default)]
    pub device_id: Option<String>,
    #[serde(default)]
    pub session_gen: u64,
    #[serde(default)]
    pub video_stream_id: u32,
    #[serde(default)]
    pub target_hz: Option<u32>,
    #[serde(default)]
    pub capture_new_fps: Option<f32>,
    #[serde(default)]
    pub capture_idle_repeat_fps: Option<f32>,
    #[serde(default)]
    pub capture_fps: Option<f32>,
    #[serde(default)]
    pub encode_fps: Option<f32>,
    #[serde(default)]
    pub send_fps: Option<f32>,
    #[serde(default)]
    pub receive_fps: Option<f32>,
    #[serde(default)]
    pub decode_fps: Option<f32>,
    #[serde(default)]
    pub commit_fps: Option<f32>,
    #[serde(default)]
    pub present_fps: Option<f32>,
    /// Adjacent monotonic frame delta (ms) for active vs static percentile calculation.
    #[serde(default)]
    pub frame_interval_ms: Option<f32>,
    #[serde(default)]
    pub user_bitrate_cap_mbps: Option<f32>,
    #[serde(default)]
    pub encoder_target_mbps: Option<f32>,
    #[serde(default)]
    pub source_bitrate_mbps: Option<f32>,
    #[serde(default)]
    pub wire_bitrate_mbps: Option<f32>,
    #[serde(default)]
    pub wire_includes_fec: bool,
    #[serde(default)]
    pub send_queue_depth: Option<u32>,
    #[serde(default)]
    pub send_queue_wait_ms: Option<f32>,
    #[serde(default)]
    pub decode_ms: Option<f32>,
    #[serde(default)]
    pub loss_packets_lost: Option<u64>,
    #[serde(default)]
    pub loss_packets_total: Option<u64>,
    #[serde(default)]
    pub unrecoverable_frames: Option<u32>,
    #[serde(default)]
    pub usb_backlog_timeouts: Option<u32>,
    #[serde(default)]
    pub is_lan: bool,
    #[serde(default)]
    pub is_idle_paced: bool,
    #[serde(default = "default_video_active")]
    pub video_active: bool,
    #[serde(default)]
    pub rtt_ms_opt: Option<f32>,
}

impl Default for PerfSample {
    fn default() -> Self {
        Self {
            timestamp_ms: 0,
            fps: 0.0,
            bitrate_mbps: 0.0,
            encode_ms: 0.0,
            rtt_ms: 0.0,
            loss_pct: 0.0,
            device_id: None,
            session_gen: 0,
            video_stream_id: 0,
            target_hz: None,
            capture_new_fps: None,
            capture_idle_repeat_fps: None,
            capture_fps: None,
            encode_fps: None,
            send_fps: None,
            receive_fps: None,
            decode_fps: None,
            commit_fps: None,
            present_fps: None,
            frame_interval_ms: None,
            user_bitrate_cap_mbps: None,
            encoder_target_mbps: None,
            source_bitrate_mbps: None,
            wire_bitrate_mbps: None,
            wire_includes_fec: false,
            send_queue_depth: None,
            send_queue_wait_ms: None,
            decode_ms: None,
            loss_packets_lost: None,
            loss_packets_total: None,
            unrecoverable_frames: None,
            usb_backlog_timeouts: None,
            is_lan: false,
            is_idle_paced: false,
            video_active: true,
            rtt_ms_opt: None,
        }
    }
}

impl PerfSample {
    pub fn effective_rtt_ms(&self) -> Option<f32> {
        self.rtt_ms_opt
            .or((self.rtt_ms > 0.0).then_some(self.rtt_ms))
    }

    /// Computes packet loss percentage only when a valid positive denominator exists.
    /// Returns `None` when `loss_packets_total` is `Some(0)` or missing (PRD 8.1:
    /// never report `0%` without a valid denominator).
    pub fn effective_loss_pct(&self) -> Option<f32> {
        let (lost, total) = (self.loss_packets_lost?, self.loss_packets_total?);
        if total == 0 {
            return None;
        }
        Some(((lost.min(total) as f64 / total as f64) * 100.0) as f32)
    }

    /// Honest presentation wording: `"呈现"` only with system present evidence,
    /// `"提交"` when only render-commit evidence exists, `None` otherwise.
    pub fn presentation_stage_label(&self) -> Option<&'static str> {
        presentation_stage_label(self.present_fps, self.commit_fps)
    }

    pub fn presentation_stage_fps(&self) -> Option<(&'static str, f32)> {
        if let Some(fps) = self.present_fps {
            Some(("呈现", fps))
        } else if let Some(fps) = self.commit_fps {
            Some(("提交", fps))
        } else {
            None
        }
    }

    pub fn synthetic(tick: u64) -> Self {
        let t = tick as f64 * 0.09;
        let fps = (60.0 + (t * 0.7).sin() * 1.4 - (t * 1.9).cos().abs() * 0.9) as f32;
        let bitrate_mbps = (28.5 + (t * 0.45).sin() * 6.5) as f32;
        let encode_ms = (3.4 + (t * 1.1).sin().abs() * 1.6) as f32;
        let rtt_ms = (2.1 + (t * 0.85).cos().abs() * 2.4) as f32;
        let loss_pct = if tick.is_multiple_of(180) { 0.2 } else { 0.0 };
        let clamped_fps = fps.clamp(0.0, 120.0);
        let clamped_rtt = rtt_ms.max(0.0);
        let clamped_bitrate = bitrate_mbps.max(0.0);
        Self {
            timestamp_ms: tick.saturating_mul(16),
            fps: clamped_fps,
            bitrate_mbps: clamped_bitrate,
            encode_ms: encode_ms.max(0.0),
            rtt_ms: clamped_rtt,
            loss_pct,
            target_hz: Some(60),
            capture_new_fps: Some((clamped_fps * 0.9).max(0.0)),
            capture_idle_repeat_fps: Some((clamped_fps * 0.1).max(0.0)),
            capture_fps: Some(clamped_fps),
            encode_fps: Some(clamped_fps),
            send_fps: Some(clamped_fps),
            receive_fps: None,
            decode_fps: None,
            commit_fps: None,
            present_fps: None,
            frame_interval_ms: (clamped_fps > 0.0).then_some(1000.0 / clamped_fps),
            source_bitrate_mbps: Some(clamped_bitrate),
            wire_bitrate_mbps: None,
            wire_includes_fec: false,
            send_queue_depth: Some(0),
            send_queue_wait_ms: Some(0.8),
            is_lan: false,
            is_idle_paced: false,
            video_active: true,
            rtt_ms_opt: Some(clamped_rtt),
            ..Self::default()
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Default)]
pub struct PerfSummary {
    pub has_samples: bool,
    pub sample_count: usize,
    pub latest_fps: f32,
    pub avg_fps: f32,
    pub min_fps: f32,
    pub peak_fps: f32,
    pub latest_rtt_ms: f32,
    pub latest_rtt_ms_opt: Option<f32>,
    pub avg_rtt_ms: f32,
    pub latest_encode_ms: f32,
    pub latest_decode_ms: Option<f32>,
    pub latest_bitrate_mbps: f32,
    pub latest_loss_pct: f32,
    pub latest_effective_loss_pct: Option<f32>,
    pub latest_target_hz: Option<u32>,
    pub latest_capture_new_fps: Option<f32>,
    pub latest_capture_idle_repeat_fps: Option<f32>,
    pub latest_capture_fps: Option<f32>,
    pub latest_encode_fps: Option<f32>,
    pub latest_send_fps: Option<f32>,
    pub latest_receive_fps: Option<f32>,
    pub latest_decode_fps: Option<f32>,
    pub latest_commit_fps: Option<f32>,
    pub latest_present_fps: Option<f32>,
    pub latest_user_bitrate_cap_mbps: Option<f32>,
    pub latest_encoder_target_mbps: Option<f32>,
    pub latest_source_bitrate_mbps: Option<f32>,
    pub latest_wire_bitrate_mbps: Option<f32>,
    pub latest_wire_includes_fec: bool,
    pub latest_send_queue_depth: Option<u32>,
    pub latest_send_queue_wait_ms: Option<f32>,
    pub latest_unrecoverable_frames: Option<u32>,
    pub latest_usb_backlog_timeouts: Option<u32>,
    pub latest_is_idle_paced: bool,
    pub latest_video_active: bool,
    pub latest_is_lan: bool,
    pub frame_intervals: FrameIntervalPercentiles,
    pub active_session_gen: u64,
    pub active_video_stream_id: u32,
}

impl PerfSummary {
    pub fn presentation_stage_label(&self) -> Option<&'static str> {
        presentation_stage_label(self.latest_present_fps, self.latest_commit_fps)
    }

    pub fn presentation_stage_fps(&self) -> Option<(&'static str, f32)> {
        if let Some(fps) = self.latest_present_fps {
            Some(("呈现", fps))
        } else if let Some(fps) = self.latest_commit_fps {
            Some(("提交", fps))
        } else {
            None
        }
    }
}

#[derive(Debug, Clone)]
pub struct PerfRingBuffer {
    cap: usize,
    samples: VecDeque<PerfSample>,
    tick: u64,
    active_device_id: Option<String>,
    active_session_gen: u64,
    active_video_stream_id: u32,
    dropped_stale_count: u64,
}

impl PerfRingBuffer {
    pub fn new(capacity: usize) -> Self {
        let cap = capacity.max(8);
        Self {
            cap,
            samples: VecDeque::with_capacity(cap),
            tick: 0,
            active_device_id: None,
            active_session_gen: 0,
            active_video_stream_id: 0,
            dropped_stale_count: 0,
        }
    }

    pub fn seeded(capacity: usize, initial_count: usize) -> Self {
        let mut buf = Self::new(capacity);
        for _ in 0..initial_count {
            buf.push_synthetic();
        }
        buf
    }

    fn push_raw(&mut self, sample: PerfSample) {
        if self.samples.len() >= self.cap {
            self.samples.pop_front();
        }
        self.samples.push_back(sample);
    }

    /// Pushes a sample tagged with `(device_id, session_gen, video_stream_id)`.
    /// - Clears stale samples when the device changes or stream generation advances.
    /// - Drops samples from an older `(session_gen, video_stream_id)` for the active device.
    ///
    /// Returns `true` if accepted, `false` if dropped as stale.
    pub fn push_for_stream(
        &mut self,
        device_id: &str,
        session_gen: u64,
        video_stream_id: u32,
        mut sample: PerfSample,
    ) -> bool {
        sample.device_id = Some(device_id.to_string());
        sample.session_gen = session_gen;
        sample.video_stream_id = video_stream_id;

        match self.active_device_id.as_deref() {
            None => {
                self.active_device_id = Some(device_id.to_string());
                self.active_session_gen = session_gen;
                self.active_video_stream_id = video_stream_id;
                self.push_raw(sample);
                true
            }
            Some(cur_dev) if cur_dev != device_id => {
                self.samples.clear();
                self.active_device_id = Some(device_id.to_string());
                self.active_session_gen = session_gen;
                self.active_video_stream_id = video_stream_id;
                self.push_raw(sample);
                true
            }
            Some(_) => {
                let incoming_gen = (session_gen, video_stream_id);
                let active_gen = (self.active_session_gen, self.active_video_stream_id);
                if incoming_gen < active_gen {
                    self.dropped_stale_count = self.dropped_stale_count.saturating_add(1);
                    return false;
                }
                if incoming_gen > active_gen {
                    self.samples.clear();
                    self.active_session_gen = session_gen;
                    self.active_video_stream_id = video_stream_id;
                }
                self.push_raw(sample);
                true
            }
        }
    }

    pub fn push(&mut self, sample: PerfSample) {
        if let Some(device_id) = sample.device_id.clone() {
            let _ = self.push_for_stream(
                &device_id,
                sample.session_gen,
                sample.video_stream_id,
                sample,
            );
            return;
        }
        self.push_raw(sample);
    }

    pub fn clear(&mut self) {
        self.samples.clear();
        self.tick = 0;
        self.active_device_id = None;
        self.active_session_gen = 0;
        self.active_video_stream_id = 0;
        self.dropped_stale_count = 0;
    }

    pub fn active_stream_identity(&self) -> Option<(&str, u64, u32)> {
        self.active_device_id
            .as_deref()
            .map(|id| (id, self.active_session_gen, self.active_video_stream_id))
    }

    pub fn dropped_stale_count(&self) -> u64 {
        self.dropped_stale_count
    }

    pub fn push_synthetic(&mut self) -> PerfSample {
        let sample = PerfSample::synthetic(self.tick);
        self.tick = self.tick.wrapping_add(1);
        self.push_raw(sample.clone());
        sample
    }

    pub fn samples(&self) -> &VecDeque<PerfSample> {
        &self.samples
    }

    pub fn latest(&self) -> Option<PerfSample> {
        self.samples.back().cloned()
    }

    pub fn len(&self) -> usize {
        self.samples.len()
    }

    pub fn is_empty(&self) -> bool {
        self.samples.is_empty()
    }

    pub fn fps_scale_max(&self, target_refresh_hz: u32) -> f32 {
        let peak = self.samples.iter().map(|s| s.fps).fold(0.0_f32, f32::max);
        if peak > 65.0 || target_refresh_hz > 60 {
            120.0
        } else {
            60.0
        }
    }

    /// Computes active vs static frame-interval P95/P99 percentiles (ms) strictly
    /// within the current isolated stream buffer. Empty buckets stay `None`.
    pub fn compute_frame_interval_percentiles(&self) -> FrameIntervalPercentiles {
        let mut active: Vec<f32> = Vec::new();
        let mut idle: Vec<f32> = Vec::new();
        for s in &self.samples {
            if !s.video_active {
                continue;
            }
            let Some(dt) = s.frame_interval_ms else {
                continue;
            };
            if !dt.is_finite() || dt <= 0.0 {
                continue;
            }
            if s.is_idle_paced {
                idle.push(dt);
            } else {
                active.push(dt);
            }
        }
        active.sort_by(f32::total_cmp);
        idle.sort_by(f32::total_cmp);
        FrameIntervalPercentiles {
            active_p95_ms: percentile_nearest_rank(&active, 95.0),
            active_p99_ms: percentile_nearest_rank(&active, 99.0),
            active_sample_count: active.len(),
            static_p95_ms: percentile_nearest_rank(&idle, 95.0),
            static_p99_ms: percentile_nearest_rank(&idle, 99.0),
            static_sample_count: idle.len(),
        }
    }

    pub fn evaluate_stability(&self, connected: bool) -> StabilityLevel {
        if !connected {
            return StabilityLevel::Offline;
        }
        let Some(latest) = self.samples.back() else {
            return StabilityLevel::Offline;
        };
        let recent_count = self.samples.len().min(5);
        let recent = self.samples.iter().rev().take(recent_count);
        let mut loss_sum = 0.0_f32;
        let mut loss_count = 0_usize;
        let mut max_rtt = latest.effective_rtt_ms().unwrap_or(0.0);
        for s in recent {
            // Respect honest zero/missing denominator: when `loss_packets_total == Some(0)`
            // do not treat loss as 0% or pull down average.
            let sample_loss = if let Some(eff) = s.effective_loss_pct() {
                Some(eff)
            } else if s.loss_packets_total.is_none() {
                Some(s.loss_pct)
            } else {
                None
            };
            if let Some(l) = sample_loss {
                loss_sum += l;
                loss_count += 1;
            }
            let rtt = s.effective_rtt_ms().unwrap_or(0.0);
            if rtt > max_rtt {
                max_rtt = rtt;
            }
        }
        let avg_loss = if loss_count > 0 {
            loss_sum / loss_count as f32
        } else {
            0.0
        };
        let latest_loss = if let Some(eff) = latest.effective_loss_pct() {
            eff
        } else if latest.loss_packets_total.is_none() {
            latest.loss_pct
        } else {
            0.0
        };
        if avg_loss > 2.5 || latest_loss > 2.5 || max_rtt > 30.0 {
            return StabilityLevel::Fluctuating;
        }
        if latest.video_active && !latest.is_idle_paced && latest.fps > 0.0 && latest.fps < 30.0 {
            return StabilityLevel::Fluctuating;
        }
        if (latest.is_idle_paced || !latest.video_active || latest.fps >= 55.0)
            && max_rtt <= 12.0
            && avg_loss <= 0.5
        {
            return StabilityLevel::Excellent;
        }
        StabilityLevel::Good
    }

    pub fn summary(&self) -> PerfSummary {
        let Some(latest) = self.samples.back() else {
            return PerfSummary::default();
        };
        let mut fps_sum = 0.0_f32;
        let mut rtt_sum = 0.0_f32;
        let mut rtt_count = 0_usize;
        let mut min_fps = f32::MAX;
        let mut peak_fps = 0.0_f32;
        for s in &self.samples {
            fps_sum += s.fps;
            if let Some(rtt) = s.effective_rtt_ms() {
                rtt_sum += rtt;
                rtt_count += 1;
            }
            if s.fps < min_fps {
                min_fps = s.fps;
            }
            if s.fps > peak_fps {
                peak_fps = s.fps;
            }
        }
        let n = self.samples.len() as f32;
        PerfSummary {
            has_samples: true,
            sample_count: self.samples.len(),
            latest_fps: latest.fps,
            avg_fps: fps_sum / n,
            min_fps,
            peak_fps,
            latest_rtt_ms: latest.rtt_ms,
            latest_rtt_ms_opt: latest.effective_rtt_ms(),
            avg_rtt_ms: if rtt_count > 0 {
                rtt_sum / rtt_count as f32
            } else {
                0.0
            },
            latest_encode_ms: latest.encode_ms,
            latest_decode_ms: latest.decode_ms,
            latest_bitrate_mbps: latest.bitrate_mbps,
            latest_loss_pct: latest.loss_pct,
            latest_effective_loss_pct: latest.effective_loss_pct(),
            latest_target_hz: latest.target_hz,
            latest_capture_new_fps: latest.capture_new_fps,
            latest_capture_idle_repeat_fps: latest.capture_idle_repeat_fps,
            latest_capture_fps: latest.capture_fps,
            latest_encode_fps: latest.encode_fps,
            latest_send_fps: latest.send_fps,
            latest_receive_fps: latest.receive_fps,
            latest_decode_fps: latest.decode_fps,
            latest_commit_fps: latest.commit_fps,
            latest_present_fps: latest.present_fps,
            latest_user_bitrate_cap_mbps: latest.user_bitrate_cap_mbps,
            latest_encoder_target_mbps: latest.encoder_target_mbps,
            latest_source_bitrate_mbps: latest.source_bitrate_mbps,
            latest_wire_bitrate_mbps: latest.wire_bitrate_mbps,
            latest_wire_includes_fec: latest.wire_includes_fec,
            latest_send_queue_depth: latest.send_queue_depth,
            latest_send_queue_wait_ms: latest.send_queue_wait_ms,
            latest_unrecoverable_frames: latest.unrecoverable_frames,
            latest_usb_backlog_timeouts: latest.usb_backlog_timeouts,
            latest_is_idle_paced: latest.is_idle_paced,
            latest_video_active: latest.video_active,
            latest_is_lan: latest.is_lan,
            frame_intervals: self.compute_frame_interval_percentiles(),
            active_session_gen: self.active_session_gen,
            active_video_stream_id: self.active_video_stream_id,
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn ring_buffer_caps_and_evaluates_stability() {
        let mut buf = PerfRingBuffer::new(16);
        for _ in 0..32 {
            buf.push_synthetic();
        }
        assert_eq!(buf.len(), 16);
        let summary = buf.summary();
        assert!(summary.has_samples);
        assert_eq!(summary.sample_count, 16);
        assert!(summary.latest_fps > 50.0 && summary.latest_fps <= 120.0);
        assert!(summary.min_fps <= summary.avg_fps);
        assert!(summary.peak_fps >= summary.avg_fps);
        assert_eq!(buf.evaluate_stability(true), StabilityLevel::Excellent);
        assert_eq!(buf.evaluate_stability(false), StabilityLevel::Offline);
    }

    #[test]
    fn idle_pacing_and_non_video_modes_are_not_flagged_fluctuating() {
        let mut buf = PerfRingBuffer::new(16);
        buf.push(PerfSample {
            timestamp_ms: 1000,
            fps: 2.0,
            rtt_ms: 2.0,
            rtt_ms_opt: Some(2.0),
            loss_pct: 0.0,
            is_idle_paced: true,
            video_active: true,
            ..PerfSample::default()
        });
        assert_eq!(buf.evaluate_stability(true), StabilityLevel::Excellent);

        buf.clear();
        buf.push(PerfSample {
            timestamp_ms: 2000,
            fps: 2.0,
            rtt_ms: 18.0,
            rtt_ms_opt: Some(18.0),
            loss_pct: 0.0,
            is_idle_paced: true,
            video_active: true,
            ..PerfSample::default()
        });
        assert_eq!(buf.evaluate_stability(true), StabilityLevel::Good);

        // Real packet loss still flags Fluctuating even when idle-paced.
        buf.push(PerfSample {
            timestamp_ms: 3000,
            fps: 2.0,
            rtt_ms: 2.0,
            rtt_ms_opt: Some(2.0),
            loss_pct: 4.0,
            is_idle_paced: true,
            video_active: true,
            ..PerfSample::default()
        });
        assert_eq!(buf.evaluate_stability(true), StabilityLevel::Fluctuating);

        // High RTT still flags Fluctuating even in non-video mode.
        buf.clear();
        buf.push(PerfSample {
            timestamp_ms: 4000,
            fps: 0.0,
            rtt_ms: 45.0,
            rtt_ms_opt: Some(45.0),
            loss_pct: 0.0,
            is_idle_paced: false,
            video_active: false,
            ..PerfSample::default()
        });
        assert_eq!(buf.evaluate_stability(true), StabilityLevel::Fluctuating);

        // Active video below 30 FPS IS Fluctuating.
        buf.clear();
        buf.push(PerfSample {
            timestamp_ms: 5000,
            fps: 18.0,
            rtt_ms: 2.0,
            rtt_ms_opt: Some(2.0),
            loss_pct: 0.0,
            is_idle_paced: false,
            video_active: true,
            ..PerfSample::default()
        });
        assert_eq!(buf.evaluate_stability(true), StabilityLevel::Fluctuating);
    }

    #[test]
    fn independent_stage_metrics_stay_none_when_absent() {
        let mut buf = PerfRingBuffer::new(16);
        assert!(!buf.summary().has_samples);
        buf.push(PerfSample {
            timestamp_ms: 1000,
            fps: 58.0,
            bitrate_mbps: 12.0,
            encode_ms: 3.1,
            rtt_ms: 0.0,
            loss_pct: 0.0,
            ..PerfSample::default()
        });
        let summary = buf.summary();
        assert!(summary.has_samples);
        assert_eq!(summary.latest_capture_fps, None);
        assert_eq!(summary.latest_capture_new_fps, None);
        assert_eq!(summary.latest_capture_idle_repeat_fps, None);
        assert_eq!(summary.latest_encode_fps, None);
        assert_eq!(summary.latest_send_fps, None);
        assert_eq!(summary.latest_receive_fps, None);
        assert_eq!(summary.latest_decode_fps, None);
        assert_eq!(summary.latest_commit_fps, None);
        assert_eq!(summary.latest_present_fps, None);
        assert_eq!(summary.latest_rtt_ms_opt, None);
        assert_eq!(summary.latest_effective_loss_pct, None);
        assert_eq!(summary.presentation_stage_label(), None);
    }

    #[test]
    fn d01_zero_denominator_loss_returns_none_not_zero() {
        let missing = PerfSample::default();
        assert_eq!(missing.effective_loss_pct(), None);

        let zero_denom = PerfSample {
            loss_packets_lost: Some(0),
            loss_packets_total: Some(0),
            ..PerfSample::default()
        };
        assert_eq!(zero_denom.effective_loss_pct(), None);

        let valid = PerfSample {
            loss_packets_lost: Some(3),
            loss_packets_total: Some(120),
            ..PerfSample::default()
        };
        let pct = valid.effective_loss_pct().unwrap();
        assert!((pct - 2.5).abs() < 0.01);

        let clamped = PerfSample {
            loss_packets_lost: Some(200),
            loss_packets_total: Some(100),
            ..PerfSample::default()
        };
        assert_eq!(clamped.effective_loss_pct(), Some(100.0));
    }

    #[test]
    fn d01_stream_generation_isolation_clears_and_drops_stale_samples() {
        let mut buf = PerfRingBuffer::new(16);
        assert!(buf.push_for_stream(
            "dev-a",
            1,
            10,
            PerfSample {
                timestamp_ms: 100,
                fps: 60.0,
                ..PerfSample::default()
            }
        ));
        assert_eq!(buf.len(), 1);
        assert_eq!(buf.active_stream_identity(), Some(("dev-a", 1, 10)));

        // Stale older video_stream_id on same session_gen is dropped.
        assert!(!buf.push_for_stream(
            "dev-a",
            1,
            9,
            PerfSample {
                timestamp_ms: 120,
                fps: 12.0,
                ..PerfSample::default()
            }
        ));
        assert_eq!(buf.len(), 1);
        assert_eq!(buf.dropped_stale_count(), 1);
        assert_eq!(buf.latest().unwrap().fps, 60.0);

        // Stale older session_gen is dropped.
        assert!(!buf.push_for_stream(
            "dev-a",
            0,
            99,
            PerfSample {
                timestamp_ms: 130,
                fps: 5.0,
                ..PerfSample::default()
            }
        ));
        assert_eq!(buf.len(), 1);
        assert_eq!(buf.dropped_stale_count(), 2);

        // Advancing stream generation clears old samples.
        assert!(buf.push_for_stream(
            "dev-a",
            1,
            11,
            PerfSample {
                timestamp_ms: 200,
                fps: 58.0,
                ..PerfSample::default()
            }
        ));
        assert_eq!(buf.len(), 1);
        assert_eq!(buf.active_stream_identity(), Some(("dev-a", 1, 11)));
        assert_eq!(buf.latest().unwrap().fps, 58.0);

        // Switching device isolates buffer completely.
        assert!(buf.push_for_stream(
            "dev-b",
            1,
            1,
            PerfSample {
                timestamp_ms: 210,
                fps: 45.0,
                ..PerfSample::default()
            }
        ));
        assert_eq!(buf.len(), 1);
        assert_eq!(buf.active_stream_identity(), Some(("dev-b", 1, 1)));
        assert_eq!(buf.latest().unwrap().fps, 45.0);
    }

    #[test]
    fn d01_active_vs_static_frame_interval_percentiles_are_separated() {
        let mut buf = PerfRingBuffer::new(32);
        // Active intervals: 10..=100 (10 samples) -> P95 = 100, P99 = 100; let's use 20 samples.
        for i in 1..=20 {
            buf.push(PerfSample {
                timestamp_ms: i * 16,
                fps: 60.0,
                frame_interval_ms: Some(i as f32),
                is_idle_paced: false,
                video_active: true,
                ..PerfSample::default()
            });
        }
        // Static idle intervals: 500ms repeats (4 samples)
        for i in 0..4 {
            buf.push(PerfSample {
                timestamp_ms: 1000 + i * 500,
                fps: 2.0,
                frame_interval_ms: Some(500.0 + i as f32 * 10.0),
                is_idle_paced: true,
                video_active: true,
                ..PerfSample::default()
            });
        }
        let pct = buf.compute_frame_interval_percentiles();
        assert_eq!(pct.active_sample_count, 20);
        assert_eq!(pct.active_p95_ms, Some(19.0));
        assert_eq!(pct.active_p99_ms, Some(20.0));
        assert_eq!(pct.static_sample_count, 4);
        assert_eq!(pct.static_p95_ms, Some(530.0));
        assert_eq!(pct.static_p99_ms, Some(530.0));

        // Buffer with only active samples keeps static percentiles as None.
        let mut active_only = PerfRingBuffer::new(16);
        active_only.push(PerfSample {
            timestamp_ms: 16,
            fps: 60.0,
            frame_interval_ms: Some(16.7),
            is_idle_paced: false,
            video_active: true,
            ..PerfSample::default()
        });
        let p2 = active_only.compute_frame_interval_percentiles();
        assert_eq!(p2.active_sample_count, 1);
        assert_eq!(p2.static_sample_count, 0);
        assert_eq!(p2.static_p95_ms, None);
        assert_eq!(p2.static_p99_ms, None);
    }

    #[test]
    fn d01_commit_is_labeled_commit_not_display_present() {
        let commit_only = PerfSample {
            commit_fps: Some(59.0),
            present_fps: None,
            ..PerfSample::default()
        };
        assert_eq!(commit_only.presentation_stage_label(), Some("提交"));
        assert_eq!(commit_only.presentation_stage_fps(), Some(("提交", 59.0)));

        let with_present = PerfSample {
            commit_fps: Some(59.0),
            present_fps: Some(60.0),
            ..PerfSample::default()
        };
        assert_eq!(with_present.presentation_stage_label(), Some("呈现"));
        assert_eq!(with_present.presentation_stage_fps(), Some(("呈现", 60.0)));
    }

    #[test]
    fn d01_serde_backward_compatibility_with_legacy_json() {
        let legacy = r#"{"timestamp_ms":1000,"fps":59.5,"bitrate_mbps":20.0,"encode_ms":4.2,"rtt_ms":3.1,"loss_pct":0.0}"#;
        let sample: PerfSample = serde_json::from_str(legacy).expect("legacy json parses");
        assert_eq!(sample.fps, 59.5);
        assert_eq!(sample.device_id, None);
        assert_eq!(sample.session_gen, 0);
        assert_eq!(sample.video_stream_id, 0);
        assert_eq!(sample.capture_new_fps, None);
        assert_eq!(sample.capture_idle_repeat_fps, None);
        assert_eq!(sample.effective_loss_pct(), None);
        assert!(sample.video_active);
        assert!(!sample.is_lan);
        assert!(!sample.wire_includes_fec);
    }
}
