//! Unified 3-finger / 4-finger gesture state machine for macOS and Windows.
//!
//! Exposed over a panic-safe, callback-free C-ABI (`dm_gesture_*`).

use std::ptr;

pub const DM_GESTURE_MODE_THREE_OR_FOUR: i32 = 0;
pub const DM_GESTURE_MODE_THREE_ONLY: i32 = 1;
pub const DM_GESTURE_MODE_FOUR_ONLY: i32 = 2;

pub const DM_GESTURE_DIR_NONE: i32 = 0;
pub const DM_GESTURE_DIR_UP: i32 = 1;
pub const DM_GESTURE_DIR_DOWN: i32 = 2;
pub const DM_GESTURE_DIR_LEFT: i32 = 3;
pub const DM_GESTURE_DIR_RIGHT: i32 = 4;

pub const DM_GESTURE_ACTION_NONE: i32 = 0;
pub const DM_GESTURE_ACTION_PENDING: i32 = 1;
pub const DM_GESTURE_ACTION_COOLDOWN: i32 = 2;
pub const DM_GESTURE_ACTION_THREE_FINGER_DRAG_BEGIN: i32 = 3;
pub const DM_GESTURE_ACTION_THREE_FINGER_DRAG_MOVE: i32 = 4;
pub const DM_GESTURE_ACTION_THREE_FINGER_DRAG_END: i32 = 5;
pub const DM_GESTURE_ACTION_SHORTCUT: i32 = 6;
pub const DM_GESTURE_ACTION_THREE_FINGER_TAP: i32 = 7;

const THREE_FINGER_TAP_MAX_DURATION_US: u64 = 320_000;
const THREE_FINGER_TAP_MAX_TRAVEL_MM: f64 = 4.5;
const THREE_FINGER_TAP_MAX_TRAVEL_NORM: f64 = 0.025;

pub const DM_GESTURE_SHORTCUT_NONE: i32 = 0;
/// macOS Mission Control / Windows Task View (swipe up).
pub const DM_GESTURE_SHORTCUT_OVERVIEW: i32 = 1;
/// macOS App Expose / Windows Show Desktop (swipe down).
pub const DM_GESTURE_SHORTCUT_EXPOSE_OR_DESKTOP: i32 = 2;
/// macOS Space Left / Windows Previous Desktop.
pub const DM_GESTURE_SHORTCUT_PREV_WORKSPACE: i32 = 3;
/// macOS Space Right / Windows Next Desktop.
pub const DM_GESTURE_SHORTCUT_NEXT_WORKSPACE: i32 = 4;
/// Windows 3-finger Alt+Tab forward.
pub const DM_GESTURE_SHORTCUT_ALT_TAB_NEXT: i32 = 5;
/// Windows 3-finger Shift+Alt+Tab reverse.
pub const DM_GESTURE_SHORTCUT_ALT_TAB_PREV: i32 = 6;

#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct DmGestureConfig {
    /// One of `DM_GESTURE_MODE_*`.
    pub mode: i32,
    /// Non-zero to enable 3-finger drag.
    pub enable_three_finger_drag: u8,
    /// Non-zero to implicitly enable 3-finger drag when `use_physical_mm != 0`
    /// and `mode == DM_GESTURE_MODE_FOUR_ONLY` (Windows TrackpadEngine behavior).
    pub implicit_three_finger_drag_in_four_mode: u8,
    /// Non-zero to map 3-finger horizontal swipes in physical-mm mode to Alt+Tab.
    pub three_finger_alt_tab: u8,
    /// Non-zero to evaluate thresholds in physical mm rather than normalized [0, 1] coords.
    pub use_physical_mm: u8,
    /// Non-zero to invert horizontal workspace swipes (dx > 0 -> prev, dx < 0 -> next).
    pub invert_horizontal_swipe: u8,
    /// Non-zero to hold 3-finger swipes inside the stabilization window when 4-finger upgrade
    /// is allowed (macOS behavior). When 0, only 3-finger drag waits (Windows behavior).
    pub stabilize_three_finger_swipes: u8,
    /// Non-zero to immediately reject disallowed 4-finger landings into cooldown (macOS behavior).
    pub reject_four_finger_into_cooldown: u8,
    /// Non-zero to recognize quick stationary 3-finger taps as `DM_GESTURE_ACTION_THREE_FINGER_TAP`.
    pub enable_three_finger_tap: u8,
    /// Stabilization window in microseconds (default: 45_000 us = 45 ms).
    pub stabilization_window_us: u64,
    /// Swipe threshold in normalized coordinates (default: 0.06 macOS / 0.055 Windows).
    pub norm_swipe_threshold: f64,
    /// Drag start deadzone in normalized coordinates (default: 0.004 macOS / 0.008 Windows).
    pub norm_drag_start_threshold: f64,
    /// Axis dominance ratio for normalized swipes (default: 1.0 macOS / 1.2 Windows).
    pub norm_axis_dominance_ratio: f64,
    /// Vertical swipe threshold in mm (default: 18.0).
    pub mm_vertical_threshold: f64,
    /// Horizontal swipe threshold in mm (default: 22.0).
    pub mm_horizontal_threshold: f64,
    /// Drag start threshold in mm (default: 2.0).
    pub mm_drag_start_threshold: f64,
}

impl Default for DmGestureConfig {
    fn default() -> Self {
        Self {
            mode: DM_GESTURE_MODE_THREE_OR_FOUR,
            enable_three_finger_drag: 0,
            implicit_three_finger_drag_in_four_mode: 1,
            three_finger_alt_tab: 0,
            use_physical_mm: 0,
            invert_horizontal_swipe: 1,
            stabilize_three_finger_swipes: 1,
            reject_four_finger_into_cooldown: 1,
            enable_three_finger_tap: 0,
            stabilization_window_us: 45_000,
            norm_swipe_threshold: 0.06,
            norm_drag_start_threshold: 0.004,
            norm_axis_dominance_ratio: 1.0,
            mm_vertical_threshold: 18.0,
            mm_horizontal_threshold: 22.0,
            mm_drag_start_threshold: 2.0,
        }
    }
}

impl DmGestureConfig {
    pub fn sanitized(mut self) -> Self {
        if self.mode != DM_GESTURE_MODE_THREE_ONLY && self.mode != DM_GESTURE_MODE_FOUR_ONLY {
            self.mode = DM_GESTURE_MODE_THREE_OR_FOUR;
        }
        if !self.norm_swipe_threshold.is_finite() || self.norm_swipe_threshold <= 0.0 {
            self.norm_swipe_threshold = 0.06;
        }
        if !self.norm_drag_start_threshold.is_finite() || self.norm_drag_start_threshold < 0.0 {
            self.norm_drag_start_threshold = 0.004;
        }
        if !self.norm_axis_dominance_ratio.is_finite() || self.norm_axis_dominance_ratio < 1.0 {
            self.norm_axis_dominance_ratio = 1.0;
        }
        if !self.mm_vertical_threshold.is_finite() || self.mm_vertical_threshold <= 0.0 {
            self.mm_vertical_threshold = 18.0;
        }
        if !self.mm_horizontal_threshold.is_finite() || self.mm_horizontal_threshold <= 0.0 {
            self.mm_horizontal_threshold = 22.0;
        }
        if !self.mm_drag_start_threshold.is_finite() || self.mm_drag_start_threshold < 0.0 {
            self.mm_drag_start_threshold = 2.0;
        }
        self
    }

