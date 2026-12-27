//! Display transition overlay state machine and readiness tracker.
//!
//! Unified source of truth: HarmonyOS superset `DisplayTransitionState.ets`,
//! supporting `ModeSwitch` / `OrientationSwitch` / `FirstFrame` / `Reconfigure`
//! / `StallRecovery`, `STALL_SHOW_DELAY_MS = 1200`, optional health samples,
//! 10 s latched timeout guard, `surface_generation` evidence invalidation, and
//! monotonic `ReadinessStage`.

pub const TIMEOUT_MS: i64 = 10_000;
pub const STALL_SHOW_DELAY_MS: i64 = 1_200;

pub const WORK_MODE_EXTENDED: i32 = 1;
pub const WORK_MODE_KEYBOARD: i32 = 2;
pub const WORK_MODE_MIRROR: i32 = 3;
pub const WORK_MODE_DRAWING: i32 = 4;
pub const WORK_MODE_INPUT_SHARE: i32 = 5;

#[repr(i32)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, PartialOrd, Ord, Default)]
pub enum ReadinessStage {
    #[default]
    Waiting = 0,
    PacketsReceived = 1,
    DecodedOutput = 2,
    RenderCommitted = 3,
    SystemPresented = 4,
    InputChannelReady = 5,
}

impl ReadinessStage {
    pub fn label(self) -> &'static str {
        match self {
            Self::PacketsReceived => "已收到视频数据，等待解码",
            Self::DecodedOutput => "已完成解码，等待提交渲染",
            Self::RenderCommitted => "画面已提交，等待显示确认",
            Self::SystemPresented => "画面已呈现",
            Self::InputChannelReady => "输入通道已就绪",
            Self::Waiting => "等待首帧画面",
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum TransitionReason {
    #[default]
    None,
    ModeSwitch,
    OrientationSwitch,
    FirstFrame,
    Reconfigure,
    StallRecovery,
}

impl TransitionReason {
    pub fn as_str(self) -> &'static str {
        match self {
            Self::None => "none",
            Self::ModeSwitch => "mode_switch",
            Self::OrientationSwitch => "orientation_switch",
            Self::FirstFrame => "first_frame",
            Self::Reconfigure => "reconfigure",
            Self::StallRecovery => "stall_recovery",
        }
    }
}

#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
pub struct DisplayTransitionHealthSample {
    pub in_foreground_with_surface: bool,
    pub work_mode: i32,
    pub frames_received: i64,
    pub frames_rendered: i64,
    pub frames_dropped_waiting_keyframe: i64,
    pub lan_unrecoverable: i64,
    pub decoder_recoveries: i64,
    pub waiting_for_keyframe: bool,
    pub reconnect_pending: bool,
}

#[derive(Debug, Clone, Default)]
pub struct DisplayTransitionState {
    visible: bool,
    title: &'static str,
    subtitle: &'static str,
    reason: TransitionReason,
    started_at_ms: i64,
    baseline_keyframes_rendered: i64,
    baseline_frames_rendered: i64,
    baseline_decoder_opens: i64,
    baseline_work_mode_ack_revision: i64,
    target_work_mode: i32,
    saw_non_streaming: bool,

    readiness_stage: ReadinessStage,
    surface_generation: i64,
    surface_changed_awaiting_evidence: bool,
    last_keyframes_rendered: i64,
    last_decoder_opens: i64,
    surface_baseline_keyframes: i64,
    surface_baseline_frames: i64,
    surface_baseline_decoder_opens: i64,

    last_rendered_count: i64,
    last_received_count: i64,
    last_waiting_drops_count: i64,
    last_unrecoverable_count: i64,
    last_decoder_recoveries_count: i64,
    last_render_progress_at_ms: i64,
    last_work_mode_observed: i32,
    first_frame_timed_out: bool,
    stall_timed_out_at_rendered: Option<i64>,
}

impl DisplayTransitionState {
    pub fn new() -> Self {
        Self::default()
    }

    #[inline]
    pub const fn is_video_mode(work_mode: i32) -> bool {
        work_mode != WORK_MODE_KEYBOARD
            && work_mode != WORK_MODE_DRAWING
            && work_mode != WORK_MODE_INPUT_SHARE
    }

