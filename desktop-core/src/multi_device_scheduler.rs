//! Multi-device manual priority and dynamic fair resource allocator (PRD 7.4).
//!
//! Covers Tasks T35 and T39 with zero external dependencies (`std` only).

use std::collections::{BTreeMap, BTreeSet};

use crate::capability::TransportKind;
use crate::perf_policy::ThermalPressure;
use crate::readiness::WorkMode;

/// Minimum reserved bandwidth per session for control channel, key-up releases,
/// heartbeats, and essential audio (Mbps).
pub const CONTROL_AND_AUDIO_RESERVE_MBPS: f32 = 0.5;
/// Non-starvation floor guaranteed to every active `Background` video session (Mbps)
/// whenever total encoder capacity allows.
pub const BACKGROUND_VIDEO_FLOOR_MBPS: f32 = 3.0;
/// Minimum non-starvation FPS guaranteed to every video session (when requested >= floor).
pub const BACKGROUND_VIDEO_FLOOR_FPS: u32 = 10;
/// Static idle repeat-frame cap used when trimming idle sessions first.
pub const STATIC_IDLE_TRIM_FPS: u32 = 2;
/// Exponential decay half-life (ms) for recent interaction score smoothing.
pub const INTERACTION_DECAY_HALF_LIFE_MS: f32 = 4_000.0;
/// Debounce deadband for small interaction score fluctuations.
pub const INTERACTION_DEBOUNCE_EPSILON: f32 = 0.05;
/// Multiplier applied to an unhealthy link's own ceiling (isolated to that link only).
pub const UNHEALTHY_LINK_BACKOFF_FACTOR: f32 = 0.85;

/// User-facing per-device priority tier (PRD 7.4, T35).
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, Hash)]
pub enum DevicePriority {
    #[default]
    Auto,
    /// "优先保证此设备"
    Prioritized,
    /// "后台辅助设备"
    Background,
}

impl DevicePriority {
    pub const fn label(self) -> &'static str {
        match self {
            Self::Auto => "自动",
            Self::Prioritized => "优先保证此设备",
            Self::Background => "后台辅助设备",
        }
    }

    pub const fn base_weight(self) -> f32 {
        match self {
            Self::Prioritized => 3.0,
            Self::Auto => 1.5,
            Self::Background => 0.6,
        }
    }
}

/// Per-session input snapshot submitted to `MultiDeviceResourceAllocator`.
#[derive(Clone, Debug, PartialEq)]
pub struct ScheduledSessionInput {
    pub device_id: String,
    pub work_mode: WorkMode,
    pub transport_kind: TransportKind,
    pub priority: DevicePriority,
    /// Raw interaction recency score in `0.0..=1.0`.
    pub recent_interaction_score: f32,
    /// Screen content activity score in `0.0..=1.0`.
    pub screen_activity_score: f32,
    pub link_healthy: bool,
    pub link_max_bitrate_mbps: f32,
    pub user_bitrate_cap_mbps: Option<f32>,
    pub requested_fps: u32,
    pub is_static_idle: bool,
}

/// Host-wide encoder and thermal capacity envelope.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct HostResourceEnvelope {
    pub total_encoder_bitrate_mbps: f32,
    pub total_encoder_fps_units: f32,
    pub host_thermal_pressure: ThermalPressure,
}

impl HostResourceEnvelope {
    pub const fn thermal_scale(&self) -> f32 {
        match self.host_thermal_pressure {
            ThermalPressure::Critical => 0.55,
            ThermalPressure::Serious => 0.80,
            ThermalPressure::Unknown | ThermalPressure::Nominal | ThermalPressure::Fair => 1.0,
        }
    }
}

/// Allocation output for one connected device session.
#[derive(Clone, Debug, PartialEq)]
pub struct DeviceAllocation {
    pub device_id: String,
    /// Control channel, key-up releases, heartbeats, and essential audio are always reserved first.
    pub control_and_audio_protected: bool,
    /// `false` for non-video modes (`KeyboardTrackpad`, `DrawingTablet`, `InputShare`).
    pub video_quota_active: bool,
    pub allocated_bitrate_mbps: f32,
    pub allocated_fps: u32,
    pub trimmed_repeat_frames: bool,
    /// `true` when capped solely by this device's own link health/capacity (never penalizes peers).
    pub isolated_by_own_link: bool,
    pub smoothed_interaction_score: f32,
    pub allocation_reason: String,
}

