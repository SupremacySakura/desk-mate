//! Single authoritative per-device performance, idle pacing, weak-network continuity,
//! battery/thermal pressure, and local scene adaptation planner (PRD 7.1–7.3).
//!
//! Covers Tasks T23, T24, T25, T26, and T38 with zero external dependencies (`std` only).

use crate::readiness::WorkMode;

/// Minimum manual bitrate cap allowed by the wire protocol (Mbps).
pub const MIN_MANUAL_BITRATE_CAP_MBPS: u16 = 5;
/// Maximum manual bitrate cap allowed by the wire protocol (Mbps).
pub const MAX_MANUAL_BITRATE_CAP_MBPS: u16 = 120;
/// Minimum fixed idle-pacing FPS allowed by PRD 7.2.
pub const MIN_FIXED_IDLE_FPS: u32 = 1;
/// Maximum fixed idle-pacing FPS allowed by PRD 7.2.
pub const MAX_FIXED_IDLE_FPS: u32 = 120;

/// Default ABR floor matching `deskmate-protocol/src/lan_video.rs` (`LanAbrController`).
pub const DEFAULT_ABR_MIN_BITRATE_KBPS: u32 = 6_000;
/// Absolute floor matching `deskmate-protocol/src/lan_video.rs` when a lower manual cap is set.
pub const ABSOLUTE_ABR_MIN_BITRATE_KBPS: u32 = 1_000;
/// Default ABR ceiling (kbps) when no manual cap is set.
pub const DEFAULT_AUTO_MAX_BITRATE_KBPS: u32 = 80_000;
/// Loss threshold (ppm) matching `LanAbrController` (`4%`).
pub const ABR_BAD_LOSS_PPM: u32 = 40_000;
/// Healthy loss threshold (ppm) matching `LanAbrController` (`1%`).
pub const ABR_GOOD_LOSS_PPM: u32 = 10_000;
/// Jitter threshold (us) matching `LanAbrController` (`25 ms`).
pub const ABR_BAD_JITTER_US: u32 = 25_000;
/// Consecutive poor windows before cutting bitrate by 15%.
pub const ABR_BAD_WINDOWS_THRESHOLD: u32 = 2;
/// Consecutive healthy windows before raising bitrate by 10%.
pub const ABR_GOOD_WINDOWS_THRESHOLD: u32 = 4;

/// Battery prompt threshold when unplugged (PRD 7.3).
pub const LOW_BATTERY_PROMPT_THRESHOLD: u8 = 20;
/// Critical battery auto-saver threshold when unplugged AND consented (PRD 7.3).
pub const CRITICAL_BATTERY_SAVER_THRESHOLD: u8 = 10;
/// Minimum consecutive valid samples while plugged & draining before prompting.
pub const PLUGGED_DRAIN_MIN_SAMPLES: u32 = 3;
/// Consecutive stable (`Nominal` or `Fair`) thermal readings required before stepping up.
pub const THERMAL_RECOVERY_STABLE_SAMPLES: u32 = 3;

/// Frame change rate (Hz) at or above which content is treated as continuous video
/// even with zero touch/mouse input (T23, T38).
pub const VIDEO_ACTIVITY_CHANGE_RATE_THRESHOLD_HZ: f32 = 10.0;
/// Default minimum dwell window (ms) before local scene adaptation switches state.
pub const DEFAULT_SCENE_MIN_DWELL_MS: u64 = 1_500;
/// Default cooldown window (ms) after a scene transition to prevent flapping.
pub const DEFAULT_SCENE_COOLDOWN_MS: u64 = 1_000;

/// User-facing performance presets defined in PRD 7.1 (T25).
///
/// NOTE: These are policy presets, NOT wire-level `StreamQualityPreset` enum values.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, Hash)]
pub enum PerformancePreset {
    #[default]
    SmartBalanced,
    TextOffice,
    LowLatency,
    HighQuality,
    PowerSaver,
    Custom,
}

impl PerformancePreset {
    pub const ALL: [PerformancePreset; 6] = [
        Self::SmartBalanced,
        Self::TextOffice,
        Self::LowLatency,
        Self::HighQuality,
        Self::PowerSaver,
        Self::Custom,
    ];

    pub const fn label(self) -> &'static str {
        match self {
            Self::SmartBalanced => "智能均衡",
            Self::TextOffice => "文字办公",
            Self::LowLatency => "低延迟",
            Self::HighQuality => "高画质",
            Self::PowerSaver => "节能",
            Self::Custom => "自定义",
        }
    }

    /// Baseline stream settings mapped from each named preset.
    ///
    /// For `Custom`, returns the neutral `CustomStreamSettings::default()`.
    pub const fn default_settings(self) -> CustomStreamSettings {
        match self {
            Self::SmartBalanced => CustomStreamSettings {
                quality_preset_text_sharp: false,
                prefer_chroma_444: false,
                user_bitrate_cap_mbps: 0,
                idle_pacing_mode: IdlePacingMode::Auto,
                allow_hdr10: false,
            },
            Self::TextOffice => CustomStreamSettings {
                quality_preset_text_sharp: true,
                prefer_chroma_444: true,
                user_bitrate_cap_mbps: 0,
                idle_pacing_mode: IdlePacingMode::Auto,
                allow_hdr10: false,
            },
            Self::LowLatency => CustomStreamSettings {
                quality_preset_text_sharp: false,
                prefer_chroma_444: false,
                user_bitrate_cap_mbps: 0,
                idle_pacing_mode: IdlePacingMode::Off,
                allow_hdr10: false,
            },
            Self::HighQuality => CustomStreamSettings {
                quality_preset_text_sharp: true,
                prefer_chroma_444: true,
                user_bitrate_cap_mbps: 0,
                idle_pacing_mode: IdlePacingMode::MatchTarget,
                allow_hdr10: true,
            },
            Self::PowerSaver => CustomStreamSettings {
                quality_preset_text_sharp: false,
                prefer_chroma_444: false,
                user_bitrate_cap_mbps: 20,
                idle_pacing_mode: IdlePacingMode::Auto,
                allow_hdr10: false,
            },
            Self::Custom => CustomStreamSettings::default_const(),
        }
    }

    /// Default auto max bitrate ceiling (kbps) when `user_bitrate_cap_mbps == 0`.
    pub const fn default_auto_max_bitrate_kbps(self) -> u32 {
        match self {
            Self::SmartBalanced => 45_000,
            Self::TextOffice => 40_000,
            Self::LowLatency => 35_000,
            Self::HighQuality => DEFAULT_AUTO_MAX_BITRATE_KBPS,
            Self::PowerSaver => 20_000,
            Self::Custom => DEFAULT_AUTO_MAX_BITRATE_KBPS,
        }
    }
}

/// Idle repeat-frame pacing mode (PRD 7.2, T23).
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, Hash)]
pub enum IdlePacingMode {
    /// Adaptive repeat-frame schedule: <1s target, 1..5s <=30, 5..30s <=10, >=30s <=2.
    #[default]
    Auto,
    /// Disable repeat-frame pacing.
    Off,
    /// Keep repeat-frame rate aligned with negotiated target Hz.
    MatchTarget,
    /// Legacy fixed repeat-frame cap in `1..=120` Hz.
    Fixed(u32),
}

impl IdlePacingMode {
    /// Clamps `Fixed(fps)` to `1..=120`.
    pub const fn sanitized(self) -> Self {
        match self {
            Self::Fixed(fps) => {
                if fps < MIN_FIXED_IDLE_FPS {
                    Self::Fixed(MIN_FIXED_IDLE_FPS)
                } else if fps > MAX_FIXED_IDLE_FPS {
                    Self::Fixed(MAX_FIXED_IDLE_FPS)
                } else {
                    Self::Fixed(fps)
                }
            }
            other => other,
        }
    }
}

/// Clamps manual bitrate cap to `0` (auto) or `5..=120` Mbps.
pub const fn sanitize_bitrate_cap_mbps(mbps: u16) -> u16 {
    if mbps == 0 {
        0
    } else if mbps < MIN_MANUAL_BITRATE_CAP_MBPS {
        MIN_MANUAL_BITRATE_CAP_MBPS
    } else if mbps > MAX_MANUAL_BITRATE_CAP_MBPS {
        MAX_MANUAL_BITRATE_CAP_MBPS
    } else {
        mbps
    }
}

/// Custom or preset-managed stream parameters (T25).
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub struct CustomStreamSettings {
    pub quality_preset_text_sharp: bool,
    pub prefer_chroma_444: bool,
    /// `0` = auto, `5..=120` = manual cap in Mbps.
    pub user_bitrate_cap_mbps: u16,
    pub idle_pacing_mode: IdlePacingMode,
    pub allow_hdr10: bool,
}

