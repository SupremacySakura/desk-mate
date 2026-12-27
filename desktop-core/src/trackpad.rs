//! Unified trackpad physics engine for macOS (QuartzCompatible) and Windows (SendInput).
//!
//! Includes One-Euro low-pass filtering, S-curve pointer acceleration with subpixel
//! accumulation, tap / tap-and-drag (150ms grace) / optional hold-drag / two-finger
//! right-tap, pixel/wheel scroll with 120 Hz inertia momentum and instant brake,
//! pinch zoom, physical button events, multi-touch frame reconciliation, and
//! embedded `DmMultiFingerRouter` for 3/4-finger drag & system swipes.

use std::collections::{BTreeMap, VecDeque};
use std::f64::consts::PI;
use std::ptr;

use crate::gestures::{
    DmGestureConfig, DmGestureTouchEvent, DmMultiFingerRouter, DM_GESTURE_ACTION_COOLDOWN,
    DM_GESTURE_ACTION_SHORTCUT, DM_GESTURE_ACTION_THREE_FINGER_DRAG_BEGIN,
    DM_GESTURE_ACTION_THREE_FINGER_DRAG_END, DM_GESTURE_ACTION_THREE_FINGER_DRAG_MOVE,
    DM_GESTURE_ACTION_THREE_FINGER_TAP, DM_GESTURE_DIR_NONE, DM_GESTURE_SHORTCUT_NONE,
};

pub const DM_TP_TOUCH_DOWN: i32 = 0;
pub const DM_TP_TOUCH_MOVE: i32 = 1;
pub const DM_TP_TOUCH_UP: i32 = 2;
pub const DM_TP_TOUCH_CANCEL: i32 = 3;

pub const DM_TP_FLAG_MULTI_TOUCH_FRAME: u32 = 1 << 0;
pub const DM_TP_FLAG_FRAME_COMMIT: u32 = 1 << 1;
pub const DM_TP_FLAG_PHYSICAL_BUTTON: u32 = 1 << 2;
pub const DM_TP_FLAG_HAS_CONTACT_COUNT: u32 = 1 << 3;
pub const DM_TP_FLAG_CONTACT_COUNT_SHIFT: u32 = 8;
pub const DM_TP_FLAG_CONTACT_COUNT_MASK: u32 = 0x0F << 8;

pub const DM_SCROLL_PHASE_NONE: i32 = 0;
pub const DM_SCROLL_PHASE_BEGAN: i32 = 1;
pub const DM_SCROLL_PHASE_CHANGED: i32 = 2;
pub const DM_SCROLL_PHASE_ENDED: i32 = 3;
pub const DM_SCROLL_PHASE_CANCELLED: i32 = 4;

pub const DM_MOMENTUM_PHASE_NONE: i32 = 0;
pub const DM_MOMENTUM_PHASE_BEGAN: i32 = 1;
pub const DM_MOMENTUM_PHASE_CHANGED: i32 = 2;
pub const DM_MOMENTUM_PHASE_ENDED: i32 = 3;

pub const DM_TP_ACTION_NONE: i32 = 0;
pub const DM_TP_ACTION_MOVE: i32 = 1;
pub const DM_TP_ACTION_LEFT_DOWN: i32 = 2;
pub const DM_TP_ACTION_LEFT_UP: i32 = 3;
pub const DM_TP_ACTION_RIGHT_CLICK: i32 = 4;
pub const DM_TP_ACTION_RIGHT_DOWN: i32 = 5;
pub const DM_TP_ACTION_RIGHT_UP: i32 = 6;
pub const DM_TP_ACTION_SCROLL: i32 = 7;
pub const DM_TP_ACTION_PINCH_ZOOM: i32 = 8;
pub const DM_TP_ACTION_PINCH_BEGIN: i32 = 9;
pub const DM_TP_ACTION_PINCH_END: i32 = 10;
pub const DM_TP_ACTION_THREE_FINGER_SWIPE: i32 = 11;
pub const DM_TP_ACTION_FOUR_FINGER_SWIPE: i32 = 12;
pub const DM_TP_ACTION_CANCEL_DRAG: i32 = 13;
pub const DM_TP_ACTION_RELEASE_ALL: i32 = 14;
pub const DM_TP_ACTION_MIDDLE_CLICK: i32 = 15;

const TAP_MAX_DURATION_S: f64 = 0.180;
const TAP_MAX_TRAVEL_MM: f64 = 3.0;
const TAP_DRAG_DOUBLE_WINDOW_S: f64 = 0.220;
const TAP_DRAG_RELEASE_GRACE_US: u64 = 150_000;
const HOLD_DRAG_DELAY_US: u64 = 300_000;
const HOLD_DRAG_MAX_TRAVEL_MM: f64 = 2.0;
const TWO_FINGER_TAP_JOIN_WINDOW_S: f64 = 0.060;
const TWO_FINGER_TAP_MAX_DURATION_S: f64 = 0.220;
const TWO_FINGER_TAP_MAX_TRAVEL_MM: f64 = 4.0;
const PINCH_LOCK_DELTA_MM: f64 = 6.5;
const MOMENTUM_STEP_S: f64 = 1.0 / 120.0;
const MOMENTUM_DECAY_PER_STEP: f64 = 0.93;
const VELOCITY_WINDOW_S: f64 = 0.050;

#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct DmTrackpadConfig {
    pub width_mm: f64,
    pub height_mm: f64,
    /// One-Euro filter minimum cutoff frequency in Hz (default: 12.0 to match macOS/Windows).
    pub one_euro_min_cutoff: f64,
    /// One-Euro filter speed coefficient (default: 0.35 to match macOS/Windows).
    pub one_euro_beta: f64,
    /// One-Euro filter derivative cutoff frequency in Hz (default: 1.0).
    pub one_euro_d_cutoff: f64,
    /// Base pointer counts/pixels per mm before acceleration (default: 6.5).
    pub base_counts_per_mm: f64,
    /// Default pointer speed multiplier (overridden when input carries valid multiplier).
    pub pointer_speed_multiplier: f64,
    /// Host-side pointer speed gain clamped to [0.5, 2.0] (default: 1.0).
    pub host_pointer_speed_gain: f64,
    /// Default scroll speed multiplier (overridden when input carries valid milli-multiplier).
    pub scroll_speed_multiplier: f64,
    /// Scroll pixels/units per mm (default: 7.5 macOS / 18.0 Windows).
    pub scroll_units_per_mm: f64,
    /// Minimum scroll velocity (units/s) to launch inertia momentum (40.0 macOS / 60.0 Windows).
    pub momentum_start_threshold: f64,
    /// Velocity (units/s) below which momentum stops (default: 18.0).
    pub momentum_stop_threshold: f64,
    /// Per-120Hz-step exponential decay multiplier (default: 0.93).
    pub momentum_decay_per_step: f64,
    /// Pinch step threshold in mm for discrete zoom events (e.g. 5.0 on macOS).
    /// When 0.0, emits continuous wheel deltas scaled by `scroll_units_per_mm` (Windows).
    pub pinch_step_mm: f64,
    /// Non-zero to invert horizontal scroll delta (1 on Windows SendInput, 0 on macOS pixel scroll).
    pub invert_scroll_x: u8,
    /// Non-zero to enable 300ms stationary hold-to-drag (1 on Windows, 0 on macOS).
    pub enable_hold_drag: u8,
    /// Non-zero to suppress taps and multi-finger system gestures (e.g. DrawingTablet mode).
    pub suppress_tap_and_system_gestures: u8,
    pub _reserved: [u8; 5],
    /// Embedded multi-finger gesture router configuration.
    pub gesture_config: DmGestureConfig,
}

impl Default for DmTrackpadConfig {
    fn default() -> Self {
        Self {
            width_mm: 120.0,
            height_mm: 72.0,
            one_euro_min_cutoff: 12.0,
            one_euro_beta: 0.35,
            one_euro_d_cutoff: 1.0,
            base_counts_per_mm: 6.5,
            pointer_speed_multiplier: 1.8,
            host_pointer_speed_gain: 1.0,
            scroll_speed_multiplier: 1.0,
            scroll_units_per_mm: 7.5,
            momentum_start_threshold: 40.0,
            momentum_stop_threshold: 18.0,
            momentum_decay_per_step: MOMENTUM_DECAY_PER_STEP,
            pinch_step_mm: 5.0,
            invert_scroll_x: 0,
            enable_hold_drag: 0,
            suppress_tap_and_system_gestures: 0,
            _reserved: [0; 5],
            gesture_config: DmGestureConfig {
                enable_three_finger_tap: 1,
                ..DmGestureConfig::default()
            },
        }
    }
}

impl DmTrackpadConfig {
    fn sanitized(mut self) -> Self {
        if !self.width_mm.is_finite() || self.width_mm < 40.0 {
            self.width_mm = 120.0;
        }
        if !self.height_mm.is_finite() || self.height_mm < 30.0 {
            self.height_mm = 72.0;
        }
        if !self.one_euro_min_cutoff.is_finite() || self.one_euro_min_cutoff <= 0.0 {
            self.one_euro_min_cutoff = 12.0;
        }
        if !self.one_euro_beta.is_finite() || self.one_euro_beta < 0.0 {
            self.one_euro_beta = 0.35;
        }
        if !self.one_euro_d_cutoff.is_finite() || self.one_euro_d_cutoff <= 0.0 {
            self.one_euro_d_cutoff = 1.0;
        }
        if !self.base_counts_per_mm.is_finite() || self.base_counts_per_mm <= 0.0 {
            self.base_counts_per_mm = 6.5;
        }
        if !self.pointer_speed_multiplier.is_finite() || self.pointer_speed_multiplier <= 0.0 {
            self.pointer_speed_multiplier = 1.8;
        }
        self.host_pointer_speed_gain = if self.host_pointer_speed_gain.is_finite() {
            self.host_pointer_speed_gain.clamp(0.5, 2.0)
        } else {
            1.0
        };
        if !self.scroll_speed_multiplier.is_finite() || self.scroll_speed_multiplier <= 0.0 {
            self.scroll_speed_multiplier = 1.0;
        }
        if !self.scroll_units_per_mm.is_finite() || self.scroll_units_per_mm <= 0.0 {
            self.scroll_units_per_mm = 7.5;
        }
        if !self.momentum_start_threshold.is_finite() || self.momentum_start_threshold < 0.0 {
            self.momentum_start_threshold = 40.0;
        }
        if !self.momentum_stop_threshold.is_finite() || self.momentum_stop_threshold < 0.0 {
            self.momentum_stop_threshold = 18.0;
        }
        if !self.momentum_decay_per_step.is_finite()
            || self.momentum_decay_per_step <= 0.0
            || self.momentum_decay_per_step >= 1.0
        {
            self.momentum_decay_per_step = MOMENTUM_DECAY_PER_STEP;
        }
        if !self.pinch_step_mm.is_finite() || self.pinch_step_mm < 0.0 {
            self.pinch_step_mm = 0.0;
        }
        self.gesture_config = self.gesture_config.sanitized();
        self
    }
}

#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct DmTrackpadTouchInput {
    /// One of `DM_TP_TOUCH_*`.
    pub kind: i32,
    /// Contact identifier (or button index for `DM_TP_FLAG_PHYSICAL_BUTTON`: 0=left, 1=right).
    pub pointer_id: i32,
    /// Bitmask of `DM_TP_FLAG_*` + optional contact count in bits 8..11.
    pub flags: u32,
    /// Scroll speed multiplier in thousandths (250..=4000), or 0 to leave unchanged.
    pub scroll_speed_milli: u32,
    /// Normalized contact X coordinate in [0, 1].
    pub norm_x: f32,
    /// Normalized contact Y coordinate in [0, 1].
    pub norm_y: f32,
    /// Optional surface aspect ratio (width/height in (0.25, 4.5)), or 0 to leave unchanged.
    pub aspect_ratio: f32,
    /// Optional pointer speed multiplier in [0.4, 4.0], or 0 to leave unchanged.
    pub pointer_speed_override: f32,
    /// Client monotonic timestamp in microseconds (0 falls back to `host_timestamp_us`).
    pub client_timestamp_us: u64,
    /// Host monotonic timestamp in microseconds (used for inertia ticks and release grace timers).
    pub host_timestamp_us: u64,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct DmTrackpadAction {
    /// One of `DM_TP_ACTION_*`.
    pub kind: i32,
    /// Integer delta X (subpixel-accumulated move counts or scroll pixels/wheel units).
    pub dx: i32,
    /// Integer delta Y (subpixel-accumulated move counts or scroll pixels/wheel units).
    pub dy: i32,
    /// One of `DM_SCROLL_PHASE_*` (valid for `DM_TP_ACTION_SCROLL`).
    pub scroll_phase: i32,
    /// One of `DM_MOMENTUM_PHASE_*` (valid for `DM_TP_ACTION_SCROLL`).
    pub momentum_phase: i32,
    /// One of `DM_GESTURE_DIR_*` (valid for swipe actions).
    pub direction: i32,
    /// One of `DM_GESTURE_SHORTCUT_*` (valid for swipe actions).
    pub shortcut: i32,
    /// Non-zero when `MOVE` is performed while left button / drag is active.
    pub dragging: u8,
    pub _reserved: [u8; 3],
    /// Floating-point delta X (before subpixel truncation).
    pub dx_f: f64,
    /// Floating-point delta Y (before subpixel truncation).
    pub dy_f: f64,
    /// Pinch zoom delta (+1.0 / -1.0 for discrete step mode, or continuous wheel units).
    pub pinch_delta_f: f64,
}