    #[inline]
    pub fn allows_three_finger_drag(&self) -> bool {
        self.enable_three_finger_drag != 0
            || (self.implicit_three_finger_drag_in_four_mode != 0
                && self.use_physical_mm != 0
                && self.mode == DM_GESTURE_MODE_FOUR_ONLY)
    }

    #[inline]
    pub fn allows_four_finger_gesture(&self) -> bool {
        self.mode == DM_GESTURE_MODE_FOUR_ONLY || self.mode == DM_GESTURE_MODE_THREE_OR_FOUR
    }

    #[inline]
    pub fn allows_system_shortcut_for(&self, finger_count: i32) -> bool {
        if finger_count == 3 {
            if self.allows_three_finger_drag() {
                return false;
            }
            self.mode == DM_GESTURE_MODE_THREE_ONLY || self.mode == DM_GESTURE_MODE_THREE_OR_FOUR
        } else if finger_count >= 4 {
            self.allows_four_finger_gesture()
        } else {
            false
        }
    }
}

#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct DmGestureTouchEvent {
    pub contact_count: i32,
    pub allow_three_finger_drag: u8,
    pub suppressed: u8,
    pub _reserved: [u8; 2],
    pub centroid_x: f64,
    pub centroid_y: f64,
    pub width_mm: f64,
    pub height_mm: f64,
    pub timestamp_us: u64,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct DmGestureAction {
    /// One of `DM_GESTURE_ACTION_*`.
    pub kind: i32,
    /// One of `DM_GESTURE_DIR_*`.
    pub direction: i32,
    /// One of `DM_GESTURE_SHORTCUT_*`.
    pub shortcut: i32,
    /// Effective finger count when action fired (3 or 4).
    pub finger_count: i32,
    pub drag_dx_norm: f64,
    pub drag_dy_norm: f64,
    pub drag_dx_mm: f64,
    pub drag_dy_mm: f64,
    pub dt_s: f64,
    pub entered_cooldown: u8,
    pub _reserved: [u8; 7],
}

impl Default for DmGestureAction {
    fn default() -> Self {
        Self {
            kind: DM_GESTURE_ACTION_NONE,
            direction: DM_GESTURE_DIR_NONE,
            shortcut: DM_GESTURE_SHORTCUT_NONE,
            finger_count: 0,
            drag_dx_norm: 0.0,
            drag_dy_norm: 0.0,
            drag_dx_mm: 0.0,
            drag_dy_mm: 0.0,
            dt_s: 0.0,
            entered_cooldown: 0,
            _reserved: [0; 7],
        }
    }
}

/// Stateful 3-finger / 4-finger gesture router.
pub struct DmMultiFingerRouter {
    config: DmGestureConfig,
    tracking: bool,
    cooldown: bool,
    dragging: bool,
    triggered: bool,
    three_tap_eligible: bool,
    pending_three_tap: bool,
    three_tap_start_us: u64,
    stabilization_start_us: u64,
    prev_time_us: u64,
    peak_finger_count: i32,
    start_x: f64,
    start_y: f64,
    last_x: f64,
    last_y: f64,
}

impl DmMultiFingerRouter {
    pub fn new(config: DmGestureConfig) -> Self {
        Self {
            config: config.sanitized(),
            tracking: false,
            cooldown: false,
            dragging: false,
            triggered: false,
            three_tap_eligible: false,
            pending_three_tap: false,
            three_tap_start_us: 0,
            stabilization_start_us: 0,
            prev_time_us: 0,
            peak_finger_count: 0,
            start_x: 0.0,
            start_y: 0.0,
            last_x: 0.0,
            last_y: 0.0,
        }
    }

    pub fn config(&self) -> DmGestureConfig {
        self.config
    }

    pub fn set_config(&mut self, config: DmGestureConfig) {
        self.config = config.sanitized();
    }

    pub fn is_active(&self) -> bool {
        self.tracking || self.dragging
    }

    pub fn is_dragging(&self) -> bool {
        self.dragging
    }

    pub fn is_in_cooldown(&self) -> bool {
        self.cooldown
    }

    pub fn is_triggered(&self) -> bool {
        self.triggered
    }

    pub fn active_finger_count(&self) -> i32 {
        self.peak_finger_count
    }

    /// Returns true when NativeTouch should relinquish kernel contacts to this router.
    pub fn should_intercept_native_touch(&self, finger_count: i32) -> bool {
        if finger_count < 3 {
            return false;
        }
        if self.tracking || self.dragging || self.cooldown {
            return true;
        }
        match self.config.mode {
            DM_GESTURE_MODE_THREE_OR_FOUR => true,
            DM_GESTURE_MODE_THREE_ONLY => finger_count == 3,
            DM_GESTURE_MODE_FOUR_ONLY => {
                finger_count >= 4
                    || (finger_count == 3 && self.config.enable_three_finger_drag != 0)
            }
            _ => false,
        }
    }

    /// Resets internal gesture state. Returns true if a 3-finger drag was active
    /// so the caller can release the primary button.
    pub fn reset(&mut self) -> bool {
        let was_dragging = self.dragging;
        self.tracking = false;
        self.cooldown = false;
        self.dragging = false;
        self.triggered = false;
        self.three_tap_eligible = false;
        self.pending_three_tap = false;
        self.three_tap_start_us = 0;
        self.stabilization_start_us = 0;
        self.prev_time_us = 0;
        self.peak_finger_count = 0;
        self.start_x = 0.0;
        self.start_y = 0.0;
        self.last_x = 0.0;
        self.last_y = 0.0;
        was_dragging
    }

    fn should_emit_three_finger_tap(&self, end_time_us: u64) -> bool {
        if self.config.enable_three_finger_tap == 0 || self.dragging {
            return false;
        }
        let eligible_now = self.tracking
            && !self.triggered
            && self.three_tap_eligible
            && self.peak_finger_count == 3;
        if !(eligible_now || self.pending_three_tap) {
            return false;
        }
        let effective_end = if end_time_us >= self.three_tap_start_us {
            end_time_us
        } else {
            self.prev_time_us
        };
        effective_end.saturating_sub(self.three_tap_start_us) <= THREE_FINGER_TAP_MAX_DURATION_US
    }