impl CustomStreamSettings {
    pub const fn default_const() -> Self {
        Self {
            quality_preset_text_sharp: false,
            prefer_chroma_444: false,
            user_bitrate_cap_mbps: 0,
            idle_pacing_mode: IdlePacingMode::Auto,
            allow_hdr10: false,
        }
    }

    pub const fn sanitized(self) -> Self {
        Self {
            quality_preset_text_sharp: self.quality_preset_text_sharp,
            prefer_chroma_444: self.prefer_chroma_444,
            user_bitrate_cap_mbps: sanitize_bitrate_cap_mbps(self.user_bitrate_cap_mbps),
            idle_pacing_mode: self.idle_pacing_mode.sanitized(),
            allow_hdr10: self.allow_hdr10,
        }
    }
}

impl Default for CustomStreamSettings {
    fn default() -> Self {
        Self::default_const()
    }
}

/// Single editable preset-managed field (T25).
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum PresetFieldEdit {
    QualityPresetTextSharp(bool),
    PreferChroma444(bool),
    UserBitrateCapMbps(u16),
    IdlePacingMode(IdlePacingMode),
    AllowHdr10(bool),
}

impl PresetFieldEdit {
    pub const fn apply(self, mut settings: CustomStreamSettings) -> CustomStreamSettings {
        match self {
            Self::QualityPresetTextSharp(v) => settings.quality_preset_text_sharp = v,
            Self::PreferChroma444(v) => settings.prefer_chroma_444 = v,
            Self::UserBitrateCapMbps(v) => {
                settings.user_bitrate_cap_mbps = sanitize_bitrate_cap_mbps(v);
            }
            Self::IdlePacingMode(v) => settings.idle_pacing_mode = v.sanitized(),
            Self::AllowHdr10(v) => settings.allow_hdr10 = v,
        }
        settings
    }
}

/// Outcome of selecting a preset or editing a preset-managed field (T25).
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct PresetEditResult {
    pub active_preset: PerformancePreset,
    pub effective_settings: CustomStreamSettings,
    pub last_custom_settings: Option<CustomStreamSettings>,
    pub transitioned_to_custom: bool,
    pub restored_last_custom: bool,
    /// Always `true`: send-FPS throttling never changes the OS display refresh rate.
    pub os_refresh_hz_unchanged: bool,
    pub note: String,
}

/// Tracks the user's long-term preset preference and preserved custom snapshot.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct PresetState {
    active_preset: PerformancePreset,
    active_settings: CustomStreamSettings,
    last_custom_settings: Option<CustomStreamSettings>,
}

impl Default for PresetState {
    fn default() -> Self {
        Self::new(PerformancePreset::SmartBalanced)
    }
}

impl PresetState {
    pub fn new(initial_preset: PerformancePreset) -> Self {
        let settings = initial_preset.default_settings();
        Self {
            active_preset: initial_preset,
            active_settings: settings,
            last_custom_settings: if initial_preset == PerformancePreset::Custom {
                Some(settings)
            } else {
                None
            },
        }
    }

    pub fn from_custom(settings: CustomStreamSettings) -> Self {
        let clean = settings.sanitized();
        Self {
            active_preset: PerformancePreset::Custom,
            active_settings: clean,
            last_custom_settings: Some(clean),
        }
    }

    pub const fn active_preset(&self) -> PerformancePreset {
        self.active_preset
    }

    pub const fn active_settings(&self) -> CustomStreamSettings {
        self.active_settings
    }

    pub const fn last_custom_settings(&self) -> Option<CustomStreamSettings> {
        self.last_custom_settings
    }

    /// Switches to `preset`.
    /// - Leaving `Custom` snapshots current settings into `last_custom_settings`.
    /// - Switching back to `Custom` restores `last_custom_settings` when available.
    pub fn select_preset(&mut self, preset: PerformancePreset) -> PresetEditResult {
        if preset == self.active_preset {
            return PresetEditResult {
                active_preset: self.active_preset,
                effective_settings: self.active_settings,
                last_custom_settings: self.last_custom_settings,
                transitioned_to_custom: false,
                restored_last_custom: false,
                os_refresh_hz_unchanged: true,
                note: format!("保持当前预设「{}」", preset.label()),
            };
        }

        if self.active_preset == PerformancePreset::Custom {
            self.last_custom_settings = Some(self.active_settings);
        }

        let mut restored_last_custom = false;
        if preset == PerformancePreset::Custom {
            if let Some(saved) = self.last_custom_settings {
                self.active_settings = saved;
                restored_last_custom = true;
            }
        } else {
            self.active_settings = preset.default_settings();
        }
        self.active_preset = preset;

        let note = if restored_last_custom {
            "已切回「自定义」并恢复上次自定义参数".to_string()
        } else {
            format!("已切换至「{}」预设", preset.label())
        };

        PresetEditResult {
            active_preset: self.active_preset,
            effective_settings: self.active_settings,
            last_custom_settings: self.last_custom_settings,
            transitioned_to_custom: preset == PerformancePreset::Custom,
            restored_last_custom,
            os_refresh_hz_unchanged: true,
            note,
        }
    }

    /// Edits a preset-managed field.
    ///
    /// If currently on a named preset, transitions cleanly to `Custom` while
    /// **preserving** any previously saved `last_custom_settings` snapshot.
    /// If already on `Custom`, updates both `active_settings` and `last_custom_settings`.
    pub fn edit_field(&mut self, edit: PresetFieldEdit) -> PresetEditResult {
        let was_named = self.active_preset != PerformancePreset::Custom;
        let next = edit.apply(self.active_settings).sanitized();
        self.active_settings = next;
        if was_named {
            self.active_preset = PerformancePreset::Custom;
        } else {
            self.last_custom_settings = Some(next);
        }

        let note = if was_named {
            if self.last_custom_settings.is_some() {
                "已修改预设项并转入「自定义」，原有自定义快照已保留".to_string()
            } else {
                "已修改预设项并转入「自定义」".to_string()
            }
        } else {
            "已更新「自定义」参数".to_string()
        };

        PresetEditResult {
            active_preset: self.active_preset,
            effective_settings: self.active_settings,
            last_custom_settings: self.last_custom_settings,
            transitioned_to_custom: was_named,
            restored_last_custom: false,
            os_refresh_hz_unchanged: true,
            note,
        }
    }

    /// Explicitly restores the saved `last_custom_settings` snapshot when present.
    pub fn restore_last_custom(&mut self) -> Option<PresetEditResult> {
        let saved = self.last_custom_settings?;
        self.active_preset = PerformancePreset::Custom;
        self.active_settings = saved;
        Some(PresetEditResult {
            active_preset: self.active_preset,
            effective_settings: self.active_settings,
            last_custom_settings: self.last_custom_settings,
            transitioned_to_custom: false,
            restored_last_custom: true,
            os_refresh_hz_unchanged: true,
            note: "已恢复上次保存的自定义参数".to_string(),
        })
    }
}

/// Activity signals used for instant idle wake (T23).
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct ActivitySignals {
    pub new_frame_content: bool,
    pub host_cursor_moved: bool,
    pub scroll_event: bool,
    pub pen_or_touch_input: bool,
    pub keyframe_recovery: bool,
    /// Instantaneous frame content change rate (Hz). Continuous video keeps pacing awake.
    pub frame_change_rate_hz: f32,
}

impl ActivitySignals {
    pub fn has_wake_event(&self) -> bool {
        self.new_frame_content
            || self.host_cursor_moved
            || self.scroll_event
            || self.pen_or_touch_input
            || self.keyframe_recovery
            || self.is_continuous_video()
    }

    pub fn is_continuous_video(&self) -> bool {
        self.frame_change_rate_hz.is_finite()
            && self.frame_change_rate_hz >= VIDEO_ACTIVITY_CHANGE_RATE_THRESHOLD_HZ
    }
}

/// Exact PRD 7.2 `Auto` repeat-frame cap schedule.
///
/// Never raises the cap above `negotiated_target_hz`.
pub const fn auto_idle_repeat_cap_hz(negotiated_target_hz: u32, idle_elapsed_ms: u64) -> u32 {
    if negotiated_target_hz == 0 {
        return 0;
    }
    let tier_cap = if idle_elapsed_ms < 1_000 {
        negotiated_target_hz
    } else if idle_elapsed_ms < 5_000 {
        30
    } else if idle_elapsed_ms < 30_000 {
        10
    } else {
        2
    };
    if negotiated_target_hz < tier_cap {
        negotiated_target_hz
    } else {
        tier_cap
    }
}