impl Default for DmTrackpadAction {
    fn default() -> Self {
        Self {
            kind: DM_TP_ACTION_NONE,
            dx: 0,
            dy: 0,
            scroll_phase: DM_SCROLL_PHASE_NONE,
            momentum_phase: DM_MOMENTUM_PHASE_NONE,
            direction: DM_GESTURE_DIR_NONE,
            shortcut: DM_GESTURE_SHORTCUT_NONE,
            dragging: 0,
            _reserved: [0; 3],
            dx_f: 0.0,
            dy_f: 0.0,
            pinch_delta_f: 0.0,
        }
    }
}

/// One-Euro low-pass filter with NaN/Inf resilience.
struct OneEuroFilter1D {
    min_cutoff: f64,
    beta: f64,
    d_cutoff: f64,
    initialized: bool,
    prev_raw: f64,
    prev_hat: f64,
    prev_dhat: f64,
}

impl OneEuroFilter1D {
    fn new(min_cutoff: f64, beta: f64, d_cutoff: f64) -> Self {
        Self {
            min_cutoff,
            beta,
            d_cutoff,
            initialized: false,
            prev_raw: 0.0,
            prev_hat: 0.0,
            prev_dhat: 0.0,
        }
    }

    fn reset(&mut self) {
        self.initialized = false;
        self.prev_raw = 0.0;
        self.prev_hat = 0.0;
        self.prev_dhat = 0.0;
    }

    fn set_params(&mut self, min_cutoff: f64, beta: f64, d_cutoff: f64) {
        self.min_cutoff = min_cutoff;
        self.beta = beta;
        self.d_cutoff = d_cutoff;
        self.reset();
    }

    fn alpha(cutoff_hz: f64, dt_seconds: f64) -> f64 {
        let safe_dt = dt_seconds.max(1.0e-4);
        let safe_cutoff = cutoff_hz.max(1.0e-3);
        let tau = 1.0 / (2.0 * PI * safe_cutoff);
        1.0 / (1.0 + tau / safe_dt)
    }

    fn filter(&mut self, value: f64, dt_seconds: f64) -> f64 {
        if !value.is_finite() {
            return if self.initialized { self.prev_hat } else { 0.0 };
        }
        if !self.initialized {
            self.initialized = true;
            self.prev_raw = value;
            self.prev_hat = value;
            self.prev_dhat = 0.0;
            return value;
        }
        let dt = dt_seconds.clamp(0.001, 0.1);
        let dx = (value - self.prev_raw) / dt;
        let ad = Self::alpha(self.d_cutoff, dt);
        let dhat = ad * dx + (1.0 - ad) * self.prev_dhat;
        let cutoff = self.min_cutoff + self.beta * dhat.abs();
        let a = Self::alpha(cutoff, dt);
        let hat = a * value + (1.0 - a) * self.prev_hat;
        self.prev_raw = value;
        self.prev_hat = hat;
        self.prev_dhat = dhat;
        hat
    }
}

#[derive(Clone, Copy)]
struct TpContact {
    id: i32,
    norm_x: f32,
    norm_y: f32,
    start_time_s: f64,
    travel_mm: f64,
}

#[derive(Clone, Copy)]
struct ScrollSample {
    timestamp_s: f64,
    vx_per_s: f64,
    vy_per_s: f64,
}

struct SinglePrev {
    id: i32,
    filt_x: f64,
    filt_y: f64,
    client_time_s: f64,
}

/// Computes piecewise S-curve pointer acceleration gain in [0.8, 4.5].
pub fn pointer_gain_for_speed_mm_s(speed_mm_s: f64) -> f64 {
    if !speed_mm_s.is_finite() {
        return 0.8;
    }
    let v = speed_mm_s.max(0.0);
    if v < 30.0 {
        let t = (v / 30.0).clamp(0.0, 1.0);
        let smooth = t * t * (3.0 - 2.0 * t);
        0.8 + 0.2 * smooth
    } else if v <= 250.0 {
        1.0 + 2.2 * ((v - 30.0) / 220.0).powf(1.35)
    } else {
        (3.2 + 1.3 * (1.0 - (-(v - 250.0) / 140.0).exp())).min(4.5)
    }
}

/// Stateful per-channel trackpad physics engine.
pub struct DmTrackpadEngine {
    config: DmTrackpadConfig,
    active_width_mm: f64,
    active_height_mm: f64,
    pointer_speed_multiplier: f64,
    scroll_speed_multiplier: f64,

    contacts: BTreeMap<i32, TpContact>,
    frame_touched_ids: Vec<i32>,
    frame_saw_up_or_cancel: bool,
    max_fingers: i32,
    max_lifted_travel_mm: f64,
    gesture_start_time_s: f64,
    cooldown_until_zero: bool,

    filter_x: OneEuroFilter1D,
    filter_y: OneEuroFilter1D,
    single_prev: Option<SinglePrev>,
    rem_x: f64,
    rem_y: f64,

    recent_tap_up_time_s: f64,
    tap_drag_armed: bool,
    tap_dragging: bool,
    drag_release_pending: bool,
    drag_release_deadline_us: u64,
    single_down_host_us: u64,
    hold_drag_eligible: bool,
    hold_dragging: bool,
    physical_left_held: bool,
    physical_right_held: bool,
    left_button_held: bool,

    two_finger_active: bool,
    two_tap_eligible: bool,
    two_did_scroll: bool,
    two_pinch_locked: bool,
    pinch_active: bool,
    pending_two_tap: bool,
    pending_two_momentum: bool,
    two_prev_mid: Option<(f32, f32, f64)>,
    two_start_mid: (f32, f32),
    two_start_dist_mm: f64,
    two_prev_dist_mm: f64,
    two_pinch_ref_dist_mm: f64,
    scroll_rem_x: f64,
    scroll_rem_y: f64,
    pinch_rem: f64,
    scroll_samples: VecDeque<ScrollSample>,

    momentum_active: bool,
    momentum_began_posted: bool,
    momentum_vx: f64,
    momentum_vy: f64,
    momentum_last_tick_us: u64,
    momentum_step_accum_s: f64,

    multi_finger_router: DmMultiFingerRouter,
    three_active: bool,
    three_drag_active: bool,
}

impl DmTrackpadEngine {
    pub fn new(config: DmTrackpadConfig) -> Self {
        let cfg = config.sanitized();
        let router = DmMultiFingerRouter::new(cfg.gesture_config);
        Self {
            active_width_mm: cfg.width_mm,
            active_height_mm: cfg.height_mm,
            pointer_speed_multiplier: cfg.pointer_speed_multiplier,
            scroll_speed_multiplier: cfg.scroll_speed_multiplier,
            filter_x: OneEuroFilter1D::new(
                cfg.one_euro_min_cutoff,
                cfg.one_euro_beta,
                cfg.one_euro_d_cutoff,
            ),
            filter_y: OneEuroFilter1D::new(
                cfg.one_euro_min_cutoff,
                cfg.one_euro_beta,
                cfg.one_euro_d_cutoff,
            ),
            config: cfg,
            contacts: BTreeMap::new(),
            frame_touched_ids: Vec::new(),
            frame_saw_up_or_cancel: false,
            max_fingers: 0,
            max_lifted_travel_mm: 0.0,
            gesture_start_time_s: 0.0,
            cooldown_until_zero: false,
            single_prev: None,
            rem_x: 0.0,
            rem_y: 0.0,
            recent_tap_up_time_s: -10.0,
            tap_drag_armed: false,
            tap_dragging: false,
            drag_release_pending: false,
            drag_release_deadline_us: 0,
            single_down_host_us: 0,
            hold_drag_eligible: false,
            hold_dragging: false,
            physical_left_held: false,
            physical_right_held: false,
            left_button_held: false,
            two_finger_active: false,
            two_tap_eligible: false,
            two_did_scroll: false,
            two_pinch_locked: false,
            pinch_active: false,
            pending_two_tap: false,
            pending_two_momentum: false,
            two_prev_mid: None,
            two_start_mid: (0.0, 0.0),
            two_start_dist_mm: 0.0,
            two_prev_dist_mm: 0.0,
            two_pinch_ref_dist_mm: 0.0,
            scroll_rem_x: 0.0,
            scroll_rem_y: 0.0,
            pinch_rem: 0.0,
            scroll_samples: VecDeque::new(),
            momentum_active: false,
            momentum_began_posted: false,
            momentum_vx: 0.0,
            momentum_vy: 0.0,
            momentum_last_tick_us: 0,
            momentum_step_accum_s: 0.0,
            multi_finger_router: router,
            three_active: false,
            three_drag_active: false,
        }
    }

    pub fn set_config(&mut self, config: DmTrackpadConfig) {
        let cfg = config.sanitized();
        self.active_width_mm = cfg.width_mm;
        self.active_height_mm = cfg.height_mm;
        self.pointer_speed_multiplier = cfg.pointer_speed_multiplier;
        self.scroll_speed_multiplier = cfg.scroll_speed_multiplier;
        self.filter_x.set_params(
            cfg.one_euro_min_cutoff,
            cfg.one_euro_beta,
            cfg.one_euro_d_cutoff,
        );
        self.filter_y.set_params(
            cfg.one_euro_min_cutoff,
            cfg.one_euro_beta,
            cfg.one_euro_d_cutoff,
        );
        self.multi_finger_router.set_config(cfg.gesture_config);
        self.config = cfg;
    }

    pub fn set_gesture_config(&mut self, gesture_cfg: DmGestureConfig) {
        let sanitized = gesture_cfg.sanitized();
        self.config.gesture_config = sanitized;
        self.multi_finger_router.set_config(sanitized);
    }

    pub fn is_momentum_active(&self) -> bool {
        self.momentum_active
    }

    pub fn has_pending_timers(&self) -> bool {
        self.momentum_active || self.drag_release_pending || self.hold_drag_eligible
    }

    pub fn has_active_state(&self) -> bool {
        !self.contacts.is_empty()
            || self.two_did_scroll
            || self.two_pinch_locked
            || self.pinch_active
            || self.left_button_held
            || self.physical_right_held
            || self.momentum_active
            || self.drag_release_pending
            || self.three_active
            || self.multi_finger_router.is_active()
    }

    fn mm_distance(&self, x1: f32, y1: f32, x2: f32, y2: f32) -> f64 {
        let dx = (x2 as f64 - x1 as f64) * self.active_width_mm;
        let dy = (y2 as f64 - y1 as f64) * self.active_height_mm;
        dx.hypot(dy)
    }

    fn stop_momentum(&mut self, out: &mut Vec<DmTrackpadAction>) {
        if self.momentum_active && self.momentum_began_posted {
            out.push(DmTrackpadAction {
                kind: DM_TP_ACTION_SCROLL,
                scroll_phase: DM_SCROLL_PHASE_ENDED,
                momentum_phase: DM_MOMENTUM_PHASE_ENDED,
                ..DmTrackpadAction::default()
            });
        }
        self.momentum_active = false;
        self.momentum_began_posted = false;
        self.momentum_vx = 0.0;
        self.momentum_vy = 0.0;
        self.momentum_step_accum_s = 0.0;
        self.scroll_rem_x = 0.0;
        self.scroll_rem_y = 0.0;
    }

    fn set_left_button(&mut self, down: bool, out: &mut Vec<DmTrackpadAction>) {
        if self.left_button_held == down {
            return;
        }
        self.left_button_held = down;
        out.push(DmTrackpadAction {
            kind: if down {
                DM_TP_ACTION_LEFT_DOWN
            } else {
                DM_TP_ACTION_LEFT_UP
            },
            ..DmTrackpadAction::default()
        });
    }