#[derive(Clone, Copy, Debug)]
struct InteractionTrack {
    smoothed: f32,
    last_update_ms: u64,
}

/// Stateful fair scheduler with interaction decay, debounce, link isolation,
/// non-starvation floor, and instant disconnect reclamation (PRD 7.4, T35/T39).
#[derive(Clone, Debug, Default)]
pub struct MultiDeviceResourceAllocator {
    tracks: BTreeMap<String, InteractionTrack>,
}

impl MultiDeviceResourceAllocator {
    pub fn new() -> Self {
        Self::default()
    }

    pub fn tracked_device_count(&self) -> usize {
        self.tracks.len()
    }

    fn update_interaction(&mut self, device_id: &str, raw: f32, now_ms: u64) -> f32 {
        let clamped = if raw.is_finite() {
            raw.clamp(0.0, 1.0)
        } else {
            0.0
        };

        let track = self
            .tracks
            .entry(device_id.to_string())
            .or_insert(InteractionTrack {
                smoothed: clamped,
                last_update_ms: now_ms,
            });

        let dt_ms = now_ms.saturating_sub(track.last_update_ms) as f32;
        track.last_update_ms = now_ms;

        // Exponential decay toward 0.0 when no newer interaction arrives.
        let decayed = if dt_ms > 0.0 {
            let factor = 0.5_f32.powf(dt_ms / INTERACTION_DECAY_HALF_LIFE_MS);
            track.smoothed * factor
        } else {
            track.smoothed
        };

        // Pick peak of decayed history vs new event, with debounce deadband on downward wobble.
        let candidate = if clamped >= decayed { clamped } else { decayed };

        if (candidate - track.smoothed).abs() >= INTERACTION_DEBOUNCE_EPSILON
            || candidate == 0.0
            || candidate == 1.0
        {
            track.smoothed = candidate;
        } else {
            track.smoothed = decayed;
        }
        track.smoothed
    }

