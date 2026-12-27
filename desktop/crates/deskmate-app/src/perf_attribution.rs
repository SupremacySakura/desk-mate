use crate::perf::PerfSample;
use serde::{Deserialize, Serialize};
use std::collections::VecDeque;

/// Exact 7 PRD 8.2 evidence-based performance attribution categories (T28 / D02).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Serialize, Deserialize)]
pub enum AttributionKind {
    StaticScreenThrottling,
    HostEncoderBottleneck,
    WirelessFluctuation,
    UsbLinkBacklog,
    ClientDecodeOrCommitSlow,
    MultiDeviceHostContention,
    InsufficientOrConflictingEvidence,
}

impl AttributionKind {
    pub fn headline(self) -> &'static str {
        match self {
            Self::StaticScreenThrottling => "画面静止，正在节省资源",
            Self::HostEncoderBottleneck => "电脑处理较慢，建议降低刷新率或减少高负载会话",
            Self::WirelessFluctuation => "无线连接波动，建议调整网络或使用数据线",
            Self::UsbLinkBacklog => "可能受有线链路限制，建议检查线缆、接口或扩展坞",
            Self::ClientDecodeOrCommitSlow => "设备处理较慢，建议尝试兼容规格或编码格式",
            Self::MultiDeviceHostContention => "多设备同时活跃导致电脑资源紧张",
            Self::InsufficientOrConflictingEvidence => "暂时无法定位，建议采集诊断数据并复测",
        }
    }

    pub fn suggested_action(self) -> &'static str {
        match self {
            Self::StaticScreenThrottling => "无需操作",
            Self::HostEncoderBottleneck => "降低刷新率或减少高负载会话",
            Self::WirelessFluctuation => "调整网络或使用数据线",
            Self::UsbLinkBacklog => "检查线缆、接口或扩展坞",
            Self::ClientDecodeOrCommitSlow => "尝试兼容规格或编码格式",
            Self::MultiDeviceHostContention => "调整多设备优先级或将非核心会话设为后台",
            Self::InsufficientOrConflictingEvidence => "采集诊断数据并复测",
        }
    }

    pub fn is_healthy_normal(self) -> bool {
        matches!(self, Self::StaticScreenThrottling)
    }
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct AttributionDiagnosis {
    pub kind: AttributionKind,
    pub headline: String,
    pub suggested_action: String,
    pub evidence_summary: String,
    pub is_healthy_normal: bool,
}

#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub struct AttributionContext {
    /// Number of active video sessions sharing the host encoder/CPU budget.
    pub active_video_session_count: usize,
    /// Optional aliases of competing active sessions for evidence display.
    pub competing_sessions: Vec<String>,
}

