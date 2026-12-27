//! Bounded local `render_stall` decoder recovery and automatic session rebuild policies.
//!
//! 1:1 Rust port of `apps/android-client/app/src/main/cpp/session_reconnect_policy.hpp`
//! and `apps/harmonyos-client/entry/src/main/cpp/session_reconnect_policy.hpp`.

pub const MAX_SESSION_REBUILDS: i32 = 5;
pub const MAX_CONSECUTIVE_RENDER_STALL_RECOVERIES: i32 = 3;
pub const RENDER_STALL_RECENT_RX_WINDOW_MS: i64 = 1500;
pub const RENDER_STALL_RESET_MIN_RENDERED_FRAMES: u64 = 5;

pub const RENDER_STALL_BACKOFF_MS: [i64; 3] = [1500, 3000, 5000];

/// Returns the render-stall timeout in milliseconds for the given consecutive recovery count.
#[must_use]
pub const fn render_stall_timeout_ms_for_attempt(consecutive_recoveries: i32) -> i64 {
    if consecutive_recoveries <= 0 {
        RENDER_STALL_BACKOFF_MS[0]
    } else if consecutive_recoveries == 1 {
        RENDER_STALL_BACKOFF_MS[1]
    } else {
        RENDER_STALL_BACKOFF_MS[2]
    }
}

/// Decision produced by [`RenderStallRecoveryPolicy::evaluate`].
#[repr(u8)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum RenderStallDecision {
    #[default]
    None = 0,
    RecoverDecoder = 1,
    LimitReached = 2,
}

/// Pure state machine for bounded USB/LAN local `render_stall` decoder recovery:
/// - Tracks per-tick receive activity (not stale cumulative diffs) so a static
///   desktop after an earlier frame never triggers decoder rebuild.
/// - Applies backoff 1500ms -> 3000ms -> 5000ms across consecutive recoveries.
/// - Caps consecutive recoveries at [`MAX_CONSECUTIVE_RENDER_STALL_RECOVERIES`] (3),
///   emitting [`RenderStallDecision::LimitReached`] exactly once so callers log once
///   and defer to upper reconnect/hold policy.
/// - Requires >= 5 rendered frames of progress after recovery before clearing
///   `consecutive_recoveries`.
#[derive(Debug, Clone, Copy, Default)]
pub struct RenderStallRecoveryPolicy {
    has_prev_tick: bool,
    limit_logged: bool,
    consecutive_recoveries: i32,
    rendered_progress_since_recovery: u64,
    stall_last_received: u64,
    stall_last_rendered: u64,
    prev_tick_received: u64,
    stall_since_ms: i64,
    last_rx_activity_ms: i64,
}

impl RenderStallRecoveryPolicy {
    #[must_use]
    pub const fn new() -> Self {
        Self {
            has_prev_tick: false,
            limit_logged: false,
            consecutive_recoveries: 0,
            rendered_progress_since_recovery: 0,
            stall_last_received: 0,
            stall_last_rendered: 0,
            prev_tick_received: 0,
            stall_since_ms: 0,
            last_rx_activity_ms: 0,
        }
    }

    pub fn reset(
        &mut self,
        now_ms: i64,
        frames_received: u64,
        frames_rendered: u64,
        reset_consecutive: bool,
    ) {
        self.stall_since_ms = now_ms;
        self.stall_last_received = frames_received;
        self.stall_last_rendered = frames_rendered;
        self.prev_tick_received = frames_received;
        self.has_prev_tick = true;
        self.last_rx_activity_ms = 0;
        if reset_consecutive {
            self.consecutive_recoveries = 0;
            self.rendered_progress_since_recovery = 0;
            self.limit_logged = false;
        }
    }

    pub fn evaluate(
        &mut self,
        now_ms: i64,
        frames_received: u64,
        frames_rendered: u64,
    ) -> RenderStallDecision {
        if !self.has_prev_tick {
            self.reset(now_ms, frames_received, frames_rendered, false);
            return RenderStallDecision::None;
        }

        if frames_received < self.prev_tick_received {
            self.prev_tick_received = frames_received;
            self.stall_last_received = frames_received;
            self.last_rx_activity_ms = 0;
            self.stall_since_ms = now_ms;
        } else if frames_received > self.prev_tick_received {
            self.prev_tick_received = frames_received;
            self.last_rx_activity_ms = now_ms;
        }

        if frames_rendered != self.stall_last_rendered {
            if frames_rendered > self.stall_last_rendered {
                let delta = frames_rendered - self.stall_last_rendered;
                if self.consecutive_recoveries > 0 {
                    self.rendered_progress_since_recovery =
                        self.rendered_progress_since_recovery.saturating_add(delta);
                    if self.rendered_progress_since_recovery
                        >= RENDER_STALL_RESET_MIN_RENDERED_FRAMES
                    {
                        self.consecutive_recoveries = 0;
                        self.rendered_progress_since_recovery = 0;
                        self.limit_logged = false;
                    }
                }
            } else {
                self.rendered_progress_since_recovery = 0;
            }
            self.stall_last_rendered = frames_rendered;
            self.stall_last_received = frames_received;
            self.stall_since_ms = now_ms;
            return RenderStallDecision::None;
        }

        let has_recent_rx = self.last_rx_activity_ms > 0
            && now_ms >= self.last_rx_activity_ms
            && (now_ms - self.last_rx_activity_ms) <= RENDER_STALL_RECENT_RX_WINDOW_MS;
        if !has_recent_rx {
            self.stall_since_ms = now_ms;
            return RenderStallDecision::None;
        }

        if self.consecutive_recoveries >= MAX_CONSECUTIVE_RENDER_STALL_RECOVERIES {
            if !self.limit_logged {
                self.limit_logged = true;
                return RenderStallDecision::LimitReached;
            }
            return RenderStallDecision::None;
        }

        let threshold_ms = render_stall_timeout_ms_for_attempt(self.consecutive_recoveries);
        if now_ms >= self.stall_since_ms && (now_ms - self.stall_since_ms) >= threshold_ms {
            return RenderStallDecision::RecoverDecoder;
        }
        RenderStallDecision::None
    }