    fn end_pinch(&mut self, out: &mut Vec<DmTrackpadAction>) {
        if self.pinch_active {
            self.pinch_active = false;
            out.push(DmTrackpadAction {
                kind: DM_TP_ACTION_PINCH_END,
                ..DmTrackpadAction::default()
            });
        }
        self.pinch_rem = 0.0;
    }

    fn end_scroll_phase(&mut self, out: &mut Vec<DmTrackpadAction>) {
        if self.two_did_scroll {
            self.two_did_scroll = false;
            out.push(DmTrackpadAction {
                kind: DM_TP_ACTION_SCROLL,
                scroll_phase: DM_SCROLL_PHASE_ENDED,
                momentum_phase: DM_MOMENTUM_PHASE_NONE,
                ..DmTrackpadAction::default()
            });
        }
    }

    pub fn reset(&mut self, out: &mut Vec<DmTrackpadAction>) {
        self.stop_momentum(out);
        self.end_scroll_phase(out);
        self.end_pinch(out);
        self.physical_left_held = false;
        if self.physical_right_held {
            self.physical_right_held = false;
            out.push(DmTrackpadAction {
                kind: DM_TP_ACTION_RIGHT_UP,
                ..DmTrackpadAction::default()
            });
        }
        if self.left_button_held {
            self.set_left_button(false, out);
        }
        self.contacts.clear();
        self.frame_touched_ids.clear();
        self.frame_saw_up_or_cancel = false;
        self.single_prev = None;
        self.filter_x.reset();
        self.filter_y.reset();
        self.rem_x = 0.0;
        self.rem_y = 0.0;
        self.two_finger_active = false;
        self.two_tap_eligible = false;
        self.two_did_scroll = false;
        self.two_pinch_locked = false;
        self.pending_two_tap = false;
        self.pending_two_momentum = false;
        self.two_prev_mid = None;
        self.scroll_samples.clear();
        let _ = self.multi_finger_router.reset();
        self.three_active = false;
        self.three_drag_active = false;
        self.tap_drag_armed = false;
        self.tap_dragging = false;
        self.drag_release_pending = false;
        self.drag_release_deadline_us = 0;
        self.hold_drag_eligible = false;
        self.hold_dragging = false;
        self.cooldown_until_zero = false;
        self.max_fingers = 0;
        self.max_lifted_travel_mm = 0.0;
    }

    pub fn process_touch(&mut self, input: &DmTrackpadTouchInput, out: &mut Vec<DmTrackpadAction>) {
        if input.aspect_ratio.is_finite() && input.aspect_ratio > 0.25 && input.aspect_ratio < 4.5 {
            self.active_width_mm = self.config.width_mm.max(40.0);
            self.active_height_mm = (self.active_width_mm / input.aspect_ratio as f64)
                .clamp(40.0, self.active_width_mm * 1.2);
        }
        if input.pointer_speed_override.is_finite()
            && input.pointer_speed_override >= 0.4
            && input.pointer_speed_override <= 4.0
        {
            self.pointer_speed_multiplier = input.pointer_speed_override as f64;
        }
        if input.scroll_speed_milli >= 250 && input.scroll_speed_milli <= 4000 {
            self.scroll_speed_multiplier = input.scroll_speed_milli as f64 / 1000.0;
        }

        // Physical click-pad button event.
        if (input.flags & DM_TP_FLAG_PHYSICAL_BUTTON) != 0 {
            let down = input.kind == DM_TP_TOUCH_DOWN;
            let is_right = input.pointer_id == 1;
            if is_right {
                if self.physical_right_held != down {
                    self.physical_right_held = down;
                    out.push(DmTrackpadAction {
                        kind: if down {
                            DM_TP_ACTION_RIGHT_DOWN
                        } else {
                            DM_TP_ACTION_RIGHT_UP
                        },
                        ..DmTrackpadAction::default()
                    });
                }
            } else {
                if down {
                    self.stop_momentum(out);
                    self.drag_release_pending = false;
                    self.drag_release_deadline_us = 0;
                    self.tap_drag_armed = false;
                    self.hold_drag_eligible = false;
                }
                if self.physical_left_held != down {
                    self.physical_left_held = down;
                    let should_hold =
                        down || self.tap_dragging || self.hold_dragging || self.three_drag_active;
                    self.set_left_button(should_hold, out);
                }
            }
            return;
        }

        if input.kind == DM_TP_TOUCH_CANCEL {
            self.reset(out);
            return;
        }

        if !input.norm_x.is_finite() || !input.norm_y.is_finite() {
            return;
        }

        let nx = input.norm_x.clamp(0.0, 1.0);
        let ny = input.norm_y.clamp(0.0, 1.0);
        let id = input.pointer_id;
        let client_us = if input.client_timestamp_us != 0 {
            input.client_timestamp_us
        } else {
            input.host_timestamp_us
        };
        let host_us = input.host_timestamp_us;
        let client_now_s = client_us as f64 * 1.0e-6;
        let is_mt = (input.flags & DM_TP_FLAG_MULTI_TOUCH_FRAME) != 0;
        let has_count = (input.flags & DM_TP_FLAG_HAS_CONTACT_COUNT) != 0;
        let reported_count = ((input.flags & DM_TP_FLAG_CONTACT_COUNT_MASK)
            >> DM_TP_FLAG_CONTACT_COUNT_SHIFT) as usize;

        match input.kind {
            DM_TP_TOUCH_DOWN => {
                self.stop_momentum(out);
                if self.contacts.is_empty() {
                    self.gesture_start_time_s = client_now_s;
                    self.cooldown_until_zero = false;
                    self.max_fingers = 0;
                    self.max_lifted_travel_mm = 0.0;
                    if self.drag_release_pending {
                        self.drag_release_pending = false;
                        self.drag_release_deadline_us = 0;
                        self.hold_drag_eligible = false;
                    } else if (client_now_s - self.recent_tap_up_time_s) <= TAP_DRAG_DOUBLE_WINDOW_S
                    {
                        self.tap_drag_armed = true;
                        self.hold_drag_eligible = false;
                    } else {
                        self.tap_drag_armed = false;
                        self.single_down_host_us = host_us;
                        self.hold_drag_eligible = self.config.enable_hold_drag != 0;
                    }
                }
                self.contacts.insert(
                    id,
                    TpContact {
                        id,
                        norm_x: nx,
                        norm_y: ny,
                        start_time_s: client_now_s,
                        travel_mm: 0.0,
                    },
                );
                if is_mt {
                    self.frame_touched_ids.push(id);
                }
            }
            DM_TP_TOUCH_MOVE => {
                if let Some(existing) = self.contacts.get(&id).copied() {
                    let delta_mm = self.mm_distance(existing.norm_x, existing.norm_y, nx, ny);
                    if let Some(entry) = self.contacts.get_mut(&id) {
                        entry.travel_mm += delta_mm;
                        entry.norm_x = nx;
                        entry.norm_y = ny;
                    }
                } else {
                    if self.contacts.is_empty() {
                        self.gesture_start_time_s = client_now_s;
                    }
                    self.contacts.insert(
                        id,
                        TpContact {
                            id,
                            norm_x: nx,
                            norm_y: ny,
                            start_time_s: client_now_s,
                            travel_mm: 0.0,
                        },
                    );
                }
                if is_mt {
                    self.frame_touched_ids.push(id);
                }
            }
            DM_TP_TOUCH_UP => {
                if let Some(removed) = self.contacts.remove(&id) {
                    if removed.travel_mm > self.max_lifted_travel_mm {
                        self.max_lifted_travel_mm = removed.travel_mm;
                    }
                }
                if is_mt {
                    self.frame_saw_up_or_cancel = true;
                }
            }
            _ => return,
        }

        if is_mt && (input.flags & DM_TP_FLAG_FRAME_COMMIT) == 0 {
            return;
        }

        if is_mt {
            self.reconcile_contacts(reported_count, has_count);
            self.frame_touched_ids.clear();
            self.frame_saw_up_or_cancel = false;
        }

        let count = self.contacts.len() as i32;
        if count > self.max_fingers {
            self.max_fingers = count;
        }

        self.evaluate(client_us, client_now_s, host_us, out);
    }

    fn reconcile_contacts(&mut self, reported_count: usize, has_count: bool) {
        if reported_count == 0 {
            if has_count && self.frame_saw_up_or_cancel && !self.contacts.is_empty() {
                for c in self.contacts.values() {
                    if c.travel_mm > self.max_lifted_travel_mm {
                        self.max_lifted_travel_mm = c.travel_mm;
                    }
                }
                self.contacts.clear();
            }
            return;
        }
        while self.contacts.len() > reported_count {
            let mut victim: Option<(i32, bool, f64)> = None;
            for (&cid, c) in &self.contacts {
                let touched = self.frame_touched_ids.contains(&cid);
                let replace = match victim {
                    None => true,
                    Some((_, v_touched, v_start)) => {
                        (!touched && v_touched)
                            || (touched == v_touched && c.start_time_s < v_start)
                    }
                };
                if replace {
                    victim = Some((cid, touched, c.start_time_s));
                }
            }
            if let Some((cid, _, _)) = victim {
                if let Some(removed) = self.contacts.remove(&cid) {
                    if removed.travel_mm > self.max_lifted_travel_mm {
                        self.max_lifted_travel_mm = removed.travel_mm;
                    }
                }
            } else {
                break;
            }
        }
    }

    fn drop_multi_finger_to_cooldown(
        &mut self,
        remaining: i32,
        client_us: u64,
        out: &mut Vec<DmTrackpadAction>,
    ) {
        let ev = DmGestureTouchEvent {
            contact_count: remaining,
            allow_three_finger_drag: 1,
            suppressed: self.config.suppress_tap_and_system_gestures,
            _reserved: [0; 2],
            centroid_x: 0.0,
            centroid_y: 0.0,
            width_mm: self.active_width_mm,
            height_mm: self.active_height_mm,
            timestamp_us: client_us,
        };
        let step = self.multi_finger_router.process_event(&ev);
        if self.three_drag_active || step.kind == DM_GESTURE_ACTION_THREE_FINGER_DRAG_END {
            self.three_drag_active = false;
            let hold = self.physical_left_held;
            self.set_left_button(hold, out);
        }
        self.three_active = false;
        self.cooldown_until_zero = true;
    }

    fn evaluate(
        &mut self,
        client_us: u64,
        client_now_s: f64,
        host_us: u64,
        out: &mut Vec<DmTrackpadAction>,
    ) {
        let count = self.contacts.len();
        if count == 0 {
            self.handle_zero_contacts(client_us, client_now_s, host_us, out);
            return;
        }
        if self.cooldown_until_zero {
            if count >= 4 && self.multi_finger_router.is_in_cooldown() {
                let ev = DmGestureTouchEvent {
                    contact_count: count as i32,
                    allow_three_finger_drag: 1,
                    suppressed: self.config.suppress_tap_and_system_gestures,
                    _reserved: [0; 2],
                    centroid_x: 0.0,
                    centroid_y: 0.0,
                    width_mm: self.active_width_mm,
                    height_mm: self.active_height_mm,
                    timestamp_us: client_us,
                };
                let _ = self.multi_finger_router.process_event(&ev);
            }
            return;
        }
        if count == 1 {
            if self.two_finger_active {
                self.pending_two_tap = self.two_tap_eligible;
                self.pending_two_momentum = self.two_did_scroll && !self.two_pinch_locked;
                self.two_finger_active = false;
                self.end_pinch(out);
                self.cooldown_until_zero = true;
                return;
            }
            if self.three_active || self.three_drag_active || self.multi_finger_router.is_active() {
                self.drop_multi_finger_to_cooldown(count as i32, client_us, out);
                return;
            }
            self.handle_one_finger(client_now_s, host_us, out);
            return;
        }
        if count == 2 {
            if self.three_active
                || self.three_drag_active
                || self.multi_finger_router.is_active()
                || self.max_fingers >= 3
            {
                self.drop_multi_finger_to_cooldown(count as i32, client_us, out);
                return;
            }
            if self.tap_dragging || self.hold_dragging {
                self.tap_dragging = false;
                self.hold_dragging = false;
                let hold = self.physical_left_held;
                self.set_left_button(hold, out);
            }
            self.tap_drag_armed = false;
            self.hold_drag_eligible = false;
            self.drag_release_pending = false;
            self.single_prev = None;
            self.handle_two_fingers(client_now_s, out);
            return;
        }

        // count >= 3
        self.end_scroll_phase(out);
        self.end_pinch(out);
        self.two_finger_active = false;
        self.two_tap_eligible = false;
        self.two_pinch_locked = false;
        if self.tap_dragging || self.hold_dragging {
            self.tap_dragging = false;
            self.hold_dragging = false;
            let hold = self.physical_left_held;
            self.set_left_button(hold, out);
        }
        self.tap_drag_armed = false;
        self.hold_drag_eligible = false;
        self.drag_release_pending = false;
        self.single_prev = None;
        self.handle_multi_fingers(client_us, out);
    }

