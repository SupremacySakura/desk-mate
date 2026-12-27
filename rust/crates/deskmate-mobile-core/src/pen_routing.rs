//! Unified stylus routing math, active-rect mapping, coordinate stabilization,
//! flag builder, and 450 ms palm-rejection state machine.
//!
//! Unified source of truth: Android `PenRoutingLogic.java`.

use crate::pressure_curve::{PressureCurve, PressureCurveConfig};

pub const PEN_PHASE_HOVER_ENTER: i32 = 1;
pub const PEN_PHASE_HOVER_MOVE: i32 = 2;
pub const PEN_PHASE_HOVER_EXIT: i32 = 3;
pub const PEN_PHASE_DOWN: i32 = 4;
pub const PEN_PHASE_MOVE: i32 = 5;
pub const PEN_PHASE_UP: i32 = 6;
pub const PEN_PHASE_CANCEL: i32 = 7;

pub const TOOL_TYPE_UNKNOWN: i32 = 0;
pub const TOOL_TYPE_FINGER: i32 = 1;
pub const TOOL_TYPE_STYLUS: i32 = 2;
pub const TOOL_TYPE_MOUSE: i32 = 3;
pub const TOOL_TYPE_ERASER: i32 = 4;

pub const PEN_FLAG_IN_RANGE: i32 = 0x0001;
pub const PEN_FLAG_TIP_DOWN: i32 = 0x0002;
pub const PEN_FLAG_BARREL_PRIMARY: i32 = 0x0004;
pub const PEN_FLAG_BARREL_SECONDARY: i32 = 0x0008;
pub const PEN_FLAG_ERASER: i32 = 0x0010;
pub const PEN_FLAG_DRAWING_TABLET_SURFACE: i32 = 0x0020;

pub const PALM_REJECTION_WINDOW_MS: i64 = 450;
pub const UP_JUMP_THRESHOLD_NORM: f32 = 0.08;
pub const UP_ORIGIN_SNAP_THRESHOLD_NORM: f32 = 0.02;
pub const ORIGIN_EPS_NORM: f32 = 1e-4;

#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct ResolvedNorm {
    pub nx: f32,
    pub ny: f32,
    pub reused_last: bool,
}

#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct SurfaceRect {
    pub left: f32,
    pub top: f32,
    pub width: f32,
    pub height: f32,
}

#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct TiltXY {
    pub tilt_x: f32,
    pub tilt_y: f32,
}

#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct PenPacket {
    pub phase: i32,
    pub flags: i32,
    pub nx: f32,
    pub ny: f32,
    pub pressure: f32,
    pub tilt_x: f32,
    pub tilt_y: f32,
    pub twist: f32,
}

impl PenPacket {
    const ZERO: Self = Self {
        phase: 0,
        flags: 0,
        nx: 0.0,
        ny: 0.0,
        pressure: 0.0,
        tilt_x: 0.0,
        tilt_y: 0.0,
        twist: 0.0,
    };
}

/// Zero-allocation fixed buffer returned by [`PenRoutingLogic::cancel_if_active`].
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct CancelPackets {
    items: [PenPacket; 2],
    len: usize,
}

impl CancelPackets {
    pub const fn empty() -> Self {
        Self {
            items: [PenPacket::ZERO; 2],
            len: 0,
        }
    }

    pub fn as_slice(&self) -> &[PenPacket] {
        &self.items[..self.len]
    }

    pub fn len(&self) -> usize {
        self.len
    }

    pub fn is_empty(&self) -> bool {
        self.len == 0
    }
}

#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct VisualFeedback {
    pub active: bool,
    pub in_contact: bool,
    pub x: f32,
    pub y: f32,
    pub pressure: f32,
    pub eraser: bool,
}

#[inline]
pub const fn is_stylus_tool_type(tool_type: i32) -> bool {
    tool_type == TOOL_TYPE_STYLUS || tool_type == TOOL_TYPE_ERASER
}

/// Selects the active stylus pointer index from a MotionEvent-style pointer list,
/// prioritizing `action_index` on pointer down/up transitions so co-existing palm
/// contacts never hijack pointer 0.
pub fn select_stylus_pointer_index(
    prioritize_action_index: bool,
    action_index: usize,
    tool_types: &[i32],
) -> Option<usize> {
    if tool_types.is_empty() {
        return None;
    }
    if prioritize_action_index
        && action_index < tool_types.len()
        && is_stylus_tool_type(tool_types[action_index])
    {
        return Some(action_index);
    }
    tool_types.iter().position(|&t| is_stylus_tool_type(t))
}

