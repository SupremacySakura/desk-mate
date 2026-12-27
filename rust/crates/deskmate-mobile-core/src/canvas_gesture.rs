//! Callback-free, lock-free canvas gesture & palm-rejection state machine for
//! both pure Drawing Tablet mode and Extended/Mirror Display mode.
//!
//! Designed for 120 Hz+ hot paths: callers supply a reusable output buffer
//! (`&mut Vec<GestureOutput>`) and receive pure data events with zero closures.

pub const STORAGE_KEY_ENABLED: &str = "deskMateCanvasGesturesEnabled";
pub const STORAGE_KEY_ACTIVATION: &str = "deskMateCanvasGestureActivation";
pub const STORAGE_KEY_PEN_ONLY: &str = "deskMatePenOnlyMode";

pub const ACTIVATION_STYLUS_WINDOW: &str = "stylus_window";
pub const ACTIVATION_ALWAYS: &str = "always";

pub const STYLUS_ACTIVE_WINDOW_MS: i64 = 10_000;
pub const PALM_REJECTION_WINDOW_MS: i64 = crate::pen_routing::PALM_REJECTION_WINDOW_MS;
pub const TWO_FINGER_JOIN_WINDOW_MS: i64 = 140;
pub const TWO_FINGER_TAP_MAX_MS: i64 = 280;
pub const THREE_FINGER_TAP_MAX_MS: i64 = 320;
pub const TAP_MOVE_THRESHOLD_DP: f32 = 14.0;
pub const PAN_MOVE_THRESHOLD_DP: f32 = 14.0;
pub const PINCH_SPAN_THRESHOLD_DP: f32 = 14.0;
pub const SINGLE_FINGER_PROMOTE_MS: i64 = 70;
pub const PALM_MAJOR_THRESHOLD_DP: f32 = 36.0;
pub const PALM_SIZE_THRESHOLD: f32 = 0.35;
pub const PALM_CONTEXT_MAJOR_THRESHOLD_DP: f32 = 26.0;
pub const PALM_CONTEXT_SIZE_THRESHOLD: f32 = 0.22;
pub const PALM_EDGE_MAJOR_THRESHOLD_DP: f32 = 24.0;
pub const PALM_EDGE_SIZE_THRESHOLD: f32 = 0.18;
pub const PALM_EDGE_MARGIN_DP: f32 = 56.0;
pub const PALM_DWELL_MS: i64 = 120;
pub const PALM_DWELL_MOVE_MAX_DP: f32 = 6.0;
pub const PALM_FAR_PEN_DISTANCE_DP: f32 = 160.0;

pub const PHASE_DOWN: i32 = 1;
pub const PHASE_MOVE: i32 = 2;
pub const PHASE_UP: i32 = 3;
pub const PHASE_CANCEL: i32 = 4;

pub const TP_KIND_DOWN: i32 = 1;
pub const TP_KIND_MOVE: i32 = 2;
pub const TP_KIND_UP: i32 = 3;
pub const TP_KIND_CANCEL: i32 = 4;

pub const ACTION_UNDO: &str = "undo";
pub const ACTION_REDO: &str = "redo";

pub const HID_MOD_SHIFT: i32 = 0x0010;
pub const HID_MOD_CTRL: i32 = 0x0020;
pub const HID_MOD_META: i32 = 0x0080;
pub const HID_KEY_Y: i32 = 0x1C;
pub const HID_KEY_Z: i32 = 0x1D;

#[repr(u8)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum ActivationMode {
    #[default]
    StylusWindow = 0,
    Always = 1,
}

impl ActivationMode {
    pub fn normalize_str(raw: &str) -> Self {
        if raw == ACTIVATION_ALWAYS {
            Self::Always
        } else {
            Self::StylusWindow
        }
    }

    pub fn as_str(self) -> &'static str {
        match self {
            Self::Always => ACTIVATION_ALWAYS,
            Self::StylusWindow => ACTIVATION_STYLUS_WINDOW,
        }
    }

    pub fn label(self) -> &'static str {
        match self {
            Self::Always => "始终启用",
            Self::StylusWindow => "用笔后 10 秒内自动激活",
        }
    }
}

#[repr(u8)]
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum ShortcutAction {
    Undo = 0,
    Redo = 1,
}