    pub fn note_recovery_triggered(
        &mut self,
        now_ms: i64,
        frames_received: u64,
        frames_rendered: u64,
    ) {
        if self.consecutive_recoveries < MAX_CONSECUTIVE_RENDER_STALL_RECOVERIES {
            self.consecutive_recoveries += 1;
        }
        self.rendered_progress_since_recovery = 0;
        self.stall_since_ms = now_ms;
        self.stall_last_received = frames_received;
        self.stall_last_rendered = frames_rendered;
        self.prev_tick_received = frames_received;
        self.has_prev_tick = true;
        self.last_rx_activity_ms = 0;
    }

    #[must_use]
    pub const fn consecutive_recoveries(&self) -> i32 {
        self.consecutive_recoveries
    }

    #[must_use]
    pub const fn rendered_progress_since_recovery(&self) -> u64 {
        self.rendered_progress_since_recovery
    }

    #[must_use]
    pub const fn limit_logged(&self) -> bool {
        self.limit_logged
    }

    #[must_use]
    pub const fn stall_since_ms(&self) -> i64 {
        self.stall_since_ms
    }

    #[must_use]
    pub const fn last_rx_activity_ms(&self) -> i64 {
        self.last_rx_activity_ms
    }

    #[must_use]
    pub const fn prev_tick_received(&self) -> u64 {
        self.prev_tick_received
    }

    #[must_use]
    pub const fn stall_last_received(&self) -> u64 {
        self.stall_last_received
    }

    #[must_use]
    pub const fn stall_last_rendered(&self) -> u64 {
        self.stall_last_rendered
    }
}

/// Output of [`evaluate_session_rebuild`] / [`evaluate_session_rebuild_with_max`].
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct SessionRebuildDecision {
    pub rebuild: bool,
    pub enter_disconnected_hold: bool,
    pub hit_limit: bool,
    pub next_rebuilds: i32,
    pub sleep_ms: i32,
}

/// Pure decision function for automatic terminal session rebuild accounting
/// using [`MAX_SESSION_REBUILDS`].
#[must_use]
pub const fn evaluate_session_rebuild(
    requested_rebuild: bool,
    enter_disconnected_hold: bool,
    is_io_failure: bool,
    user_initiated_reconnect: bool,
    hung_up: bool,
    stop_requested: bool,
    current_rebuilds: i32,
) -> SessionRebuildDecision {
    evaluate_session_rebuild_with_max(
        requested_rebuild,
        enter_disconnected_hold,
        is_io_failure,
        user_initiated_reconnect,
        hung_up,
        stop_requested,
        current_rebuilds,
        MAX_SESSION_REBUILDS,
    )
}

/// Pure decision function for automatic terminal session rebuild accounting
/// with an explicit `max_rebuilds` cap.
#[must_use]
#[allow(clippy::too_many_arguments)]
pub const fn evaluate_session_rebuild_with_max(
    requested_rebuild: bool,
    enter_disconnected_hold: bool,
    is_io_failure: bool,
    user_initiated_reconnect: bool,
    hung_up: bool,
    stop_requested: bool,
    current_rebuilds: i32,
    max_rebuilds: i32,
) -> SessionRebuildDecision {
    let mut out = SessionRebuildDecision {
        rebuild: requested_rebuild,
        enter_disconnected_hold,
        hit_limit: false,
        next_rebuilds: current_rebuilds,
        sleep_ms: 0,
    };

    if hung_up || stop_requested {
        out.rebuild = false;
        out.enter_disconnected_hold = false;
        return out;
    }

    if !out.rebuild {
        return out;
    }

    if user_initiated_reconnect {
        out.sleep_ms = 0;
        return out;
    }

    if current_rebuilds.saturating_add(1) > max_rebuilds {
        out.hit_limit = true;
        out.enter_disconnected_hold = true;
        out.rebuild = false;
        out.next_rebuilds = current_rebuilds;
        return out;
    }

    out.next_rebuilds = current_rebuilds + 1;
    out.sleep_ms = if is_io_failure { 300 } else { 400 };
    out
}
