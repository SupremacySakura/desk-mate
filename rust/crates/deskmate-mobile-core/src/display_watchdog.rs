//! Display render-dead watchdog and auto-reconnect quota policy.
//!
//! Aligned 1:1 with Android `DisplayRecoveryWatchdog.java` /
//! `DisplayAutoReconnectPolicy.java` and HarmonyOS `DisplayRecoveryWatchdog.ets`.

pub const DISPLAY_RENDER_DEAD_TIMEOUT_MS: i64 = 4000;
pub const DISPLAY_LOCAL_RECOVERY_GRACE_MS: i64 = 2500;
pub const DISPLAY_RECENT_ACTIVITY_WINDOW_MS: i64 = 1500;
pub const DISPLAY_MAX_AUTO_RECONNECT_ATTEMPTS: i32 = 1;
pub const DISPLAY_HEALTHY_RESET_MIN_FRAMES: i64 = 30;
pub const DISPLAY_HEALTHY_RESET_MIN_DURATION_MS: i64 = 5000;

#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
pub struct DisplayRecoveryWatchdogSample {
    pub now_ms: i64,
    pub is_lan_transport: bool,
    pub is_streaming: bool,
    pub in_foreground_with_surface: bool,
    pub work_mode: i32,
    pub fps: i32,
    pub frames_received: i64,
    pub frames_dropped_waiting_keyframe: i64,
    pub frames_submitted: i64,
    pub frames_rendered: i64,
    pub lan_unrecoverable: i64,
    pub decoder_recoveries: i64,
    pub waiting_for_keyframe: bool,
}

#[derive(Debug, Clone, Default)]
pub struct DisplayRecoveryWatchdog {
    last_rendered: i64,
    last_received: i64,
    last_submitted: i64,
    last_waiting_drops: i64,
    last_unrecoverable: i64,
    prev_sample_received: i64,
    prev_sample_submitted: i64,
    prev_sample_waiting_drops: i64,
    prev_sample_unrecoverable: i64,
    has_prev_sample: bool,
    last_input_activity_at_ms: i64,
    last_work_mode: i32,
    last_decoder_recoveries: i64,
    last_render_progress_at_ms: i64,
    local_recovery_grace_until_ms: i64,
    local_recovery_grace_used: bool,
}

impl DisplayRecoveryWatchdog {
    pub fn new() -> Self {
        Self::default()
    }

    pub fn reset(&mut self, now_ms: i64) {
        self.last_rendered = 0;
        self.last_received = 0;
        self.last_submitted = 0;
        self.last_waiting_drops = 0;
        self.last_unrecoverable = 0;
        self.prev_sample_received = 0;
        self.prev_sample_submitted = 0;
        self.prev_sample_waiting_drops = 0;
        self.prev_sample_unrecoverable = 0;
        self.has_prev_sample = false;
        self.last_input_activity_at_ms = 0;
        self.last_work_mode = 0;
        self.last_decoder_recoveries = 0;
        self.last_render_progress_at_ms = now_ms;
        self.local_recovery_grace_until_ms = 0;
        self.local_recovery_grace_used = false;
    }

    #[inline]
    pub fn last_render_progress_at_ms(&self) -> i64 {
        self.last_render_progress_at_ms
    }

    #[inline]
    pub fn last_rendered_observed(&self) -> i64 {
        self.last_rendered
    }

    #[inline]
    pub fn is_in_local_recovery_grace(&self, now_ms: i64) -> bool {
        self.local_recovery_grace_until_ms > 0 && now_ms < self.local_recovery_grace_until_ms
    }