    fn handle_zero_contacts(
        &mut self,
        client_us: u64,
        client_now_s: f64,
        host_us: u64,
        out: &mut Vec<DmTrackpadAction>,
    ) {
        self.end_pinch(out);
        let zero_ev = DmGestureTouchEvent {
            contact_count: 0,
            allow_three_finger_drag: 1,
            suppressed: self.config.suppress_tap_and_system_gestures,
            _reserved: [0; 2],
            centroid_x: 0.0,
            centroid_y: 0.0,
            width_mm: self.active_width_mm,
            height_mm: self.active_height_mm,
            timestamp_us: client_us,
        };
        let zero_step = self.multi_finger_router.process_event(&zero_ev);
        let was_router_dragging = zero_step.kind == DM_GESTURE_ACTION_THREE_FINGER_DRAG_END;
        if self.three_drag_active || was_router_dragging {
            self.three_drag_active = false;
            let hold = self.physical_left_held;
            self.set_left_button(hold, out);
        }
        self.end_scroll_phase(out);

        if self.hold_dragging {
            self.hold_dragging = false;
            self.hold_drag_eligible = false;
            let hold = self.physical_left_held;
            self.set_left_button(hold, out);
        } else if self.tap_dragging {
            self.drag_release_pending = true;
            self.drag_release_deadline_us = host_us.saturating_add(TAP_DRAG_RELEASE_GRACE_US);
        } else if self.physical_left_held {
            // Keep physical left button held while user repositions finger.
        } else if self.config.suppress_tap_and_system_gestures == 0
            && zero_step.kind == DM_GESTURE_ACTION_THREE_FINGER_TAP
        {
            out.push(DmTrackpadAction {
                kind: DM_TP_ACTION_MIDDLE_CLICK,
                ..DmTrackpadAction::default()
            });
        } else if self.config.suppress_tap_and_system_gestures == 0
            && ((self.two_finger_active && self.two_tap_eligible) || self.pending_two_tap)
        {
            if (client_now_s - self.gesture_start_time_s) < TWO_FINGER_TAP_MAX_DURATION_S
                && self.max_lifted_travel_mm < TWO_FINGER_TAP_MAX_TRAVEL_MM
            {
                out.push(DmTrackpadAction {
                    kind: DM_TP_ACTION_RIGHT_DOWN,
                    ..DmTrackpadAction::default()
                });
                out.push(DmTrackpadAction {
                    kind: DM_TP_ACTION_RIGHT_UP,
                    ..DmTrackpadAction::default()
                });
            }
        } else if (self.two_finger_active && !self.two_pinch_locked) || self.pending_two_momentum {
            // Scroll phase ended above; launch momentum from recent scroll samples.
            if !self.scroll_samples.is_empty() {
                self.launch_momentum(client_now_s, host_us);
            }
        } else if self.config.suppress_tap_and_system_gestures == 0
            && self.max_fingers == 1
            && !self.cooldown_until_zero
            && (client_now_s - self.gesture_start_time_s) < TAP_MAX_DURATION_S
            && self.max_lifted_travel_mm < TAP_MAX_TRAVEL_MM
        {
            out.push(DmTrackpadAction {
                kind: DM_TP_ACTION_LEFT_DOWN,
                ..DmTrackpadAction::default()
            });
            out.push(DmTrackpadAction {
                kind: DM_TP_ACTION_LEFT_UP,
                ..DmTrackpadAction::default()
            });
            self.recent_tap_up_time_s = client_now_s;
        }

        self.single_prev = None;
        self.filter_x.reset();
        self.filter_y.reset();
        self.rem_x = 0.0;
        self.rem_y = 0.0;
        self.two_finger_active = false;
        self.two_tap_eligible = false;
        self.two_did_scroll = false;
        self.two_pinch_locked = false;
        self.pending_two_tap = false;
        self.pending_two_momentum = false;
        self.two_prev_mid = None;
        self.scroll_samples.clear();
        self.three_active = false;
        self.three_drag_active = false;
        self.tap_drag_armed = false;
        self.hold_drag_eligible = false;
        self.cooldown_until_zero = false;
        self.max_fingers = 0;
        self.max_lifted_travel_mm = 0.0;
    }

    fn handle_one_finger(
        &mut self,
        client_now_s: f64,
        host_us: u64,
        out: &mut Vec<DmTrackpadAction>,
    ) {
        let Some(c) = self.contacts.values().next().copied() else {
            return;
        };
        if self.config.enable_hold_drag != 0 {
            if c.travel_mm >= HOLD_DRAG_MAX_TRAVEL_MM {
                self.hold_drag_eligible = false;
            } else if self.hold_drag_eligible
                && !self.hold_dragging
                && !self.tap_dragging
                && host_us.saturating_sub(self.single_down_host_us) >= HOLD_DRAG_DELAY_US
            {
                self.hold_drag_eligible = false;
                self.hold_dragging = true;
                self.set_left_button(true, out);
            }
        }

        let raw_x_mm = c.norm_x as f64 * self.active_width_mm;
        let raw_y_mm = c.norm_y as f64 * self.active_height_mm;
        if let Some(prev) = &self.single_prev {
            if prev.id == c.id {
                let dt = (client_now_s - prev.client_time_s).clamp(0.001, 0.1);
                let filt_x = self.filter_x.filter(raw_x_mm, dt);
                let filt_y = self.filter_y.filter(raw_y_mm, dt);
                let fx = filt_x - prev.filt_x;
                let fy = filt_y - prev.filt_y;
                self.single_prev = Some(SinglePrev {
                    id: c.id,
                    filt_x,
                    filt_y,
                    client_time_s: client_now_s,
                });
                if self.tap_drag_armed
                    && !self.tap_dragging
                    && (c.travel_mm >= 0.4 || fx.hypot(fy) >= 0.25)
                {
                    self.tap_drag_armed = false;
                    self.hold_drag_eligible = false;
                    self.tap_dragging = true;
                    self.set_left_button(true, out);
                }
                self.emit_relative_move_mm(fx, fy, dt, true, out);
                return;
            }
        }

        self.filter_x.reset();
        self.filter_y.reset();
        let _ = self.filter_x.filter(raw_x_mm, MOMENTUM_STEP_S);
        let _ = self.filter_y.filter(raw_y_mm, MOMENTUM_STEP_S);
        self.single_prev = Some(SinglePrev {
            id: c.id,
            filt_x: raw_x_mm,
            filt_y: raw_y_mm,
            client_time_s: client_now_s,
        });
    }

    fn emit_relative_move_mm(
        &mut self,
        fx_mm: f64,
        fy_mm: f64,
        dt_s: f64,
        apply_accel: bool,
        out: &mut Vec<DmTrackpadAction>,
    ) {
        let gain = if apply_accel {
            let speed = fx_mm.hypot(fy_mm) / dt_s.max(0.001);
            pointer_gain_for_speed_mm_s(speed)
        } else {
            1.0
        };
        let scale = self.config.base_counts_per_mm
            * self.pointer_speed_multiplier
            * self.config.host_pointer_speed_gain
            * gain;
        let dx_f = fx_mm * scale;
        let dy_f = fy_mm * scale;
        self.rem_x += dx_f;
        self.rem_y += dy_f;
        let ix = self.rem_x.trunc() as i32;
        let iy = self.rem_y.trunc() as i32;
        if ix != 0 || iy != 0 {
            self.rem_x -= ix as f64;
            self.rem_y -= iy as f64;
            let dragging = u8::from(
                self.tap_dragging
                    || self.hold_dragging
                    || self.physical_left_held
                    || self.three_drag_active,
            );
            out.push(DmTrackpadAction {
                kind: DM_TP_ACTION_MOVE,
                dx: ix,
                dy: iy,
                dragging,
                dx_f,
                dy_f,
                ..DmTrackpadAction::default()
            });
        }
    }

    fn handle_two_fingers(&mut self, client_now_s: f64, out: &mut Vec<DmTrackpadAction>) {
        let mut iter = self.contacts.values();
        let (Some(a), Some(b)) = (iter.next().copied(), iter.next().copied()) else {
            return;
        };
        let mx = 0.5 * (a.norm_x + b.norm_x);
        let my = 0.5 * (a.norm_y + b.norm_y);
        let dist_mm = self.mm_distance(a.norm_x, a.norm_y, b.norm_x, b.norm_y);

        if !self.two_finger_active {
            self.two_finger_active = true;
            self.two_did_scroll = false;
            self.two_pinch_locked = false;
            self.two_tap_eligible = (a.start_time_s - b.start_time_s).abs()
                <= TWO_FINGER_TAP_JOIN_WINDOW_S
                && a.travel_mm < TWO_FINGER_TAP_MAX_TRAVEL_MM
                && b.travel_mm < TWO_FINGER_TAP_MAX_TRAVEL_MM;
            self.two_start_mid = (mx, my);
            self.two_prev_mid = Some((mx, my, client_now_s));
            self.two_start_dist_mm = dist_mm;
            self.two_prev_dist_mm = dist_mm;
            self.two_pinch_ref_dist_mm = dist_mm;
            self.scroll_samples.clear();
            self.pinch_rem = 0.0;
            return;
        }

        if a.travel_mm >= TWO_FINGER_TAP_MAX_TRAVEL_MM
            || b.travel_mm >= TWO_FINGER_TAP_MAX_TRAVEL_MM
        {
            self.two_tap_eligible = false;
        }
        let Some((prev_mx, prev_my, prev_t)) = self.two_prev_mid else {
            return;
        };
        let dt = (client_now_s - prev_t).clamp(0.001, 0.1);
        let dx_mm = (mx as f64 - prev_mx as f64) * self.active_width_mm;
        let dy_mm = (my as f64 - prev_my as f64) * self.active_height_mm;
        let step_dist_mm = dist_mm - self.two_prev_dist_mm;
        self.two_prev_mid = Some((mx, my, client_now_s));
        self.two_prev_dist_mm = dist_mm;

        let centroid_mm = self.mm_distance(self.two_start_mid.0, self.two_start_mid.1, mx, my);
        let dist_delta_mm = (dist_mm - self.two_start_dist_mm).abs();

        if !self.two_did_scroll
            && (self.two_pinch_locked
                || (dist_delta_mm > PINCH_LOCK_DELTA_MM && dist_delta_mm > centroid_mm * 1.15))
        {
            self.two_pinch_locked = true;
            self.two_tap_eligible = false;
            if self.config.pinch_step_mm > 0.0 {
                let step = dist_mm - self.two_pinch_ref_dist_mm;
                if step >= self.config.pinch_step_mm {
                    out.push(DmTrackpadAction {
                        kind: DM_TP_ACTION_PINCH_ZOOM,
                        dx: 1,
                        pinch_delta_f: 1.0,
                        ..DmTrackpadAction::default()
                    });
                    self.two_pinch_ref_dist_mm = dist_mm;
                } else if step <= -self.config.pinch_step_mm {
                    out.push(DmTrackpadAction {
                        kind: DM_TP_ACTION_PINCH_ZOOM,
                        dx: -1,
                        pinch_delta_f: -1.0,
                        ..DmTrackpadAction::default()
                    });
                    self.two_pinch_ref_dist_mm = dist_mm;
                }
            } else {
                if !self.pinch_active {
                    self.pinch_active = true;
                    out.push(DmTrackpadAction {
                        kind: DM_TP_ACTION_PINCH_BEGIN,
                        ..DmTrackpadAction::default()
                    });
                }
                let delta_units = step_dist_mm * self.config.scroll_units_per_mm;
                self.pinch_rem += delta_units;
                let wheel = self.pinch_rem.trunc() as i32;
                if wheel != 0 {
                    self.pinch_rem -= wheel as f64;
                    out.push(DmTrackpadAction {
                        kind: DM_TP_ACTION_PINCH_ZOOM,
                        dx: wheel,
                        pinch_delta_f: delta_units,
                        ..DmTrackpadAction::default()
                    });
                }
            }
            return;
        }

        let scroll_scale = self.config.scroll_units_per_mm * self.scroll_speed_multiplier;
        let x_sign = if self.config.invert_scroll_x != 0 {
            -1.0
        } else {
            1.0
        };
        let px_x = x_sign * dx_mm * scroll_scale;
        let px_y = dy_mm * scroll_scale;

        if dx_mm.hypot(dy_mm) > 0.25 || centroid_mm > 1.5 {
            self.scroll_rem_x += px_x;
            self.scroll_rem_y += px_y;
            let ix = self.scroll_rem_x.trunc() as i32;
            let iy = self.scroll_rem_y.trunc() as i32;
            self.scroll_rem_x -= ix as f64;
            self.scroll_rem_y -= iy as f64;
            if ix != 0 || iy != 0 {
                let phase = if self.two_did_scroll {
                    DM_SCROLL_PHASE_CHANGED
                } else {
                    DM_SCROLL_PHASE_BEGAN
                };
                out.push(DmTrackpadAction {
                    kind: DM_TP_ACTION_SCROLL,
                    dx: ix,
                    dy: iy,
                    scroll_phase: phase,
                    momentum_phase: DM_MOMENTUM_PHASE_NONE,
                    dx_f: px_x,
                    dy_f: px_y,
                    ..DmTrackpadAction::default()
                });
                self.two_did_scroll = true;
            } else if !self.two_did_scroll {
                self.two_did_scroll = true;
            }
            self.two_tap_eligible = false;
            self.scroll_samples.push_back(ScrollSample {
                timestamp_s: client_now_s,
                vx_per_s: px_x / dt,
                vy_per_s: px_y / dt,
            });
            while let Some(front) = self.scroll_samples.front() {
                if (client_now_s - front.timestamp_s) > VELOCITY_WINDOW_S {
                    self.scroll_samples.pop_front();
                } else {
                    break;
                }
            }
        }
    }