impl ShortcutAction {
    pub fn as_str(self) -> &'static str {
        match self {
            Self::Undo => ACTION_UNDO,
            Self::Redo => ACTION_REDO,
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct ShortcutSpec {
    pub action: ShortcutAction,
    pub mod_mask: i32,
    pub hid_usage: i32,
    pub toast_text: &'static str,
}

#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct PointerInput {
    pub id: i32,
    pub phase: i32,
    pub x_dp: f32,
    pub y_dp: f32,
    pub major_dp: f32,
    pub normalized_size: f32,
    pub canceled: bool,
}

#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct TrackpadOutputEvent {
    pub kind: i32,
    pub pointer_id: i32,
    pub norm_x: f32,
    pub norm_y: f32,
    pub aspect: f32,
    pub commit: bool,
    pub active_count: i32,
}

#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct DisplayOutputPoint {
    pub id: i32,
    pub norm_x: f32,
    pub norm_y: f32,
    pub x_dp: f32,
    pub y_dp: f32,
}

/// Pure data output produced by [`CanvasGestureRecognizer`].
#[derive(Debug, Clone, PartialEq)]
pub enum GestureOutput {
    Shortcut(ShortcutSpec),
    TrackpadFrame(Vec<TrackpadOutputEvent>),
    TrackpadCancel,
    DisplayTouchFrame {
        cancel: bool,
        points: Vec<DisplayOutputPoint>,
    },
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum State {
    Idle,
    PendingClassify,
    TrackpadPanPinch,
    DisplayPassThrough,
    CooldownUntilZero,
}

#[derive(Debug, Clone, Copy)]
struct TrackedFinger {
    id: i32,
    start_x: f32,
    start_y: f32,
    cur_x: f32,
    cur_y: f32,
    down_time_ms: i64,
    moved_exceeds_tap: bool,
}

#[inline]
pub fn clamp01(val: f32) -> f32 {
    if !val.is_finite() {
        return 0.0;
    }
    val.clamp(0.0, 1.0)
}

pub fn normalize_activation_mode(raw: &str) -> &'static str {
    ActivationMode::normalize_str(raw).as_str()
}

pub fn activation_label(mode: &str) -> &'static str {
    ActivationMode::normalize_str(mode).label()
}

pub fn resolve_shortcut_spec(action: ShortcutAction, is_mac_host: bool) -> ShortcutSpec {
    match action {
        ShortcutAction::Redo => {
            if is_mac_host {
                ShortcutSpec {
                    action: ShortcutAction::Redo,
                    mod_mask: HID_MOD_META | HID_MOD_SHIFT,
                    hid_usage: HID_KEY_Z,
                    toast_text: "重做 ⇧⌘Z",
                }
            } else {
                ShortcutSpec {
                    action: ShortcutAction::Redo,
                    mod_mask: HID_MOD_CTRL,
                    hid_usage: HID_KEY_Y,
                    toast_text: "重做 Ctrl+Y",
                }
            }
        }
        ShortcutAction::Undo => ShortcutSpec {
            action: ShortcutAction::Undo,
            mod_mask: if is_mac_host {
                HID_MOD_META
            } else {
                HID_MOD_CTRL
            },
            hid_usage: HID_KEY_Z,
            toast_text: if is_mac_host {
                "撤销 ⌘Z"
            } else {
                "撤销 Ctrl+Z"
            },
        },
    }
}

#[inline]
pub fn is_palm_touch_sample(p: &PointerInput) -> bool {
    if p.canceled {
        return true;
    }
    if p.major_dp.is_finite() && p.major_dp >= PALM_MAJOR_THRESHOLD_DP {
        return true;
    }
    p.normalized_size.is_finite()
        && p.normalized_size >= PALM_SIZE_THRESHOLD
        && p.normalized_size <= 1.0
}

#[derive(Debug, Clone)]
pub struct TouchFrameInput<'a> {
    pub now_ms: i64,
    pub surface_width_dp: f32,
    pub surface_height_dp: f32,
    pub inputs: &'a [PointerInput],
    pub is_drawing_tablet_surface: bool,
    pub pen_in_range: bool,
    pub pen_tip_down: bool,
    pub pen_last_inactive_at_ms: i64,
    pub global_cancel: bool,
}

#[derive(Debug, Clone)]
pub struct CanvasGestureRecognizer {
    enabled: bool,
    activation_mode: ActivationMode,
    is_mac_host: bool,
    pen_only_mode: bool,
    last_stylus_activity_ms: i64,
    last_pen_hover_or_down_ms: i64,
    last_pen_norm_x: f32,
    last_pen_norm_y: f32,

    state: State,
    fingers: Vec<TrackedFinger>,
    ignored_palm_ids: Vec<i32>,
    gesture_start_time_ms: i64,
    max_finger_count: usize,
    tap_eligible: bool,
    was_suppressed_single_on_down: bool,
    last_surface_w: f32,
    last_surface_h: f32,
    last_down_display_point: Option<DisplayOutputPoint>,
}