/// Output of the idle frame pacing step (T23).
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct IdlePacingDecision {
    pub video_budget_active: bool,
    pub idle_elapsed_ms: u64,
    /// Repeat-frame cap in Hz (`0` when video pacing is disabled or mode is `Off`).
    pub repeat_frame_cap_hz: u32,
    pub is_idle_paced: bool,
    pub wake_immediately: bool,
    /// Always `true`: repeat-frame pacing never changes the OS display refresh rate.
    pub os_refresh_hz_unchanged: bool,
}

/// Maintains per-device idle timer state for T23.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct IdlePacerState {
    idle_elapsed_ms: u64,
    last_tick_ms: Option<u64>,
    was_idle_paced: bool,
}

impl IdlePacerState {
    pub const fn idle_elapsed_ms(&self) -> u64 {
        self.idle_elapsed_ms
    }

    pub fn reset(&mut self) {
        self.idle_elapsed_ms = 0;
        self.last_tick_ms = None;
        self.was_idle_paced = false;
    }

    pub fn step(
        &mut self,
        work_mode: WorkMode,
        mode: IdlePacingMode,
        negotiated_target_hz: u32,
        now_ms: u64,
        activity: ActivitySignals,
    ) -> IdlePacingDecision {
        if !work_mode.is_video_mode() {
            self.reset();
            return IdlePacingDecision {
                video_budget_active: false,
                idle_elapsed_ms: 0,
                repeat_frame_cap_hz: 0,
                is_idle_paced: false,
                wake_immediately: false,
                os_refresh_hz_unchanged: true,
            };
        }

        let dt_ms = match self.last_tick_ms {
            Some(prev) => now_ms.saturating_sub(prev),
            None => 0,
        };
        self.last_tick_ms = Some(now_ms);

        let woke = activity.has_wake_event();
        if woke {
            self.idle_elapsed_ms = 0;
        } else {
            self.idle_elapsed_ms = self.idle_elapsed_ms.saturating_add(dt_ms);
        }

        let (repeat_frame_cap_hz, is_idle_paced) = match mode.sanitized() {
            IdlePacingMode::Auto => {
                if activity.is_continuous_video() {
                    (negotiated_target_hz, false)
                } else {
                    let cap = auto_idle_repeat_cap_hz(negotiated_target_hz, self.idle_elapsed_ms);
                    let paced = self.idle_elapsed_ms >= 1_000 && cap < negotiated_target_hz;
                    (cap, paced)
                }
            }
            IdlePacingMode::Off => (0, false),
            IdlePacingMode::MatchTarget => (negotiated_target_hz, false),
            IdlePacingMode::Fixed(fps) => {
                let cap = negotiated_target_hz.min(fps);
                let paced = !activity.is_continuous_video()
                    && self.idle_elapsed_ms >= 1_000
                    && cap < negotiated_target_hz;
                (cap, paced)
            }
        };

        let wake_immediately = woke && (self.was_idle_paced || self.idle_elapsed_ms == 0);
        self.was_idle_paced = is_idle_paced;

        IdlePacingDecision {
            video_budget_active: true,
            idle_elapsed_ms: self.idle_elapsed_ms,
            repeat_frame_cap_hz,
            is_idle_paced,
            wake_immediately,
            os_refresh_hz_unchanged: true,
        }
    }
}

/// Transport feedback window mirroring `deskmate-protocol/src/lan_video.rs` (`LanAbrController`).
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct NetworkFeedback {
    pub loss_ppm: u32,
    pub fec_recovered_frames: u32,
    pub unrecoverable_frames: u32,
    pub jitter_us: u32,
    pub rx_bitrate_kbps: u32,
    pub queue_growing: bool,
}

impl NetworkFeedback {
    pub const fn is_empty(&self) -> bool {
        self.rx_bitrate_kbps == 0
            && self.loss_ppm == 0
            && self.fec_recovered_frames == 0
            && self.unrecoverable_frames == 0
            && !self.queue_growing
    }

    pub const fn is_poor(&self) -> bool {
        self.unrecoverable_frames > 0
            || self.loss_ppm > ABR_BAD_LOSS_PPM
            || self.jitter_us > ABR_BAD_JITTER_US
            || self.queue_growing
    }

    pub const fn is_healthy(&self) -> bool {
        self.unrecoverable_frames == 0
            && self.loss_ppm < ABR_GOOD_LOSS_PPM
            && self.jitter_us <= ABR_BAD_JITTER_US
            && !self.queue_growing
    }
}

/// Weak-network continuity invariants guaranteed on every decision (PRD 7.2, T24).
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub struct ContinuityInvariants {
    pub preserve_input: bool,
    pub preserve_audio: bool,
    pub preserve_virtual_display_layout: bool,
    pub forbid_silent_mirror: bool,
    pub forbid_drop_inflight_or_reference_frames: bool,
}

impl ContinuityInvariants {
    pub const fn guaranteed() -> Self {
        Self {
            preserve_input: true,
            preserve_audio: true,
            preserve_virtual_display_layout: true,
            forbid_silent_mirror: true,
            forbid_drop_inflight_or_reference_frames: true,
        }
    }
}

/// ABR controller mirroring `LanAbrController` baseline (T24).
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct NetworkAbrState {
    default_min_bitrate_kbps: u32,
    max_bitrate_kbps: u32,
    target_bitrate_kbps: u32,
    consecutive_bad: u32,
    consecutive_good: u32,
}

impl NetworkAbrState {
    pub fn new(initial_kbps: u32, max_kbps: u32, min_kbps: u32) -> Self {
        let default_min = min_kbps.max(ABSOLUTE_ABR_MIN_BITRATE_KBPS);
        let max = max_kbps.max(ABSOLUTE_ABR_MIN_BITRATE_KBPS);
        let effective_min = default_min.min(max);
        Self {
            default_min_bitrate_kbps: default_min,
            max_bitrate_kbps: max,
            target_bitrate_kbps: initial_kbps.clamp(effective_min, max),
            consecutive_bad: 0,
            consecutive_good: 0,
        }
    }

    pub const fn min_bitrate_kbps(&self) -> u32 {
        if self.default_min_bitrate_kbps < self.max_bitrate_kbps {
            self.default_min_bitrate_kbps
        } else if self.max_bitrate_kbps > ABSOLUTE_ABR_MIN_BITRATE_KBPS {
            self.max_bitrate_kbps
        } else {
            ABSOLUTE_ABR_MIN_BITRATE_KBPS
        }
    }

    pub const fn max_bitrate_kbps(&self) -> u32 {
        self.max_bitrate_kbps
    }

    pub const fn target_bitrate_kbps(&self) -> u32 {
        self.target_bitrate_kbps
    }

    pub fn set_max_bitrate_kbps(&mut self, max_kbps: u32) {
        self.max_bitrate_kbps = max_kbps.max(ABSOLUTE_ABR_MIN_BITRATE_KBPS);
        let floor = self.min_bitrate_kbps();
        self.target_bitrate_kbps = self.target_bitrate_kbps.clamp(floor, self.max_bitrate_kbps);
    }

    /// Processes a feedback window and returns `(target_bitrate_kbps, changed_dir)`.
    /// `changed_dir`: `-1` when cut by 15%, `+1` when raised by 10%, `0` otherwise.
    pub fn update(&mut self, feedback: NetworkFeedback) -> (u32, i8) {
        if feedback.is_empty() {
            return (self.target_bitrate_kbps, 0);
        }

        if feedback.is_poor() {
            self.consecutive_bad = self.consecutive_bad.saturating_add(1);
            self.consecutive_good = 0;
            if self.consecutive_bad >= ABR_BAD_WINDOWS_THRESHOLD {
                let reduced = ((self.target_bitrate_kbps as u64) * 17) / 20;
                let floor = self.min_bitrate_kbps();
                let next = (reduced as u32).max(floor);
                let changed = if next < self.target_bitrate_kbps {
                    -1
                } else {
                    0
                };
                self.target_bitrate_kbps = next;
                self.consecutive_bad = 0;
                return (self.target_bitrate_kbps, changed);
            }
            return (self.target_bitrate_kbps, 0);
        }

        self.consecutive_bad = 0;
        if feedback.is_healthy() {
            self.consecutive_good = self.consecutive_good.saturating_add(1);
            if self.consecutive_good >= ABR_GOOD_WINDOWS_THRESHOLD {
                let step = (self.target_bitrate_kbps / 10).max(1);
                let increased = (self.target_bitrate_kbps as u64) + (step as u64);
                let next = increased.min(self.max_bitrate_kbps as u64) as u32;
                let changed = if next > self.target_bitrate_kbps {
                    1
                } else {
                    0
                };
                self.target_bitrate_kbps = next;
                self.consecutive_good = 0;
                return (self.target_bitrate_kbps, changed);
            }
        } else {
            self.consecutive_good = 0;
        }
        (self.target_bitrate_kbps, 0)
    }
}