    /// Handles contact count dropping below 3 (or 0).
    pub fn end_or_drop(&mut self, remaining_fingers: i32) -> DmGestureAction {
        let mut action = DmGestureAction::default();
        let was_dragging = self.dragging;
        let was_active = self.tracking || self.dragging;
        let keep_pending_tap = was_active
            && !was_dragging
            && !self.triggered
            && self.three_tap_eligible
            && self.peak_finger_count == 3
            && self.config.enable_three_finger_tap != 0;
        if was_dragging {
            self.dragging = false;
            action.kind = DM_GESTURE_ACTION_THREE_FINGER_DRAG_END;
            action.finger_count = 3;
        }
        if remaining_fingers <= 0 {
            if !was_dragging && self.should_emit_three_finger_tap(self.prev_time_us) {
                action.kind = DM_GESTURE_ACTION_THREE_FINGER_TAP;
                action.finger_count = 3;
            }
            self.reset();
        } else if was_active {
            self.tracking = false;
            self.cooldown = true;
            self.three_tap_eligible = false;
            self.pending_three_tap = keep_pending_tap;
            action.entered_cooldown = 1;
            if action.kind == DM_GESTURE_ACTION_NONE {
                action.kind = DM_GESTURE_ACTION_COOLDOWN;
            }
        }
        action
    }