    /// Computes fair, explainable resource allocations across all active sessions.
    pub fn allocate(
        &mut self,
        envelope: &HostResourceEnvelope,
        sessions: &[ScheduledSessionInput],
        now_ms: u64,
    ) -> Vec<DeviceAllocation> {
        // Disconnect reclamation: drop stale state immediately for removed devices.
        let active_ids: BTreeSet<&str> = sessions.iter().map(|s| s.device_id.as_str()).collect();
        self.tracks.retain(|id, _| active_ids.contains(id.as_str()));

        if sessions.is_empty() {
            return Vec::new();
        }

        let thermal_scale = envelope.thermal_scale();
        let total_bitrate = if envelope.total_encoder_bitrate_mbps.is_finite() {
            (envelope.total_encoder_bitrate_mbps.max(0.0)) * thermal_scale
        } else {
            0.0
        };
        let total_fps = if envelope.total_encoder_fps_units.is_finite() {
            (envelope.total_encoder_fps_units.max(0.0)) * thermal_scale
        } else {
            0.0
        };

        // Step 1: Reserve control channel, key-up releases, heartbeats, and essential audio first.
        let reserved_control =
            (CONTROL_AND_AUDIO_RESERVE_MBPS * sessions.len() as f32).min(total_bitrate * 0.25);
        let available_video_bitrate = (total_bitrate - reserved_control).max(0.0);

        // Pre-compute smoothed interaction scores and per-session eligibility.
        struct VideoSlot {
            out_idx: usize,
            ceiling_mbps: f32,
            floor_mbps: f32,
            weight: f32,
            alloc_mbps: f32,
            requested_fps: u32,
            effective_fps_cap: u32,
            is_static_idle: bool,
            isolated_by_own_link: bool,
        }

        let mut results: Vec<DeviceAllocation> = Vec::with_capacity(sessions.len());
        let mut video_slots: Vec<VideoSlot> = Vec::new();

        for s in sessions {
            let smoothed =
                self.update_interaction(&s.device_id, s.recent_interaction_score, now_ms);
            let out_idx = results.len();

            if !s.work_mode.is_video_mode() {
                // Non-video sessions consume ZERO video encoder quota!
                results.push(DeviceAllocation {
                    device_id: s.device_id.clone(),
                    control_and_audio_protected: true,
                    video_quota_active: false,
                    allocated_bitrate_mbps: 0.0,
                    allocated_fps: 0,
                    trimmed_repeat_frames: false,
                    isolated_by_own_link: false,
                    smoothed_interaction_score: smoothed,
                    allocation_reason: format!(
                        "{}为无视频模式，不占用视频编码预算，已保障控制与音频",
                        s.work_mode.label()
                    ),
                });
                continue;
            }

            let raw_link_cap = if s.link_max_bitrate_mbps.is_finite() {
                s.link_max_bitrate_mbps.max(0.0)
            } else {
                0.0
            };
            // Link isolation: unhealthy link scales ONLY this device's own ceiling.
            let isolated_by_own_link = !s.link_healthy;
            let link_cap = if isolated_by_own_link {
                raw_link_cap * UNHEALTHY_LINK_BACKOFF_FACTOR
            } else {
                raw_link_cap
            };
            let ceiling_mbps = match s.user_bitrate_cap_mbps {
                Some(cap) if cap.is_finite() && cap > 0.0 => link_cap.min(cap),
                _ => link_cap,
            };

            let activity = if s.screen_activity_score.is_finite() {
                s.screen_activity_score.clamp(0.0, 1.0)
            } else {
                0.0
            };
            let idle_factor = if s.is_static_idle { 0.35 } else { 1.0 };
            let weight =
                s.priority.base_weight() * (1.0 + 0.5 * smoothed + 0.4 * activity) * idle_factor;

            let floor_mbps = if s.is_static_idle {
                ceiling_mbps.min(1.0)
            } else {
                ceiling_mbps.min(BACKGROUND_VIDEO_FLOOR_MBPS)
            };

            let effective_fps_cap = if s.is_static_idle {
                s.requested_fps.min(STATIC_IDLE_TRIM_FPS)
            } else {
                s.requested_fps
            };

            video_slots.push(VideoSlot {
                out_idx,
                ceiling_mbps,
                floor_mbps,
                weight: weight.max(0.01),
                alloc_mbps: 0.0,
                requested_fps: s.requested_fps,
                effective_fps_cap,
                is_static_idle: s.is_static_idle,
                isolated_by_own_link,
            });

            results.push(DeviceAllocation {
                device_id: s.device_id.clone(),
                control_and_audio_protected: true,
                video_quota_active: true,
                allocated_bitrate_mbps: 0.0,
                allocated_fps: 0,
                trimmed_repeat_frames: s.is_static_idle,
                isolated_by_own_link,
                smoothed_interaction_score: smoothed,
                allocation_reason: String::new(),
            });
        }

        if video_slots.is_empty() {
            return results;
        }

        // Step 2: Guarantee non-starvation floor to every video session first.
        let floor_sum: f32 = video_slots.iter().map(|v| v.floor_mbps).sum();
        let remaining_bitrate = if floor_sum <= available_video_bitrate {
            for v in &mut video_slots {
                v.alloc_mbps = v.floor_mbps;
            }
            available_video_bitrate - floor_sum
        } else {
            let scale = if floor_sum > 0.0 {
                available_video_bitrate / floor_sum
            } else {
                0.0
            };
            for v in &mut video_slots {
                v.alloc_mbps = v.floor_mbps * scale;
            }
            0.0
        };

        // Step 3: Water-fill remaining encoder bitrate by priority + smoothed interaction + activity.
        let mut budget_left = remaining_bitrate;
        for _ in 0..video_slots.len() {
            if budget_left <= 1e-4 {
                break;
            }
            let total_weight: f32 = video_slots
                .iter()
                .filter(|v| v.alloc_mbps + 1e-4 < v.ceiling_mbps)
                .map(|v| v.weight)
                .sum();
            if total_weight <= 0.0 {
                break;
            }
            let mut distributed = 0.0;
            for v in &mut video_slots {
                let headroom = (v.ceiling_mbps - v.alloc_mbps).max(0.0);
                if headroom <= 1e-4 {
                    continue;
                }
                let share = budget_left * (v.weight / total_weight);
                let grant = share.min(headroom);
                v.alloc_mbps += grant;
                distributed += grant;
            }
            if distributed <= 1e-4 {
                break;
            }
            budget_left = (budget_left - distributed).max(0.0);
        }

        // Step 4: Allocate FPS units (trim static idle first, guarantee non-starvation floor).
        let mut fps_left = total_fps;
        let mut alloc_fps: Vec<f32> = vec![0.0; video_slots.len()];
        let active_count = video_slots.iter().filter(|v| !v.is_static_idle).count();

        // First assign trimmed idle FPS.
        for (i, v) in video_slots.iter().enumerate() {
            if v.is_static_idle {
                let want = v.effective_fps_cap as f32;
                let grant = want.min(fps_left);
                alloc_fps[i] = grant;
                fps_left = (fps_left - grant).max(0.0);
            }
        }

        // Then reserve non-starvation floor for active video sessions.
        if active_count > 0 {
            let mut active_floors = vec![0.0_f32; video_slots.len()];
            let mut active_floor_sum = 0.0;
            for (i, v) in video_slots.iter().enumerate() {
                if !v.is_static_idle {
                    let f = v.effective_fps_cap.min(BACKGROUND_VIDEO_FLOOR_FPS) as f32;
                    active_floors[i] = f;
                    active_floor_sum += f;
                }
            }
            if active_floor_sum <= fps_left {
                for (i, f) in active_floors.iter().enumerate() {
                    if *f > 0.0 {
                        alloc_fps[i] = *f;
                    }
                }
                fps_left -= active_floor_sum;
            } else if active_floor_sum > 0.0 {
                let scale = fps_left / active_floor_sum;
                for (i, f) in active_floors.iter().enumerate() {
                    if *f > 0.0 {
                        alloc_fps[i] = f * scale;
                    }
                }
                fps_left = 0.0;
            }

            // Water-fill remaining FPS units across active sessions.
            for _ in 0..video_slots.len() {
                if fps_left <= 0.1 {
                    break;
                }
                let total_weight: f32 = video_slots
                    .iter()
                    .enumerate()
                    .filter(|(i, v)| {
                        !v.is_static_idle && alloc_fps[*i] + 0.1 < v.effective_fps_cap as f32
                    })
                    .map(|(_, v)| v.weight)
                    .sum();
                if total_weight <= 0.0 {
                    break;
                }
                let mut distributed = 0.0;
                for (i, v) in video_slots.iter().enumerate() {
                    if v.is_static_idle {
                        continue;
                    }
                    let headroom = (v.effective_fps_cap as f32 - alloc_fps[i]).max(0.0);
                    if headroom <= 0.1 {
                        continue;
                    }
                    let grant = (fps_left * (v.weight / total_weight)).min(headroom);
                    alloc_fps[i] += grant;
                    distributed += grant;
                }
                if distributed <= 0.1 {
                    break;
                }
                fps_left = (fps_left - distributed).max(0.0);
            }
        }

        // Write back results with human-explainable allocation reasons.
        for (i, v) in video_slots.iter().enumerate() {
            let s = &sessions[v.out_idx];
            let fps_out = alloc_fps[i].round().clamp(0.0, v.requested_fps as f32) as u32;
            let mut parts = vec![format!("优先级：{}", s.priority.label())];
            if v.is_static_idle {
                parts.push(format!(
                    "画面静止优先裁剪重复帧至 {} FPS",
                    STATIC_IDLE_TRIM_FPS
                ));
            }
            if v.isolated_by_own_link {
                parts.push("仅受自身链路波动限制，不影响其他独立链路设备".to_string());
            }
            if s.priority == DevicePriority::Background && !v.is_static_idle {
                parts.push("已保留后台保底预算，避免饥饿或断连".to_string());
            }
            if envelope.host_thermal_pressure >= ThermalPressure::Serious {
                parts.push(format!(
                    "主机{}，总预算已按 {}% 收紧",
                    envelope.host_thermal_pressure.label(),
                    (thermal_scale * 100.0).round() as u32
                ));
            }
            parts.push("已优先保障控制通道与必要音频".to_string());

            let out = &mut results[v.out_idx];
            out.allocated_bitrate_mbps = v.alloc_mbps;
            out.allocated_fps = fps_out;
            out.allocation_reason = parts.join("；");
        }

        results
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn video_session(
        id: &str,
        transport: TransportKind,
        priority: DevicePriority,
    ) -> ScheduledSessionInput {
        ScheduledSessionInput {
            device_id: id.to_string(),
            work_mode: WorkMode::ExtendedDisplay,
            transport_kind: transport,
            priority,
            recent_interaction_score: 0.0,
            screen_activity_score: 0.8,
            link_healthy: true,
            link_max_bitrate_mbps: 60.0,
            user_bitrate_cap_mbps: None,
            requested_fps: 60,
            is_static_idle: false,
        }
    }

    fn default_envelope(bitrate: f32, fps: f32) -> HostResourceEnvelope {
        HostResourceEnvelope {
            total_encoder_bitrate_mbps: bitrate,
            total_encoder_fps_units: fps,
            host_thermal_pressure: ThermalPressure::Nominal,
        }
    }

    #[test]
    fn p04_non_video_session_consumes_zero_video_quota() {
        let mut sched = MultiDeviceResourceAllocator::new();
        let sessions = vec![
            video_session("tab-a", TransportKind::UsbNet, DevicePriority::Auto),
            ScheduledSessionInput {
                device_id: "pad-input".to_string(),
                work_mode: WorkMode::DrawingTablet,
                transport_kind: TransportKind::UsbAoa,
                priority: DevicePriority::Prioritized,
                recent_interaction_score: 1.0,
                screen_activity_score: 1.0,
                link_healthy: true,
                link_max_bitrate_mbps: 20.0,
                user_bitrate_cap_mbps: None,
                requested_fps: 60,
                is_static_idle: false,
            },
            ScheduledSessionInput {
                device_id: "phone-share".to_string(),
                work_mode: WorkMode::InputShare,
                transport_kind: TransportKind::UsbAoa,
                priority: DevicePriority::Prioritized,
                recent_interaction_score: 1.0,
                screen_activity_score: 0.0,
                link_healthy: true,
                link_max_bitrate_mbps: 20.0,
                user_bitrate_cap_mbps: None,
                requested_fps: 0,
                is_static_idle: false,
            },
        ];

        let allocs = sched.allocate(&default_envelope(40.0, 60.0), &sessions, 1_000);
        assert!(allocs[0].video_quota_active);
        assert!(allocs[0].allocated_bitrate_mbps > 35.0);
        assert_eq!(allocs[0].allocated_fps, 60);

        for idx in [1, 2] {
            assert!(allocs[idx].control_and_audio_protected);
            assert!(!allocs[idx].video_quota_active);
            assert_eq!(allocs[idx].allocated_bitrate_mbps, 0.0);
            assert_eq!(allocs[idx].allocated_fps, 0);
        }
    }

    #[test]
    fn p04_priority_weights_and_background_non_starvation_floor() {
        let mut sched = MultiDeviceResourceAllocator::new();
        let sessions = vec![
            video_session("prio", TransportKind::UsbNet, DevicePriority::Prioritized),
            video_session("auto", TransportKind::UsbNet, DevicePriority::Auto),
            video_session("bg", TransportKind::UsbNet, DevicePriority::Background),
        ];

        let allocs = sched.allocate(&default_envelope(30.0, 90.0), &sessions, 0);
        let prio = &allocs[0];
        let auto = &allocs[1];
        let bg = &allocs[2];

        assert!(prio.allocated_bitrate_mbps > auto.allocated_bitrate_mbps);
        assert!(auto.allocated_bitrate_mbps > bg.allocated_bitrate_mbps);
        // Background device is NEVER starved.
        assert!(bg.allocated_bitrate_mbps >= BACKGROUND_VIDEO_FLOOR_MBPS);
        assert!(bg.allocated_fps >= BACKGROUND_VIDEO_FLOOR_FPS);
        assert!(bg.control_and_audio_protected);
        assert!(bg.allocation_reason.contains("后台保底"));
    }

    #[test]
    fn p04_weak_wifi_never_throttles_independent_wired_usb() {
        let mut sched = MultiDeviceResourceAllocator::new();
        let mut healthy_usb = video_session("usb-tab", TransportKind::UsbNet, DevicePriority::Auto);
        healthy_usb.link_max_bitrate_mbps = 50.0;
        let mut weak_wifi = video_session("wifi-tab", TransportKind::LanWifi, DevicePriority::Auto);
        weak_wifi.link_healthy = false;
        weak_wifi.link_max_bitrate_mbps = 8.0;

        // Compare solo USB vs USB alongside degraded Wi-Fi when encoder envelope is ample.
        let env = default_envelope(100.0, 120.0);
        let usb_solo = sched.allocate(&env, std::slice::from_ref(&healthy_usb), 0);
        let usb_plus_wifi = sched.allocate(&env, &[healthy_usb, weak_wifi], 100);

        // USB device retains its exact solo throughput & FPS despite peer Wi-Fi degradation.
        assert!(
            (usb_plus_wifi[0].allocated_bitrate_mbps - usb_solo[0].allocated_bitrate_mbps).abs()
                < 1e-3
        );
        assert_eq!(usb_plus_wifi[0].allocated_fps, 60);
        assert!(!usb_plus_wifi[0].isolated_by_own_link);

        // Only the weak Wi-Fi device is clamped to its own link ceiling * backoff factor.
        assert!(usb_plus_wifi[1].isolated_by_own_link);
        assert!(
            usb_plus_wifi[1].allocated_bitrate_mbps <= 8.0 * UNHEALTHY_LINK_BACKOFF_FACTOR + 0.01
        );
        assert!(usb_plus_wifi[1]
            .allocation_reason
            .contains("不影响其他独立链路"));
    }

    #[test]
    fn p04_static_idle_trimmed_before_penalizing_active_session() {
        let mut sched = MultiDeviceResourceAllocator::new();
        let active = video_session("active", TransportKind::UsbNet, DevicePriority::Auto);
        let mut idle = video_session("idle", TransportKind::UsbNet, DevicePriority::Auto);
        idle.is_static_idle = true;
        idle.screen_activity_score = 0.0;

        let allocs = sched.allocate(&default_envelope(25.0, 62.0), &[active, idle], 0);
        assert!(!allocs[0].trimmed_repeat_frames);
        assert_eq!(allocs[0].allocated_fps, 60);
        assert!(allocs[1].trimmed_repeat_frames);
        assert_eq!(allocs[1].allocated_fps, STATIC_IDLE_TRIM_FPS);
        assert!(allocs[0].allocated_bitrate_mbps > allocs[1].allocated_bitrate_mbps);
    }

    #[test]
    fn p04_disconnect_reclaims_budget_and_tracking_state() {
        let mut sched = MultiDeviceResourceAllocator::new();
        let s1 = video_session("tab-1", TransportKind::UsbNet, DevicePriority::Auto);
        let s2 = video_session("tab-2", TransportKind::UsbNet, DevicePriority::Auto);
        let env = default_envelope(40.0, 60.0);

        let both = sched.allocate(&env, &[s1.clone(), s2], 0);
        assert_eq!(sched.tracked_device_count(), 2);
        let shared_share = both[0].allocated_bitrate_mbps;
        let shared_fps = both[0].allocated_fps;

        // tab-2 disconnects -> budget is immediately reclaimed by tab-1.
        let solo = sched.allocate(&env, &[s1], 100);
        assert_eq!(sched.tracked_device_count(), 1);
        assert!(solo[0].allocated_bitrate_mbps > shared_share);
        assert!(solo[0].allocated_fps > shared_fps);
        assert_eq!(solo[0].allocated_fps, 60);
    }

    #[test]
    fn p04_interaction_decay_and_equal_priority_fairness() {
        let mut sched = MultiDeviceResourceAllocator::new();
        let mut a = video_session("a", TransportKind::UsbNet, DevicePriority::Auto);
        let b = video_session("b", TransportKind::UsbNet, DevicePriority::Auto);
        let env = default_envelope(30.0, 60.0);

        // Fresh interaction favors A over equal-priority B.
        a.recent_interaction_score = 1.0;
        let t0 = sched.allocate(&env, &[a.clone(), b.clone()], 0);
        assert!(t0[0].allocated_bitrate_mbps > t0[1].allocated_bitrate_mbps);

        // After several half-lives with no new interaction, A decays back toward fairness.
        a.recent_interaction_score = 0.0;
        let t_later = sched.allocate(&env, &[a, b], 40_000);
        let diff = (t_later[0].allocated_bitrate_mbps - t_later[1].allocated_bitrate_mbps).abs();
        assert!(diff < 0.5, "expected decayed fairness, got diff={diff}");
    }

    #[test]
    fn p04_host_thermal_pressure_scales_envelope_and_explains_reason() {
        let mut sched = MultiDeviceResourceAllocator::new();
        let sessions = vec![video_session(
            "a",
            TransportKind::UsbNet,
            DevicePriority::Auto,
        )];
        let nominal = sched.allocate(&default_envelope(50.0, 60.0), &sessions, 0);
        let critical = sched.allocate(
            &HostResourceEnvelope {
                total_encoder_bitrate_mbps: 50.0,
                total_encoder_fps_units: 60.0,
                host_thermal_pressure: ThermalPressure::Critical,
            },
            &sessions,
            100,
        );
        assert!(critical[0].allocated_bitrate_mbps < nominal[0].allocated_bitrate_mbps);
        assert!(critical[0].allocated_fps < nominal[0].allocated_fps);
        assert!(critical[0].allocation_reason.contains("严重热压力"));
    }
}