/// Real battery sample from OS power APIs (PRD 7.3, T26).
///
/// `None` means unknown — never fabricate values!
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct BatteryReading {
    pub percent: Option<u8>,
    pub is_charging: Option<bool>,
    /// Number of consecutive valid samples where device is plugged in yet draining.
    pub draining_while_plugged_samples: u32,
}

/// OS thermal pressure levels (PRD 7.3, T26).
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, PartialOrd, Ord, Hash)]
pub enum ThermalPressure {
    #[default]
    Unknown,
    Nominal,
    Fair,
    Serious,
    Critical,
}

impl ThermalPressure {
    pub const fn label(self) -> &'static str {
        match self {
            Self::Unknown => "未知",
            Self::Nominal => "正常",
            Self::Fair => "轻度温热",
            Self::Serious => "明显热压力",
            Self::Critical => "严重热压力",
        }
    }

    pub const fn is_stable_for_recovery(self) -> bool {
        matches!(self, Self::Nominal | Self::Fair)
    }
}

/// One-shot battery prompts emitted without spamming repeated samples (T26).
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, Hash)]
pub enum BatteryPrompt {
    #[default]
    None,
    SuggestPowerSaver,
    CheckPowerSupply,
}

/// Thermal clamp level currently enforced (T26).
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, PartialOrd, Ord, Hash)]
pub enum ThermalClamp {
    #[default]
    None,
    /// `Serious`: cuts repeat frames and non-essential load.
    CutRepeatFramesAndNonEssential,
    /// `Critical`: OS-priority load clamp regardless of app preset.
    OsPriorityLoadClamp,
}

/// Outcome of the battery & thermal pressure manager (T26).
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct PowerThermalDecision {
    pub prompt: BatteryPrompt,
    pub temporary_battery_saver: bool,
    pub thermal_clamp: ThermalClamp,
    pub requires_stable_recovery: bool,
}

/// Tracks hysteresis and one-shot prompt suppression for battery and thermal pressure (T26).
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct PowerThermalState {
    low_battery_prompted: bool,
    low_battery_dismissed_for_session: bool,
    plugged_drain_prompted: bool,
    temporary_battery_saver: bool,
    thermal_clamp: ThermalClamp,
    stable_thermal_samples: u32,
}

impl PowerThermalState {
    pub fn dismiss_prompt_for_session(&mut self) {
        self.low_battery_dismissed_for_session = true;
    }

    pub const fn thermal_clamp(&self) -> ThermalClamp {
        self.thermal_clamp
    }

    pub const fn temporary_battery_saver(&self) -> bool {
        self.temporary_battery_saver
    }

    pub fn evaluate(
        &mut self,
        battery: BatteryReading,
        thermal: ThermalPressure,
        user_consented_auto_power_saver: bool,
    ) -> PowerThermalDecision {
        let mut prompt = BatteryPrompt::None;

        // Battery logic: never fabricate values when percent or is_charging is None.
        match (battery.percent, battery.is_charging) {
            (Some(pct), Some(false)) => {
                self.plugged_drain_prompted = false;
                if pct < LOW_BATTERY_PROMPT_THRESHOLD {
                    if !self.low_battery_prompted && !self.low_battery_dismissed_for_session {
                        prompt = BatteryPrompt::SuggestPowerSaver;
                        self.low_battery_prompted = true;
                    }
                } else {
                    self.low_battery_prompted = false;
                }

                if pct < CRITICAL_BATTERY_SAVER_THRESHOLD && user_consented_auto_power_saver {
                    self.temporary_battery_saver = true;
                } else if pct >= CRITICAL_BATTERY_SAVER_THRESHOLD
                    || !user_consented_auto_power_saver
                {
                    self.temporary_battery_saver = false;
                }
            }
            (_, Some(true)) => {
                self.low_battery_prompted = false;
                self.temporary_battery_saver = false;
                if battery.draining_while_plugged_samples >= PLUGGED_DRAIN_MIN_SAMPLES {
                    if !self.plugged_drain_prompted {
                        prompt = BatteryPrompt::CheckPowerSupply;
                        self.plugged_drain_prompted = true;
                    }
                } else {
                    self.plugged_drain_prompted = false;
                }
            }
            _ => {
                // Unknown battery/charging state: never invent values or trigger prompts.
                self.temporary_battery_saver = false;
            }
        }

        // Thermal pressure with anti-flap recovery hysteresis.
        match thermal {
            ThermalPressure::Critical => {
                self.thermal_clamp = ThermalClamp::OsPriorityLoadClamp;
                self.stable_thermal_samples = 0;
            }
            ThermalPressure::Serious => {
                self.stable_thermal_samples = 0;
                if self.thermal_clamp < ThermalClamp::CutRepeatFramesAndNonEssential {
                    self.thermal_clamp = ThermalClamp::CutRepeatFramesAndNonEssential;
                }
                // If stepping down from Critical -> Serious, remain clamped until stable.
            }
            ThermalPressure::Nominal | ThermalPressure::Fair => {
                if self.thermal_clamp != ThermalClamp::None {
                    self.stable_thermal_samples = self.stable_thermal_samples.saturating_add(1);
                    if self.stable_thermal_samples >= THERMAL_RECOVERY_STABLE_SAMPLES {
                        self.thermal_clamp = ThermalClamp::None;
                        self.stable_thermal_samples = 0;
                    }
                }
            }
            ThermalPressure::Unknown => {
                self.stable_thermal_samples = 0;
            }
        }

        PowerThermalDecision {
            prompt,
            temporary_battery_saver: self.temporary_battery_saver,
            thermal_clamp: self.thermal_clamp,
            requires_stable_recovery: self.thermal_clamp != ThermalClamp::None,
        }
    }
}

/// Locally inferred scene category using ONLY timing/rate/input counts (PRD 7.2, T38).
///
/// Never inspects screen content, text, or keystrokes.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, Hash)]
pub enum LocalScene {
    #[default]
    Unknown,
    StaticOffice,
    FastScrollOrDrag,
    ContinuousVideo,
    StylusOrTouchInteractive,
}

impl LocalScene {
    pub const fn label(self) -> &'static str {
        match self {
            Self::Unknown => "未知场景",
            Self::StaticOffice => "静态文档/办公",
            Self::FastScrollOrDrag => "快速滚动或拖动",
            Self::ContinuousVideo => "连续视频播放",
            Self::StylusOrTouchInteractive => "手写笔或触控交互",
        }
    }
}

/// Privacy-preserving local behavioral signals for scene detection (T38).
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct SceneSignals {
    pub frame_change_rate_hz: f32,
    pub scroll_or_drag_events_per_sec: f32,
    pub stylus_or_touch_events_per_sec: f32,
    pub idle_elapsed_ms: u64,
    pub now_ms: u64,
}

/// Hysteresis-guarded local scene classifier (T38).
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct SceneAdapterState {
    current_scene: LocalScene,
    candidate_scene: LocalScene,
    candidate_since_ms: Option<u64>,
    last_transition_ms: Option<u64>,
    min_dwell_ms: u64,
    cooldown_ms: u64,
}

impl Default for SceneAdapterState {
    fn default() -> Self {
        Self::new(DEFAULT_SCENE_MIN_DWELL_MS, DEFAULT_SCENE_COOLDOWN_MS)
    }
}

impl SceneAdapterState {
    pub const fn new(min_dwell_ms: u64, cooldown_ms: u64) -> Self {
        Self {
            current_scene: LocalScene::Unknown,
            candidate_scene: LocalScene::Unknown,
            candidate_since_ms: None,
            last_transition_ms: None,
            min_dwell_ms,
            cooldown_ms,
        }
    }

    pub const fn current_scene(&self) -> LocalScene {
        self.current_scene
    }

    fn classify_raw(work_mode: WorkMode, signals: SceneSignals) -> LocalScene {
        if !work_mode.is_video_mode() {
            return LocalScene::Unknown;
        }
        let stylus = signals.stylus_or_touch_events_per_sec;
        if stylus.is_finite() && stylus >= 2.0 {
            return LocalScene::StylusOrTouchInteractive;
        }
        let scroll = signals.scroll_or_drag_events_per_sec;
        if scroll.is_finite() && scroll >= 3.0 {
            return LocalScene::FastScrollOrDrag;
        }
        let fps = signals.frame_change_rate_hz;
        if fps.is_finite() && fps >= VIDEO_ACTIVITY_CHANGE_RATE_THRESHOLD_HZ {
            return LocalScene::ContinuousVideo;
        }
        if signals.idle_elapsed_ms >= 1_000 || (fps.is_finite() && fps <= 2.0) {
            return LocalScene::StaticOffice;
        }
        LocalScene::Unknown
    }