    /// Processes a single multi-finger frame and returns the resulting action.
    pub fn process_event(&mut self, ev: &DmGestureTouchEvent) -> DmGestureAction {
        let mut action = DmGestureAction::default();

        if ev.contact_count <= 0 {
            let emit_tap = ev.suppressed == 0 && self.should_emit_three_finger_tap(ev.timestamp_us);
            if self.reset() {
                action.kind = DM_GESTURE_ACTION_THREE_FINGER_DRAG_END;
                action.finger_count = 3;
            } else if emit_tap {
                action.kind = DM_GESTURE_ACTION_THREE_FINGER_TAP;
                action.finger_count = 3;
            }
            return action;
        }

        if ev.suppressed != 0 {
            self.three_tap_eligible = false;
            self.pending_three_tap = false;
            if self.dragging {
                self.dragging = false;
                self.tracking = true;
                self.triggered = true;
                self.cooldown = true;
                action.kind = DM_GESTURE_ACTION_THREE_FINGER_DRAG_END;
                action.finger_count = 3;
                action.entered_cooldown = 1;
            } else if ev.contact_count >= 3 {
                self.tracking = true;
                self.triggered = true;
                self.cooldown = true;
                action.kind = DM_GESTURE_ACTION_COOLDOWN;
                action.entered_cooldown = 1;
            } else {
                return self.end_or_drop(ev.contact_count);
            }
            return action;
        }

        if self.cooldown || self.triggered {
            if ev.contact_count >= 4 {
                self.three_tap_eligible = false;
                self.pending_three_tap = false;
            }
            action.kind = DM_GESTURE_ACTION_COOLDOWN;
            action.entered_cooldown = 1;
            return action;
        }

        if ev.contact_count < 3 {
            return self.end_or_drop(ev.contact_count);
        }

        if !ev.centroid_x.is_finite() || !ev.centroid_y.is_finite() {
            return action;
        }

        let width_mm = if ev.width_mm.is_finite() && ev.width_mm > 0.0 {
            ev.width_mm
        } else {
            120.0
        };
        let height_mm = if ev.height_mm.is_finite() && ev.height_mm > 0.0 {
            ev.height_mm
        } else {
            72.0
        };

        let cx = ev.centroid_x;
        let cy = ev.centroid_y;
        let now_us = ev.timestamp_us;

        // If already in 3-finger drag:
        if self.dragging {
            if ev.contact_count == 3 {
                let dt =
                    (now_us.saturating_sub(self.prev_time_us) as f64 * 1.0e-6).clamp(0.001, 0.1);
                let dx_norm = cx - self.last_x;
                let dy_norm = cy - self.last_y;
                self.last_x = cx;
                self.last_y = cy;
                self.prev_time_us = now_us;
                action.kind = DM_GESTURE_ACTION_THREE_FINGER_DRAG_MOVE;
                action.finger_count = 3;
                action.drag_dx_norm = dx_norm;
                action.drag_dy_norm = dy_norm;
                action.drag_dx_mm = dx_norm * width_mm;
                action.drag_dy_mm = dy_norm * height_mm;
                action.dt_s = dt;
                return action;
            }
            // Finger count changed away from 3 (e.g. 4th finger landed): cleanly end drag.
            self.dragging = false;
            self.tracking = false;
            self.cooldown = true;
            action.kind = DM_GESTURE_ACTION_THREE_FINGER_DRAG_END;
            action.finger_count = 3;
            action.entered_cooldown = 1;
            return action;
        }

        if !self.tracking {
            if ev.contact_count >= 4
                && !self.config.allows_four_finger_gesture()
                && self.config.reject_four_finger_into_cooldown != 0
            {
                self.cooldown = true;
                self.tracking = false;
                self.three_tap_eligible = false;
                self.pending_three_tap = false;
                action.kind = DM_GESTURE_ACTION_COOLDOWN;
                action.entered_cooldown = 1;
                return action;
            }
            self.tracking = true;
            self.stabilization_start_us = now_us;
            self.prev_time_us = now_us;
            self.peak_finger_count = ev.contact_count;
            self.three_tap_eligible =
                ev.contact_count == 3 && self.config.enable_three_finger_tap != 0;
            self.pending_three_tap = false;
            self.three_tap_start_us = now_us;
            self.start_x = cx;
            self.start_y = cy;
            self.last_x = cx;
            self.last_y = cy;
            if ev.contact_count == 3 && self.config.allows_four_finger_gesture() {
                action.kind = DM_GESTURE_ACTION_PENDING;
                action.finger_count = 3;
            }
            return action;
        }

        // Handle finger count changes while tracking (not yet dragging).
        if ev.contact_count > self.peak_finger_count {
            self.peak_finger_count = ev.contact_count;
            if self.peak_finger_count >= 4 {
                self.three_tap_eligible = false;
                self.pending_three_tap = false;
            }
            self.start_x = cx;
            self.start_y = cy;
            self.last_x = cx;
            self.last_y = cy;
            self.prev_time_us = now_us;
            if ev.contact_count >= 4
                && !self.config.allows_four_finger_gesture()
                && self.config.reject_four_finger_into_cooldown != 0
            {
                self.cooldown = true;
                self.tracking = false;
                action.kind = DM_GESTURE_ACTION_COOLDOWN;
                action.entered_cooldown = 1;
                return action;
            }
            action.kind = DM_GESTURE_ACTION_PENDING;
            action.finger_count = ev.contact_count;
            return action;
        }

        if ev.contact_count < self.peak_finger_count {
            // Finger count dropped (e.g. 4 -> 3 while lifting): enter cooldown so no
            // secondary 3-finger gesture fires on the way up.
            self.three_tap_eligible = false;
            self.pending_three_tap = false;
            self.tracking = false;
            self.cooldown = true;
            action.kind = DM_GESTURE_ACTION_COOLDOWN;
            action.entered_cooldown = 1;
            return action;
        }

        let dt = (now_us.saturating_sub(self.prev_time_us) as f64 * 1.0e-6).clamp(0.001, 0.1);
        let step_dx_norm = cx - self.last_x;
        let step_dy_norm = cy - self.last_y;
        let step_dx_mm = step_dx_norm * width_mm;
        let step_dy_mm = step_dy_norm * height_mm;
        self.last_x = cx;
        self.last_y = cy;
        self.prev_time_us = now_us;

        let total_dx_norm = cx - self.start_x;
        let total_dy_norm = cy - self.start_y;
        let total_dx_mm = total_dx_norm * width_mm;
        let total_dy_mm = total_dy_norm * height_mm;
        if self.three_tap_eligible {
            let exceeded_tap_tol = if self.config.use_physical_mm != 0 {
                total_dx_mm.hypot(total_dy_mm) > THREE_FINGER_TAP_MAX_TRAVEL_MM
            } else {
                total_dx_norm.hypot(total_dy_norm) > THREE_FINGER_TAP_MAX_TRAVEL_NORM
            };
            if exceeded_tap_tol {
                self.three_tap_eligible = false;
                self.pending_three_tap = false;
            }
        }
        let elapsed_us = now_us.saturating_sub(self.stabilization_start_us);
        let in_stabilization = self.peak_finger_count == 3
            && self.config.allows_four_finger_gesture()
            && elapsed_us < self.config.stabilization_window_us;

        let effective_count = if self.peak_finger_count >= 4 { 4 } else { 3 };

        // 3-finger drag path (always gated behind stabilization window when 4-finger upgrade is allowed).
        if effective_count == 3
            && self.config.allows_three_finger_drag()
            && ev.allow_three_finger_drag != 0
        {
            if in_stabilization {
                action.kind = DM_GESTURE_ACTION_PENDING;
                action.finger_count = 3;
                return action;
            }
            let exceeded = if self.config.use_physical_mm != 0 {
                total_dx_mm.hypot(total_dy_mm) >= self.config.mm_drag_start_threshold
            } else {
                total_dx_norm.hypot(total_dy_norm) >= self.config.norm_drag_start_threshold
            };
            if exceeded {
                self.dragging = true;
                self.three_tap_eligible = false;
                self.pending_three_tap = false;
                action.kind = DM_GESTURE_ACTION_THREE_FINGER_DRAG_BEGIN;
                action.finger_count = 3;
                action.drag_dx_norm = step_dx_norm;
                action.drag_dy_norm = step_dy_norm;
                action.drag_dx_mm = step_dx_mm;
                action.drag_dy_mm = step_dy_mm;
                action.dt_s = dt;
            } else {
                action.kind = DM_GESTURE_ACTION_PENDING;
                action.finger_count = 3;
            }
            return action;
        }

        // System shortcut path.
        if in_stabilization && self.config.stabilize_three_finger_swipes != 0 {
            action.kind = DM_GESTURE_ACTION_PENDING;
            action.finger_count = 3;
            return action;
        }

        if !self.config.allows_system_shortcut_for(effective_count) {
            action.kind = DM_GESTURE_ACTION_PENDING;
            action.finger_count = effective_count;
            return action;
        }

        if self.config.use_physical_mm != 0 {
            let abs_x = total_dx_mm.abs();
            let abs_y = total_dy_mm.abs();
            if abs_y >= abs_x {
                if total_dy_mm < -self.config.mm_vertical_threshold {
                    return self.fire_shortcut(
                        DM_GESTURE_DIR_UP,
                        DM_GESTURE_SHORTCUT_OVERVIEW,
                        effective_count,
                    );
                }
                if total_dy_mm > self.config.mm_vertical_threshold {
                    return self.fire_shortcut(
                        DM_GESTURE_DIR_DOWN,
                        DM_GESTURE_SHORTCUT_EXPOSE_OR_DESKTOP,
                        effective_count,
                    );
                }
            } else if total_dx_mm < -self.config.mm_horizontal_threshold {
                let shortcut = if self.config.three_finger_alt_tab != 0 && effective_count == 3 {
                    DM_GESTURE_SHORTCUT_ALT_TAB_PREV
                } else if self.config.invert_horizontal_swipe != 0 {
                    DM_GESTURE_SHORTCUT_NEXT_WORKSPACE
                } else {
                    DM_GESTURE_SHORTCUT_PREV_WORKSPACE
                };
                return self.fire_shortcut(DM_GESTURE_DIR_LEFT, shortcut, effective_count);
            } else if total_dx_mm > self.config.mm_horizontal_threshold {
                let shortcut = if self.config.three_finger_alt_tab != 0 && effective_count == 3 {
                    DM_GESTURE_SHORTCUT_ALT_TAB_NEXT
                } else if self.config.invert_horizontal_swipe != 0 {
                    DM_GESTURE_SHORTCUT_PREV_WORKSPACE
                } else {
                    DM_GESTURE_SHORTCUT_NEXT_WORKSPACE
                };
                return self.fire_shortcut(DM_GESTURE_DIR_RIGHT, shortcut, effective_count);
            }
            action.kind = DM_GESTURE_ACTION_PENDING;
            action.finger_count = effective_count;
            return action;
        }

        let abs_x = total_dx_norm.abs();
        let abs_y = total_dy_norm.abs();
        let ratio = self.config.norm_axis_dominance_ratio;
        let thresh = self.config.norm_swipe_threshold;
        if abs_y >= thresh && abs_y >= abs_x * ratio {
            let (dir, shortcut) = if total_dy_norm < 0.0 {
                (DM_GESTURE_DIR_UP, DM_GESTURE_SHORTCUT_OVERVIEW)
            } else {
                (DM_GESTURE_DIR_DOWN, DM_GESTURE_SHORTCUT_EXPOSE_OR_DESKTOP)
            };
            return self.fire_shortcut(dir, shortcut, effective_count);
        }
        if abs_x >= thresh && abs_x >= abs_y * ratio {
            let (dir, shortcut) = if total_dx_norm < 0.0 {
                (
                    DM_GESTURE_DIR_LEFT,
                    if self.config.invert_horizontal_swipe != 0 {
                        DM_GESTURE_SHORTCUT_NEXT_WORKSPACE
                    } else {
                        DM_GESTURE_SHORTCUT_PREV_WORKSPACE
                    },
                )
            } else {
                (
                    DM_GESTURE_DIR_RIGHT,
                    if self.config.invert_horizontal_swipe != 0 {
                        DM_GESTURE_SHORTCUT_PREV_WORKSPACE
                    } else {
                        DM_GESTURE_SHORTCUT_NEXT_WORKSPACE
                    },
                )
            };
            return self.fire_shortcut(dir, shortcut, effective_count);
        }
        action.kind = DM_GESTURE_ACTION_PENDING;
        action.finger_count = effective_count;
        action
    }