#[inline]
pub fn clamp01(value: f32) -> f32 {
    if !value.is_finite() {
        return 0.0;
    }
    value.clamp(0.0, 1.0)
}

#[inline]
pub fn clamp_range(value: f32, min_val: f32, max_val: f32) -> f32 {
    if !value.is_finite() {
        return 0.0;
    }
    value.clamp(min_val, max_val)
}

#[inline]
pub fn normalize_twist(raw_degrees: f32) -> f32 {
    if !raw_degrees.is_finite() {
        return 0.0;
    }
    let m = ((raw_degrees % 360.0) + 360.0) % 360.0;
    if m.is_finite() {
        m
    } else {
        0.0
    }
}

/// Converts Android `MotionEvent` `AXIS_TILT` (radians) + `AXIS_ORIENTATION` (radians)
/// into signed X/Y tilt angles in degrees clamped to `[-90, 90]`:
/// - `tilt_x = deg(atan2(sin(tilt) * sin(orientation), cos(tilt)))`
/// - `tilt_y = deg(atan2(-sin(tilt) * cos(orientation), cos(tilt)))`
pub fn android_tilt_to_xy(tilt_rad: f32, orientation_rad: f32) -> TiltXY {
    if !tilt_rad.is_finite() || !orientation_rad.is_finite() {
        return TiltXY {
            tilt_x: 0.0,
            tilt_y: 0.0,
        };
    }
    let clamped_tilt = (tilt_rad as f64).clamp(0.0, std::f64::consts::FRAC_PI_2);
    let sin_t = clamped_tilt.sin();
    let cos_t = clamped_tilt.cos();
    let orient = orientation_rad as f64;
    let raw_sin_o = orient.sin();
    let raw_cos_o = orient.cos();
    let sin_o = if raw_sin_o.abs() < 1e-6 {
        0.0
    } else {
        raw_sin_o
    };
    let cos_o = if raw_cos_o.abs() < 1e-6 {
        0.0
    } else {
        raw_cos_o
    };
    let tilt_x = clamp_range(
        (sin_t * sin_o).atan2(cos_t).to_degrees() as f32,
        -90.0,
        90.0,
    );
    let tilt_y = clamp_range(
        (-sin_t * cos_o).atan2(cos_t).to_degrees() as f32,
        -90.0,
        90.0,
    );
    TiltXY { tilt_x, tilt_y }
}

#[inline]
pub fn is_valid_surface_rect(rect: Option<SurfaceRect>) -> bool {
    let Some(r) = rect else {
        return false;
    };
    r.left.is_finite()
        && r.top.is_finite()
        && r.width.is_finite()
        && r.width > 0.0
        && r.height.is_finite()
        && r.height > 0.0
}

#[inline]
pub const fn build_surface_only_flags(is_drawing_tablet_surface: bool) -> i32 {
    if is_drawing_tablet_surface {
        PEN_FLAG_DRAWING_TABLET_SURFACE
    } else {
        0
    }
}

pub fn compute_tablet_active_rect(
    canvas_width: f32,
    canvas_height: f32,
    target_width_px: i32,
    target_height_px: i32,
    force_proportions: bool,
    inset: f32,
) -> SurfaceRect {
    let safe_inset = if inset.is_finite() {
        inset.max(0.0)
    } else {
        0.0
    };
    let safe_w = if canvas_width.is_finite() {
        canvas_width
    } else {
        1.0
    };
    let safe_h = if canvas_height.is_finite() {
        canvas_height
    } else {
        1.0
    };
    let usable_w = (safe_w - safe_inset * 2.0).max(1.0);
    let usable_h = (safe_h - safe_inset * 2.0).max(1.0);
    if !force_proportions || target_width_px <= 0 || target_height_px <= 0 {
        return SurfaceRect {
            left: safe_inset,
            top: safe_inset,
            width: usable_w,
            height: usable_h,
        };
    }
    let target_aspect = (target_width_px as f32) / (target_height_px as f32);
    let canvas_aspect = usable_w / usable_h;
    let (active_w, active_h) = if canvas_aspect > target_aspect {
        let h = usable_h;
        let w = (h * target_aspect).max(1.0);
        (w, h)
    } else {
        let w = usable_w;
        let h = (w / target_aspect).max(1.0);
        (w, h)
    };
    SurfaceRect {
        left: safe_inset + (usable_w - active_w) * 0.5,
        top: safe_inset + (usable_h - active_h) * 0.5,
        width: active_w,
        height: active_h,
    }
}