    pub fn update(&mut self, work_mode: WorkMode, signals: SceneSignals) -> LocalScene {
        if !work_mode.is_video_mode() {
            self.current_scene = LocalScene::Unknown;
            self.candidate_scene = LocalScene::Unknown;
            self.candidate_since_ms = None;
            return LocalScene::Unknown;
        }

        let raw = Self::classify_raw(work_mode, signals);
        if raw == self.current_scene {
            self.candidate_scene = raw;
            self.candidate_since_ms = None;
            return self.current_scene;
        }

        if let Some(last) = self.last_transition_ms {
            if signals.now_ms.saturating_sub(last) < self.cooldown_ms {
                return self.current_scene;
            }
        }

        if self.candidate_scene != raw {
            self.candidate_scene = raw;
            self.candidate_since_ms = Some(signals.now_ms);
            return self.current_scene;
        }

        let since = self.candidate_since_ms.unwrap_or(signals.now_ms);
        if signals.now_ms.saturating_sub(since) >= self.min_dwell_ms {
            self.current_scene = raw;
            self.candidate_since_ms = None;
            self.last_transition_ms = Some(signals.now_ms);
        }
        self.current_scene
    }
}

/// Complete input bundle evaluated atomically once per device tick.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct BudgetEvaluationInput {
    pub work_mode: WorkMode,
    pub negotiated_target_hz: u32,
    pub now_ms: u64,
    pub activity: ActivitySignals,
    pub network_feedback: Option<NetworkFeedback>,
    pub battery: BatteryReading,
    pub thermal: ThermalPressure,
    pub user_consented_auto_power_saver: bool,
    pub scroll_or_drag_events_per_sec: f32,
    pub stylus_or_touch_events_per_sec: f32,
    pub hardware_supports_hdr10: bool,
}

impl Default for BudgetEvaluationInput {
    fn default() -> Self {
        Self {
            work_mode: WorkMode::ExtendedDisplay,
            negotiated_target_hz: 60,
            now_ms: 0,
            activity: ActivitySignals::default(),
            network_feedback: None,
            battery: BatteryReading::default(),
            thermal: ThermalPressure::Unknown,
            user_consented_auto_power_saver: false,
            scroll_or_drag_events_per_sec: 0.0,
            stylus_or_touch_events_per_sec: 0.0,
            hardware_supports_hdr10: false,
        }
    }
}

/// Single authoritative per-device budget decision combining T23–T26 and T38.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct BudgetDecision {
    pub effective_preset: PerformancePreset,
    pub long_term_preset: PerformancePreset,
    pub temporary_override_active: bool,
    pub effective_settings: CustomStreamSettings,
    pub video_budget_active: bool,
    pub target_bitrate_kbps: u32,
    pub effective_bitrate_cap_kbps: u32,
    pub repeat_frame_cap_hz: u32,
    pub max_send_fps_hz: u32,
    pub is_idle_paced: bool,
    pub wake_immediately: bool,
    /// Always `true`: send-FPS throttling never changes the OS display refresh rate.
    pub os_refresh_hz_unchanged: bool,
    pub detected_scene: LocalScene,
    pub scene_override_applied: bool,
    pub battery_prompt: BatteryPrompt,
    pub thermal_clamp: ThermalClamp,
    pub continuity: ContinuityInvariants,
    pub adjustment_reasons: Vec<String>,
    pub recovery_conditions: Vec<String>,
}

/// Single authoritative per-device controller preventing double-downgrading (PRD 7.2).
#[derive(Clone, Debug)]
pub struct DeviceBudgetController {
    presets: PresetState,
    idle_pacer: IdlePacerState,
    abr: NetworkAbrState,
    power_thermal: PowerThermalState,
    scene_adapter: SceneAdapterState,
}

impl Default for DeviceBudgetController {
    fn default() -> Self {
        Self::new(PerformancePreset::SmartBalanced)
    }
}

impl DeviceBudgetController {
    pub fn new(initial_preset: PerformancePreset) -> Self {
        let presets = PresetState::new(initial_preset);
        let max_kbps = presets.active_preset().default_auto_max_bitrate_kbps();
        Self {
            presets,
            idle_pacer: IdlePacerState::default(),
            abr: NetworkAbrState::new(max_kbps, max_kbps, DEFAULT_ABR_MIN_BITRATE_KBPS),
            power_thermal: PowerThermalState::default(),
            scene_adapter: SceneAdapterState::default(),
        }
    }

    pub fn preset_state(&self) -> &PresetState {
        &self.presets
    }

    pub fn select_preset(&mut self, preset: PerformancePreset) -> PresetEditResult {
        let res = self.presets.select_preset(preset);
        let cap = self.compute_cap_kbps(res.active_preset, res.effective_settings);
        self.abr.set_max_bitrate_kbps(cap);
        res
    }

    pub fn edit_field(&mut self, edit: PresetFieldEdit) -> PresetEditResult {
        let res = self.presets.edit_field(edit);
        let cap = self.compute_cap_kbps(res.active_preset, res.effective_settings);
        self.abr.set_max_bitrate_kbps(cap);
        res
    }

    pub fn restore_last_custom(&mut self) -> Option<PresetEditResult> {
        let res = self.presets.restore_last_custom()?;
        let cap = self.compute_cap_kbps(res.active_preset, res.effective_settings);
        self.abr.set_max_bitrate_kbps(cap);
        Some(res)
    }

    pub fn dismiss_battery_prompt_for_session(&mut self) {
        self.power_thermal.dismiss_prompt_for_session();
    }

    pub fn with_scene_timing(mut self, min_dwell_ms: u64, cooldown_ms: u64) -> Self {
        self.scene_adapter = SceneAdapterState::new(min_dwell_ms, cooldown_ms);
        self
    }

    fn compute_cap_kbps(&self, preset: PerformancePreset, settings: CustomStreamSettings) -> u32 {
        if settings.user_bitrate_cap_mbps > 0 {
            (settings.user_bitrate_cap_mbps as u32) * 1_000
        } else {
            preset.default_auto_max_bitrate_kbps()
        }
    }