fn build_evidence_summary(
    kind: AttributionKind,
    sample: &PerfSample,
    ctx: &AttributionContext,
) -> String {
    let target_hz = sample.target_hz.unwrap_or(60).max(1);
    let budget_ms = 1000.0 / target_hz as f32;
    match kind {
        AttributionKind::StaticScreenThrottling => {
            format!("空闲节流 {:.0} FPS · 链路正常", sample.fps)
        }
        AttributionKind::HostEncoderBottleneck => {
            let depth = sample
                .send_queue_depth
                .map(|d| format!(" · 队列 {d}"))
                .unwrap_or_default();
            format!(
                "编码 {:.1}ms > 预算 {:.1}ms{depth}",
                sample.encode_ms, budget_ms
            )
        }
        AttributionKind::WirelessFluctuation => {
            let mut parts = Vec::new();
            if let Some(unrec) = sample.unrecoverable_frames.filter(|&v| v > 0) {
                parts.push(format!("不可恢复 {unrec} 帧"));
            }
            if let Some(loss) = sample.effective_loss_pct().filter(|&v| v > 2.5) {
                parts.push(format!("丢包 {loss:.1}%"));
            } else if sample.loss_packets_total.is_none() && sample.loss_pct > 2.5 {
                parts.push(format!("丢包 {:.1}%", sample.loss_pct));
            }
            if let Some(rtt) = sample.effective_rtt_ms().filter(|&v| v > 25.0) {
                parts.push(format!("LAN RTT {rtt:.1}ms"));
            }
            if parts.is_empty() {
                "无线抖动或丢包异常".to_string()
            } else {
                parts.join(" · ")
            }
        }
        AttributionKind::UsbLinkBacklog => {
            let mut parts = Vec::new();
            if let Some(to) = sample.usb_backlog_timeouts.filter(|&v| v > 0) {
                parts.push(format!("USB 超时 {to} 次"));
            }
            if let Some(wait) = sample.send_queue_wait_ms.filter(|&v| v > 0.0) {
                parts.push(format!("排队 {wait:.1}ms"));
            }
            if parts.is_empty() {
                "有线链路持续积压".to_string()
            } else {
                parts.join(" · ")
            }
        }
        AttributionKind::ClientDecodeOrCommitSlow => {
            let recv = sample
                .receive_fps
                .map(|v| format!("收 {v:.0}"))
                .unwrap_or_else(|| "收 —".to_string());
            if let Some(dec_ms) = sample.decode_ms.filter(|&v| v > budget_ms * 1.25) {
                format!("{recv} · 解码 {dec_ms:.1}ms > 预算 {:.1}ms", budget_ms)
            } else if let Some((stage, fps)) = sample.presentation_stage_fps() {
                format!("{recv} · {stage} {fps:.0} FPS 偏低")
            } else {
                format!("{recv} · 端侧处理偏慢")
            }
        }
        AttributionKind::MultiDeviceHostContention => {
            let peers = if ctx.competing_sessions.is_empty() {
                String::new()
            } else {
                format!(" ({})", ctx.competing_sessions.join(", "))
            };
            format!(
                "{} 个视频会话活跃{peers} · 编码 {:.1}ms",
                ctx.active_video_session_count.max(2),
                sample.encode_ms
            )
        }
        AttributionKind::InsufficientOrConflictingEvidence => {
            "阶段指标缺失或存在多重冲突信号".to_string()
        }
    }
}

fn build_diagnosis(
    kind: AttributionKind,
    sample: &PerfSample,
    ctx: &AttributionContext,
) -> AttributionDiagnosis {
    AttributionDiagnosis {
        kind,
        headline: kind.headline().to_string(),
        suggested_action: kind.suggested_action().to_string(),
        evidence_summary: build_evidence_summary(kind, sample, ctx),
        is_healthy_normal: kind.is_healthy_normal(),
    }
}