#[inline]
pub fn normalize_coord(value: f32, origin: f32, extent: f32) -> f32 {
    if !value.is_finite() || !origin.is_finite() || !extent.is_finite() || extent <= 0.0 {
        return 0.0;
    }
    clamp01((value - origin) / extent)
}

pub fn resolve_pen_phase_norm(
    phase: i32,
    raw_nx: f32,
    raw_ny: f32,
    last_norm_x: f32,
    last_norm_y: f32,
    pen_down: bool,
    has_valid_last_norm: bool,
) -> ResolvedNorm {
    let safe_last_x = clamp01(last_norm_x);
    let safe_last_y = clamp01(last_norm_y);
    if phase == PEN_PHASE_HOVER_EXIT || phase == PEN_PHASE_CANCEL {
        return ResolvedNorm {
            nx: safe_last_x,
            ny: safe_last_y,
            reused_last: true,
        };
    }
    let clamped_x = clamp01(raw_nx);
    let clamped_y = clamp01(raw_ny);
    if phase == PEN_PHASE_UP && pen_down && has_valid_last_norm {
        let dist = (clamped_x - safe_last_x).hypot(clamped_y - safe_last_y);
        let is_origin_snap = clamped_x <= ORIGIN_EPS_NORM
            && clamped_y <= ORIGIN_EPS_NORM
            && dist > UP_ORIGIN_SNAP_THRESHOLD_NORM;
        if dist > UP_JUMP_THRESHOLD_NORM || is_origin_snap {
            return ResolvedNorm {
                nx: safe_last_x,
                ny: safe_last_y,
                reused_last: true,
            };
        }
    }
    ResolvedNorm {
        nx: clamped_x,
        ny: clamped_y,
        reused_last: false,
    }
}

/// Stateful stylus routing & 450 ms palm-rejection state machine.
#[derive(Debug, Clone)]
pub struct PenRoutingLogic {
    pen_in_range: bool,
    pen_down: bool,
    last_pen_inactive_at_ms: i64,
    last_pen_activity_at_ms: i64,
    last_norm_x: f32,
    last_norm_y: f32,
    has_valid_last_norm: bool,
    software_eraser: bool,
    software_barrel_secondary: bool,
    pressure_curve: PressureCurve,
}

impl Default for PenRoutingLogic {
    fn default() -> Self {
        Self::new()
    }
}

impl PenRoutingLogic {
    pub fn new() -> Self {
        Self {
            pen_in_range: false,
            pen_down: false,
            last_pen_inactive_at_ms: -1,
            last_pen_activity_at_ms: -1,
            last_norm_x: 0.5,
            last_norm_y: 0.5,
            has_valid_last_norm: false,
            software_eraser: false,
            software_barrel_secondary: false,
            pressure_curve: PressureCurve::new(),
        }
    }

    pub fn set_software_eraser(&mut self, enabled: bool) {
        self.software_eraser = enabled;
    }

    pub fn is_software_eraser_enabled(&self) -> bool {
        self.software_eraser
    }

    pub fn set_software_barrel_secondary(&mut self, enabled: bool) {
        self.software_barrel_secondary = enabled;
    }

    pub fn is_software_barrel_secondary_enabled(&self) -> bool {
        self.software_barrel_secondary
    }

    pub fn set_pressure_curve_config(&mut self, config: PressureCurveConfig) {
        self.pressure_curve.set_config(config);
    }

    pub fn set_pressure_curve_config_json(&mut self, raw_json: &str) {
        self.pressure_curve.set_config_json(raw_json);
    }

    pub fn pressure_curve_config(&self) -> PressureCurveConfig {
        self.pressure_curve.config()
    }