    #[inline]
    pub fn is_visible(&self) -> bool {
        self.visible
    }

    #[inline]
    pub fn title(&self) -> &'static str {
        self.title
    }

    #[inline]
    pub fn subtitle(&self) -> &'static str {
        self.subtitle
    }

    #[inline]
    pub fn reason(&self) -> TransitionReason {
        self.reason
    }

    #[inline]
    pub fn reason_str(&self) -> &'static str {
        self.reason.as_str()
    }

    #[inline]
    pub fn readiness_stage(&self) -> ReadinessStage {
        self.readiness_stage
    }

    #[inline]
    pub fn readiness_label(&self) -> &'static str {
        self.readiness_stage.label()
    }

    #[inline]
    pub fn surface_generation(&self) -> i64 {
        self.surface_generation
    }

    pub fn on_surface_generation_changed(&mut self, generation: i64, now_ms: i64) {
        let normalized = generation.max(0);
        if normalized == self.surface_generation {
            return;
        }
        self.surface_generation = normalized;
        self.readiness_stage = ReadinessStage::Waiting;
        self.surface_changed_awaiting_evidence = true;
        self.surface_baseline_keyframes = self.last_keyframes_rendered;
        self.surface_baseline_frames = self.last_rendered_count;
        self.surface_baseline_decoder_opens = self.last_decoder_opens;
        self.first_frame_timed_out = false;
        self.stall_timed_out_at_rendered = None;
        if self.visible && now_ms > 0 {
            self.started_at_ms = now_ms;
            self.saw_non_streaming = true;
            self.baseline_keyframes_rendered = self.last_keyframes_rendered;
            self.baseline_frames_rendered = self.last_rendered_count;
            self.baseline_decoder_opens = self.last_decoder_opens;
        }
    }

    pub fn on_packets_received(&mut self, surface_gen: i64) {
        if surface_gen != self.surface_generation {
            return;
        }
        if self.readiness_stage < ReadinessStage::PacketsReceived {
            self.readiness_stage = ReadinessStage::PacketsReceived;
        }
    }

    pub fn on_decoded_output(&mut self, surface_gen: i64) {
        if surface_gen != self.surface_generation {
            return;
        }
        if self.readiness_stage < ReadinessStage::DecodedOutput {
            self.readiness_stage = ReadinessStage::DecodedOutput;
        }
    }

    pub fn on_frame_render_committed(&mut self, surface_gen: i64) {
        if surface_gen != self.surface_generation {
            return;
        }
        self.surface_changed_awaiting_evidence = false;
        self.first_frame_timed_out = false;
        self.stall_timed_out_at_rendered = None;
        if self.readiness_stage < ReadinessStage::RenderCommitted {
            self.readiness_stage = ReadinessStage::RenderCommitted;
        }
        if self.visible && self.target_work_mode == 0 {
            self.clear_overlay_only();
        }
    }

    pub fn on_system_presented(&mut self, surface_gen: i64) {
        if surface_gen != self.surface_generation {
            return;
        }
        self.surface_changed_awaiting_evidence = false;
        self.first_frame_timed_out = false;
        self.stall_timed_out_at_rendered = None;
        if self.readiness_stage < ReadinessStage::SystemPresented {
            self.readiness_stage = ReadinessStage::SystemPresented;
        }
        if self.visible && self.target_work_mode == 0 {
            self.clear_overlay_only();
        }
    }

    pub fn begin_mode_switch(
        &mut self,
        target_work_mode: i32,
        baseline_keyframes_rendered: i64,
        baseline_decoder_opens: i64,
        baseline_work_mode_ack_revision: i64,
        now_ms: i64,
    ) {
        if !Self::is_video_mode(target_work_mode) {
            self.clear_overlay_only();
            self.readiness_stage = ReadinessStage::Waiting;
            self.surface_changed_awaiting_evidence = false;
            self.first_frame_timed_out = false;
            self.stall_timed_out_at_rendered = None;
            return;
        }
        self.visible = true;
        self.reason = TransitionReason::ModeSwitch;
        self.target_work_mode = target_work_mode;
        self.baseline_keyframes_rendered = baseline_keyframes_rendered.max(0);
        self.baseline_frames_rendered = self.last_rendered_count;
        self.baseline_decoder_opens = baseline_decoder_opens.max(0);
        self.baseline_work_mode_ack_revision = baseline_work_mode_ack_revision.max(0);
        self.started_at_ms = now_ms;
        self.saw_non_streaming = false;
        self.readiness_stage = ReadinessStage::Waiting;
        self.surface_changed_awaiting_evidence = false;
        self.first_frame_timed_out = false;
        self.stall_timed_out_at_rendered = None;
        self.title = if target_work_mode == WORK_MODE_MIRROR {
            "正在切换为镜像主屏…"
        } else if target_work_mode == WORK_MODE_EXTENDED {
            "正在切换为扩展副屏…"
        } else {
            "正在切换显示模式…"
        };
        self.subtitle = "正在重新协商分辨率与首帧画面";
    }

    pub fn begin_orientation_switch(
        &mut self,
        target_portrait: bool,
        baseline_keyframes_rendered: i64,
        baseline_decoder_opens: i64,
        now_ms: i64,
    ) {
        self.visible = true;
        self.reason = TransitionReason::OrientationSwitch;
        self.target_work_mode = 0;
        self.baseline_keyframes_rendered = baseline_keyframes_rendered.max(0);
        self.baseline_frames_rendered = self.last_rendered_count;
        self.baseline_decoder_opens = baseline_decoder_opens.max(0);
        self.baseline_work_mode_ack_revision = 0;
        self.started_at_ms = now_ms;
        self.saw_non_streaming = false;
        self.readiness_stage = ReadinessStage::Waiting;
        self.surface_changed_awaiting_evidence = false;
        self.first_frame_timed_out = false;
        self.stall_timed_out_at_rendered = None;
        self.title = if target_portrait {
            "正在切换为竖屏副屏…"
        } else {
            "正在切换为横屏副屏…"
        };
        self.subtitle = "正在重新协商分辨率与首帧画面";
    }

    pub fn on_work_mode_rejected(&mut self) {
        self.clear_overlay_only();
    }

    pub fn clear(&mut self) {
        self.clear_overlay_only();
        self.readiness_stage = ReadinessStage::Waiting;
        self.surface_changed_awaiting_evidence = false;
        self.last_keyframes_rendered = 0;
        self.last_decoder_opens = 0;
        self.surface_baseline_keyframes = 0;
        self.surface_baseline_frames = 0;
        self.surface_baseline_decoder_opens = 0;
        self.last_rendered_count = 0;
        self.last_received_count = 0;
        self.last_waiting_drops_count = 0;
        self.last_unrecoverable_count = 0;
        self.last_decoder_recoveries_count = 0;
        self.last_render_progress_at_ms = 0;
        self.last_work_mode_observed = 0;
        self.first_frame_timed_out = false;
        self.stall_timed_out_at_rendered = None;
    }

    fn clear_overlay_only(&mut self) {
        self.visible = false;
        self.title = "";
        self.subtitle = "";
        self.reason = TransitionReason::None;
        self.started_at_ms = 0;
        self.baseline_keyframes_rendered = 0;
        self.baseline_frames_rendered = 0;
        self.baseline_decoder_opens = 0;
        self.baseline_work_mode_ack_revision = 0;
        self.target_work_mode = 0;
        self.saw_non_streaming = false;
    }

    fn sync_health_baselines(&mut self, health: &DisplayTransitionHealthSample, now_ms: i64) {
        self.last_rendered_count = health.frames_rendered.max(0);
        self.last_received_count = health.frames_received.max(0);
        self.last_waiting_drops_count = health.frames_dropped_waiting_keyframe.max(0);
        self.last_unrecoverable_count = health.lan_unrecoverable.max(0);
        self.last_decoder_recoveries_count = health.decoder_recoveries.max(0);
        self.last_render_progress_at_ms = now_ms;
    }

    fn stall_subtitle(health: &DisplayTransitionHealthSample) -> &'static str {
        if health.waiting_for_keyframe {
            "等待关键帧以恢复画面"
        } else if health.reconnect_pending {
            "正在重连并等待画面恢复"
        } else {
            "等待桌面端恢复画面下发"
        }
    }

    #[allow(clippy::too_many_arguments)]
    pub fn on_session_sample(
        &mut self,
        is_display_page: bool,
        connected: bool,
        session_stage: &str,
        current_work_mode: i32,
        keyframes_rendered: i64,
        decoder_opens: i64,
        work_mode_ack_revision: i64,
        now_ms: i64,
        health: Option<DisplayTransitionHealthSample>,
        surface_generation: Option<i64>,
    ) {
        if !is_display_page || !connected {
            self.clear();
            return;
        }

        let stage = session_stage.trim().to_ascii_lowercase();
        if matches!(
            stage.as_str(),
            "disconnected" | "stopped" | "failed" | "idle"
        ) {
            self.clear();
            return;
        }

        let effective_work_mode = match health {
            Some(h) if h.work_mode > 0 => h.work_mode,
            _ => current_work_mode,
        };
        let is_video_mode = Self::is_video_mode(effective_work_mode);
        let mode_changed = self.last_work_mode_observed != 0
            && effective_work_mode != self.last_work_mode_observed;
        self.last_work_mode_observed = effective_work_mode;
        let is_reconfiguring_stage = stage == "reconfiguring" || stage == "awaiting_first_idr";

        if !is_video_mode {
            if let Some(h) = &health {
                self.sync_health_baselines(h, now_ms);
            }
            self.clear_overlay_only();
            self.surface_changed_awaiting_evidence = false;
            self.readiness_stage = ReadinessStage::InputChannelReady;
            self.first_frame_timed_out = false;
            self.stall_timed_out_at_rendered = None;
            return;
        }

        if let Some(gen) = surface_generation {
            if gen != self.surface_generation {
                return;
            }
        }

        let safe_keyframes = keyframes_rendered.max(0);
        let safe_decoder_opens = decoder_opens.max(0);
        self.last_keyframes_rendered = safe_keyframes;
        self.last_decoder_opens = safe_decoder_opens;

        let mut render_advanced = false;
        let mut abnormal_activity = false;
        let mut stall_elapsed_ms: i64 = 0;

        if let Some(h) = &health {
            let rendered_now = h.frames_rendered.max(0);
            let received_now = h.frames_received.max(0);
            let waiting_drops_now = h.frames_dropped_waiting_keyframe.max(0);
            let unrecoverable_now = h.lan_unrecoverable.max(0);
            let recoveries_now = h.decoder_recoveries.max(0);

            if !h.in_foreground_with_surface || mode_changed {
                self.sync_health_baselines(h, now_ms);
                if self.reason == TransitionReason::StallRecovery {
                    self.clear_overlay_only();
                }
            } else if rendered_now > 0 && rendered_now != self.last_rendered_count {
                if rendered_now > self.last_rendered_count {
                    render_advanced = true;
                }
                self.sync_health_baselines(h, now_ms);
                self.first_frame_timed_out = false;
                self.stall_timed_out_at_rendered = None;
            } else if rendered_now == 0 {
                self.sync_health_baselines(h, now_ms);
            } else {
                if self.last_render_progress_at_ms == 0 {
                    self.last_render_progress_at_ms = now_ms;
                }
                if received_now < self.last_received_count {
                    self.last_received_count = received_now;
                }
                if waiting_drops_now < self.last_waiting_drops_count {
                    self.last_waiting_drops_count = waiting_drops_now;
                }
                if unrecoverable_now < self.last_unrecoverable_count {
                    self.last_unrecoverable_count = unrecoverable_now;
                }
                if recoveries_now < self.last_decoder_recoveries_count {
                    self.last_decoder_recoveries_count = recoveries_now;
                }
                let has_counter_activity = received_now > self.last_received_count
                    || waiting_drops_now > self.last_waiting_drops_count
                    || unrecoverable_now > self.last_unrecoverable_count
                    || recoveries_now > self.last_decoder_recoveries_count;
                abnormal_activity = h.waiting_for_keyframe
                    || h.reconnect_pending
                    || is_reconfiguring_stage
                    || has_counter_activity;
                if !abnormal_activity || stage == "paused" {
                    self.last_render_progress_at_ms = now_ms;
                    abnormal_activity = false;
                } else {
                    stall_elapsed_ms = now_ms
                        .saturating_sub(self.last_render_progress_at_ms)
                        .max(0);
                }
            }
        }

        if !self.visible {
            if let Some(h) = &health {
                if h.in_foreground_with_surface {
                    let rendered_now = h.frames_rendered.max(0);
                    if rendered_now <= 0 || self.surface_changed_awaiting_evidence {
                        if self.surface_changed_awaiting_evidence {
                            let new_evidence_after_surface = rendered_now
                                > self.surface_baseline_frames
                                || (safe_keyframes > self.surface_baseline_keyframes
                                    && rendered_now > 0)
                                || (safe_decoder_opens > self.surface_baseline_decoder_opens
                                    && rendered_now > 0);
                            if new_evidence_after_surface {
                                self.surface_changed_awaiting_evidence = false;
                                if self.readiness_stage < ReadinessStage::RenderCommitted {
                                    self.readiness_stage = ReadinessStage::RenderCommitted;
                                }
                                return;
                            }
                        }
                        if !self.first_frame_timed_out {
                            self.visible = true;
                            self.reason = TransitionReason::FirstFrame;
                            self.title = "正在协商画面…";
                            self.subtitle = "等待桌面端下发首帧画面";
                            self.started_at_ms = now_ms;
                            self.baseline_keyframes_rendered = safe_keyframes;
                            self.baseline_frames_rendered =
                                if self.surface_changed_awaiting_evidence {
                                    self.surface_baseline_frames
                                } else {
                                    0
                                };
                            self.baseline_decoder_opens = safe_decoder_opens;
                            self.baseline_work_mode_ack_revision = work_mode_ack_revision.max(0);
                            self.target_work_mode = 0;
                            self.saw_non_streaming = stage != "streaming";
                        }
                        return;
                    }
                    if stage == "streaming"
                        && !is_reconfiguring_stage
                        && self.readiness_stage < ReadinessStage::RenderCommitted
                    {
                        self.readiness_stage = ReadinessStage::RenderCommitted;
                    }
                    if is_reconfiguring_stage {
                        self.enter_reconfigure(
                            keyframes_rendered,
                            rendered_now,
                            decoder_opens,
                            work_mode_ack_revision,
                            now_ms,
                        );
                        return;
                    }
                    let should_show_stall = abnormal_activity
                        && self.stall_timed_out_at_rendered != Some(rendered_now)
                        && (h.reconnect_pending || stall_elapsed_ms >= STALL_SHOW_DELAY_MS);
                    if should_show_stall {
                        self.visible = true;
                        self.reason = TransitionReason::StallRecovery;
                        self.title = "正在恢复画面…";
                        self.subtitle = Self::stall_subtitle(h);
                        self.started_at_ms = now_ms;
                        self.baseline_keyframes_rendered = keyframes_rendered.max(0);
                        self.baseline_frames_rendered = rendered_now;
                        self.baseline_decoder_opens = decoder_opens.max(0);
                        self.baseline_work_mode_ack_revision = work_mode_ack_revision.max(0);
                        self.target_work_mode = 0;
                        self.saw_non_streaming = stage != "streaming";
                        return;
                    }
                }
            }
            if is_reconfiguring_stage {
                let rendered_base = health.map_or(0, |h| h.frames_rendered.max(0));
                self.enter_reconfigure(
                    keyframes_rendered,
                    rendered_base,
                    decoder_opens,
                    work_mode_ack_revision,
                    now_ms,
                );
            } else if stage == "streaming"
                && !self.surface_changed_awaiting_evidence
                && safe_keyframes > 0
                && self.readiness_stage < ReadinessStage::RenderCommitted
            {
                self.readiness_stage = ReadinessStage::RenderCommitted;
            }
            return;
        }

        // Hard timeout guard so the overlay can never stay latched forever.
        if self.started_at_ms > 0
            && now_ms >= self.started_at_ms
            && (now_ms - self.started_at_ms) >= TIMEOUT_MS
        {
            if self.reason == TransitionReason::FirstFrame {
                self.first_frame_timed_out = true;
            } else if self.reason == TransitionReason::StallRecovery {
                self.stall_timed_out_at_rendered = Some(self.baseline_frames_rendered);
            }
            self.clear_overlay_only();
            return;
        }

        if self.reason == TransitionReason::StallRecovery && abnormal_activity {
            if let Some(h) = &health {
                self.subtitle = Self::stall_subtitle(h);
            }
        }

        if stage != "streaming" {
            self.saw_non_streaming = true;
            if decoder_opens == self.baseline_decoder_opens
                && keyframes_rendered >= 0
                && keyframes_rendered < self.baseline_keyframes_rendered
            {
                self.baseline_keyframes_rendered = keyframes_rendered;
            }
            return;
        }

        let decoder_reopened = decoder_opens > self.baseline_decoder_opens;
        let rendered_now_for_clear = health.map_or(0, |h| h.frames_rendered.max(0));

        if self.surface_changed_awaiting_evidence {
            let decoder_reopened_after_surface =
                safe_decoder_opens > self.surface_baseline_decoder_opens;
            let new_frame_after_surface = rendered_now_for_clear > self.surface_baseline_frames
                || safe_keyframes > self.surface_baseline_keyframes
                || (decoder_reopened_after_surface
                    && (rendered_now_for_clear > 0 || safe_keyframes > 0));
            if !new_frame_after_surface {
                return;
            }
            self.surface_changed_awaiting_evidence = false;
        }

        if self.reason == TransitionReason::FirstFrame {
            if rendered_now_for_clear > self.baseline_frames_rendered
                || (decoder_reopened && rendered_now_for_clear > 0)
            {
                if self.readiness_stage < ReadinessStage::RenderCommitted {
                    self.readiness_stage = ReadinessStage::RenderCommitted;
                }
                self.clear_overlay_only();
            }
            return;
        }

        if self.reason == TransitionReason::StallRecovery {
            if render_advanced
                || rendered_now_for_clear > self.baseline_frames_rendered
                || (decoder_reopened && rendered_now_for_clear > 0)
            {
                if self.readiness_stage < ReadinessStage::RenderCommitted {
                    self.readiness_stage = ReadinessStage::RenderCommitted;
                }
                self.clear_overlay_only();
            }
            return;
        }

        let new_decoder_keyframe_rendered = decoder_reopened && safe_keyframes > 0;
        let same_decoder_keyframe_rendered =
            !decoder_reopened && safe_keyframes > self.baseline_keyframes_rendered;

        if self.target_work_mode > 0 {
            let ack_or_transition_observed = work_mode_ack_revision
                > self.baseline_work_mode_ack_revision
                || self.saw_non_streaming
                || decoder_reopened;
            if effective_work_mode == self.target_work_mode
                && ack_or_transition_observed
                && (new_decoder_keyframe_rendered || same_decoder_keyframe_rendered)
            {
                if self.readiness_stage < ReadinessStage::RenderCommitted {
                    self.readiness_stage = ReadinessStage::RenderCommitted;
                }
                self.clear_overlay_only();
            }
            return;
        }

        if new_decoder_keyframe_rendered
            || (self.saw_non_streaming && same_decoder_keyframe_rendered)
        {
            if self.readiness_stage < ReadinessStage::RenderCommitted {
                self.readiness_stage = ReadinessStage::RenderCommitted;
            }
            self.clear_overlay_only();
        }
    }

    fn enter_reconfigure(
        &mut self,
        keyframes_rendered: i64,
        rendered_now: i64,
        decoder_opens: i64,
        work_mode_ack_revision: i64,
        now_ms: i64,
    ) {
        self.visible = true;
        self.reason = TransitionReason::Reconfigure;
        self.title = "正在重新协商画面…";
        self.subtitle = "等待桌面端下发首帧画面";
        self.started_at_ms = now_ms;
        self.baseline_keyframes_rendered = keyframes_rendered.max(0);
        self.baseline_frames_rendered = rendered_now;
        self.baseline_decoder_opens = decoder_opens.max(0);
        self.baseline_work_mode_ack_revision = work_mode_ack_revision.max(0);
        self.target_work_mode = 0;
        self.saw_non_streaming = true;
        self.readiness_stage = ReadinessStage::Waiting;
        self.surface_changed_awaiting_evidence = false;
    }
}