    fn fire_shortcut(
        &mut self,
        direction: i32,
        shortcut: i32,
        finger_count: i32,
    ) -> DmGestureAction {
        self.triggered = true;
        self.cooldown = true;
        self.tracking = false;
        self.three_tap_eligible = false;
        self.pending_three_tap = false;
        DmGestureAction {
            kind: DM_GESTURE_ACTION_SHORTCUT,
            direction,
            shortcut,
            finger_count,
            entered_cooldown: 1,
            ..DmGestureAction::default()
        }
    }
}

/// Returns the default `DmGestureConfig`.
#[no_mangle]
pub extern "C" fn dm_gesture_config_default() -> DmGestureConfig {
    DmGestureConfig::default()
}

/// Resolves macOS `.auto` multi-finger policy from system trackpad preferences.
///
/// Writes `DM_GESTURE_MODE_*` to `*out_mode` and `0/1` to `*out_three_finger_drag`
/// when non-NULL.
///
/// # Safety
/// Any non-NULL output pointer must be properly aligned and writable.
#[no_mangle]
pub unsafe extern "C" fn dm_gesture_resolve_mac_auto(
    three_finger_drag: u8,
    three_finger_vert_swipe: i32,
    four_finger_vert_swipe: i32,
    three_finger_horiz_swipe: i32,
    four_finger_horiz_swipe: i32,
    out_mode: *mut i32,
    out_three_finger_drag: *mut u8,
) {
    let vert_four_only = three_finger_vert_swipe == 0 && four_finger_vert_swipe > 0;
    let horiz_four_only = three_finger_horiz_swipe == 0 && four_finger_horiz_swipe > 0;
    let prefers_four = three_finger_drag != 0 || vert_four_only || horiz_four_only;
    let mode = if prefers_four {
        DM_GESTURE_MODE_FOUR_ONLY
    } else {
        DM_GESTURE_MODE_THREE_OR_FOUR
    };
    let drag = u8::from(prefers_four);
    if !out_mode.is_null() {
        ptr::write(out_mode, mode);
    }
    if !out_three_finger_drag.is_null() {
        ptr::write(out_three_finger_drag, drag);
    }
}

/// Allocates a new `DmMultiFingerRouter`. Uses defaults when `cfg` is NULL.
///
/// # Safety
/// If `cfg` is non-NULL, it must point to an initialized `DmGestureConfig`.
#[no_mangle]
pub unsafe extern "C" fn dm_gesture_router_create(
    cfg: *const DmGestureConfig,
) -> *mut DmMultiFingerRouter {
    let config = if cfg.is_null() {
        DmGestureConfig::default()
    } else {
        *cfg
    };
    Box::into_raw(Box::new(DmMultiFingerRouter::new(config)))
}

/// Frees a `DmMultiFingerRouter` created by `dm_gesture_router_create`.
///
/// # Safety
/// `router` must be NULL or a live pointer returned by `dm_gesture_router_create`
/// that has not already been destroyed.
#[no_mangle]
pub unsafe extern "C" fn dm_gesture_router_destroy(router: *mut DmMultiFingerRouter) {
    if !router.is_null() {
        drop(Box::from_raw(router));
    }
}

/// Updates configuration on an existing `DmMultiFingerRouter`.
///
/// # Safety
/// Any non-NULL pointer must be valid and properly aligned.
#[no_mangle]
pub unsafe extern "C" fn dm_gesture_router_set_config(
    router: *mut DmMultiFingerRouter,
    cfg: *const DmGestureConfig,
) {
    if router.is_null() || cfg.is_null() {
        return;
    }
    (*router).set_config(*cfg);
}

/// Resets internal state. Returns 1 if a 3-finger drag was active and the caller
/// should emit a button-up event, 0 otherwise.
///
/// # Safety
/// `router` must be NULL or a valid `DmMultiFingerRouter` pointer.
#[no_mangle]
pub unsafe extern "C" fn dm_gesture_router_reset(router: *mut DmMultiFingerRouter) -> u8 {
    if router.is_null() {
        return 0;
    }
    u8::from((*router).reset())
}

/// Returns 1 if the router should intercept kernel NativeTouch contacts for `finger_count`.
///
/// # Safety
/// `router` must be NULL or a valid `DmMultiFingerRouter` pointer.
#[no_mangle]
pub unsafe extern "C" fn dm_gesture_router_should_intercept(
    router: *const DmMultiFingerRouter,
    finger_count: i32,
) -> u8 {
    if router.is_null() {
        return 0;
    }
    u8::from((*router).should_intercept_native_touch(finger_count))
}

/// Returns 1 if the router is currently tracking or dragging.
///
/// # Safety
/// `router` must be NULL or a valid `DmMultiFingerRouter` pointer.
#[no_mangle]
pub unsafe extern "C" fn dm_gesture_router_is_active(router: *const DmMultiFingerRouter) -> u8 {
    if router.is_null() {
        return 0;
    }
    u8::from((*router).is_active())
}

/// Returns 1 if a 3-finger drag is currently active.
///
/// # Safety
/// `router` must be NULL or a valid `DmMultiFingerRouter` pointer.
#[no_mangle]
pub unsafe extern "C" fn dm_gesture_router_is_dragging(router: *const DmMultiFingerRouter) -> u8 {
    if router.is_null() {
        return 0;
    }
    u8::from((*router).is_dragging())
}

/// Returns 1 if the router is waiting for all contacts to lift before accepting a new gesture.
///
/// # Safety
/// `router` must be NULL or a valid `DmMultiFingerRouter` pointer.
#[no_mangle]
pub unsafe extern "C" fn dm_gesture_router_is_cooldown(router: *const DmMultiFingerRouter) -> u8 {
    if router.is_null() {
        return 0;
    }
    u8::from((*router).is_in_cooldown())
}

/// Processes a multi-finger event and writes the resulting action (if not `NONE`)
/// into `out_actions` (up to `out_cap`). Returns the total action count (0 or 1).
///
/// # Safety
/// Any non-NULL pointer must be valid, properly aligned, and (for `out_actions`)
/// writable for at least `out_cap` elements.
#[no_mangle]
pub unsafe extern "C" fn dm_gesture_router_process_event(
    router: *mut DmMultiFingerRouter,
    ev: *const DmGestureTouchEvent,
    out_actions: *mut DmGestureAction,
    out_cap: usize,
) -> usize {
    if router.is_null() || ev.is_null() {
        return 0;
    }
    let action = (*router).process_event(&*ev);
    if action.kind == DM_GESTURE_ACTION_NONE {
        return 0;
    }
    if !out_actions.is_null() && out_cap > 0 {
        ptr::write(out_actions, action);
    }
    1
}