/// Evaluates a single sample against PRD 8.2 evidence rules.
/// Returns `None` when active streaming looks healthy normal.
pub fn classify_perf_sample(
    sample: &PerfSample,
    prev: Option<&PerfSample>,
    ctx: &AttributionContext,
) -> Option<AttributionKind> {
    if !sample.video_active {
        return None;
    }

    let target_hz = sample.target_hz.unwrap_or(60).max(1) as f32;
    let frame_budget_ms = 1000.0 / target_hz;
    let rtt = sample.effective_rtt_ms();
    let prev_rtt = prev.and_then(PerfSample::effective_rtt_ms);

    let effective_loss = if let Some(eff) = sample.effective_loss_pct() {
        Some(eff)
    } else if sample.loss_packets_total.is_none() && sample.loss_pct > 0.0 {
        Some(sample.loss_pct)
    } else {
        None
    };

    let unrecoverable = sample.unrecoverable_frames.unwrap_or(0);
    let usb_timeouts = sample.usb_backlog_timeouts.unwrap_or(0);

    let wireless_bad = sample.is_lan
        && (unrecoverable > 0
            || effective_loss.is_some_and(|l| l > 2.5)
            || rtt.is_some_and(|r| r > 35.0)
            || rtt
                .zip(prev_rtt)
                .is_some_and(|(cur, pre)| cur - pre > 20.0 && cur > 25.0));

    let usb_backlog = !sample.is_lan
        && (usb_timeouts > 0 || sample.send_queue_wait_ms.is_some_and(|w| w > 30.0));

    // Normal static screen throttling MUST NEVER be flagged as a network error.
    if sample.is_idle_paced && !wireless_bad && !usb_backlog {
        return Some(AttributionKind::StaticScreenThrottling);
    }

    let capture_fps = sample.capture_fps.or(sample.capture_new_fps);
    let capture_healthy = capture_fps.is_some_and(|f| f >= target_hz * 0.75);
    let encode_slow = sample.encode_ms > frame_budget_ms;

    let queue_growing = match (
        prev.and_then(|p| p.send_queue_depth),
        sample.send_queue_depth,
    ) {
        (Some(pre), Some(cur)) if cur < pre => {
            cur >= 6 || sample.send_queue_wait_ms.is_some_and(|w| w > frame_budget_ms)
        }
        (Some(pre), Some(cur)) => {
            (cur > pre && cur >= 2)
                || cur >= 3
                || sample.send_queue_wait_ms.is_some_and(|w| w > frame_budget_ms)
        }
        (None, Some(cur)) => {
            cur >= 3 || sample.send_queue_wait_ms.is_some_and(|w| w > frame_budget_ms)
        }
        (_, None) => sample.send_queue_wait_ms.is_some_and(|w| w > frame_budget_ms),
    };

    let host_encoder_bad = capture_healthy && encode_slow && queue_growing;

    let receive_steady = sample.receive_fps.is_some_and(|f| f >= target_hz * 0.75);
    let decode_slow = sample.decode_ms.is_some_and(|ms| ms > frame_budget_ms * 1.25);
    let commit_or_present_slow = sample
        .receive_fps
        .zip(sample.present_fps.or(sample.commit_fps))
        .is_some_and(|(recv, out)| recv >= 20.0 && out < recv * 0.75);
    let client_decode_bad = receive_steady && (decode_slow || commit_or_present_slow);

    let usb_other_stages_healthy = capture_healthy && !encode_slow && !decode_slow;

    let mut candidates: Vec<AttributionKind> = Vec::new();
    if host_encoder_bad {
        if ctx.active_video_session_count >= 2 {
            candidates.push(AttributionKind::MultiDeviceHostContention);
        } else {
            candidates.push(AttributionKind::HostEncoderBottleneck);
        }
    }
    if wireless_bad {
        candidates.push(AttributionKind::WirelessFluctuation);
    }
    if usb_backlog && usb_other_stages_healthy {
        candidates.push(AttributionKind::UsbLinkBacklog);
    }
    if client_decode_bad {
        candidates.push(AttributionKind::ClientDecodeOrCommitSlow);
    }

    if candidates.len() >= 2 {
        return Some(AttributionKind::InsufficientOrConflictingEvidence);
    }
    if let Some(single) = candidates.into_iter().next() {
        return Some(single);
    }

    // Conflicting/incomplete evidence checks: never blame a specific device without evidence.
    if usb_backlog && !usb_other_stages_healthy {
        return Some(AttributionKind::InsufficientOrConflictingEvidence);
    }

    let missing_all_stages = sample.capture_fps.is_none()
        && sample.capture_new_fps.is_none()
        && sample.encode_fps.is_none()
        && sample.send_fps.is_none()
        && sample.receive_fps.is_none()
        && sample.decode_fps.is_none()
        && sample.commit_fps.is_none()
        && sample.present_fps.is_none();

    let low_fps_unexplained =
        !sample.is_idle_paced && sample.fps > 0.0 && sample.fps < (target_hz * 0.5).max(15.0);

    if low_fps_unexplained
        || (missing_all_stages
            && (sample.fps < target_hz * 0.8 || effective_loss.is_some_and(|l| l > 2.5)))
    {
        return Some(AttributionKind::InsufficientOrConflictingEvidence);
    }

    None
}