    pub fn evaluate_render_dead(&mut self, sample: &DisplayRecoveryWatchdogSample) -> bool {
        let is_video_mode = sample.work_mode != 2 && sample.work_mode != 4;
        let mode_changed = self.last_work_mode != 0 && sample.work_mode != self.last_work_mode;
        self.last_work_mode = sample.work_mode;

        if sample.decoder_recoveries > self.last_decoder_recoveries {
            self.last_decoder_recoveries = sample.decoder_recoveries;
            if sample.is_streaming && !self.local_recovery_grace_used {
                self.local_recovery_grace_used = true;
                self.local_recovery_grace_until_ms =
                    sample.now_ms + DISPLAY_LOCAL_RECOVERY_GRACE_MS;
            }
        } else if sample.decoder_recoveries < self.last_decoder_recoveries {
            self.last_decoder_recoveries = sample.decoder_recoveries;
        }

        if sample.frames_rendered > 0 && sample.frames_rendered != self.last_rendered {
            self.sync_progress(sample, true);
            return false;
        }

        if self.last_render_progress_at_ms == 0
            || !sample.in_foreground_with_surface
            || !sample.is_streaming
            || !is_video_mode
            || mode_changed
        {
            self.sync_progress(sample, !sample.is_streaming);
            return false;
        }

        let prev_received = if self.has_prev_sample {
            self.prev_sample_received
        } else {
            sample.frames_received
        };
        let prev_submitted = if self.has_prev_sample {
            self.prev_sample_submitted
        } else {
            sample.frames_submitted
        };
        let prev_waiting_drops = if self.has_prev_sample {
            self.prev_sample_waiting_drops
        } else {
            sample.frames_dropped_waiting_keyframe
        };
        let prev_unrecoverable = if self.has_prev_sample {
            self.prev_sample_unrecoverable
        } else {
            sample.lan_unrecoverable
        };

        let mut step_received_delta = false;
        let mut step_submitted_delta = false;
        let mut step_waiting_drops_delta = false;
        let mut step_unrecoverable_delta = false;
        let mut received_regressed = false;

        if sample.frames_received < prev_received {
            self.last_received = sample.frames_received;
            received_regressed = true;
        } else if sample.frames_received > prev_received {
            step_received_delta = true;
        }
        if sample.frames_submitted < prev_submitted {
            self.last_submitted = sample.frames_submitted;
        } else if sample.frames_submitted > prev_submitted {
            step_submitted_delta = true;
        }
        if sample.frames_dropped_waiting_keyframe < prev_waiting_drops {
            self.last_waiting_drops = sample.frames_dropped_waiting_keyframe;
        } else if sample.frames_dropped_waiting_keyframe > prev_waiting_drops {
            step_waiting_drops_delta = true;
        }
        if sample.lan_unrecoverable < prev_unrecoverable {
            self.last_unrecoverable = sample.lan_unrecoverable;
        } else if sample.lan_unrecoverable > prev_unrecoverable {
            step_unrecoverable_delta = true;
        }

        self.prev_sample_received = sample.frames_received;
        self.prev_sample_submitted = sample.frames_submitted;
        self.prev_sample_waiting_drops = sample.frames_dropped_waiting_keyframe;
        self.prev_sample_unrecoverable = sample.lan_unrecoverable;
        self.has_prev_sample = true;

        let has_step_activity = step_received_delta
            || (sample.is_lan_transport
                && (step_submitted_delta || step_waiting_drops_delta || step_unrecoverable_delta));
        if has_step_activity {
            self.last_input_activity_at_ms = sample.now_ms;
        } else if received_regressed {
            self.last_input_activity_at_ms = 0;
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

        let has_recent_activity = self.last_input_activity_at_ms > 0
            && sample.now_ms >= self.last_input_activity_at_ms
            && (sample.now_ms - self.last_input_activity_at_ms)
                <= DISPLAY_RECENT_ACTIVITY_WINDOW_MS;
        if !has_recent_activity {
            self.last_render_progress_at_ms = sample.now_ms;
            return false;
        }

        let in_grace = self.is_in_local_recovery_grace(sample.now_ms);
        sample.fps == 0
            && !in_grace
            && (sample.now_ms - self.last_render_progress_at_ms) >= DISPLAY_RENDER_DEAD_TIMEOUT_MS
    }

    fn sync_progress(&mut self, sample: &DisplayRecoveryWatchdogSample, clear_grace: bool) {
        self.last_rendered = sample.frames_rendered;
        self.last_received = sample.frames_received;
        self.last_submitted = sample.frames_submitted;
        self.last_waiting_drops = sample.frames_dropped_waiting_keyframe;
        self.last_unrecoverable = sample.lan_unrecoverable;
        self.prev_sample_received = sample.frames_received;
        self.prev_sample_submitted = sample.frames_submitted;
        self.prev_sample_waiting_drops = sample.frames_dropped_waiting_keyframe;
        self.prev_sample_unrecoverable = sample.lan_unrecoverable;
        self.has_prev_sample = true;
        self.last_input_activity_at_ms = 0;
        self.last_render_progress_at_ms = sample.now_ms;
        if clear_grace {
            self.local_recovery_grace_until_ms = 0;
            self.local_recovery_grace_used = false;
        }
    }
}

#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
pub struct DisplayAutoReconnectSample {
    pub now_ms: i64,
    pub is_streaming: bool,
    pub in_foreground_with_surface: bool,
    pub reconnect_pending: bool,
    pub render_dead: bool,
    pub render_active: bool,
    pub frames_rendered: i64,
    pub decoder_recoveries: i64,
}

#[derive(Debug, Clone, Default)]
pub struct DisplayAutoReconnectPolicy {
    attempts: i32,
    healthy_active: bool,
    healthy_start_at_ms: i64,
    healthy_start_rendered: i64,
    healthy_start_recoveries: i64,
    last_rendered_seen: i64,
    last_recoveries_seen: i64,
}

impl DisplayAutoReconnectPolicy {
    pub fn new() -> Self {
        Self::default()
    }