/// Ends or drops a multi-finger gesture when contact count falls below 3.
/// Writes `THREE_FINGER_DRAG_END` or `COOLDOWN` into `out_actions` if non-empty.
/// Returns the total action count (0 or 1).
///
/// # Safety
/// Any non-NULL pointer must be valid, properly aligned, and (for `out_actions`)
/// writable for at least `out_cap` elements.
#[no_mangle]
pub unsafe extern "C" fn dm_gesture_router_end_or_drop(
    router: *mut DmMultiFingerRouter,
    remaining_fingers: i32,
    out_actions: *mut DmGestureAction,
    out_cap: usize,
) -> usize {
    if router.is_null() {
        return 0;
    }
    let action = (*router).end_or_drop(remaining_fingers);
    if action.kind == DM_GESTURE_ACTION_NONE {
        return 0;
    }
    if !out_actions.is_null() && out_cap > 0 {
        ptr::write(out_actions, action);
    }
    1
}

#[cfg(test)]
mod tests {
    use super::*;

    fn ev(count: i32, x: f64, y: f64, t_us: u64) -> DmGestureTouchEvent {
        DmGestureTouchEvent {
            contact_count: count,
            allow_three_finger_drag: 1,
            suppressed: 0,
            _reserved: [0; 2],
            centroid_x: x,
            centroid_y: y,
            width_mm: 120.0,
            height_mm: 72.0,
            timestamp_us: t_us,
        }
    }

    #[test]
    fn mac_auto_policy_resolution() {
        let mut mode = -1;
        let mut drag = 99;
        unsafe {
            dm_gesture_resolve_mac_auto(1, 2, 2, 2, 2, &mut mode, &mut drag);
        }
        assert_eq!(mode, DM_GESTURE_MODE_FOUR_ONLY);
        assert_eq!(drag, 1);

        unsafe {
            dm_gesture_resolve_mac_auto(0, 0, 2, 2, 2, &mut mode, &mut drag);
        }
        assert_eq!(mode, DM_GESTURE_MODE_FOUR_ONLY);
        assert_eq!(drag, 1);

        unsafe {
            dm_gesture_resolve_mac_auto(0, 2, 2, 2, 2, &mut mode, &mut drag);
        }
        assert_eq!(mode, DM_GESTURE_MODE_THREE_OR_FOUR);
        assert_eq!(drag, 0);
    }

    #[test]
    fn stabilization_window_upgrades_three_to_four_without_drag() {
        let cfg = DmGestureConfig {
            mode: DM_GESTURE_MODE_FOUR_ONLY,
            enable_three_finger_drag: 1,
            ..DmGestureConfig::default()
        };
        let mut router = DmMultiFingerRouter::new(cfg);

        assert_eq!(
            router.process_event(&ev(3, 0.5, 0.6, 1_000_000)).kind,
            DM_GESTURE_ACTION_PENDING
        );
        assert_eq!(
            router.process_event(&ev(3, 0.5, 0.58, 1_015_000)).kind,
            DM_GESTURE_ACTION_PENDING
        );
        assert!(!router.is_dragging());

        // 4th finger lands at +20ms -> upgrades smoothly to 4-finger swipe.
        assert_eq!(
            router.process_event(&ev(4, 0.5, 0.58, 1_020_000)).kind,
            DM_GESTURE_ACTION_PENDING
        );
        let swipe = router.process_event(&ev(4, 0.5, 0.45, 1_050_000));
        assert_eq!(swipe.kind, DM_GESTURE_ACTION_SHORTCUT);
        assert_eq!(swipe.direction, DM_GESTURE_DIR_UP);
        assert_eq!(swipe.shortcut, DM_GESTURE_SHORTCUT_OVERVIEW);
        assert_eq!(swipe.finger_count, 4);

        // Sequential 4->3->2->1->0 lift stays in cooldown until 0.
        assert_eq!(
            router.process_event(&ev(3, 0.5, 0.30, 1_060_000)).kind,
            DM_GESTURE_ACTION_COOLDOWN
        );
        assert_eq!(
            router.process_event(&ev(2, 0.5, 0.30, 1_070_000)).kind,
            DM_GESTURE_ACTION_COOLDOWN
        );
        assert_eq!(
            router.process_event(&ev(1, 0.5, 0.30, 1_080_000)).kind,
            DM_GESTURE_ACTION_COOLDOWN
        );
        assert_eq!(
            router.process_event(&ev(0, 0.0, 0.0, 1_090_000)).kind,
            DM_GESTURE_ACTION_NONE
        );
        assert!(!router.is_in_cooldown());
    }

    #[test]
    fn three_finger_drag_starts_after_stabilization_and_ends_on_fourth_finger() {
        let cfg = DmGestureConfig {
            mode: DM_GESTURE_MODE_FOUR_ONLY,
            enable_three_finger_drag: 1,
            ..DmGestureConfig::default()
        };
        let mut router = DmMultiFingerRouter::new(cfg);

        assert_eq!(
            router.process_event(&ev(3, 0.4, 0.5, 2_000_000)).kind,
            DM_GESTURE_ACTION_PENDING
        );
        let begin = router.process_event(&ev(3, 0.43, 0.5, 2_055_000));
        assert_eq!(begin.kind, DM_GESTURE_ACTION_THREE_FINGER_DRAG_BEGIN);
        assert!(router.is_dragging());

        let mv = router.process_event(&ev(3, 0.48, 0.52, 2_075_000));
        assert_eq!(mv.kind, DM_GESTURE_ACTION_THREE_FINGER_DRAG_MOVE);
        assert!((mv.drag_dx_norm - 0.05).abs() < 1.0e-9);
        assert!((mv.drag_dy_norm - 0.02).abs() < 1.0e-9);

        // Landing a 4th finger cleanly ends the drag and enters cooldown.
        let end = router.process_event(&ev(4, 0.48, 0.52, 2_090_000));
        assert_eq!(end.kind, DM_GESTURE_ACTION_THREE_FINGER_DRAG_END);
        assert_eq!(end.entered_cooldown, 1);
        assert!(!router.is_dragging());
        assert!(router.is_in_cooldown());
    }

    #[test]
    fn direct_four_finger_landing_in_three_only_mode_enters_cooldown() {
        let cfg = DmGestureConfig {
            mode: DM_GESTURE_MODE_THREE_ONLY,
            ..DmGestureConfig::default()
        };
        let mut router = DmMultiFingerRouter::new(cfg);
        let a = router.process_event(&ev(4, 0.5, 0.5, 1_000_000));
        assert_eq!(a.kind, DM_GESTURE_ACTION_COOLDOWN);
        assert!(router.is_in_cooldown());
        assert!(!router.is_active());
    }

