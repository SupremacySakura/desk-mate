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

#[derive(Debug, Clone, Copy, PartialEq, Serialize, Deserialize)]
pub struct PerfSample {
    pub timestamp_ms: u64,
    pub fps: f32,
    pub bitrate_mbps: f32,
    pub encode_ms: f32,
    pub rtt_ms: f32,
    pub loss_pct: f32,
}

impl PerfSample {
    pub fn synthetic(tick: u64) -> Self {
        let t = tick as f64 * 0.09;
        let fps = (60.0 + (t * 0.7).sin() * 1.4 - (t * 1.9).cos().abs() * 0.9) as f32;
        let bitrate_mbps = (28.5 + (t * 0.45).sin() * 6.5) as f32;
        let encode_ms = (3.4 + (t * 1.1).sin().abs() * 1.6) as f32;
        let rtt_ms = (2.1 + (t * 0.85).cos().abs() * 2.4) as f32;
        let loss_pct = if tick.is_multiple_of(180) { 0.2 } else { 0.0 };
        Self {
            timestamp_ms: tick.saturating_mul(16),
            fps: fps.clamp(0.0, 120.0),
            bitrate_mbps: bitrate_mbps.max(0.0),
            encode_ms: encode_ms.max(0.0),
            rtt_ms: rtt_ms.max(0.0),
            loss_pct,
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Default)]
pub struct PerfSummary {
    pub latest_fps: f32,
    pub avg_fps: f32,
    pub min_fps: f32,
    pub peak_fps: f32,
    pub latest_rtt_ms: f32,
    pub avg_rtt_ms: f32,
    pub latest_encode_ms: f32,
    pub latest_bitrate_mbps: f32,
    pub latest_loss_pct: f32,
}

#[derive(Debug, Clone)]
pub struct PerfRingBuffer {
    cap: usize,
    samples: VecDeque<PerfSample>,
    tick: u64,
}

impl PerfRingBuffer {
    pub fn new(capacity: usize) -> Self {
        let cap = capacity.max(8);
        Self {
            cap,
            samples: VecDeque::with_capacity(cap),
            tick: 0,
        }
    }

    pub fn seeded(capacity: usize, initial_count: usize) -> Self {
        let mut buf = Self::new(capacity);
        for _ in 0..initial_count {
            buf.push_synthetic();
        }
        buf
    }

    pub fn push(&mut self, sample: PerfSample) {
        if self.samples.len() >= self.cap {
            self.samples.pop_front();
        }
        self.samples.push_back(sample);
    }

    pub fn clear(&mut self) {
        self.samples.clear();
        self.tick = 0;
    }

    pub fn push_synthetic(&mut self) -> PerfSample {
        let sample = PerfSample::synthetic(self.tick);
        self.tick = self.tick.wrapping_add(1);
        self.push(sample);
        sample
    }

    pub fn samples(&self) -> &VecDeque<PerfSample> {
        &self.samples
    }

    pub fn latest(&self) -> Option<PerfSample> {
        self.samples.back().copied()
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
        let mut max_rtt = latest.rtt_ms;
        for s in recent {
            loss_sum += s.loss_pct;
            if s.rtt_ms > max_rtt {
                max_rtt = s.rtt_ms;
            }
        }
        let avg_loss = loss_sum / recent_count.max(1) as f32;
        if avg_loss > 2.5 || latest.loss_pct > 2.5 || max_rtt > 30.0 || (latest.fps > 0.0 && latest.fps < 30.0) {
            return StabilityLevel::Fluctuating;
        }
        if latest.fps >= 55.0 && max_rtt <= 12.0 && avg_loss <= 0.5 {
            return StabilityLevel::Excellent;
        }
        StabilityLevel::Good
    }

    pub fn summary(&self) -> PerfSummary {
        let Some(latest) = self.samples.back().copied() else {
            return PerfSummary::default();
        };
        let mut fps_sum = 0.0_f32;
        let mut rtt_sum = 0.0_f32;
        let mut min_fps = f32::MAX;
        let mut peak_fps = 0.0_f32;
        for s in &self.samples {
            fps_sum += s.fps;
            rtt_sum += s.rtt_ms;
            if s.fps < min_fps {
                min_fps = s.fps;
            }
            if s.fps > peak_fps {
                peak_fps = s.fps;
            }
        }
        let n = self.samples.len() as f32;
        PerfSummary {
            latest_fps: latest.fps,
            avg_fps: fps_sum / n,
            min_fps,
            peak_fps,
            latest_rtt_ms: latest.rtt_ms,
            avg_rtt_ms: rtt_sum / n,
            latest_encode_ms: latest.encode_ms,
            latest_bitrate_mbps: latest.bitrate_mbps,
            latest_loss_pct: latest.loss_pct,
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
        assert!(summary.latest_fps > 50.0 && summary.latest_fps <= 120.0);
        assert!(summary.min_fps <= summary.avg_fps);
        assert!(summary.peak_fps >= summary.avg_fps);
        assert_eq!(buf.evaluate_stability(true), StabilityLevel::Excellent);
        assert_eq!(buf.evaluate_stability(false), StabilityLevel::Offline);
    }
}