impl Default for CanvasGestureRecognizer {
    fn default() -> Self {
        Self::new()
    }
}

impl CanvasGestureRecognizer {
    pub fn new() -> Self {
        Self {
            enabled: true,
            activation_mode: ActivationMode::StylusWindow,
            is_mac_host: true,
            pen_only_mode: false,
            last_stylus_activity_ms: -1,
            last_pen_hover_or_down_ms: -1,
            last_pen_norm_x: -1.0,
            last_pen_norm_y: -1.0,
            state: State::Idle,
            fingers: Vec::with_capacity(8),
            ignored_palm_ids: Vec::with_capacity(8),
            gesture_start_time_ms: 0,
            max_finger_count: 0,
            tap_eligible: false,
            was_suppressed_single_on_down: false,
            last_surface_w: 1.0,
            last_surface_h: 1.0,
            last_down_display_point: None,
        }
    }

    /// Java-aligned `set_config` normalizing `activation_mode` string.
    pub fn set_config(&mut self, enabled: bool, activation_mode: &str, is_mac_host: bool) {
        self.enabled = enabled;
        self.activation_mode = ActivationMode::normalize_str(activation_mode);
        self.is_mac_host = is_mac_host;
    }

    pub fn set_config_with_pen_only(
        &mut self,
        enabled: bool,
        activation_mode: &str,
        is_mac_host: bool,
        pen_only_mode: bool,
    ) {
        self.set_config(enabled, activation_mode, is_mac_host);
        self.pen_only_mode = pen_only_mode;
    }

    pub fn set_pen_only_mode(&mut self, pen_only_mode: bool) {
        self.pen_only_mode = pen_only_mode;
    }

    #[inline]
    pub fn is_pen_only_mode(&self) -> bool {
        self.pen_only_mode
    }

    #[inline]
    pub fn is_enabled(&self) -> bool {
        self.enabled
    }

    #[inline]
    pub fn activation_mode(&self) -> ActivationMode {
        self.activation_mode
    }