/// Anti-flap attribution tracker with immediate recognition of normal static
/// throttling and automatic clearance after recovery.
#[derive(Debug, Clone)]
pub struct PerfAttributionTracker {
    pub required_consecutive_samples: usize,
    pub recovery_clear_samples: usize,
    active: Option<AttributionDiagnosis>,
    candidate_kind: Option<AttributionKind>,
    candidate_streak: usize,
    healthy_streak: usize,
    prev_sample: Option<PerfSample>,
}

impl Default for PerfAttributionTracker {
    fn default() -> Self {
        Self::new()
    }
}

impl PerfAttributionTracker {
    pub fn new() -> Self {
        Self {
            required_consecutive_samples: 2,
            recovery_clear_samples: 2,
            active: None,
            candidate_kind: None,
            candidate_streak: 0,
            healthy_streak: 0,
            prev_sample: None,
        }
    }

    pub fn reset(&mut self) {
        self.active = None;
        self.candidate_kind = None;
        self.candidate_streak = 0;
        self.healthy_streak = 0;
        self.prev_sample = None;
    }

    pub fn current(&self) -> Option<&AttributionDiagnosis> {
        self.active.as_ref()
    }

    pub fn observe(
        &mut self,
        sample: &PerfSample,
        ctx: &AttributionContext,
    ) -> Option<&AttributionDiagnosis> {
        let raw = classify_perf_sample(sample, self.prev_sample.as_ref(), ctx);
        self.prev_sample = Some(sample.clone());

        match raw {
            // Static screen throttling is healthy normal — show immediately without debounce.
            Some(AttributionKind::StaticScreenThrottling) => {
                self.candidate_kind = None;
                self.candidate_streak = 0;
                self.healthy_streak = 0;
                self.active = Some(build_diagnosis(
                    AttributionKind::StaticScreenThrottling,
                    sample,
                    ctx,
                ));
            }
            Some(kind) => {
                self.healthy_streak = 0;
                if self.active.as_ref().is_some_and(|d| d.kind == kind) {
                    self.active = Some(build_diagnosis(kind, sample, ctx));
                    self.candidate_kind = None;
                    self.candidate_streak = 0;
                } else {
                    if self.candidate_kind == Some(kind) {
                        self.candidate_streak = self.candidate_streak.saturating_add(1);
                    } else {
                        self.candidate_kind = Some(kind);
                        self.candidate_streak = 1;
                    }
                    if self.candidate_streak >= self.required_consecutive_samples.max(1) {
                        self.active = Some(build_diagnosis(kind, sample, ctx));
                        self.candidate_kind = None;
                        self.candidate_streak = 0;
                    }
                }
            }
            None => {
                self.candidate_kind = None;
                self.candidate_streak = 0;
                if self.active.as_ref().is_some_and(|d| d.is_healthy_normal) {
                    // Resumed active content from static idle throttling: clear notice right away.
                    self.active = None;
                    self.healthy_streak = 0;
                } else if self.active.is_some() {
                    self.healthy_streak = self.healthy_streak.saturating_add(1);
                    if self.healthy_streak >= self.recovery_clear_samples.max(1) {
                        self.active = None;
                        self.healthy_streak = 0;
                    }
                } else {
                    self.healthy_streak = 0;
                }
            }
        }

        self.active.as_ref()
    }