    #[inline]
    pub fn evaluate_pressure(&self, raw_pressure: f32) -> f32 {
        self.pressure_curve.evaluate(raw_pressure)
    }

    #[inline]
    pub fn map_touch_pressure(&self, phase: i32, raw_pressure: f32) -> f32 {
        if phase == PEN_PHASE_DOWN || phase == PEN_PHASE_MOVE {
            self.pressure_curve.evaluate(raw_pressure)
        } else {
            0.0
        }
    }

    #[inline]
    pub fn is_pen_in_range(&self) -> bool {
        self.pen_in_range
    }

    #[inline]
    pub fn is_pen_down(&self) -> bool {
        self.pen_down
    }

    #[inline]
    pub fn last_pen_inactive_at_ms(&self) -> i64 {
        self.last_pen_inactive_at_ms
    }

    #[inline]
    pub fn last_pen_activity_at_ms(&self) -> i64 {
        self.last_pen_activity_at_ms
    }

    #[inline]
    pub fn last_norm_x(&self) -> f32 {
        self.last_norm_x
    }

    #[inline]
    pub fn last_norm_y(&self) -> f32 {
        self.last_norm_y
    }

    pub fn update_last_norm(&mut self, nx: f32, ny: f32) {
        self.last_norm_x = clamp01(nx);
        self.last_norm_y = clamp01(ny);
        self.has_valid_last_norm = true;
    }

    #[inline]
    pub fn last_norm_x_or_negative(&self) -> f32 {
        if self.has_valid_last_norm {
            self.last_norm_x
        } else {
            -1.0
        }
    }

    #[inline]
    pub fn last_norm_y_or_negative(&self) -> f32 {
        if self.has_valid_last_norm {
            self.last_norm_y
        } else {
            -1.0
        }
    }

    pub fn resolve_and_track_norm(&mut self, phase: i32, raw_nx: f32, raw_ny: f32) -> ResolvedNorm {
        let resolved = resolve_pen_phase_norm(
            phase,
            raw_nx,
            raw_ny,
            self.last_norm_x,
            self.last_norm_y,
            self.pen_down,
            self.has_valid_last_norm,
        );
        if !resolved.reused_last {
            self.last_norm_x = resolved.nx;
            self.last_norm_y = resolved.ny;
            self.has_valid_last_norm = true;
        }
        resolved
    }

    #[allow(clippy::too_many_arguments)]
    pub fn build_flags(
        &self,
        is_drawing_tablet_surface: bool,
        in_range: bool,
        tip_down: bool,
        hardware_barrel_primary: bool,
        hardware_barrel_secondary: bool,
        hardware_eraser: bool,
    ) -> i32 {
        let mut flags = 0;
        if in_range {
            flags |= PEN_FLAG_IN_RANGE;
        }
        if tip_down {
            flags |= PEN_FLAG_TIP_DOWN;
        }
        if is_drawing_tablet_surface {
            flags |= PEN_FLAG_DRAWING_TABLET_SURFACE;
        }
        if hardware_barrel_primary {
            flags |= PEN_FLAG_BARREL_PRIMARY;
        }
        if hardware_barrel_secondary || self.software_barrel_secondary {
            flags |= PEN_FLAG_BARREL_SECONDARY;
        }
        if hardware_eraser || self.software_eraser {
            flags |= PEN_FLAG_ERASER;
        }
        flags
    }

    pub fn on_pen_phase_transition(&mut self, phase: i32, now_ms: i64) {
        match phase {
            PEN_PHASE_HOVER_ENTER | PEN_PHASE_HOVER_MOVE => {
                self.pen_in_range = true;
                self.pen_down = false;
                // Continuously refresh post-hover protection while stylus remains in range.
                self.last_pen_inactive_at_ms = now_ms;
                self.last_pen_activity_at_ms = now_ms;
            }
            PEN_PHASE_DOWN | PEN_PHASE_MOVE => {
                self.pen_in_range = true;
                self.pen_down = true;
                self.last_pen_activity_at_ms = now_ms;
            }
            PEN_PHASE_UP | PEN_PHASE_HOVER_EXIT => {
                // Release pen_in_range on UP so fast lift without HOVER_EXIT cannot
                // permanently lock finger touch; last_pen_inactive_at_ms holds 450 ms rejection.
                self.pen_down = false;
                self.pen_in_range = false;
                self.last_pen_inactive_at_ms = now_ms;
                self.last_pen_activity_at_ms = now_ms;
            }
            PEN_PHASE_CANCEL => {
                // CANCEL does NOT refresh last_pen_activity_at_ms.
                self.pen_down = false;
                self.pen_in_range = false;
                self.last_pen_inactive_at_ms = now_ms;
            }
            _ => {}
        }
    }