    #[test]
    fn physical_mm_mode_alt_tab_and_horizontal_direction() {
        let cfg = DmGestureConfig {
            mode: DM_GESTURE_MODE_THREE_OR_FOUR,
            use_physical_mm: 1,
            invert_horizontal_swipe: 0,
            three_finger_alt_tab: 1,
            stabilize_three_finger_swipes: 0,
            ..DmGestureConfig::default()
        };
        let mut router = DmMultiFingerRouter::new(cfg);
        router.process_event(&ev(3, 0.5, 0.5, 1_000_000));
        // +0.25 * 120mm = +30mm > 22mm -> Alt+Tab forward
        let right = router.process_event(&ev(3, 0.75, 0.5, 1_020_000));
        assert_eq!(right.kind, DM_GESTURE_ACTION_SHORTCUT);
        assert_eq!(right.direction, DM_GESTURE_DIR_RIGHT);
        assert_eq!(right.shortcut, DM_GESTURE_SHORTCUT_ALT_TAB_NEXT);

        router.reset();
        router.process_event(&ev(4, 0.5, 0.5, 2_000_000));
        // 4-finger swipe left with invert=0 -> PREV_WORKSPACE
        let left = router.process_event(&ev(4, 0.25, 0.5, 2_020_000));
        assert_eq!(left.kind, DM_GESTURE_ACTION_SHORTCUT);
        assert_eq!(left.direction, DM_GESTURE_DIR_LEFT);
        assert_eq!(left.shortcut, DM_GESTURE_SHORTCUT_PREV_WORKSPACE);
    }

    #[test]
    fn drop_during_stabilization_enforces_cooldown() {
        let cfg = DmGestureConfig {
            mode: DM_GESTURE_MODE_FOUR_ONLY,
            enable_three_finger_drag: 1,
            ..DmGestureConfig::default()
        };
        let mut router = DmMultiFingerRouter::new(cfg);
        assert_eq!(
            router.process_event(&ev(3, 0.5, 0.5, 1_000_000)).kind,
            DM_GESTURE_ACTION_PENDING
        );
        let drop_act = router.end_or_drop(2);
        assert_eq!(drop_act.kind, DM_GESTURE_ACTION_COOLDOWN);
        assert_eq!(drop_act.entered_cooldown, 1);
        assert!(router.is_in_cooldown());
    }

    #[test]
    fn suppressed_dragging_emits_drag_end_and_cooldown() {
        let cfg = DmGestureConfig {
            mode: DM_GESTURE_MODE_FOUR_ONLY,
            enable_three_finger_drag: 1,
            ..DmGestureConfig::default()
        };
        let mut router = DmMultiFingerRouter::new(cfg);
        router.process_event(&ev(3, 0.5, 0.5, 1_000_000));
        assert_eq!(
            router.process_event(&ev(3, 0.55, 0.5, 1_060_000)).kind,
            DM_GESTURE_ACTION_THREE_FINGER_DRAG_BEGIN
        );
        let mut sup = ev(3, 0.60, 0.5, 1_080_000);
        sup.suppressed = 1;
        let act = router.process_event(&sup);
        assert_eq!(act.kind, DM_GESTURE_ACTION_THREE_FINGER_DRAG_END);
        assert_eq!(act.entered_cooldown, 1);
        assert!(!router.is_dragging());
        assert!(router.is_in_cooldown());
    }

    #[test]
    fn non_finite_inputs_and_null_ptrs_are_safe() {
        let mut router = DmMultiFingerRouter::new(DmGestureConfig::default());
        assert_eq!(
            router.process_event(&ev(3, f64::NAN, 0.5, 1_000_000)).kind,
            DM_GESTURE_ACTION_NONE
        );
        assert_eq!(
            router
                .process_event(&ev(3, 0.5, f64::INFINITY, 1_010_000))
                .kind,
            DM_GESTURE_ACTION_NONE
        );

        unsafe {
            assert_eq!(
                dm_gesture_router_process_event(ptr::null_mut(), ptr::null(), ptr::null_mut(), 0),
                0
            );
            assert_eq!(dm_gesture_router_reset(ptr::null_mut()), 0);
            assert_eq!(dm_gesture_router_should_intercept(ptr::null(), 3), 0);
            dm_gesture_router_destroy(ptr::null_mut());
            let r = dm_gesture_router_create(ptr::null());
            assert!(!r.is_null());
            let e = ev(3, 0.5, 0.5, 1_000_000);
            // Zero-cap buffer still returns logical count without writing.
            assert_eq!(
                dm_gesture_router_process_event(r, &e, ptr::null_mut(), 0),
                1
            );
            dm_gesture_router_destroy(r);
        }
    }

    #[test]
    fn windows_diagonal_dominance_and_should_intercept() {
        let cfg = DmGestureConfig {
            mode: DM_GESTURE_MODE_THREE_ONLY,
            norm_swipe_threshold: 0.055,
            norm_axis_dominance_ratio: 1.2,
            ..DmGestureConfig::default()
        };
        let mut router = DmMultiFingerRouter::new(cfg);
        assert!(!router.should_intercept_native_touch(2));
        assert!(router.should_intercept_native_touch(3));
        assert!(!router.should_intercept_native_touch(4));

        router.process_event(&ev(3, 0.5, 0.5, 1_000_000));
        // Diagonal (dx=0.10, dy=0.09): neither axis beats the other by 1.2x.
        assert_eq!(
            router.process_event(&ev(3, 0.60, 0.59, 1_060_000)).kind,
            DM_GESTURE_ACTION_PENDING
        );
        // Push horizontal past dominance ratio (dx=0.15, dy=0.09 -> 0.15 >= 0.108).
        let fired = router.process_event(&ev(3, 0.65, 0.59, 1_080_000));
        assert_eq!(fired.kind, DM_GESTURE_ACTION_SHORTCUT);
        assert_eq!(fired.direction, DM_GESTURE_DIR_RIGHT);
        assert_eq!(fired.shortcut, DM_GESTURE_SHORTCUT_PREV_WORKSPACE);
    }