    fn handle_multi_fingers(&mut self, client_us: u64, out: &mut Vec<DmTrackpadAction>) {
        let count = self.contacts.len();
        if count == 0 {
            return;
        }
        if self.config.suppress_tap_and_system_gestures != 0 {
            if self.multi_finger_router.reset() || self.three_drag_active {
                self.three_drag_active = false;
                let hold = self.physical_left_held;
                self.set_left_button(hold, out);
            }
            self.three_active = false;
            return;
        }

        let mut sum_x = 0.0_f64;
        let mut sum_y = 0.0_f64;
        for c in self.contacts.values() {
            sum_x += c.norm_x as f64;
            sum_y += c.norm_y as f64;
        }
        let cx = sum_x / count as f64;
        let cy = sum_y / count as f64;
        self.three_active = true;

        let ev = DmGestureTouchEvent {
            contact_count: count as i32,
            allow_three_finger_drag: 1,
            suppressed: 0,
            _reserved: [0; 2],
            centroid_x: cx,
            centroid_y: cy,
            width_mm: self.active_width_mm,
            height_mm: self.active_height_mm,
            timestamp_us: client_us,
        };
        let step = self.multi_finger_router.process_event(&ev);
        match step.kind {
            DM_GESTURE_ACTION_THREE_FINGER_DRAG_BEGIN => {
                self.three_drag_active = true;
                self.set_left_button(true, out);
                if step.drag_dx_mm.abs() > 1.0e-6 || step.drag_dy_mm.abs() > 1.0e-6 {
                    self.emit_relative_move_mm(
                        step.drag_dx_mm,
                        step.drag_dy_mm,
                        step.dt_s,
                        false,
                        out,
                    );
                }
            }
            DM_GESTURE_ACTION_THREE_FINGER_DRAG_MOVE => {
                self.emit_relative_move_mm(step.drag_dx_mm, step.drag_dy_mm, step.dt_s, false, out);
            }
            DM_GESTURE_ACTION_THREE_FINGER_DRAG_END => {
                self.three_drag_active = false;
                let hold = self.physical_left_held;
                self.set_left_button(hold, out);
                self.cooldown_until_zero = true;
            }
            DM_GESTURE_ACTION_SHORTCUT => {
                self.stop_momentum(out);
                if self.three_drag_active {
                    self.three_drag_active = false;
                }
                if self.left_button_held && !self.physical_left_held {
                    self.set_left_button(false, out);
                }
                let kind = if step.finger_count >= 4 {
                    DM_TP_ACTION_FOUR_FINGER_SWIPE
                } else {
                    DM_TP_ACTION_THREE_FINGER_SWIPE
                };
                out.push(DmTrackpadAction {
                    kind,
                    direction: step.direction,
                    shortcut: step.shortcut,
                    ..DmTrackpadAction::default()
                });
                self.cooldown_until_zero = true;
            }
            DM_GESTURE_ACTION_COOLDOWN => {
                self.three_drag_active = false;
                self.cooldown_until_zero = true;
            }
            _ => {}
        }
    }

    fn launch_momentum(&mut self, client_now_s: f64, host_us: u64) {
        let mut sum_w = 0.0;
        let mut sum_vx = 0.0;
        let mut sum_vy = 0.0;
        for s in &self.scroll_samples {
            let age = (client_now_s - s.timestamp_s).max(0.0);
            if age > VELOCITY_WINDOW_S {
                continue;
            }
            let w = 1.0 + (VELOCITY_WINDOW_S - age) / VELOCITY_WINDOW_S;
            sum_w += w;
            sum_vx += w * s.vx_per_s;
            sum_vy += w * s.vy_per_s;
        }
        self.scroll_samples.clear();
        if sum_w <= 0.0 {
            return;
        }
        let vx = sum_vx / sum_w;
        let vy = sum_vy / sum_w;
        if vx.hypot(vy) < self.config.momentum_start_threshold {
            return;
        }
        self.momentum_active = true;
        self.momentum_began_posted = false;
        self.momentum_vx = vx;
        self.momentum_vy = vy;
        self.momentum_last_tick_us = host_us;
        self.momentum_step_accum_s = 0.0;
    }

    pub fn tick_momentum(&mut self, now_us: u64, out: &mut Vec<DmTrackpadAction>) {
        // Stationary hold-to-drag timeout (Windows).
        if self.config.enable_hold_drag != 0
            && self.contacts.len() == 1
            && self.hold_drag_eligible
            && !self.hold_dragging
            && !self.tap_dragging
            && !self.cooldown_until_zero
            && now_us.saturating_sub(self.single_down_host_us) >= HOLD_DRAG_DELAY_US
        {
            if let Some(c) = self.contacts.values().next() {
                if c.travel_mm < HOLD_DRAG_MAX_TRAVEL_MM {
                    self.hold_drag_eligible = false;
                    self.hold_dragging = true;
                    self.set_left_button(true, out);
                }
            }
        }

        // Tap-and-drag 150ms relay grace expiration.
        if self.drag_release_pending && now_us >= self.drag_release_deadline_us {
            self.drag_release_pending = false;
            self.drag_release_deadline_us = 0;
            self.tap_dragging = false;
            let hold = self.physical_left_held;
            self.set_left_button(hold, out);
        }

        if !self.momentum_active || now_us <= self.momentum_last_tick_us {
            return;
        }
        let elapsed = ((now_us - self.momentum_last_tick_us) as f64 * 1.0e-6).min(0.1);
        self.momentum_last_tick_us = now_us;
        self.momentum_step_accum_s += elapsed;

        while self.momentum_step_accum_s >= MOMENTUM_STEP_S && self.momentum_active {
            self.momentum_step_accum_s -= MOMENTUM_STEP_S;
            let dx_f = self.momentum_vx * MOMENTUM_STEP_S;
            let dy_f = self.momentum_vy * MOMENTUM_STEP_S;
            self.scroll_rem_x += dx_f;
            self.scroll_rem_y += dy_f;
            let ix = self.scroll_rem_x.trunc() as i32;
            let iy = self.scroll_rem_y.trunc() as i32;
            if ix != 0 || iy != 0 {
                self.scroll_rem_x -= ix as f64;
                self.scroll_rem_y -= iy as f64;
                let phase = if self.momentum_began_posted {
                    DM_MOMENTUM_PHASE_CHANGED
                } else {
                    DM_MOMENTUM_PHASE_BEGAN
                };
                self.momentum_began_posted = true;
                out.push(DmTrackpadAction {
                    kind: DM_TP_ACTION_SCROLL,
                    dx: ix,
                    dy: iy,
                    scroll_phase: DM_SCROLL_PHASE_ENDED,
                    momentum_phase: phase,
                    dx_f,
                    dy_f,
                    ..DmTrackpadAction::default()
                });
            }
            self.momentum_vx *= self.config.momentum_decay_per_step;
            self.momentum_vy *= self.config.momentum_decay_per_step;
            if self.momentum_vx.hypot(self.momentum_vy) < self.config.momentum_stop_threshold {
                self.stop_momentum(out);
            }
        }
    }
}

unsafe fn write_actions(
    actions: &[DmTrackpadAction],
    out_actions: *mut DmTrackpadAction,
    out_cap: usize,
) -> usize {
    if !out_actions.is_null() && out_cap > 0 {
        let count = actions.len().min(out_cap);
        for (i, action) in actions.iter().take(count).enumerate() {
            ptr::write(out_actions.add(i), *action);
        }
    }
    actions.len()
}

/// Returns the default `DmTrackpadConfig` (matching macOS QuartzCompatible defaults).
#[no_mangle]
pub extern "C" fn dm_trackpad_config_default() -> DmTrackpadConfig {
    DmTrackpadConfig::default()
}

/// Computes the piecewise S-curve pointer acceleration gain in [0.8, 4.5].
#[no_mangle]
pub extern "C" fn dm_trackpad_pointer_gain_for_speed(speed_mm_s: f64) -> f64 {
    pointer_gain_for_speed_mm_s(speed_mm_s)
}

/// Allocates a new `DmTrackpadEngine`. Uses defaults when `cfg` is NULL.
///
/// # Safety
/// If `cfg` is non-NULL, it must point to an initialized `DmTrackpadConfig`.
#[no_mangle]
pub unsafe extern "C" fn dm_trackpad_create(cfg: *const DmTrackpadConfig) -> *mut DmTrackpadEngine {
    let config = if cfg.is_null() {
        DmTrackpadConfig::default()
    } else {
        *cfg
    };
    Box::into_raw(Box::new(DmTrackpadEngine::new(config)))
}

/// Frees a `DmTrackpadEngine` created by `dm_trackpad_create`.
///
/// # Safety
/// `engine` must be NULL or a live pointer returned by `dm_trackpad_create`
/// that has not already been destroyed.
#[no_mangle]
pub unsafe extern "C" fn dm_trackpad_destroy(engine: *mut DmTrackpadEngine) {
    if !engine.is_null() {
        drop(Box::from_raw(engine));
    }
}

/// Updates configuration on an existing `DmTrackpadEngine`.
///
/// # Safety
/// Any non-NULL pointer must be valid and properly aligned.
#[no_mangle]
pub unsafe extern "C" fn dm_trackpad_set_config(
    engine: *mut DmTrackpadEngine,
    cfg: *const DmTrackpadConfig,
) {
    if engine.is_null() || cfg.is_null() {
        return;
    }
    (*engine).set_config(*cfg);
}

/// Updates only the embedded multi-finger gesture configuration.
///
/// # Safety
/// Any non-NULL pointer must be valid and properly aligned.
#[no_mangle]
pub unsafe extern "C" fn dm_trackpad_set_gesture_config(
    engine: *mut DmTrackpadEngine,
    cfg: *const DmGestureConfig,
) {
    if engine.is_null() || cfg.is_null() {
        return;
    }
    (*engine).set_gesture_config(*cfg);
}

/// Resets engine state and emits any required button-up / scroll-end / pinch-end actions.
/// Returns the total action count (writes up to `out_cap` into `out_actions`).
///
/// # Safety
/// Any non-NULL pointer must be valid, properly aligned, and (for `out_actions`)
/// writable for at least `out_cap` elements.
#[no_mangle]
pub unsafe extern "C" fn dm_trackpad_reset(
    engine: *mut DmTrackpadEngine,
    out_actions: *mut DmTrackpadAction,
    out_cap: usize,
) -> usize {
    if engine.is_null() {
        return 0;
    }
    let mut actions = Vec::with_capacity(6);
    (*engine).reset(&mut actions);
    write_actions(&actions, out_actions, out_cap)
}

/// Processes a single trackpad touch or physical button event.
/// Returns the total action count (writes up to `out_cap` into `out_actions`).
///
/// # Safety
/// Any non-NULL pointer must be valid, properly aligned, and (for `out_actions`)
/// writable for at least `out_cap` elements.
#[no_mangle]
pub unsafe extern "C" fn dm_trackpad_process_touch(
    engine: *mut DmTrackpadEngine,
    input: *const DmTrackpadTouchInput,
    out_actions: *mut DmTrackpadAction,
    out_cap: usize,
) -> usize {
    if engine.is_null() || input.is_null() {
        return 0;
    }
    let mut actions = Vec::with_capacity(4);
    (*engine).process_touch(&*input, &mut actions);
    write_actions(&actions, out_actions, out_cap)
}