    #[inline]
    pub fn should_suppress_finger_touch(&self, now_ms: i64) -> bool {
        if self.pen_in_range || self.pen_down {
            return true;
        }
        if self.last_pen_inactive_at_ms >= 0 {
            let elapsed = now_ms - self.last_pen_inactive_at_ms;
            return (0..PALM_REJECTION_WINDOW_MS).contains(&elapsed);
        }
        false
    }

    #[inline]
    pub fn should_suppress_single_finger_touch(&self, now_ms: i64) -> bool {
        self.should_suppress_finger_touch(now_ms)
    }

    #[inline]
    pub fn should_suppress_multi_finger_touch(&self) -> bool {
        self.pen_down
    }

    /// Recovers a stale `pen_down` state when a hover event arrives by emitting
    /// a `PEN_PHASE_UP` packet with `in_range = true, tip_down = false`.
    #[allow(clippy::too_many_arguments)]
    pub fn recover_stale_pen_down_for_hover(
        &mut self,
        is_drawing_tablet_surface: bool,
        hardware_barrel_primary: bool,
        hardware_barrel_secondary: bool,
        hardware_eraser: bool,
        nx: f32,
        ny: f32,
        tilt_x: f32,
        tilt_y: f32,
        now_ms: i64,
    ) -> Option<PenPacket> {
        if !self.pen_down {
            return None;
        }
        let up_flags = self.build_flags(
            is_drawing_tablet_surface,
            true,
            false,
            hardware_barrel_primary,
            hardware_barrel_secondary,
            hardware_eraser,
        );
        self.on_pen_phase_transition(PEN_PHASE_UP, now_ms);
        Some(PenPacket {
            phase: PEN_PHASE_UP,
            flags: up_flags,
            nx: clamp01(nx),
            ny: clamp01(ny),
            pressure: 0.0,
            tilt_x: clamp_range(tilt_x, -90.0, 90.0),
            tilt_y: clamp_range(tilt_y, -90.0, 90.0),
            twist: 0.0,
        })
    }

    /// Cancels an active pen gesture (always clearing `software_barrel_secondary`).
    /// When `was_down`, emits `UP(surface_only | IN_RANGE)` followed by `CANCEL(surface_only)`;
    /// when only hovering (`was_in_range`), emits `CANCEL(surface_only)`.
    pub fn cancel_if_active(
        &mut self,
        is_drawing_tablet_surface: bool,
        now_ms: i64,
    ) -> CancelPackets {
        self.software_barrel_secondary = false;
        let was_down = self.pen_down;
        let was_in_range = self.pen_in_range;
        if !was_down && !was_in_range {
            return CancelPackets::empty();
        }
        let nx = clamp01(self.last_norm_x);
        let ny = clamp01(self.last_norm_y);
        let surface_only = build_surface_only_flags(is_drawing_tablet_surface);
        let mut out = CancelPackets::empty();
        if was_down {
            out.items[out.len] = PenPacket {
                phase: PEN_PHASE_UP,
                flags: surface_only | PEN_FLAG_IN_RANGE,
                nx,
                ny,
                pressure: 0.0,
                tilt_x: 0.0,
                tilt_y: 0.0,
                twist: 0.0,
            };
            out.len += 1;
        }
        out.items[out.len] = PenPacket {
            phase: PEN_PHASE_CANCEL,
            flags: surface_only,
            nx,
            ny,
            pressure: 0.0,
            tilt_x: 0.0,
            tilt_y: 0.0,
            twist: 0.0,
        };
        out.len += 1;
        self.on_pen_phase_transition(PEN_PHASE_CANCEL, now_ms);
        out
    }

    pub fn reset_state(&mut self) {
        self.pen_in_range = false;
        self.pen_down = false;
        self.last_pen_inactive_at_ms = -1;
        self.last_pen_activity_at_ms = -1;
        self.has_valid_last_norm = false;
    }
}