    #[test]
    fn three_finger_tap_simultaneous_and_staggered_lift() {
        let cfg = DmGestureConfig {
            mode: DM_GESTURE_MODE_FOUR_ONLY,
            enable_three_finger_drag: 1,
            enable_three_finger_tap: 1,
            ..DmGestureConfig::default()
        };
        let mut router = DmMultiFingerRouter::new(cfg);

        // Simultaneous 3 -> 0 within 120ms.
        router.process_event(&ev(3, 0.5, 0.5, 1_000_000));
        let tap = router.process_event(&ev(0, 0.0, 0.0, 1_120_000));
        assert_eq!(tap.kind, DM_GESTURE_ACTION_THREE_FINGER_TAP);
        assert_eq!(tap.finger_count, 3);
        assert!(!router.is_in_cooldown());

        // Staggered lift 3 -> 2 -> 1 -> 0 via process_event.
        router.process_event(&ev(3, 0.5, 0.5, 2_000_000));
        let drop2 = router.process_event(&ev(2, 0.5, 0.5, 2_060_000));
        assert_eq!(drop2.kind, DM_GESTURE_ACTION_COOLDOWN);
        let drop1 = router.process_event(&ev(1, 0.5, 0.5, 2_110_000));
        assert_eq!(drop1.kind, DM_GESTURE_ACTION_COOLDOWN);
        let lift = router.process_event(&ev(0, 0.0, 0.0, 2_150_000));
        assert_eq!(lift.kind, DM_GESTURE_ACTION_THREE_FINGER_TAP);
        assert_eq!(lift.finger_count, 3);

        // Staggered lift via end_or_drop(2) -> end_or_drop(0).
        router.process_event(&ev(3, 0.5, 0.5, 3_000_000));
        assert_eq!(router.end_or_drop(2).kind, DM_GESTURE_ACTION_COOLDOWN);
        let lift2 = router.end_or_drop(0);
        assert_eq!(lift2.kind, DM_GESTURE_ACTION_THREE_FINGER_TAP);
        assert_eq!(lift2.finger_count, 3);
    }

    #[test]
    fn three_finger_tap_disqualified_by_hold_move_drag_swipe_four_finger_or_disabled() {
        // Default config has enable_three_finger_tap == 0 -> NO tap.
        let mut disabled = DmMultiFingerRouter::new(DmGestureConfig::default());
        assert_eq!(disabled.config().enable_three_finger_tap, 0);
        disabled.process_event(&ev(3, 0.5, 0.5, 1_000_000));
        assert_eq!(
            disabled.process_event(&ev(0, 0.0, 0.0, 1_100_000)).kind,
            DM_GESTURE_ACTION_NONE
        );

        let cfg = DmGestureConfig {
            mode: DM_GESTURE_MODE_THREE_OR_FOUR,
            enable_three_finger_drag: 0,
            enable_three_finger_tap: 1,
            ..DmGestureConfig::default()
        };
        let mut router = DmMultiFingerRouter::new(cfg);

        // Slow hold (> 320ms) -> NO tap.
        router.process_event(&ev(3, 0.5, 0.5, 1_000_000));
        assert_eq!(
            router.process_event(&ev(0, 0.0, 0.0, 1_350_000)).kind,
            DM_GESTURE_ACTION_NONE
        );

        // Exceeding normalized tap tolerance (> 0.025) -> NO tap.
        router.process_event(&ev(3, 0.5, 0.5, 2_000_000));
        router.process_event(&ev(3, 0.53, 0.5, 2_020_000));
        assert_eq!(
            router.process_event(&ev(0, 0.0, 0.0, 2_080_000)).kind,
            DM_GESTURE_ACTION_NONE
        );

        // Physical mm tolerance (> 4.5mm on 120mm pad = > 0.0375 norm) -> NO tap.
        let mm_cfg = DmGestureConfig {
            use_physical_mm: 1,
            enable_three_finger_tap: 1,
            ..DmGestureConfig::default()
        };
        let mut mm_router = DmMultiFingerRouter::new(mm_cfg);
        mm_router.process_event(&ev(3, 0.5, 0.5, 2_000_000));
        mm_router.process_event(&ev(3, 0.545, 0.5, 2_020_000)); // 5.4mm
        assert_eq!(
            mm_router.process_event(&ev(0, 0.0, 0.0, 2_080_000)).kind,
            DM_GESTURE_ACTION_NONE
        );

        // 3 -> 4 -> 3 -> 2 -> 1 -> 0 -> NO tap.
        router.process_event(&ev(3, 0.5, 0.5, 3_000_000));
        router.process_event(&ev(4, 0.5, 0.5, 3_020_000));
        router.process_event(&ev(3, 0.5, 0.5, 3_050_000));
        router.process_event(&ev(2, 0.5, 0.5, 3_070_000));
        router.process_event(&ev(1, 0.5, 0.5, 3_090_000));
        assert_eq!(
            router.process_event(&ev(0, 0.0, 0.0, 3_110_000)).kind,
            DM_GESTURE_ACTION_NONE
        );

        // 3 -> 2 -> 4 -> 0 (4th finger during cooldown) -> NO tap.
        router.process_event(&ev(3, 0.5, 0.5, 4_000_000));
        router.process_event(&ev(2, 0.5, 0.5, 4_040_000));
        router.process_event(&ev(4, 0.5, 0.5, 4_060_000));
        assert_eq!(
            router.process_event(&ev(0, 0.0, 0.0, 4_100_000)).kind,
            DM_GESTURE_ACTION_NONE
        );

        // Swipe shortcut -> NO tap.
        router.process_event(&ev(3, 0.5, 0.6, 5_000_000));
        let swipe = router.process_event(&ev(3, 0.5, 0.45, 5_060_000));
        assert_eq!(swipe.kind, DM_GESTURE_ACTION_SHORTCUT);
        assert_eq!(
            router.process_event(&ev(0, 0.0, 0.0, 5_100_000)).kind,
            DM_GESTURE_ACTION_NONE
        );

        // 3-finger drag begin/end -> NO tap.
        let drag_cfg = DmGestureConfig {
            mode: DM_GESTURE_MODE_FOUR_ONLY,
            enable_three_finger_drag: 1,
            enable_three_finger_tap: 1,
            ..DmGestureConfig::default()
        };
        let mut drag_router = DmMultiFingerRouter::new(drag_cfg);
        drag_router.process_event(&ev(3, 0.5, 0.5, 6_000_000));
        let begin = drag_router.process_event(&ev(3, 0.51, 0.5, 6_060_000));
        assert_eq!(begin.kind, DM_GESTURE_ACTION_THREE_FINGER_DRAG_BEGIN);
        let end = drag_router.process_event(&ev(0, 0.0, 0.0, 6_100_000));
        assert_eq!(end.kind, DM_GESTURE_ACTION_THREE_FINGER_DRAG_END);
    }

    #[test]
    fn three_finger_tap_in_four_only_mode_without_drag() {
        let cfg = DmGestureConfig {
            mode: DM_GESTURE_MODE_FOUR_ONLY,
            enable_three_finger_drag: 0,
            enable_three_finger_tap: 1,
            ..DmGestureConfig::default()
        };
        let mut router = DmMultiFingerRouter::new(cfg);
        router.process_event(&ev(3, 0.5, 0.5, 1_000_000));
        let tap = router.process_event(&ev(0, 0.0, 0.0, 1_090_000));
        assert_eq!(tap.kind, DM_GESTURE_ACTION_THREE_FINGER_TAP);
        assert_eq!(tap.finger_count, 3);
    }
}