    /// Evaluates T25 + T23 + T24 + T26 + T38 once per device so controllers never
    /// double-downgrade the same event.
    pub fn evaluate(&mut self, input: &BudgetEvaluationInput) -> BudgetDecision {
        let mut adjustment_reasons = Vec::new();
        let mut recovery_conditions = Vec::new();

        let long_term_preset = self.presets.active_preset();
        let long_term_settings = self.presets.active_settings();

        // 1. Battery & thermal pressure (T26).
        let pt = self.power_thermal.evaluate(
            input.battery,
            input.thermal,
            input.user_consented_auto_power_saver,
        );

        let mut temporary_override_active = false;
        let mut effective_preset = long_term_preset;
        let mut effective_settings = long_term_settings;

        if pt.temporary_battery_saver {
            temporary_override_active = true;
            effective_preset = PerformancePreset::PowerSaver;
            effective_settings.idle_pacing_mode = IdlePacingMode::Auto;
            effective_settings.allow_hdr10 = false;
            adjustment_reasons.push("电量低于 10% 且已授权自动节能，临时启用节能策略".to_string());
            recovery_conditions.push("充电或电量恢复至 10% 以上后恢复最新用户偏好".to_string());
        } else if pt.prompt == BatteryPrompt::SuggestPowerSaver {
            adjustment_reasons.push("电量低于 20% 且未充电，建议开启节能".to_string());
        } else if pt.prompt == BatteryPrompt::CheckPowerSupply {
            adjustment_reasons.push("已接通电源但电量持续下降，建议检查供电".to_string());
        }

        match pt.thermal_clamp {
            ThermalClamp::OsPriorityLoadClamp => {
                temporary_override_active = true;
                effective_settings.idle_pacing_mode = IdlePacingMode::Auto;
                effective_settings.allow_hdr10 = false;
                adjustment_reasons.push("系统严重热压力，按系统限制强制控载".to_string());
                recovery_conditions.push(format!(
                    "热压力需连续 {} 个正常/轻度样本后才逐步恢复",
                    THERMAL_RECOVERY_STABLE_SAMPLES
                ));
            }
            ThermalClamp::CutRepeatFramesAndNonEssential => {
                effective_settings.idle_pacing_mode = IdlePacingMode::Auto;
                adjustment_reasons.push("系统明显热压力，优先减少重复编码和非必要负载".to_string());
                recovery_conditions.push(format!(
                    "热压力需连续 {} 个正常/轻度样本后恢复",
                    THERMAL_RECOVERY_STABLE_SAMPLES
                ));
            }
            ThermalClamp::None => {}
        }

        // Never force HDR10 when hardware does not support it (PRD 7.1).
        if effective_settings.allow_hdr10 && !input.hardware_supports_hdr10 {
            effective_settings.allow_hdr10 = false;
            adjustment_reasons.push("当前设备不支持 HDR10，已保持 SDR".to_string());
        }

        // 2. Non-video modes disable video pacing & ABR completely.
        if !input.work_mode.is_video_mode() {
            let idle = self.idle_pacer.step(
                input.work_mode,
                effective_settings.idle_pacing_mode,
                input.negotiated_target_hz,
                input.now_ms,
                input.activity,
            );
            let scene = self.scene_adapter.update(
                input.work_mode,
                SceneSignals {
                    frame_change_rate_hz: input.activity.frame_change_rate_hz,
                    scroll_or_drag_events_per_sec: input.scroll_or_drag_events_per_sec,
                    stylus_or_touch_events_per_sec: input.stylus_or_touch_events_per_sec,
                    idle_elapsed_ms: 0,
                    now_ms: input.now_ms,
                },
            );
            return BudgetDecision {
                effective_preset,
                long_term_preset,
                temporary_override_active,
                effective_settings,
                video_budget_active: false,
                target_bitrate_kbps: 0,
                effective_bitrate_cap_kbps: 0,
                repeat_frame_cap_hz: idle.repeat_frame_cap_hz,
                max_send_fps_hz: 0,
                is_idle_paced: false,
                wake_immediately: false,
                os_refresh_hz_unchanged: true,
                detected_scene: scene,
                scene_override_applied: false,
                battery_prompt: pt.prompt,
                thermal_clamp: pt.thermal_clamp,
                continuity: ContinuityInvariants::guaranteed(),
                adjustment_reasons,
                recovery_conditions,
            };
        }

        // 3. Idle frame pacing (T23).
        let idle = self.idle_pacer.step(
            input.work_mode,
            effective_settings.idle_pacing_mode,
            input.negotiated_target_hz,
            input.now_ms,
            input.activity,
        );
        if idle.is_idle_paced {
            adjustment_reasons.push(format!(
                "画面静止 {} ms，重复帧上限已节流至 {} Hz（系统刷新率未改变）",
                idle.idle_elapsed_ms, idle.repeat_frame_cap_hz
            ));
            recovery_conditions
                .push("新画面、光标、滚动、笔/触控或关键帧请求时立即唤醒".to_string());
        } else if idle.wake_immediately {
            adjustment_reasons.push("检测到交互或画面活动，已立即唤醒至活跃节奏".to_string());
        }

        // 4. Local scene adaptation (T38) — never overrides user-locked Custom settings.
        let detected_scene = self.scene_adapter.update(
            input.work_mode,
            SceneSignals {
                frame_change_rate_hz: input.activity.frame_change_rate_hz,
                scroll_or_drag_events_per_sec: input.scroll_or_drag_events_per_sec,
                stylus_or_touch_events_per_sec: input.stylus_or_touch_events_per_sec,
                idle_elapsed_ms: idle.idle_elapsed_ms,
                now_ms: input.now_ms,
            },
        );
        let mut scene_override_applied = false;
        if long_term_preset != PerformancePreset::Custom
            && pt.thermal_clamp != ThermalClamp::OsPriorityLoadClamp
        {
            match detected_scene {
                LocalScene::StaticOffice => {
                    effective_settings.quality_preset_text_sharp = true;
                    scene_override_applied = true;
                    adjustment_reasons
                        .push("本地场景识别为静态文档，优先文字清晰与低重复帧".to_string());
                }
                LocalScene::ContinuousVideo | LocalScene::StylusOrTouchInteractive => {
                    scene_override_applied = true;
                    adjustment_reasons.push(format!(
                        "本地场景识别为「{}」，保持活跃帧节奏",
                        detected_scene.label()
                    ));
                }
                LocalScene::FastScrollOrDrag => {
                    scene_override_applied = true;
                    adjustment_reasons
                        .push("本地场景识别为快速滚动/拖动，恢复活跃节奏".to_string());
                }
                LocalScene::Unknown => {}
            }
        }

        // 5. Compute ONE authoritative bitrate cap (never double-downgrade).
        let base_cap_kbps = if long_term_settings.user_bitrate_cap_mbps > 0 {
            (long_term_settings.user_bitrate_cap_mbps as u32) * 1_000
        } else {
            effective_preset.default_auto_max_bitrate_kbps()
        };
        let thermal_cap_kbps = match pt.thermal_clamp {
            ThermalClamp::OsPriorityLoadClamp => base_cap_kbps.min(12_000),
            ThermalClamp::CutRepeatFramesAndNonEssential => base_cap_kbps.min(25_000),
            ThermalClamp::None => base_cap_kbps,
        };
        let effective_bitrate_cap_kbps = if long_term_settings.user_bitrate_cap_mbps > 0 {
            thermal_cap_kbps.min((long_term_settings.user_bitrate_cap_mbps as u32) * 1_000)
        } else {
            thermal_cap_kbps
        };
        self.abr.set_max_bitrate_kbps(effective_bitrate_cap_kbps);

        // 6. Weak-network ABR update (T24) — respects effective_bitrate_cap_kbps.
        let mut target_bitrate_kbps = self.abr.target_bitrate_kbps();
        if let Some(fb) = input.network_feedback {
            let (next_kbps, dir) = self.abr.update(fb);
            target_bitrate_kbps = next_kbps;
            if dir < 0 {
                adjustment_reasons.push(format!(
                    "连续 {} 个弱网窗口，码率目标下调约 15% 至 {} kbps（保持输入/音频/布局）",
                    ABR_BAD_WINDOWS_THRESHOLD, target_bitrate_kbps
                ));
                recovery_conditions.push(format!(
                    "连续 {} 个健康窗口后逐步上调约 10%",
                    ABR_GOOD_WINDOWS_THRESHOLD
                ));
            } else if dir > 0 {
                adjustment_reasons.push(format!(
                    "连续 {} 个健康窗口，码率目标上调约 10% 至 {} kbps",
                    ABR_GOOD_WINDOWS_THRESHOLD, target_bitrate_kbps
                ));
            }
        }

        // Single final send-FPS cap combining negotiated target and thermal clamp.
        let max_send_fps_hz = match pt.thermal_clamp {
            ThermalClamp::OsPriorityLoadClamp => input.negotiated_target_hz.min(30),
            ThermalClamp::CutRepeatFramesAndNonEssential => input.negotiated_target_hz,
            ThermalClamp::None => input.negotiated_target_hz,
        };

        BudgetDecision {
            effective_preset,
            long_term_preset,
            temporary_override_active,
            effective_settings,
            video_budget_active: true,
            target_bitrate_kbps,
            effective_bitrate_cap_kbps,
            repeat_frame_cap_hz: idle.repeat_frame_cap_hz,
            max_send_fps_hz,
            is_idle_paced: idle.is_idle_paced,
            wake_immediately: idle.wake_immediately,
            os_refresh_hz_unchanged: true,
            detected_scene,
            scene_override_applied,
            battery_prompt: pt.prompt,
            thermal_clamp: pt.thermal_clamp,
            continuity: ContinuityInvariants::guaranteed(),
            adjustment_reasons,
            recovery_conditions,
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn good_feedback() -> NetworkFeedback {
        NetworkFeedback {
            loss_ppm: 1_000,
            fec_recovered_frames: 0,
            unrecoverable_frames: 0,
            jitter_us: 4_000,
            rx_bitrate_kbps: 20_000,
            queue_growing: false,
        }
    }

    fn poor_feedback() -> NetworkFeedback {
        NetworkFeedback {
            loss_ppm: 55_000,
            fec_recovered_frames: 2,
            unrecoverable_frames: 1,
            jitter_us: 32_000,
            rx_bitrate_kbps: 15_000,
            queue_growing: true,
        }
    }

    #[test]
    fn p01_auto_idle_repeat_cap_schedule_and_no_upscale() {
        assert_eq!(auto_idle_repeat_cap_hz(60, 0), 60);
        assert_eq!(auto_idle_repeat_cap_hz(60, 999), 60);
        assert_eq!(auto_idle_repeat_cap_hz(60, 1_000), 30);
        assert_eq!(auto_idle_repeat_cap_hz(60, 4_999), 30);
        assert_eq!(auto_idle_repeat_cap_hz(60, 5_000), 10);
        assert_eq!(auto_idle_repeat_cap_hz(60, 29_999), 10);
        assert_eq!(auto_idle_repeat_cap_hz(60, 30_000), 2);
        assert_eq!(auto_idle_repeat_cap_hz(120, 60_000), 2);
        // Never raises cap above negotiated target.
        assert_eq!(auto_idle_repeat_cap_hz(24, 1_500), 24);
        assert_eq!(auto_idle_repeat_cap_hz(5, 10_000), 5);
        assert_eq!(auto_idle_repeat_cap_hz(1, 60_000), 1);
    }

    #[test]
    fn p01_instant_wake_on_activity_and_continuous_video_stays_awake() {
        let mut pacer = IdlePacerState::default();
        let _ = pacer.step(
            WorkMode::ExtendedDisplay,
            IdlePacingMode::Auto,
            60,
            0,
            ActivitySignals::default(),
        );
        let paced = pacer.step(
            WorkMode::ExtendedDisplay,
            IdlePacingMode::Auto,
            60,
            35_000,
            ActivitySignals::default(),
        );
        assert_eq!(paced.repeat_frame_cap_hz, 2);
        assert!(paced.is_idle_paced);
        assert!(paced.os_refresh_hz_unchanged);

        // Pen input wakes immediately without waiting for next 2 Hz tick.
        let woke = pacer.step(
            WorkMode::ExtendedDisplay,
            IdlePacingMode::Auto,
            60,
            35_005,
            ActivitySignals {
                pen_or_touch_input: true,
                ..Default::default()
            },
        );
        assert_eq!(woke.idle_elapsed_ms, 0);
        assert_eq!(woke.repeat_frame_cap_hz, 60);
        assert!(!woke.is_idle_paced);
        assert!(woke.wake_immediately);

        // Continuous video with zero touch/mouse input stays un-paced past 30s.
        let video = pacer.step(
            WorkMode::ExtendedDisplay,
            IdlePacingMode::Auto,
            60,
            100_000,
            ActivitySignals {
                frame_change_rate_hz: 24.0,
                ..Default::default()
            },
        );
        assert_eq!(video.repeat_frame_cap_hz, 60);
        assert!(!video.is_idle_paced);
    }

    #[test]
    fn p01_non_video_modes_disable_video_pacing() {
        for mode in [
            WorkMode::KeyboardTrackpad,
            WorkMode::DrawingTablet,
            WorkMode::InputShare,
        ] {
            let mut ctrl = DeviceBudgetController::new(PerformancePreset::SmartBalanced);
            let decision = ctrl.evaluate(&BudgetEvaluationInput {
                work_mode: mode,
                negotiated_target_hz: 60,
                now_ms: 50_000,
                ..Default::default()
            });
            assert!(!decision.video_budget_active);
            assert_eq!(decision.repeat_frame_cap_hz, 0);
            assert_eq!(decision.target_bitrate_kbps, 0);
            assert!(!decision.is_idle_paced);
            assert!(decision.os_refresh_hz_unchanged);
        }
    }

    #[test]
    fn p01_preset_edit_transitions_to_custom_and_preserves_last_custom() {
        let mut state = PresetState::new(PerformancePreset::Custom);
        state.edit_field(PresetFieldEdit::UserBitrateCapMbps(42));
        state.edit_field(PresetFieldEdit::PreferChroma444(true));
        let original_custom = state.active_settings();
        assert_eq!(original_custom.user_bitrate_cap_mbps, 42);
        assert!(original_custom.prefer_chroma_444);

        // Switch to a named preset: custom snapshot is preserved.
        let res = state.select_preset(PerformancePreset::TextOffice);
        assert_eq!(res.active_preset, PerformancePreset::TextOffice);
        assert_eq!(res.last_custom_settings, Some(original_custom));
        assert!(res.os_refresh_hz_unchanged);

        // Editing a field while on a named preset transitions to Custom WITHOUT overwriting
        // the previously saved custom snapshot.
        let edited = state.edit_field(PresetFieldEdit::AllowHdr10(true));
        assert_eq!(edited.active_preset, PerformancePreset::Custom);
        assert!(edited.transitioned_to_custom);
        assert_eq!(edited.last_custom_settings, Some(original_custom));
        assert!(edited.effective_settings.allow_hdr10);
        assert!(edited.os_refresh_hz_unchanged);

        // Explicit restore brings back the original custom snapshot.
        let restored = state.restore_last_custom().expect("snapshot preserved");
        assert!(restored.restored_last_custom);
        assert_eq!(restored.effective_settings, original_custom);

        // Switching away and back to Custom also restores it.
        state.select_preset(PerformancePreset::LowLatency);
        let back = state.select_preset(PerformancePreset::Custom);
        assert!(back.restored_last_custom);
        assert_eq!(back.effective_settings, original_custom);
    }

    #[test]
    fn p01_bitrate_cap_and_fixed_idle_sanitization() {
        assert_eq!(sanitize_bitrate_cap_mbps(0), 0);
        assert_eq!(sanitize_bitrate_cap_mbps(1), 5);
        assert_eq!(sanitize_bitrate_cap_mbps(50), 50);
        assert_eq!(sanitize_bitrate_cap_mbps(250), 120);
        assert_eq!(
            IdlePacingMode::Fixed(0).sanitized(),
            IdlePacingMode::Fixed(1)
        );
        assert_eq!(
            IdlePacingMode::Fixed(500).sanitized(),
            IdlePacingMode::Fixed(120)
        );
    }

    #[test]
    fn p02_weak_network_abr_cut_15_raise_10_respects_user_cap() {
        let mut abr = NetworkAbrState::new(30_000, 40_000, DEFAULT_ABR_MIN_BITRATE_KBPS);
        // Single poor window does not reduce yet.
        assert_eq!(abr.update(poor_feedback()), (30_000, 0));
        // Second consecutive poor window reduces by 15% (30000 * 17 / 20 = 25500).
        assert_eq!(abr.update(poor_feedback()), (25_500, -1));

        // 3 healthy windows do not raise yet.
        for _ in 0..3 {
            assert_eq!(abr.update(good_feedback()), (25_500, 0));
        }
        // 4th healthy window raises by 10% (25500 + 2550 = 28050).
        assert_eq!(abr.update(good_feedback()), (28_050, 1));

        // Manual 5 Mbps cap works cleanly below default 6 Mbps floor.
        abr.set_max_bitrate_kbps(5_000);
        assert_eq!(abr.target_bitrate_kbps(), 5_000);
        for _ in 0..8 {
            abr.update(good_feedback());
        }
        assert_eq!(abr.target_bitrate_kbps(), 5_000);
    }

    #[test]
    fn p02_empty_network_feedback_is_ignored_and_invariants_hold() {
        let mut ctrl = DeviceBudgetController::new(PerformancePreset::SmartBalanced);
        let d = ctrl.evaluate(&BudgetEvaluationInput {
            network_feedback: Some(NetworkFeedback::default()),
            ..Default::default()
        });
        assert_eq!(d.target_bitrate_kbps, 45_000);
        assert!(d.continuity.preserve_input);
        assert!(d.continuity.preserve_audio);
        assert!(d.continuity.preserve_virtual_display_layout);
        assert!(d.continuity.forbid_silent_mirror);
        assert!(d.continuity.forbid_drop_inflight_or_reference_frames);
    }

    #[test]
    fn p03_battery_thresholds_no_spam_and_consent_respected() {
        let mut pt = PowerThermalState::default();

        // Unknown never fabricates values or prompts.
        let unk = pt.evaluate(BatteryReading::default(), ThermalPressure::Unknown, true);
        assert_eq!(unk.prompt, BatteryPrompt::None);
        assert!(!unk.temporary_battery_saver);

        // 21% unplugged -> no prompt.
        let ok = pt.evaluate(
            BatteryReading {
                percent: Some(21),
                is_charging: Some(false),
                draining_while_plugged_samples: 0,
            },
            ThermalPressure::Nominal,
            false,
        );
        assert_eq!(ok.prompt, BatteryPrompt::None);

        // 19% unplugged -> prompts ONCE.
        let first = pt.evaluate(
            BatteryReading {
                percent: Some(19),
                is_charging: Some(false),
                draining_while_plugged_samples: 0,
            },
            ThermalPressure::Nominal,
            false,
        );
        assert_eq!(first.prompt, BatteryPrompt::SuggestPowerSaver);

        let repeat = pt.evaluate(
            BatteryReading {
                percent: Some(18),
                is_charging: Some(false),
                draining_while_plugged_samples: 0,
            },
            ThermalPressure::Nominal,
            false,
        );
        assert_eq!(repeat.prompt, BatteryPrompt::None);

        // 9% unplugged WITHOUT consent -> MUST NOT enable temporary saver.
        let no_consent = pt.evaluate(
            BatteryReading {
                percent: Some(9),
                is_charging: Some(false),
                draining_while_plugged_samples: 0,
            },
            ThermalPressure::Nominal,
            false,
        );
        assert!(!no_consent.temporary_battery_saver);

        // 9% unplugged WITH consent -> enables temporary saver.
        let with_consent = pt.evaluate(
            BatteryReading {
                percent: Some(9),
                is_charging: Some(false),
                draining_while_plugged_samples: 0,
            },
            ThermalPressure::Nominal,
            true,
        );
        assert!(with_consent.temporary_battery_saver);

        // Session dismiss prevents re-prompting even after bouncing above/below 20%.
        pt.dismiss_prompt_for_session();
        pt.evaluate(
            BatteryReading {
                percent: Some(25),
                is_charging: Some(false),
                draining_while_plugged_samples: 0,
            },
            ThermalPressure::Nominal,
            true,
        );
        let dismissed = pt.evaluate(
            BatteryReading {
                percent: Some(19),
                is_charging: Some(false),
                draining_while_plugged_samples: 0,
            },
            ThermalPressure::Nominal,
            true,
        );
        assert_eq!(dismissed.prompt, BatteryPrompt::None);
    }

    #[test]
    fn p03_plugged_in_draining_prompts_after_3_samples() {
        let mut pt = PowerThermalState::default();
        let d2 = pt.evaluate(
            BatteryReading {
                percent: Some(60),
                is_charging: Some(true),
                draining_while_plugged_samples: 2,
            },
            ThermalPressure::Nominal,
            false,
        );
        assert_eq!(d2.prompt, BatteryPrompt::None);

        let d3 = pt.evaluate(
            BatteryReading {
                percent: Some(59),
                is_charging: Some(true),
                draining_while_plugged_samples: 3,
            },
            ThermalPressure::Nominal,
            false,
        );
        assert_eq!(d3.prompt, BatteryPrompt::CheckPowerSupply);

        // No spam on subsequent draining samples.
        let d4 = pt.evaluate(
            BatteryReading {
                percent: Some(58),
                is_charging: Some(true),
                draining_while_plugged_samples: 4,
            },
            ThermalPressure::Nominal,
            false,
        );
        assert_eq!(d4.prompt, BatteryPrompt::None);
    }

    #[test]
    fn p03_thermal_clamp_hysteresis_and_latest_user_intent_recovery() {
        let mut ctrl = DeviceBudgetController::new(PerformancePreset::HighQuality);

        // Critical overrides even HighQuality.
        let crit = ctrl.evaluate(&BudgetEvaluationInput {
            thermal: ThermalPressure::Critical,
            negotiated_target_hz: 120,
            hardware_supports_hdr10: true,
            ..Default::default()
        });
        assert_eq!(crit.thermal_clamp, ThermalClamp::OsPriorityLoadClamp);
        assert!(crit.temporary_override_active);
        assert!(!crit.effective_settings.allow_hdr10);
        assert_eq!(crit.max_send_fps_hz, 30);

        // User changes long-term preference while temporarily clamped.
        ctrl.select_preset(PerformancePreset::TextOffice);

        // First two Nominal readings do NOT release clamp (anti-flap hysteresis).
        let s1 = ctrl.evaluate(&BudgetEvaluationInput {
            thermal: ThermalPressure::Nominal,
            negotiated_target_hz: 120,
            ..Default::default()
        });
        assert_eq!(s1.thermal_clamp, ThermalClamp::OsPriorityLoadClamp);

        let s2 = ctrl.evaluate(&BudgetEvaluationInput {
            thermal: ThermalPressure::Fair,
            negotiated_target_hz: 120,
            ..Default::default()
        });
        assert_eq!(s2.thermal_clamp, ThermalClamp::OsPriorityLoadClamp);

        // Third consecutive stable reading restores LATEST user intent (TextOffice),
        // NOT the earlier HighQuality preset.
        let s3 = ctrl.evaluate(&BudgetEvaluationInput {
            thermal: ThermalPressure::Nominal,
            negotiated_target_hz: 120,
            ..Default::default()
        });
        assert_eq!(s3.thermal_clamp, ThermalClamp::None);
        assert!(!s3.temporary_override_active);
        assert_eq!(s3.effective_preset, PerformancePreset::TextOffice);
        assert_eq!(s3.max_send_fps_hz, 120);
    }

    #[test]
    fn p03_scene_adapter_hysteresis_and_never_overrides_custom() {
        let mut adapter = SceneAdapterState::new(1_500, 1_000);
        let signals = |t, fps, stylus| SceneSignals {
            frame_change_rate_hz: fps,
            scroll_or_drag_events_per_sec: 0.0,
            stylus_or_touch_events_per_sec: stylus,
            idle_elapsed_ms: 0,
            now_ms: t,
        };

        // Brief spike does not switch scene.
        assert_eq!(
            adapter.update(WorkMode::ExtendedDisplay, signals(0, 30.0, 0.0)),
            LocalScene::Unknown
        );
        assert_eq!(
            adapter.update(WorkMode::ExtendedDisplay, signals(1_000, 30.0, 0.0)),
            LocalScene::Unknown
        );
        // Sustained >= min_dwell_ms switches cleanly.
        assert_eq!(
            adapter.update(WorkMode::ExtendedDisplay, signals(1_500, 30.0, 0.0)),
            LocalScene::ContinuousVideo
        );
        // Within cooldown window, immediate change is suppressed.
        assert_eq!(
            adapter.update(WorkMode::ExtendedDisplay, signals(2_000, 0.0, 5.0)),
            LocalScene::ContinuousVideo
        );

        // Controller respects user-locked Custom settings.
        let mut ctrl =
            DeviceBudgetController::new(PerformancePreset::Custom).with_scene_timing(0, 0);
        let d = ctrl.evaluate(&BudgetEvaluationInput {
            now_ms: 5_000,
            activity: ActivitySignals {
                frame_change_rate_hz: 0.0,
                ..Default::default()
            },
            ..Default::default()
        });
        assert!(!d.scene_override_applied);
        assert!(!d.effective_settings.quality_preset_text_sharp);
    }

    #[test]
    fn p01_no_double_downgrade_when_thermal_and_weak_network_coincide() {
        let mut ctrl = DeviceBudgetController::new(PerformancePreset::SmartBalanced);
        // Thermal Serious caps max bitrate to 25_000 kbps.
        let _ = ctrl.evaluate(&BudgetEvaluationInput {
            thermal: ThermalPressure::Serious,
            network_feedback: Some(poor_feedback()),
            ..Default::default()
        });
        let second = ctrl.evaluate(&BudgetEvaluationInput {
            thermal: ThermalPressure::Serious,
            network_feedback: Some(poor_feedback()),
            ..Default::default()
        });
        // One single 15% reduction from the 25_000 ceiling (21_250), not stacked twice.
        assert_eq!(second.effective_bitrate_cap_kbps, 25_000);
        assert_eq!(second.target_bitrate_kbps, 21_250);
    }

    #[test]
    fn p03_battery_saver_recovery_restores_latest_user_intent() {
        let mut ctrl = DeviceBudgetController::new(PerformancePreset::HighQuality);
        let low = ctrl.evaluate(&BudgetEvaluationInput {
            battery: BatteryReading {
                percent: Some(8),
                is_charging: Some(false),
                draining_while_plugged_samples: 0,
            },
            user_consented_auto_power_saver: true,
            ..Default::default()
        });
        assert!(low.temporary_override_active);
        assert_eq!(low.effective_preset, PerformancePreset::PowerSaver);

        // User switches long-term preference while temporary battery saver is active.
        ctrl.select_preset(PerformancePreset::LowLatency);

        // Charging clears temporary saver and restores latest intent (LowLatency).
        let recovered = ctrl.evaluate(&BudgetEvaluationInput {
            battery: BatteryReading {
                percent: Some(9),
                is_charging: Some(true),
                draining_while_plugged_samples: 0,
            },
            user_consented_auto_power_saver: true,
            ..Default::default()
        });
        assert!(!recovered.temporary_override_active);
        assert_eq!(recovered.effective_preset, PerformancePreset::LowLatency);
        assert_eq!(recovered.long_term_preset, PerformancePreset::LowLatency);
    }

    #[test]
    fn p02_user_bitrate_cap_never_exceeded_by_abr_recovery() {
        let mut ctrl = DeviceBudgetController::new(PerformancePreset::SmartBalanced);
        ctrl.edit_field(PresetFieldEdit::UserBitrateCapMbps(18));
        for _ in 0..16 {
            let decision = ctrl.evaluate(&BudgetEvaluationInput {
                network_feedback: Some(good_feedback()),
                ..Default::default()
            });
            assert!(decision.target_bitrate_kbps <= 18_000);
            assert_eq!(decision.effective_bitrate_cap_kbps, 18_000);
        }
    }
}