    #[inline]
    pub fn attempts(&self) -> i32 {
        self.attempts
    }

    pub fn reset_for_new_link_or_manual_reconnect(&mut self) {
        self.attempts = 0;
        self.clear_healthy_window();
    }

    pub fn clear_healthy_window(&mut self) {
        self.healthy_active = false;
        self.healthy_start_at_ms = 0;
        self.healthy_start_rendered = 0;
        self.healthy_start_recoveries = 0;
        self.last_rendered_seen = 0;
        self.last_recoveries_seen = 0;
    }

    #[inline]
    pub fn can_auto_reconnect(&self, enabled: bool) -> bool {
        enabled && self.attempts < DISPLAY_MAX_AUTO_RECONNECT_ATTEMPTS
    }

    pub fn consume_auto_reconnect_attempt(&mut self, enabled: bool) -> bool {
        if !self.can_auto_reconnect(enabled) {
            return false;
        }
        self.attempts += 1;
        self.clear_healthy_window();
        true
    }

    pub fn observe_render_sample(&mut self, sample: &DisplayAutoReconnectSample) -> bool {
        if self.attempts == 0 {
            self.clear_healthy_window();
            self.last_rendered_seen = sample.frames_rendered;
            self.last_recoveries_seen = sample.decoder_recoveries;
            return false;
        }

        let can_count_healthy = sample.is_streaming
            && sample.in_foreground_with_surface
            && !sample.reconnect_pending
            && !sample.render_dead
            && sample.render_active
            && sample.frames_rendered > 0;
        if !can_count_healthy {
            self.clear_healthy_window();
            return false;
        }

        if !self.healthy_active {
            self.start_healthy_window(sample);
            return false;
        }

        if sample.frames_rendered < self.last_rendered_seen
            || sample.decoder_recoveries != self.healthy_start_recoveries
            || sample.decoder_recoveries < self.last_recoveries_seen
            || sample.now_ms < self.healthy_start_at_ms
        {
            self.start_healthy_window(sample);
            return false;
        }

        self.last_rendered_seen = sample.frames_rendered;
        self.last_recoveries_seen = sample.decoder_recoveries;

        let rendered_delta = sample.frames_rendered - self.healthy_start_rendered;
        let healthy_duration_ms = sample.now_ms - self.healthy_start_at_ms;
        if rendered_delta >= DISPLAY_HEALTHY_RESET_MIN_FRAMES
            && healthy_duration_ms >= DISPLAY_HEALTHY_RESET_MIN_DURATION_MS
        {
            self.attempts = 0;
            self.clear_healthy_window();
            return true;
        }
        false
    }

    fn start_healthy_window(&mut self, sample: &DisplayAutoReconnectSample) {
        self.healthy_active = true;
        self.healthy_start_at_ms = sample.now_ms;
        self.healthy_start_rendered = sample.frames_rendered;
        self.healthy_start_recoveries = sample.decoder_recoveries;
        self.last_rendered_seen = sample.frames_rendered;
        self.last_recoveries_seen = sample.decoder_recoveries;
    }
}