    /// Evaluates a rolling sample window deterministically (useful for read-only UI renders).
    pub fn evaluate_window(
        samples: &VecDeque<PerfSample>,
        ctx: &AttributionContext,
    ) -> Option<AttributionDiagnosis> {
        let mut tracker = Self::new();
        for s in samples {
            let _ = tracker.observe(s, ctx);
        }
        tracker.active
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn healthy_sample(ts: u64) -> PerfSample {
        PerfSample {
            timestamp_ms: ts,
            fps: 60.0,
            target_hz: Some(60),
            capture_fps: Some(60.0),
            encode_fps: Some(60.0),
            send_fps: Some(60.0),
            receive_fps: Some(60.0),
            decode_fps: Some(60.0),
            commit_fps: Some(60.0),
            encode_ms: 4.0,
            decode_ms: Some(3.5),
            rtt_ms: 2.0,
            rtt_ms_opt: Some(2.0),
            send_queue_depth: Some(0),
            send_queue_wait_ms: Some(1.0),
            loss_packets_lost: Some(0),
            loss_packets_total: Some(100),
            video_active: true,
            is_idle_paced: false,
            is_lan: false,
            ..PerfSample::default()
        }
    }

    #[test]
    fn d02_static_2fps_is_immediately_healthy_saving_resources() {
        let mut tracker = PerfAttributionTracker::new();
        let ctx = AttributionContext::default();
        let static_sample = PerfSample {
            fps: 2.0,
            is_idle_paced: true,
            ..healthy_sample(1000)
        };
        let diag = tracker
            .observe(&static_sample, &ctx)
            .expect("static idle recognized immediately");
        assert_eq!(diag.kind, AttributionKind::StaticScreenThrottling);
        assert_eq!(diag.headline, "画面静止，正在节省资源");
        assert!(diag.is_healthy_normal);

        // Returning to active healthy stream clears the idle banner immediately.
        assert!(tracker.observe(&healthy_sample(2000), &ctx).is_none());
    }

    #[test]
    fn d02_host_encoder_bottleneck_with_debounce_and_recovery_clear() {
        let mut tracker = PerfAttributionTracker::new();
        let ctx = AttributionContext::default();

        let slow_1 = PerfSample {
            encode_ms: 22.0,
            send_queue_depth: Some(4),
            send_queue_wait_ms: Some(18.0),
            ..healthy_sample(1000)
        };
        // First sample alone must NOT pop a warning (anti-flap debounce).
        assert!(tracker.observe(&slow_1, &ctx).is_none());

        let slow_2 = PerfSample {
            encode_ms: 24.0,
            send_queue_depth: Some(6),
            send_queue_wait_ms: Some(22.0),
            ..healthy_sample(2000)
        };
        let diag = tracker.observe(&slow_2, &ctx).expect("confirmed on 2nd sample");
        assert_eq!(diag.kind, AttributionKind::HostEncoderBottleneck);
        assert_eq!(diag.headline, "电脑处理较慢，建议降低刷新率或减少高负载会话");
        assert!(!diag.is_healthy_normal);

        // Single healthy sample does not clear prematurely; 2nd healthy sample clears automatically.
        assert!(tracker.observe(&healthy_sample(3000), &ctx).is_some());
        assert!(tracker.observe(&healthy_sample(4000), &ctx).is_none());
    }

    #[test]
    fn d02_single_sample_spike_does_not_flap_popup() {
        let mut tracker = PerfAttributionTracker::new();
        let ctx = AttributionContext::default();
        let spike = PerfSample {
            is_lan: true,
            rtt_ms: 85.0,
            rtt_ms_opt: Some(85.0),
            unrecoverable_frames: Some(2),
            ..healthy_sample(1000)
        };
        assert!(tracker.observe(&spike, &ctx).is_none());
        assert!(tracker.observe(&healthy_sample(2000), &ctx).is_none());
    }

    #[test]
    fn d02_wireless_fluctuation_attribution() {
        let mut tracker = PerfAttributionTracker::new();
        let ctx = AttributionContext::default();
        let s1 = PerfSample {
            is_lan: true,
            rtt_ms: 48.0,
            rtt_ms_opt: Some(48.0),
            unrecoverable_frames: Some(1),
            ..healthy_sample(1000)
        };
        let s2 = PerfSample {
            timestamp_ms: 2000,
            ..s1.clone()
        };
        assert!(tracker.observe(&s1, &ctx).is_none());
        let diag = tracker.observe(&s2, &ctx).unwrap();
        assert_eq!(diag.kind, AttributionKind::WirelessFluctuation);
        assert_eq!(diag.headline, "无线连接波动，建议调整网络或使用数据线");
    }

    #[test]
    fn d02_usb_link_backlog_attribution() {
        let mut tracker = PerfAttributionTracker::new();
        let ctx = AttributionContext::default();
        let s1 = PerfSample {
            is_lan: false,
            usb_backlog_timeouts: Some(2),
            send_queue_wait_ms: Some(42.0),
            ..healthy_sample(1000)
        };
        let s2 = PerfSample {
            timestamp_ms: 2000,
            ..s1.clone()
        };
        assert!(tracker.observe(&s1, &ctx).is_none());
        let diag = tracker.observe(&s2, &ctx).unwrap();
        assert_eq!(diag.kind, AttributionKind::UsbLinkBacklog);
        assert_eq!(diag.headline, "可能受有线链路限制，建议检查线缆、接口或扩展坞");
    }

    #[test]
    fn d02_client_decode_or_commit_slow_attribution() {
        let mut tracker = PerfAttributionTracker::new();
        let ctx = AttributionContext::default();
        let s1 = PerfSample {
            receive_fps: Some(60.0),
            decode_ms: Some(28.0),
            commit_fps: Some(32.0),
            ..healthy_sample(1000)
        };
        let s2 = PerfSample {
            timestamp_ms: 2000,
            ..s1.clone()
        };
        assert!(tracker.observe(&s1, &ctx).is_none());
        let diag = tracker.observe(&s2, &ctx).unwrap();
        assert_eq!(diag.kind, AttributionKind::ClientDecodeOrCommitSlow);
        assert_eq!(diag.headline, "设备处理较慢，建议尝试兼容规格或编码格式");
    }

    #[test]
    fn d02_multi_device_host_contention_attribution() {
        let mut tracker = PerfAttributionTracker::new();
        let ctx = AttributionContext {
            active_video_session_count: 2,
            competing_sessions: vec!["设备 B".to_string()],
        };
        let s1 = PerfSample {
            encode_ms: 21.0,
            send_queue_depth: Some(4),
            ..healthy_sample(1000)
        };
        let s2 = PerfSample {
            timestamp_ms: 2000,
            encode_ms: 23.0,
            send_queue_depth: Some(5),
            ..healthy_sample(2000)
        };
        assert!(tracker.observe(&s1, &ctx).is_none());
        let diag = tracker.observe(&s2, &ctx).unwrap();
        assert_eq!(diag.kind, AttributionKind::MultiDeviceHostContention);
        assert_eq!(diag.headline, "多设备同时活跃导致电脑资源紧张");
        assert!(diag.evidence_summary.contains("设备 B"));
    }

    #[test]
    fn d02_insufficient_or_conflicting_evidence_never_blames_specific_device() {
        // Case A: conflicting host encoder bottleneck + client decode slow.
        let mut tracker = PerfAttributionTracker::new();
        let ctx = AttributionContext::default();
        let conflict = PerfSample {
            encode_ms: 25.0,
            send_queue_depth: Some(5),
            decode_ms: Some(30.0),
            ..healthy_sample(1000)
        };
        assert!(tracker.observe(&conflict, &ctx).is_none());
        let diag = tracker
            .observe(
                &PerfSample {
                    timestamp_ms: 2000,
                    ..conflict
                },
                &ctx,
            )
            .unwrap();
        assert_eq!(diag.kind, AttributionKind::InsufficientOrConflictingEvidence);
        assert_eq!(diag.headline, "暂时无法定位，建议采集诊断数据并复测");

        // Case B: missing stage metrics with low FPS.
        let mut missing_tracker = PerfAttributionTracker::new();
        let missing = PerfSample {
            timestamp_ms: 1000,
            fps: 20.0,
            video_active: true,
            ..PerfSample::default()
        };
        assert!(missing_tracker.observe(&missing, &ctx).is_none());
        let diag2 = missing_tracker
            .observe(
                &PerfSample {
                    timestamp_ms: 2000,
                    ..missing
                },
                &ctx,
            )
            .unwrap();
        assert_eq!(
            diag2.kind,
            AttributionKind::InsufficientOrConflictingEvidence
        );
    }
}