    #[inline]
    pub fn activation_mode_str(&self) -> &'static str {
        self.activation_mode.as_str()
    }

    pub fn record_stylus_activity(&mut self, now_ms: i64) {
        self.last_stylus_activity_ms = now_ms;
    }

    pub fn record_stylus_activity_with_pos(&mut self, now_ms: i64, norm_x: f32, norm_y: f32) {
        self.last_stylus_activity_ms = now_ms;
        if norm_x.is_finite()
            && norm_y.is_finite()
            && (0.0..=1.0).contains(&norm_x)
            && (0.0..=1.0).contains(&norm_y)
        {
            self.last_pen_norm_x = norm_x;
            self.last_pen_norm_y = norm_y;
        }
    }

    pub fn clear_stylus_activity(&mut self) {
        self.last_stylus_activity_ms = -1;
        self.last_pen_hover_or_down_ms = -1;
        self.last_pen_norm_x = -1.0;
        self.last_pen_norm_y = -1.0;
    }

    #[inline]
    pub fn last_stylus_activity_ms(&self) -> i64 {
        self.last_stylus_activity_ms
    }

    #[inline]
    pub fn is_idle(&self) -> bool {
        self.state == State::Idle && self.fingers.is_empty()
    }

    #[inline]
    pub fn is_active_trackpad_pan_pinch(&self) -> bool {
        self.state == State::TrackpadPanPinch
    }

    #[inline]
    pub fn is_ignored_palm_id(&self, pointer_id: i32) -> bool {
        self.ignored_palm_ids.contains(&pointer_id)
    }

    #[inline]
    pub fn is_display_shortcut_gate_open(&self, now_ms: i64) -> bool {
        if self.pen_only_mode {
            return true;
        }
        if !self.enabled {
            return false;
        }
        if self.activation_mode == ActivationMode::Always {
            return true;
        }
        if self.last_stylus_activity_ms < 0 {
            return false;
        }
        let elapsed = now_ms - self.last_stylus_activity_ms;
        (0..=STYLUS_ACTIVE_WINDOW_MS).contains(&elapsed)
    }

    pub fn notify_pen_tip_down(&mut self, out: &mut Vec<GestureOutput>) {
        match self.state {
            State::TrackpadPanPinch => out.push(GestureOutput::TrackpadCancel),
            State::DisplayPassThrough => out.push(GestureOutput::DisplayTouchFrame {
                cancel: true,
                points: Vec::new(),
            }),
            _ => {}
        }
        self.reset_keeping_palms();
    }

    pub fn reset(&mut self, emit_cancel: bool, out: &mut Vec<GestureOutput>) {
        if emit_cancel {
            match self.state {
                State::TrackpadPanPinch => out.push(GestureOutput::TrackpadCancel),
                State::DisplayPassThrough => out.push(GestureOutput::DisplayTouchFrame {
                    cancel: true,
                    points: Vec::new(),
                }),
                _ => {}
            }
        }
        self.ignored_palm_ids.clear();
        self.last_pen_hover_or_down_ms = -1;
        self.reset_keeping_palms();
    }

    fn reset_keeping_palms(&mut self) {
        self.fingers.clear();
        self.state = State::Idle;
        self.gesture_start_time_ms = 0;
        self.max_finger_count = 0;
        self.tap_eligible = false;
        self.was_suppressed_single_on_down = false;
        self.last_down_display_point = None;
    }

    fn add_ignored_palm(&mut self, id: i32) {
        if !self.ignored_palm_ids.contains(&id) {
            self.ignored_palm_ids.push(id);
        }
    }

    fn remove_ignored_palm(&mut self, id: i32) {
        if let Some(pos) = self.ignored_palm_ids.iter().position(|&x| x == id) {
            self.ignored_palm_ids.swap_remove(pos);
        }
    }

    fn remove_finger(&mut self, id: i32) -> Option<TrackedFinger> {
        let pos = self.fingers.iter().position(|f| f.id == id)?;
        Some(self.fingers.remove(pos))
    }

    fn finger_mut(&mut self, id: i32) -> Option<&mut TrackedFinger> {
        self.fingers.iter_mut().find(|f| f.id == id)
    }

    fn should_suppress_single_finger(
        &self,
        now_ms: i64,
        pen_in_range: bool,
        pen_tip_down: bool,
        pen_last_inactive_at_ms: i64,
    ) -> bool {
        if pen_in_range || pen_tip_down {
            return true;
        }
        if pen_last_inactive_at_ms >= 0 {
            let elapsed = now_ms - pen_last_inactive_at_ms;
            if (0..PALM_REJECTION_WINDOW_MS).contains(&elapsed) {
                return true;
            }
        }
        if self.last_pen_hover_or_down_ms >= 0 {
            let hover_elapsed = now_ms - self.last_pen_hover_or_down_ms;
            if (0..PALM_REJECTION_WINDOW_MS).contains(&hover_elapsed) {
                return true;
            }
        }
        false
    }

    fn is_near_surface_edge(&self, x_dp: f32, y_dp: f32) -> bool {
        let margin = PALM_EDGE_MARGIN_DP.min(0.15 * self.last_surface_w.min(self.last_surface_h));
        x_dp <= margin
            || x_dp >= (self.last_surface_w - margin)
            || y_dp <= margin
            || y_dp >= (self.last_surface_h - margin)
    }

    fn is_far_from_pen_tip(&self, x_dp: f32, y_dp: f32) -> bool {
        if self.last_pen_norm_x < 0.0 || self.last_pen_norm_y < 0.0 {
            return false;
        }
        let pen_x = self.last_pen_norm_x * self.last_surface_w;
        let pen_y = self.last_pen_norm_y * self.last_surface_h;
        (x_dp - pen_x).hypot(y_dp - pen_y) >= PALM_FAR_PEN_DISTANCE_DP
    }

    fn is_contextual_palm_sample(
        &self,
        p: &PointerInput,
        in_protection_window: bool,
        pen_recently_used: bool,
    ) -> bool {
        if is_palm_touch_sample(p) {
            return true;
        }
        let near_edge = self.is_near_surface_edge(p.x_dp, p.y_dp);
        if near_edge {
            if p.major_dp.is_finite() && p.major_dp >= PALM_EDGE_MAJOR_THRESHOLD_DP {
                return true;
            }
            if p.normalized_size.is_finite()
                && p.normalized_size >= PALM_EDGE_SIZE_THRESHOLD
                && p.normalized_size <= 1.0
            {
                return true;
            }
        }
        if in_protection_window {
            if p.major_dp.is_finite() && p.major_dp >= PALM_CONTEXT_MAJOR_THRESHOLD_DP {
                return true;
            }
            if p.normalized_size.is_finite()
                && p.normalized_size >= PALM_CONTEXT_SIZE_THRESHOLD
                && p.normalized_size <= 1.0
            {
                return true;
            }
        }
        if pen_recently_used && near_edge && self.is_far_from_pen_tip(p.x_dp, p.y_dp) {
            return p.major_dp >= 20.0 || (p.normalized_size >= 0.14 && p.normalized_size <= 1.0);
        }
        false
    }

    fn abort_active_output_to_cooldown(&mut self, out: &mut Vec<GestureOutput>) {
        match self.state {
            State::TrackpadPanPinch => out.push(GestureOutput::TrackpadCancel),
            State::DisplayPassThrough => out.push(GestureOutput::DisplayTouchFrame {
                cancel: true,
                points: Vec::new(),
            }),
            _ => {}
        }
        self.tap_eligible = false;
        self.state = if self.fingers.is_empty() {
            State::Idle
        } else {
            State::CooldownUntilZero
        };
    }

    pub fn process_touch_frame(
        &mut self,
        frame: &TouchFrameInput<'_>,
        out: &mut Vec<GestureOutput>,
    ) {
        if !frame.surface_width_dp.is_finite()
            || !frame.surface_height_dp.is_finite()
            || frame.surface_width_dp <= 0.0
            || frame.surface_height_dp <= 0.0
        {
            return;
        }
        self.last_surface_w = frame.surface_width_dp;
        self.last_surface_h = frame.surface_height_dp;

        if frame.is_drawing_tablet_surface && !self.enabled {
            if self.state != State::Idle || !self.fingers.is_empty() {
                self.reset(true, out);
            }
            return;
        }

        if frame.pen_in_range || frame.pen_tip_down {
            self.last_pen_hover_or_down_ms = frame.now_ms;
        }

        if frame.pen_tip_down {
            // Preserve resting ignored_palm_ids across pen-down/lift transitions; only
            // remove pointers that explicitly lifted or cancelled in this snapshot.
            for p in frame.inputs {
                if p.phase == PHASE_UP || p.phase == PHASE_CANCEL {
                    self.remove_ignored_palm(p.id);
                }
            }
            self.notify_pen_tip_down(out);
            return;
        }

        if frame.global_cancel {
            self.reset(true, out);
            return;
        }

        if !frame.inputs.is_empty() {
            self.ignored_palm_ids
                .retain(|id| frame.inputs.iter().any(|p| p.id == *id));
        }

        let in_protection_window = self.should_suppress_single_finger(
            frame.now_ms,
            frame.pen_in_range,
            frame.pen_tip_down,
            frame.pen_last_inactive_at_ms,
        );
        let pen_recently_used = in_protection_window
            || (self.last_stylus_activity_ms >= 0
                && (0..=STYLUS_ACTIVE_WINDOW_MS)
                    .contains(&(frame.now_ms - self.last_stylus_activity_ms)));

        let mut lifted_for_output: Vec<(TrackedFinger, bool)> = Vec::new();
        let mut new_down_ids: Vec<i32> = Vec::new();
        let mut palm_bloomed_on_active_finger = false;

        for p in frame.inputs {
            let is_up_or_cancel = p.phase == PHASE_UP || p.phase == PHASE_CANCEL;
            if self.is_ignored_palm_id(p.id) {
                if is_up_or_cancel {
                    self.remove_ignored_palm(p.id);
                    continue;
                }
                if p.phase == PHASE_DOWN {
                    // Recycled pointer ID after missed UP during pen_tip_down: re-evaluate.
                    self.remove_ignored_palm(p.id);
                } else {
                    continue;
                }
            }

            if p.phase == PHASE_DOWN {
                if self.is_contextual_palm_sample(p, in_protection_window, pen_recently_used) {
                    self.add_ignored_palm(p.id);
                    continue;
                }
                if self.fingers.is_empty() && self.state == State::Idle {
                    self.gesture_start_time_ms = frame.now_ms;
                    self.max_finger_count = 0;
                    self.tap_eligible = true;
                    self.was_suppressed_single_on_down =
                        !frame.is_drawing_tablet_surface && in_protection_window;
                    self.state = State::PendingClassify;
                } else if (frame.now_ms - self.gesture_start_time_ms) > TWO_FINGER_JOIN_WINDOW_MS {
                    self.tap_eligible = false;
                }
                if let Some(pos) = self.fingers.iter().position(|f| f.id == p.id) {
                    self.fingers.remove(pos);
                }
                self.fingers.push(TrackedFinger {
                    id: p.id,
                    start_x: p.x_dp,
                    start_y: p.y_dp,
                    cur_x: p.x_dp,
                    cur_y: p.y_dp,
                    down_time_ms: frame.now_ms,
                    moved_exceeds_tap: false,
                });
                if !new_down_ids.contains(&p.id) {
                    new_down_ids.push(p.id);
                }
            } else if p.phase == PHASE_MOVE {
                if self.is_contextual_palm_sample(p, in_protection_window, pen_recently_used) {
                    self.add_ignored_palm(p.id);
                    if self.remove_finger(p.id).is_some() {
                        palm_bloomed_on_active_finger = true;
                    }
                    continue;
                }
                let near_edge = self.is_near_surface_edge(p.x_dp, p.y_dp);
                let far_from_pen = self.is_far_from_pen_tip(p.x_dp, p.y_dp);
                let finger_count = self.fingers.len();
                let pen_only_mode = self.pen_only_mode;
                let mut should_dwell_reject = false;
                if let Some(existing) = self.finger_mut(p.id) {
                    existing.cur_x = p.x_dp;
                    existing.cur_y = p.y_dp;
                    let disp = (p.x_dp - existing.start_x).hypot(p.y_dp - existing.start_y);
                    let dwell_ms = frame.now_ms - existing.down_time_ms;
                    if finger_count == 1
                        && !existing.moved_exceeds_tap
                        && (pen_recently_used || frame.is_drawing_tablet_surface || pen_only_mode)
                        && dwell_ms >= PALM_DWELL_MS
                        && disp <= PALM_DWELL_MOVE_MAX_DP
                        && (near_edge || p.major_dp >= 20.0 || far_from_pen)
                    {
                        should_dwell_reject = true;
                    } else if disp >= TAP_MOVE_THRESHOLD_DP {
                        existing.moved_exceeds_tap = true;
                        self.tap_eligible = false;
                    }
                }
                if should_dwell_reject {
                    self.add_ignored_palm(p.id);
                    self.remove_finger(p.id);
                    palm_bloomed_on_active_finger = true;
                }
            } else if is_up_or_cancel {
                if let Some(mut existing) = self.remove_finger(p.id) {
                    existing.cur_x = p.x_dp;
                    existing.cur_y = p.y_dp;
                    let disp = (p.x_dp - existing.start_x).hypot(p.y_dp - existing.start_y);
                    if disp >= TAP_MOVE_THRESHOLD_DP || p.phase == PHASE_CANCEL {
                        existing.moved_exceeds_tap = true;
                        self.tap_eligible = false;
                    }
                    lifted_for_output.push((existing, p.phase == PHASE_CANCEL || p.canceled));
                }
            }
        }

        if palm_bloomed_on_active_finger {
            self.abort_active_output_to_cooldown(out);
            return;
        }

        self.max_finger_count = self.max_finger_count.max(self.fingers.len());

        if frame.is_drawing_tablet_surface {
            self.evaluate_drawing_tablet(frame.now_ms, &lifted_for_output, &new_down_ids, out);
        } else {
            self.evaluate_display_screen(
                frame.now_ms,
                frame.pen_in_range,
                frame.pen_tip_down,
                frame.pen_last_inactive_at_ms,
                out,
            );
        }
    }

    fn evaluate_drawing_tablet(
        &mut self,
        now_ms: i64,
        lifted_for_output: &[(TrackedFinger, bool)],
        new_down_ids: &[i32],
        out: &mut Vec<GestureOutput>,
    ) {
        let count = self.fingers.len();

        if count == 0 {
            if self.state == State::TrackpadPanPinch {
                self.emit_trackpad_batch(lifted_for_output, new_down_ids, false, out);
            } else if self.state == State::PendingClassify && self.tap_eligible {
                let dur_ms = now_ms - self.gesture_start_time_ms;
                if self.max_finger_count == 2 && dur_ms <= TWO_FINGER_TAP_MAX_MS {
                    out.push(GestureOutput::Shortcut(resolve_shortcut_spec(
                        ShortcutAction::Undo,
                        self.is_mac_host,
                    )));
                } else if self.max_finger_count == 3 && dur_ms <= THREE_FINGER_TAP_MAX_MS {
                    out.push(GestureOutput::Shortcut(resolve_shortcut_spec(
                        ShortcutAction::Redo,
                        self.is_mac_host,
                    )));
                }
            }
            self.reset_keeping_palms();
            return;
        }

        if self.state == State::CooldownUntilZero {
            return;
        }

        if count >= 4 {
            self.abort_active_output_to_cooldown(out);
            return;
        }

        if self.state == State::TrackpadPanPinch {
            if count >= 3 {
                self.abort_active_output_to_cooldown(out);
                return;
            }
            self.emit_trackpad_batch(lifted_for_output, new_down_ids, false, out);
            return;
        }

        if count == 1 {
            return;
        }

        if count == 2 && self.max_finger_count == 2 {
            let a = self.fingers[0];
            let b = self.fingers[1];
            let start_mid_x = 0.5 * (a.start_x + b.start_x);
            let start_mid_y = 0.5 * (a.start_y + b.start_y);
            let cur_mid_x = 0.5 * (a.cur_x + b.cur_x);
            let cur_mid_y = 0.5 * (a.cur_y + b.cur_y);
            let centroid_move = (cur_mid_x - start_mid_x).hypot(cur_mid_y - start_mid_y);
            let start_span = (a.start_x - b.start_x).hypot(a.start_y - b.start_y);
            let cur_span = (a.cur_x - b.cur_x).hypot(a.cur_y - b.cur_y);
            let span_delta = (cur_span - start_span).abs();
            let max_disp = (a.cur_x - a.start_x)
                .hypot(a.cur_y - a.start_y)
                .max((b.cur_x - b.start_x).hypot(b.cur_y - b.start_y));

            if centroid_move >= PAN_MOVE_THRESHOLD_DP
                || span_delta >= PINCH_SPAN_THRESHOLD_DP
                || max_disp >= 18.0
            {
                self.tap_eligible = false;
                self.state = State::TrackpadPanPinch;
                self.emit_trackpad_batch(&[], &[], true, out);
                self.emit_trackpad_batch(&[], &[], false, out);
            }
            return;
        }

        if count == 3 && self.fingers.iter().any(|f| f.moved_exceeds_tap) {
            self.tap_eligible = false;
            self.state = State::CooldownUntilZero;
        }
    }

    fn evaluate_display_screen(
        &mut self,
        now_ms: i64,
        pen_in_range: bool,
        pen_tip_down: bool,
        pen_last_inactive_at_ms: i64,
        out: &mut Vec<GestureOutput>,
    ) {
        let count = self.fingers.len();

        if count == 0 {
            if self.state == State::DisplayPassThrough {
                out.push(GestureOutput::DisplayTouchFrame {
                    cancel: false,
                    points: Vec::new(),
                });
            } else if self.state == State::PendingClassify {
                let dur_ms = now_ms - self.gesture_start_time_ms;
                if self.max_finger_count == 2
                    && self.tap_eligible
                    && dur_ms <= TWO_FINGER_TAP_MAX_MS
                {
                    out.push(GestureOutput::Shortcut(resolve_shortcut_spec(
                        ShortcutAction::Undo,
                        self.is_mac_host,
                    )));
                } else if self.max_finger_count == 3
                    && self.tap_eligible
                    && dur_ms <= THREE_FINGER_TAP_MAX_MS
                {
                    out.push(GestureOutput::Shortcut(resolve_shortcut_spec(
                        ShortcutAction::Redo,
                        self.is_mac_host,
                    )));
                } else if self.max_finger_count == 1
                    && !self.pen_only_mode
                    && !self.was_suppressed_single_on_down
                    && !self.should_suppress_single_finger(
                        now_ms,
                        pen_in_range,
                        pen_tip_down,
                        pen_last_inactive_at_ms,
                    )
                {
                    if let Some(pt) = self.last_down_display_point {
                        out.push(GestureOutput::DisplayTouchFrame {
                            cancel: false,
                            points: vec![pt],
                        });
                        out.push(GestureOutput::DisplayTouchFrame {
                            cancel: false,
                            points: Vec::new(),
                        });
                    }
                }
            }
            self.reset_keeping_palms();
            return;
        }

        if self.state == State::CooldownUntilZero {
            return;
        }

        if self.state == State::DisplayPassThrough {
            if self.pen_only_mode && count != 2 {
                out.push(GestureOutput::DisplayTouchFrame {
                    cancel: false,
                    points: Vec::new(),
                });
                self.tap_eligible = false;
                self.state = State::CooldownUntilZero;
                return;
            }
            self.emit_display_current_fingers(out);
            return;
        }

        if count == 1 && self.max_finger_count == 1 {
            if self.pen_only_mode {
                self.last_down_display_point = None;
                return;
            }
            let f = self.fingers[0];
            self.last_down_display_point = Some(DisplayOutputPoint {
                id: f.id,
                norm_x: clamp01(f.start_x / self.last_surface_w),
                norm_y: clamp01(f.start_y / self.last_surface_h),
                x_dp: f.start_x,
                y_dp: f.start_y,
            });
            if self.should_suppress_single_finger(
                now_ms,
                pen_in_range,
                pen_tip_down,
                pen_last_inactive_at_ms,
            ) {
                return;
            }
            let disp = (f.cur_x - f.start_x).hypot(f.cur_y - f.start_y);
            let elapsed = now_ms - self.gesture_start_time_ms;
            if disp >= PAN_MOVE_THRESHOLD_DP || elapsed >= SINGLE_FINGER_PROMOTE_MS {
                self.state = State::DisplayPassThrough;
                self.emit_display_start_fingers(out);
                self.emit_display_current_fingers(out);
            }
            return;
        }

        self.last_down_display_point = None;
        let mut max_disp = 0.0f32;
        for f in &self.fingers {
            max_disp = max_disp.max((f.cur_x - f.start_x).hypot(f.cur_y - f.start_y));
        }
        let span_delta = if count == 2 {
            let a = self.fingers[0];
            let b = self.fingers[1];
            let s0 = (a.start_x - b.start_x).hypot(a.start_y - b.start_y);
            let s1 = (a.cur_x - b.cur_x).hypot(a.cur_y - b.cur_y);
            (s1 - s0).abs()
        } else {
            0.0
        };
        let elapsed = now_ms - self.gesture_start_time_ms;
        let max_dur = if count >= 3 {
            THREE_FINGER_TAP_MAX_MS
        } else {
            TWO_FINGER_TAP_MAX_MS
        };
        if max_disp >= PAN_MOVE_THRESHOLD_DP
            || span_delta >= PINCH_SPAN_THRESHOLD_DP
            || elapsed > max_dur
            || !self.tap_eligible
            || count >= 4
        {
            self.tap_eligible = false;
            if self.pen_only_mode && (count != 2 || self.max_finger_count != 2) {
                self.state = State::CooldownUntilZero;
                return;
            }
            self.state = State::DisplayPassThrough;
            self.emit_display_start_fingers(out);
            self.emit_display_current_fingers(out);
        }
    }

    fn emit_display_start_fingers(&self, out: &mut Vec<GestureOutput>) {
        let mut pts = Vec::with_capacity(self.fingers.len());
        for f in &self.fingers {
            pts.push(DisplayOutputPoint {
                id: f.id,
                norm_x: clamp01(f.start_x / self.last_surface_w),
                norm_y: clamp01(f.start_y / self.last_surface_h),
                x_dp: f.start_x,
                y_dp: f.start_y,
            });
        }
        out.push(GestureOutput::DisplayTouchFrame {
            cancel: false,
            points: pts,
        });
    }

    fn emit_display_current_fingers(&self, out: &mut Vec<GestureOutput>) {
        let mut pts = Vec::with_capacity(self.fingers.len());
        for f in &self.fingers {
            pts.push(DisplayOutputPoint {
                id: f.id,
                norm_x: clamp01(f.cur_x / self.last_surface_w),
                norm_y: clamp01(f.cur_y / self.last_surface_h),
                x_dp: f.cur_x,
                y_dp: f.cur_y,
            });
        }
        out.push(GestureOutput::DisplayTouchFrame {
            cancel: false,
            points: pts,
        });
    }

    fn emit_trackpad_batch(
        &self,
        lifted_for_output: &[(TrackedFinger, bool)],
        new_down_ids: &[i32],
        use_start_down: bool,
        out: &mut Vec<GestureOutput>,
    ) {
        let aspect = if self.last_surface_h > 0.0 {
            self.last_surface_w / self.last_surface_h
        } else {
            1.6
        };
        let active_count = self.fingers.len() as i32;
        let mut events = Vec::with_capacity(lifted_for_output.len() + self.fingers.len());

        for (f, was_cancel) in lifted_for_output {
            events.push(TrackpadOutputEvent {
                kind: if *was_cancel {
                    TP_KIND_CANCEL
                } else {
                    TP_KIND_UP
                },
                pointer_id: f.id,
                norm_x: clamp01(f.cur_x / self.last_surface_w),
                norm_y: clamp01(f.cur_y / self.last_surface_h),
                aspect,
                commit: false,
                active_count,
            });
        }

        for f in &self.fingers {
            let (px, py) = if use_start_down {
                (f.start_x, f.start_y)
            } else {
                (f.cur_x, f.cur_y)
            };
            let kind = if use_start_down || new_down_ids.contains(&f.id) {
                TP_KIND_DOWN
            } else {
                TP_KIND_MOVE
            };
            events.push(TrackpadOutputEvent {
                kind,
                pointer_id: f.id,
                norm_x: clamp01(px / self.last_surface_w),
                norm_y: clamp01(py / self.last_surface_h),
                aspect,
                commit: false,
                active_count,
            });
        }

        if let Some(last) = events.last_mut() {
            last.commit = true;
            out.push(GestureOutput::TrackpadFrame(events));
        }
    }
}