/// Advances 120 Hz inertia momentum decay and release/hold-drag timers using host monotonic time.
/// Returns the total action count (writes up to `out_cap` into `out_actions`).
///
/// # Safety
/// Any non-NULL pointer must be valid, properly aligned, and (for `out_actions`)
/// writable for at least `out_cap` elements.
#[no_mangle]
pub unsafe extern "C" fn dm_trackpad_tick_momentum(
    engine: *mut DmTrackpadEngine,
    now_us: u64,
    out_actions: *mut DmTrackpadAction,
    out_cap: usize,
) -> usize {
    if engine.is_null() {
        return 0;
    }
    let mut actions = Vec::with_capacity(8);
    (*engine).tick_momentum(now_us, &mut actions);
    write_actions(&actions, out_actions, out_cap)
}

/// Returns 1 if inertia momentum scrolling is currently active.
///
/// # Safety
/// `engine` must be NULL or a valid `DmTrackpadEngine` pointer.
#[no_mangle]
pub unsafe extern "C" fn dm_trackpad_is_momentum_active(engine: *const DmTrackpadEngine) -> u8 {
    if engine.is_null() {
        return 0;
    }
    u8::from((*engine).is_momentum_active())
}

/// Returns 1 if the engine has active momentum or pending drag-release / hold-drag timers.
///
/// # Safety
/// `engine` must be NULL or a valid `DmTrackpadEngine` pointer.
#[no_mangle]
pub unsafe extern "C" fn dm_trackpad_has_pending_timers(engine: *const DmTrackpadEngine) -> u8 {
    if engine.is_null() {
        return 0;
    }
    u8::from((*engine).has_pending_timers())
}

/// Returns 1 if the engine currently tracks contacts, held buttons, scrolling, pinch, or momentum.
///
/// # Safety
/// `engine` must be NULL or a valid `DmTrackpadEngine` pointer.
#[no_mangle]
pub unsafe extern "C" fn dm_trackpad_has_active_state(engine: *const DmTrackpadEngine) -> u8 {
    if engine.is_null() {
        return 0;
    }
    u8::from((*engine).has_active_state())
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::gestures::{
        DM_GESTURE_DIR_UP, DM_GESTURE_MODE_THREE_ONLY, DM_GESTURE_SHORTCUT_OVERVIEW,
    };

    fn tp(kind: i32, id: i32, x: f32, y: f32, t_us: u64, commit: bool) -> DmTrackpadTouchInput {
        DmTrackpadTouchInput {
            kind,
            pointer_id: id,
            flags: DM_TP_FLAG_MULTI_TOUCH_FRAME | if commit { DM_TP_FLAG_FRAME_COMMIT } else { 0 },
            scroll_speed_milli: 0,
            norm_x: x,
            norm_y: y,
            aspect_ratio: 1.6667,
            pointer_speed_override: 0.0,
            client_timestamp_us: t_us,
            host_timestamp_us: t_us,
        }
    }

    #[test]
    fn s_curve_monotonic_and_bounded() {
        let g_slow = pointer_gain_for_speed_mm_s(10.0);
        let g_mid = pointer_gain_for_speed_mm_s(120.0);
        let g_fast = pointer_gain_for_speed_mm_s(500.0);
        assert!((0.8..=1.0).contains(&g_slow));
        assert!(g_mid > 1.0 && g_mid <= 3.2);
        assert!(g_fast > g_mid && g_fast <= 4.5);
        assert_eq!(pointer_gain_for_speed_mm_s(f64::NAN), 0.8);
    }

    #[test]
    fn single_tap_and_tap_drag_with_150ms_grace() {
        let mut engine = DmTrackpadEngine::new(DmTrackpadConfig::default());
        let mut out = Vec::new();

        engine.process_touch(
            &tp(DM_TP_TOUCH_DOWN, 1, 0.5, 0.5, 1_000_000, true),
            &mut out,
        );
        engine.process_touch(
            &tp(DM_TP_TOUCH_UP, 1, 0.501, 0.501, 1_070_000, true),
            &mut out,
        );
        assert_eq!(out.len(), 2);
        assert_eq!(out[0].kind, DM_TP_ACTION_LEFT_DOWN);
        assert_eq!(out[1].kind, DM_TP_ACTION_LEFT_UP);

        out.clear();
        engine.process_touch(
            &tp(DM_TP_TOUCH_DOWN, 1, 0.5, 0.5, 1_150_000, true),
            &mut out,
        );
        engine.process_touch(
            &tp(DM_TP_TOUCH_MOVE, 1, 0.56, 0.52, 1_170_000, true),
            &mut out,
        );
        assert!(out.iter().any(|a| a.kind == DM_TP_ACTION_LEFT_DOWN));
        assert!(out
            .iter()
            .any(|a| a.kind == DM_TP_ACTION_MOVE && a.dragging == 1));

        out.clear();
        engine.process_touch(
            &tp(DM_TP_TOUCH_UP, 1, 0.56, 0.52, 1_200_000, true),
            &mut out,
        );
        engine.tick_momentum(1_260_000, &mut out);
        assert!(!out.iter().any(|a| a.kind == DM_TP_ACTION_LEFT_UP));
        engine.tick_momentum(1_360_000, &mut out);
        assert!(out.iter().any(|a| a.kind == DM_TP_ACTION_LEFT_UP));
    }

    #[test]
    fn sequential_two_finger_right_tap() {
        let mut engine = DmTrackpadEngine::new(DmTrackpadConfig::default());
        let mut out = Vec::new();
        engine.process_touch(
            &tp(DM_TP_TOUCH_DOWN, 1, 0.4, 0.4, 2_000_000, false),
            &mut out,
        );
        engine.process_touch(
            &tp(DM_TP_TOUCH_DOWN, 2, 0.45, 0.4, 2_010_000, true),
            &mut out,
        );
        engine.process_touch(&tp(DM_TP_TOUCH_UP, 1, 0.4, 0.4, 2_060_000, false), &mut out);
        engine.process_touch(
            &tp(DM_TP_TOUCH_MOVE, 2, 0.45, 0.4, 2_060_000, true),
            &mut out,
        );
        engine.process_touch(&tp(DM_TP_TOUCH_UP, 2, 0.45, 0.4, 2_080_000, true), &mut out);
        assert_eq!(out.len(), 2);
        assert_eq!(out[0].kind, DM_TP_ACTION_RIGHT_DOWN);
        assert_eq!(out[1].kind, DM_TP_ACTION_RIGHT_UP);
    }

    #[test]
    fn scroll_momentum_and_instant_brake_with_mismatched_clocks() {
        let mut engine = DmTrackpadEngine::new(DmTrackpadConfig::default());
        let mut out = Vec::new();

        let frame = |kind, id, x, y, c_us: u64, h_us: u64, commit| {
            let mut inp = tp(kind, id, x, y, c_us, commit);
            inp.host_timestamp_us = h_us;
            inp
        };

        // Client clock +490s ahead of host clock.
        engine.process_touch(
            &frame(
                DM_TP_TOUCH_DOWN,
                1,
                0.5,
                0.8,
                500_000_000,
                10_000_000,
                false,
            ),
            &mut out,
        );
        engine.process_touch(
            &frame(
                DM_TP_TOUCH_DOWN,
                2,
                0.55,
                0.8,
                500_000_000,
                10_000_000,
                true,
            ),
            &mut out,
        );
        engine.process_touch(
            &frame(
                DM_TP_TOUCH_MOVE,
                1,
                0.5,
                0.65,
                500_016_000,
                10_016_000,
                false,
            ),
            &mut out,
        );
        engine.process_touch(
            &frame(
                DM_TP_TOUCH_MOVE,
                2,
                0.55,
                0.65,
                500_016_000,
                10_016_000,
                true,
            ),
            &mut out,
        );
        engine.process_touch(
            &frame(DM_TP_TOUCH_UP, 1, 0.5, 0.65, 500_025_000, 10_025_000, false),
            &mut out,
        );
        engine.process_touch(
            &frame(DM_TP_TOUCH_UP, 2, 0.55, 0.65, 500_025_000, 10_025_000, true),
            &mut out,
        );
        assert!(engine.is_momentum_active());

        engine.tick_momentum(10_045_000, &mut out);
        assert!(out
            .iter()
            .any(|a| a.kind == DM_TP_ACTION_SCROLL && a.momentum_phase == DM_MOMENTUM_PHASE_BEGAN));

        // TouchDown brakes immediately and emits momentum ENDED.
        engine.process_touch(
            &frame(DM_TP_TOUCH_DOWN, 3, 0.5, 0.5, 500_050_000, 10_050_000, true),
            &mut out,
        );
        assert!(!engine.is_momentum_active());
        assert_eq!(out.last().unwrap().kind, DM_TP_ACTION_SCROLL);
        assert_eq!(out.last().unwrap().momentum_phase, DM_MOMENTUM_PHASE_ENDED);
    }

    #[test]
    fn one_euro_120hz_steady_motion_is_unattenuated() {
        let mut engine = DmTrackpadEngine::new(DmTrackpadConfig::default());
        let mut out = Vec::new();
        engine.process_touch(
            &tp(DM_TP_TOUCH_DOWN, 1, 0.2, 0.5, 5_000_000, true),
            &mut out,
        );
        let mut last_dx = 0;
        for step in 1..=5_u64 {
            let nx = 0.2 + step as f32 * 0.01;
            engine.process_touch(
                &tp(DM_TP_TOUCH_MOVE, 1, nx, 0.5, 5_000_000 + step * 8_333, true),
                &mut out,
            );
            if let Some(last) = out.iter().rev().find(|a| a.kind == DM_TP_ACTION_MOVE) {
                last_dx = last.dx;
            }
        }
        assert!(last_dx >= 10, "expected >= 10 px, got {last_dx}");
    }

    #[test]
    fn three_finger_swipe_up_and_disconnect_release_all() {
        let cfg = DmTrackpadConfig {
            gesture_config: DmGestureConfig {
                mode: DM_GESTURE_MODE_THREE_ONLY,
                ..DmGestureConfig::default()
            },
            ..DmTrackpadConfig::default()
        };
        let mut engine = DmTrackpadEngine::new(cfg);
        let mut out = Vec::new();

        engine.process_touch(
            &tp(DM_TP_TOUCH_DOWN, 1, 0.3, 0.7, 4_000_000, false),
            &mut out,
        );
        engine.process_touch(
            &tp(DM_TP_TOUCH_DOWN, 2, 0.5, 0.7, 4_000_000, false),
            &mut out,
        );
        engine.process_touch(
            &tp(DM_TP_TOUCH_DOWN, 3, 0.7, 0.7, 4_000_000, true),
            &mut out,
        );
        engine.process_touch(
            &tp(DM_TP_TOUCH_MOVE, 1, 0.3, 0.3, 4_020_000, false),
            &mut out,
        );
        engine.process_touch(
            &tp(DM_TP_TOUCH_MOVE, 2, 0.5, 0.3, 4_020_000, false),
            &mut out,
        );
        engine.process_touch(
            &tp(DM_TP_TOUCH_MOVE, 3, 0.7, 0.3, 4_020_000, true),
            &mut out,
        );

        assert!(out.iter().any(|a| {
            a.kind == DM_TP_ACTION_THREE_FINGER_SWIPE
                && a.direction == DM_GESTURE_DIR_UP
                && a.shortcut == DM_GESTURE_SHORTCUT_OVERVIEW
        }));

        // Physical left + right button held -> reset emits both UP events.
        out.clear();
        let mut ldown = tp(DM_TP_TOUCH_DOWN, 0, 0.5, 0.5, 5_000_000, true);
        ldown.flags = DM_TP_FLAG_PHYSICAL_BUTTON;
        let mut rdown = tp(DM_TP_TOUCH_DOWN, 1, 0.5, 0.5, 5_000_000, true);
        rdown.flags = DM_TP_FLAG_PHYSICAL_BUTTON;
        engine.process_touch(&ldown, &mut out);
        engine.process_touch(&rdown, &mut out);
        out.clear();
        engine.reset(&mut out);
        assert!(out.iter().any(|a| a.kind == DM_TP_ACTION_LEFT_UP));
        assert!(out.iter().any(|a| a.kind == DM_TP_ACTION_RIGHT_UP));
    }

    #[test]
    fn pinch_discrete_and_continuous_modes() {
        // Discrete (macOS)
        let mut mac = DmTrackpadEngine::new(DmTrackpadConfig::default());
        let mut out = Vec::new();
        mac.process_touch(
            &tp(DM_TP_TOUCH_DOWN, 1, 0.45, 0.5, 1_000_000, false),
            &mut out,
        );
        mac.process_touch(
            &tp(DM_TP_TOUCH_DOWN, 2, 0.55, 0.5, 1_000_000, true),
            &mut out,
        );
        mac.process_touch(
            &tp(DM_TP_TOUCH_MOVE, 1, 0.35, 0.5, 1_020_000, false),
            &mut out,
        );
        mac.process_touch(
            &tp(DM_TP_TOUCH_MOVE, 2, 0.65, 0.5, 1_020_000, true),
            &mut out,
        );
        assert!(out
            .iter()
            .any(|a| a.kind == DM_TP_ACTION_PINCH_ZOOM && a.pinch_delta_f > 0.0));

        // Continuous (Windows)
        let win_cfg = DmTrackpadConfig {
            pinch_step_mm: 0.0,
            scroll_units_per_mm: 18.0,
            ..DmTrackpadConfig::default()
        };
        let mut win = DmTrackpadEngine::new(win_cfg);
        out.clear();
        win.process_touch(
            &tp(DM_TP_TOUCH_DOWN, 1, 0.45, 0.5, 1_000_000, false),
            &mut out,
        );
        win.process_touch(
            &tp(DM_TP_TOUCH_DOWN, 2, 0.55, 0.5, 1_000_000, true),
            &mut out,
        );
        win.process_touch(
            &tp(DM_TP_TOUCH_MOVE, 1, 0.35, 0.5, 1_020_000, false),
            &mut out,
        );
        win.process_touch(
            &tp(DM_TP_TOUCH_MOVE, 2, 0.65, 0.5, 1_020_000, true),
            &mut out,
        );
        assert!(out.iter().any(|a| a.kind == DM_TP_ACTION_PINCH_BEGIN));
        assert!(out
            .iter()
            .any(|a| a.kind == DM_TP_ACTION_PINCH_ZOOM && a.dx > 0));
        out.clear();
        win.reset(&mut out);
        assert!(out.iter().any(|a| a.kind == DM_TP_ACTION_PINCH_END));
    }

    #[test]
    fn mt_reconciliation_evicts_dropped_touch_up() {
        let mut engine = DmTrackpadEngine::new(DmTrackpadConfig::default());
        let mut out = Vec::new();
        let mt_flags = |count: u32, commit: bool| {
            DM_TP_FLAG_MULTI_TOUCH_FRAME
                | DM_TP_FLAG_HAS_CONTACT_COUNT
                | ((count << DM_TP_FLAG_CONTACT_COUNT_SHIFT) & DM_TP_FLAG_CONTACT_COUNT_MASK)
                | if commit { DM_TP_FLAG_FRAME_COMMIT } else { 0 }
        };

        let mut d0 = tp(DM_TP_TOUCH_DOWN, 0, 0.2, 0.5, 1_000_000, false);
        d0.flags = mt_flags(2, false);
        let mut d1 = tp(DM_TP_TOUCH_DOWN, 1, 0.4, 0.5, 1_000_000, true);
        d1.flags = mt_flags(2, true);
        engine.process_touch(&d0, &mut out);
        engine.process_touch(&d1, &mut out);
        assert!(engine.has_active_state());

        let mut m1 = tp(DM_TP_TOUCH_MOVE, 1, 0.42, 0.5, 1_020_000, true);
        m1.flags = mt_flags(1, true);
        engine.process_touch(&m1, &mut out);

        let mut u1 = tp(DM_TP_TOUCH_UP, 1, 0.42, 0.5, 1_040_000, true);
        u1.flags = mt_flags(0, true);
        engine.process_touch(&u1, &mut out);
        assert!(!engine.has_active_state());
    }

    #[test]
    fn nan_inf_and_null_pointers_and_zero_cap_are_safe() {
        let mut engine = DmTrackpadEngine::new(DmTrackpadConfig::default());
        let mut out = Vec::new();
        let mut bad = tp(DM_TP_TOUCH_DOWN, 1, f32::NAN, 0.5, 1_000_000, true);
        engine.process_touch(&bad, &mut out);
        bad.norm_x = f32::INFINITY;
        engine.process_touch(&bad, &mut out);
        assert!(!engine.has_active_state());

        unsafe {
            assert_eq!(
                dm_trackpad_process_touch(ptr::null_mut(), ptr::null(), ptr::null_mut(), 0),
                0
            );
            assert_eq!(
                dm_trackpad_tick_momentum(ptr::null_mut(), 100, ptr::null_mut(), 0),
                0
            );
            assert_eq!(dm_trackpad_reset(ptr::null_mut(), ptr::null_mut(), 0), 0);
            assert_eq!(dm_trackpad_is_momentum_active(ptr::null()), 0);
            dm_trackpad_destroy(ptr::null_mut());

            let e = dm_trackpad_create(ptr::null());
            assert!(!e.is_null());
            let down = tp(DM_TP_TOUCH_DOWN, 1, 0.5, 0.5, 1_000_000, true);
            let up = tp(DM_TP_TOUCH_UP, 1, 0.5, 0.5, 1_050_000, true);
            assert_eq!(dm_trackpad_process_touch(e, &down, ptr::null_mut(), 0), 0);
            // Zero-cap buffer returns full count (2: LeftDown + LeftUp) without writing.
            assert_eq!(dm_trackpad_process_touch(e, &up, ptr::null_mut(), 0), 2);
            dm_trackpad_destroy(e);
        }
    }

    #[test]
    fn windows_hold_drag_and_invert_scroll_x_and_host_gain() {
        let cfg = DmTrackpadConfig {
            enable_hold_drag: 1,
            invert_scroll_x: 1,
            scroll_units_per_mm: 18.0,
            host_pointer_speed_gain: 1.0,
            ..DmTrackpadConfig::default()
        };
        let mut engine = DmTrackpadEngine::new(cfg);
        let mut out = Vec::new();

        // Stationary 300ms hold triggers LEFT_DOWN and releases on lift.
        engine.process_touch(
            &tp(DM_TP_TOUCH_DOWN, 1, 0.5, 0.5, 1_000_000, true),
            &mut out,
        );
        engine.tick_momentum(1_200_000, &mut out);
        assert!(out.is_empty());
        engine.tick_momentum(1_310_000, &mut out);
        assert!(out.iter().any(|a| a.kind == DM_TP_ACTION_LEFT_DOWN));
        out.clear();
        engine.process_touch(&tp(DM_TP_TOUCH_UP, 1, 0.5, 0.5, 1_350_000, true), &mut out);
        assert!(out.iter().any(|a| a.kind == DM_TP_ACTION_LEFT_UP));

        // invert_scroll_x negates horizontal scroll delta.
        out.clear();
        engine.process_touch(
            &tp(DM_TP_TOUCH_DOWN, 1, 0.4, 0.5, 2_000_000, false),
            &mut out,
        );
        engine.process_touch(
            &tp(DM_TP_TOUCH_DOWN, 2, 0.45, 0.5, 2_000_000, true),
            &mut out,
        );
        engine.process_touch(
            &tp(DM_TP_TOUCH_MOVE, 1, 0.55, 0.5, 2_020_000, false),
            &mut out,
        );
        engine.process_touch(
            &tp(DM_TP_TOUCH_MOVE, 2, 0.60, 0.5, 2_020_000, true),
            &mut out,
        );
        let scroll = out.iter().find(|a| a.kind == DM_TP_ACTION_SCROLL).unwrap();
        assert!(scroll.dx < 0);

        // host_pointer_speed_gain scales pointer delta monotonically (0.5x < 1.0x < 2.0x).
        let measure = |gain: f64| -> i32 {
            let mut e = DmTrackpadEngine::new(DmTrackpadConfig {
                host_pointer_speed_gain: gain,
                ..DmTrackpadConfig::default()
            });
            let mut actions = Vec::new();
            e.process_touch(
                &tp(DM_TP_TOUCH_DOWN, 0, 0.2, 0.2, 10_000, true),
                &mut actions,
            );
            e.process_touch(
                &tp(DM_TP_TOUCH_MOVE, 0, 0.24, 0.2, 20_000, true),
                &mut actions,
            );
            e.process_touch(
                &tp(DM_TP_TOUCH_MOVE, 0, 0.28, 0.2, 30_000, true),
                &mut actions,
            );
            actions
                .iter()
                .filter(|a| a.kind == DM_TP_ACTION_MOVE)
                .map(|a| a.dx)
                .sum()
        };
        let d_half = measure(0.5);
        let d_one = measure(1.0);
        let d_two = measure(2.0);
        assert!(d_half > 0 && d_one > d_half && d_two > d_one);
    }

    #[test]
    fn suppress_tap_and_system_gestures_blocks_clicks_and_swipes() {
        let mut engine = DmTrackpadEngine::new(DmTrackpadConfig {
            suppress_tap_and_system_gestures: 1,
            ..DmTrackpadConfig::default()
        });
        let mut out = Vec::new();
        engine.process_touch(
            &tp(DM_TP_TOUCH_DOWN, 1, 0.5, 0.5, 1_000_000, true),
            &mut out,
        );
        engine.process_touch(&tp(DM_TP_TOUCH_UP, 1, 0.5, 0.5, 1_050_000, true), &mut out);
        assert!(out.is_empty());

        engine.process_touch(
            &tp(DM_TP_TOUCH_DOWN, 1, 0.3, 0.7, 2_000_000, false),
            &mut out,
        );
        engine.process_touch(
            &tp(DM_TP_TOUCH_DOWN, 2, 0.5, 0.7, 2_000_000, false),
            &mut out,
        );
        engine.process_touch(
            &tp(DM_TP_TOUCH_DOWN, 3, 0.7, 0.7, 2_000_000, true),
            &mut out,
        );
        engine.process_touch(
            &tp(DM_TP_TOUCH_MOVE, 1, 0.3, 0.3, 2_050_000, false),
            &mut out,
        );
        engine.process_touch(
            &tp(DM_TP_TOUCH_MOVE, 2, 0.5, 0.3, 2_050_000, false),
            &mut out,
        );
        engine.process_touch(
            &tp(DM_TP_TOUCH_MOVE, 3, 0.7, 0.3, 2_050_000, true),
            &mut out,
        );
        assert!(out.is_empty());
    }

    #[test]
    fn three_finger_tap_simultaneous_and_staggered_emit_only_middle_click() {
        let mut engine = DmTrackpadEngine::new(DmTrackpadConfig::default());
        assert_eq!(engine.config.gesture_config.enable_three_finger_tap, 1);
        let mut out = Vec::new();

        // Simultaneous 3 -> 0 within 120ms.
        engine.process_touch(
            &tp(DM_TP_TOUCH_DOWN, 1, 0.3, 0.5, 1_000_000, false),
            &mut out,
        );
        engine.process_touch(
            &tp(DM_TP_TOUCH_DOWN, 2, 0.5, 0.5, 1_000_000, false),
            &mut out,
        );
        engine.process_touch(
            &tp(DM_TP_TOUCH_DOWN, 3, 0.7, 0.5, 1_000_000, true),
            &mut out,
        );
        engine.process_touch(&tp(DM_TP_TOUCH_UP, 1, 0.3, 0.5, 1_120_000, false), &mut out);
        engine.process_touch(&tp(DM_TP_TOUCH_UP, 2, 0.5, 0.5, 1_120_000, false), &mut out);
        engine.process_touch(&tp(DM_TP_TOUCH_UP, 3, 0.7, 0.5, 1_120_000, true), &mut out);
        assert_eq!(out.len(), 1);
        assert_eq!(out[0].kind, DM_TP_ACTION_MIDDLE_CLICK);

        // Staggered 1 -> 2 -> 3 -> 2 -> 1 -> 0 within 180ms (NO spurious left/right clicks).
        out.clear();
        engine.process_touch(
            &tp(DM_TP_TOUCH_DOWN, 1, 0.3, 0.5, 2_000_000, true),
            &mut out,
        );
        engine.process_touch(
            &tp(DM_TP_TOUCH_DOWN, 2, 0.5, 0.5, 2_020_000, true),
            &mut out,
        );
        engine.process_touch(
            &tp(DM_TP_TOUCH_DOWN, 3, 0.7, 0.5, 2_040_000, true),
            &mut out,
        );
        engine.process_touch(&tp(DM_TP_TOUCH_UP, 3, 0.7, 0.5, 2_100_000, true), &mut out);
        engine.process_touch(&tp(DM_TP_TOUCH_UP, 2, 0.5, 0.5, 2_140_000, true), &mut out);
        engine.process_touch(&tp(DM_TP_TOUCH_UP, 1, 0.3, 0.5, 2_180_000, true), &mut out);
        assert_eq!(out.len(), 1);
        assert_eq!(out[0].kind, DM_TP_ACTION_MIDDLE_CLICK);
    }

    #[test]
    fn three_finger_tap_blocked_by_hold_drag_swipe_four_finger_disabled_and_suppressed() {
        use crate::gestures::DM_GESTURE_MODE_FOUR_ONLY;

        let mut engine = DmTrackpadEngine::new(DmTrackpadConfig::default());
        let mut out = Vec::new();

        // Slow hold (> 320ms) -> NO middle click.
        engine.process_touch(
            &tp(DM_TP_TOUCH_DOWN, 1, 0.3, 0.5, 1_000_000, false),
            &mut out,
        );
        engine.process_touch(
            &tp(DM_TP_TOUCH_DOWN, 2, 0.5, 0.5, 1_000_000, false),
            &mut out,
        );
        engine.process_touch(
            &tp(DM_TP_TOUCH_DOWN, 3, 0.7, 0.5, 1_000_000, true),
            &mut out,
        );
        engine.process_touch(&tp(DM_TP_TOUCH_UP, 1, 0.3, 0.5, 1_400_000, false), &mut out);
        engine.process_touch(&tp(DM_TP_TOUCH_UP, 2, 0.5, 0.5, 1_400_000, false), &mut out);
        engine.process_touch(&tp(DM_TP_TOUCH_UP, 3, 0.7, 0.5, 1_400_000, true), &mut out);
        assert!(out.is_empty());

        // 3-finger swipe -> shortcut action, NO middle click.
        out.clear();
        engine.process_touch(
            &tp(DM_TP_TOUCH_DOWN, 1, 0.3, 0.7, 2_000_000, false),
            &mut out,
        );
        engine.process_touch(
            &tp(DM_TP_TOUCH_DOWN, 2, 0.5, 0.7, 2_000_000, false),
            &mut out,
        );
        engine.process_touch(
            &tp(DM_TP_TOUCH_DOWN, 3, 0.7, 0.7, 2_000_000, true),
            &mut out,
        );
        engine.process_touch(
            &tp(DM_TP_TOUCH_MOVE, 1, 0.3, 0.4, 2_060_000, false),
            &mut out,
        );
        engine.process_touch(
            &tp(DM_TP_TOUCH_MOVE, 2, 0.5, 0.4, 2_060_000, false),
            &mut out,
        );
        engine.process_touch(
            &tp(DM_TP_TOUCH_MOVE, 3, 0.7, 0.4, 2_060_000, true),
            &mut out,
        );
        engine.process_touch(&tp(DM_TP_TOUCH_UP, 1, 0.3, 0.4, 2_100_000, false), &mut out);
        engine.process_touch(&tp(DM_TP_TOUCH_UP, 2, 0.5, 0.4, 2_100_000, false), &mut out);
        engine.process_touch(&tp(DM_TP_TOUCH_UP, 3, 0.7, 0.4, 2_100_000, true), &mut out);
        assert!(out
            .iter()
            .any(|a| a.kind == DM_TP_ACTION_THREE_FINGER_SWIPE));
        assert!(!out.iter().any(|a| a.kind == DM_TP_ACTION_MIDDLE_CLICK));

        // 4-finger lift (3 -> 4 -> 3 -> 2 -> 1 -> 0) -> NO middle click.
        out.clear();
        engine.process_touch(
            &tp(DM_TP_TOUCH_DOWN, 1, 0.2, 0.5, 3_000_000, false),
            &mut out,
        );
        engine.process_touch(
            &tp(DM_TP_TOUCH_DOWN, 2, 0.4, 0.5, 3_000_000, false),
            &mut out,
        );
        engine.process_touch(
            &tp(DM_TP_TOUCH_DOWN, 3, 0.6, 0.5, 3_000_000, true),
            &mut out,
        );
        engine.process_touch(
            &tp(DM_TP_TOUCH_DOWN, 4, 0.8, 0.5, 3_020_000, true),
            &mut out,
        );
        engine.process_touch(&tp(DM_TP_TOUCH_UP, 4, 0.8, 0.5, 3_050_000, true), &mut out);
        engine.process_touch(&tp(DM_TP_TOUCH_UP, 3, 0.6, 0.5, 3_070_000, true), &mut out);
        engine.process_touch(&tp(DM_TP_TOUCH_UP, 2, 0.4, 0.5, 3_090_000, true), &mut out);
        engine.process_touch(&tp(DM_TP_TOUCH_UP, 1, 0.2, 0.5, 3_110_000, true), &mut out);
        assert!(!out.iter().any(|a| a.kind == DM_TP_ACTION_MIDDLE_CLICK));

        // 3 -> 2 -> 4 -> 0 (4th finger during cooldown) -> NO middle click.
        out.clear();
        engine.process_touch(
            &tp(DM_TP_TOUCH_DOWN, 1, 0.2, 0.5, 3_500_000, false),
            &mut out,
        );
        engine.process_touch(
            &tp(DM_TP_TOUCH_DOWN, 2, 0.4, 0.5, 3_500_000, false),
            &mut out,
        );
        engine.process_touch(
            &tp(DM_TP_TOUCH_DOWN, 3, 0.6, 0.5, 3_500_000, true),
            &mut out,
        );
        engine.process_touch(&tp(DM_TP_TOUCH_UP, 3, 0.6, 0.5, 3_530_000, true), &mut out);
        engine.process_touch(
            &tp(DM_TP_TOUCH_DOWN, 3, 0.6, 0.5, 3_550_000, true),
            &mut out,
        );
        engine.process_touch(
            &tp(DM_TP_TOUCH_DOWN, 4, 0.8, 0.5, 3_550_000, true),
            &mut out,
        );
        engine.process_touch(&tp(DM_TP_TOUCH_UP, 1, 0.2, 0.5, 3_600_000, false), &mut out);
        engine.process_touch(&tp(DM_TP_TOUCH_UP, 2, 0.4, 0.5, 3_600_000, false), &mut out);
        engine.process_touch(&tp(DM_TP_TOUCH_UP, 3, 0.6, 0.5, 3_600_000, false), &mut out);
        engine.process_touch(&tp(DM_TP_TOUCH_UP, 4, 0.8, 0.5, 3_600_000, true), &mut out);
        assert!(!out.iter().any(|a| a.kind == DM_TP_ACTION_MIDDLE_CLICK));

        // 3-finger drag enabled: quick tap -> MIDDLE_CLICK; move past drag threshold -> drag, NO middle click.
        let mut drag_engine = DmTrackpadEngine::new(DmTrackpadConfig {
            gesture_config: DmGestureConfig {
                mode: DM_GESTURE_MODE_FOUR_ONLY,
                enable_three_finger_drag: 1,
                enable_three_finger_tap: 1,
                ..DmGestureConfig::default()
            },
            ..DmTrackpadConfig::default()
        });
        out.clear();
        drag_engine.process_touch(
            &tp(DM_TP_TOUCH_DOWN, 1, 0.3, 0.5, 4_000_000, false),
            &mut out,
        );
        drag_engine.process_touch(
            &tp(DM_TP_TOUCH_DOWN, 2, 0.5, 0.5, 4_000_000, false),
            &mut out,
        );
        drag_engine.process_touch(
            &tp(DM_TP_TOUCH_DOWN, 3, 0.7, 0.5, 4_000_000, true),
            &mut out,
        );
        drag_engine.process_touch(&tp(DM_TP_TOUCH_UP, 1, 0.3, 0.5, 4_100_000, false), &mut out);
        drag_engine.process_touch(&tp(DM_TP_TOUCH_UP, 2, 0.5, 0.5, 4_100_000, false), &mut out);
        drag_engine.process_touch(&tp(DM_TP_TOUCH_UP, 3, 0.7, 0.5, 4_100_000, true), &mut out);
        assert_eq!(out.len(), 1);
        assert_eq!(out[0].kind, DM_TP_ACTION_MIDDLE_CLICK);

        out.clear();
        drag_engine.process_touch(
            &tp(DM_TP_TOUCH_DOWN, 1, 0.3, 0.5, 5_000_000, false),
            &mut out,
        );
        drag_engine.process_touch(
            &tp(DM_TP_TOUCH_DOWN, 2, 0.5, 0.5, 5_000_000, false),
            &mut out,
        );
        drag_engine.process_touch(
            &tp(DM_TP_TOUCH_DOWN, 3, 0.7, 0.5, 5_000_000, true),
            &mut out,
        );
        drag_engine.process_touch(
            &tp(DM_TP_TOUCH_MOVE, 1, 0.32, 0.5, 5_060_000, false),
            &mut out,
        );
        drag_engine.process_touch(
            &tp(DM_TP_TOUCH_MOVE, 2, 0.52, 0.5, 5_060_000, false),
            &mut out,
        );
        drag_engine.process_touch(
            &tp(DM_TP_TOUCH_MOVE, 3, 0.72, 0.5, 5_060_000, true),
            &mut out,
        );
        drag_engine.process_touch(
            &tp(DM_TP_TOUCH_UP, 1, 0.32, 0.5, 5_100_000, false),
            &mut out,
        );
        drag_engine.process_touch(
            &tp(DM_TP_TOUCH_UP, 2, 0.52, 0.5, 5_100_000, false),
            &mut out,
        );
        drag_engine.process_touch(&tp(DM_TP_TOUCH_UP, 3, 0.72, 0.5, 5_100_000, true), &mut out);
        assert!(out.iter().any(|a| a.kind == DM_TP_ACTION_LEFT_DOWN));
        assert!(out.iter().any(|a| a.kind == DM_TP_ACTION_LEFT_UP));
        assert!(!out.iter().any(|a| a.kind == DM_TP_ACTION_MIDDLE_CLICK));

        // enable_three_finger_tap == 0 via dm_trackpad_set_gesture_config -> NO middle click.
        out.clear();
        let gcfg = DmGestureConfig {
            enable_three_finger_tap: 0,
            ..DmGestureConfig::default()
        };
        unsafe {
            dm_trackpad_set_gesture_config(&mut engine, &gcfg);
        }
        engine.process_touch(
            &tp(DM_TP_TOUCH_DOWN, 1, 0.3, 0.5, 6_000_000, false),
            &mut out,
        );
        engine.process_touch(
            &tp(DM_TP_TOUCH_DOWN, 2, 0.5, 0.5, 6_000_000, false),
            &mut out,
        );
        engine.process_touch(
            &tp(DM_TP_TOUCH_DOWN, 3, 0.7, 0.5, 6_000_000, true),
            &mut out,
        );
        engine.process_touch(&tp(DM_TP_TOUCH_UP, 1, 0.3, 0.5, 6_080_000, false), &mut out);
        engine.process_touch(&tp(DM_TP_TOUCH_UP, 2, 0.5, 0.5, 6_080_000, false), &mut out);
        engine.process_touch(&tp(DM_TP_TOUCH_UP, 3, 0.7, 0.5, 6_080_000, true), &mut out);
        assert!(out.is_empty());

        // suppress_tap_and_system_gestures == 1 -> NO middle click.
        let mut sup_engine = DmTrackpadEngine::new(DmTrackpadConfig {
            suppress_tap_and_system_gestures: 1,
            ..DmTrackpadConfig::default()
        });
        out.clear();
        sup_engine.process_touch(
            &tp(DM_TP_TOUCH_DOWN, 1, 0.3, 0.5, 7_000_000, false),
            &mut out,
        );
        sup_engine.process_touch(
            &tp(DM_TP_TOUCH_DOWN, 2, 0.5, 0.5, 7_000_000, false),
            &mut out,
        );
        sup_engine.process_touch(
            &tp(DM_TP_TOUCH_DOWN, 3, 0.7, 0.5, 7_000_000, true),
            &mut out,
        );
        sup_engine.process_touch(&tp(DM_TP_TOUCH_UP, 1, 0.3, 0.5, 7_080_000, false), &mut out);
        sup_engine.process_touch(&tp(DM_TP_TOUCH_UP, 2, 0.5, 0.5, 7_080_000, false), &mut out);
        sup_engine.process_touch(&tp(DM_TP_TOUCH_UP, 3, 0.7, 0.5, 7_080_000, true), &mut out);
        assert!(out.is_empty());
    }
}
