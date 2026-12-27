//! Unified display touch, trackpad tuning, gesture gating, multi-finger gesture
//! suppression, and stylus palm rejection matching Android (`client_engine.cpp` /
//! `jni_bridge.cpp`) and HarmonyOS (`napi_init.cpp`).

use deskmate_protocol::protocol::{InputEvent, PenPhase, K_INPUT_FLAG_CANVAS_TOUCH};
use deskmate_transport::input_frames::{TouchSample, TouchTracker};

/// Post-pen palm suppression window matching HarmonyOS `napi_init.cpp` (450 ms).
pub const POST_PEN_TOUCH_SUPPRESS_NS: u64 = 450_000_000;

/// Packs pointer speed `[0.4, 4.0]` and scroll speed `[0.25, 4.0]` (scaled by
/// 1000) into the wire `keycode` field used by desktop hosts.
#[must_use]
pub fn pack_trackpad_tuning(pointer_speed: f32, scroll_speed: f32) -> u32 {
    let ptr = if pointer_speed.is_finite() {
        f64::from(pointer_speed).clamp(0.4, 4.0)
    } else {
        1.0
    };
    let scroll = if scroll_speed.is_finite() {
        f64::from(scroll_speed).clamp(0.25, 4.0)
    } else {
        1.0
    };
    let ptr_u16 = (ptr * 1000.0).round() as u32;
    let scroll_u16 = (scroll * 1000.0).round() as u32;
    (ptr_u16 << 16) | (scroll_u16 & 0xFFFF)
}

/// Stateful display touch controller shared across USB and LAN sessions.
#[derive(Debug)]
pub struct DisplayTouchController {
    enabled: bool,
    gesture_gate: bool,
    three_finger_enabled: bool,
    four_finger_enabled: bool,
    multi_finger_suppressed: bool,
    pen_active: bool,
    pen_tip_down: bool,
    pen_suppress_until_ns: u64,
    trackpad_tuning: u32,
    display_width: u32,
    display_height: u32,
    display_density: f32,
    display_refresh_hz: u32,
    tracker: TouchTracker,
}

impl Default for DisplayTouchController {
    fn default() -> Self {
        Self::new()
    }
}

impl DisplayTouchController {
    #[must_use]
    pub fn new() -> Self {
        Self {
            enabled: false,
            gesture_gate: false,
            three_finger_enabled: true,
            four_finger_enabled: true,
            multi_finger_suppressed: false,
            pen_active: false,
            pen_tip_down: false,
            pen_suppress_until_ns: 0,
            trackpad_tuning: 0,
            display_width: 1920,
            display_height: 1200,
            display_density: 1.0,
            display_refresh_hz: 60,
            tracker: TouchTracker::new(10),
        }
    }

    pub fn set_viewport(&mut self, width: u32, height: u32) {
        self.tracker.set_viewport(width, height);
    }

    pub fn set_display_metrics(&mut self, width: u32, height: u32, density: f32, refresh_hz: u32) {
        if width > 0 {
            self.display_width = width;
        }
        if height > 0 {
            self.display_height = height;
        }
        if density.is_finite() && density > 0.0 {
            self.display_density = density;
        }
        if refresh_hz > 0 {
            self.display_refresh_hz = refresh_hz;
        }
    }

    #[must_use]
    pub const fn display_width(&self) -> u32 {
        self.display_width
    }

    #[must_use]
    pub const fn display_height(&self) -> u32 {
        self.display_height
    }

    #[must_use]
    pub const fn display_density(&self) -> f32 {
        self.display_density
    }

    #[must_use]
    pub const fn display_refresh_hz(&self) -> u32 {
        self.display_refresh_hz
    }

    #[must_use]
    pub const fn trackpad_tuning(&self) -> u32 {
        self.trackpad_tuning
    }

    #[must_use]
    pub const fn touch_enabled(&self) -> bool {
        self.enabled
    }

    #[must_use]
    pub const fn gesture_gate(&self) -> bool {
        self.gesture_gate
    }

    #[must_use]
    pub const fn three_finger_enabled(&self) -> bool {
        self.three_finger_enabled
    }

    #[must_use]
    pub const fn four_finger_enabled(&self) -> bool {
        self.four_finger_enabled
    }

    pub fn set_display_trackpad_tuning(&mut self, pointer_speed: f32, scroll_speed: f32) -> u32 {
        self.trackpad_tuning = pack_trackpad_tuning(pointer_speed, scroll_speed);
        self.trackpad_tuning
    }

    pub fn set_touch_enabled(&mut self, enabled: bool, now_us: u64) -> Vec<InputEvent> {
        self.enabled = enabled;
        if !enabled {
            self.multi_finger_suppressed = false;
            return self.release_all_stamped(true, now_us);
        }
        Vec::new()
    }

    pub fn set_display_gesture_gate(&mut self, gated: bool, now_us: u64) -> Vec<InputEvent> {
        let was_gated = self.gesture_gate;
        self.gesture_gate = gated;
        if gated && !was_gated && self.tracker.active_contacts() > 0 {
            return self.release_all_stamped(true, now_us);
        }
        Vec::new()
    }

    pub fn set_display_multi_finger_config(
        &mut self,
        three_enabled: bool,
        four_enabled: bool,
        now_us: u64,
    ) -> Vec<InputEvent> {
        self.three_finger_enabled = three_enabled;
        self.four_finger_enabled = four_enabled;
        let active_now = self.tracker.active_contacts();
        let should_suppress =
            (active_now == 3 && !three_enabled) || (active_now >= 4 && !four_enabled);
        if should_suppress && !self.multi_finger_suppressed {
            self.multi_finger_suppressed = true;
            return self.release_all_stamped(true, now_us);
        }
        Vec::new()
    }

    pub fn note_pen_activity(&mut self, phase: PenPhase, now_ns: u64) {
        match phase {
            PenPhase::Down | PenPhase::Move => {
                self.pen_active = true;
                self.pen_tip_down = true;
                self.pen_suppress_until_ns = now_ns.saturating_add(POST_PEN_TOUCH_SUPPRESS_NS);
            }
            PenPhase::HoverEnter | PenPhase::HoverMove => {
                self.pen_active = true;
                self.pen_tip_down = false;
                self.pen_suppress_until_ns = now_ns.saturating_add(POST_PEN_TOUCH_SUPPRESS_NS);
            }
            PenPhase::Up | PenPhase::Cancel | PenPhase::HoverExit => {
                self.pen_active = false;
                self.pen_tip_down = false;
                self.pen_suppress_until_ns = now_ns.saturating_add(POST_PEN_TOUCH_SUPPRESS_NS);
            }
        }
    }

    /// Processes a full touch snapshot matching Android (`submit_touch_frame`) and
    /// HarmonyOS (`DispatchTouchEvent`) semantics.
    pub fn process_touch_frame(
        &mut self,
        samples: &[TouchSample],
        cancel: bool,
        canvas_touch: bool,
        now_ns: u64,
    ) -> Vec<InputEvent> {
        let now_us = now_ns / 1_000;
        if cancel {
            self.multi_finger_suppressed = false;
            let events = self.tracker.update(&[], true);
            return self.stamp_events(events, canvas_touch, now_us);
        }
        if self.gesture_gate {
            return if self.tracker.active_contacts() > 0 {
                self.release_all_stamped(true, now_us)
            } else {
                Vec::new()
            };
        }
        if !self.enabled {
            return Vec::new();
        }

        let active_after = samples.iter().filter(|s| s.pressed).count();
        if self.pen_tip_down {
            return Vec::new();
        }
        if active_after <= 1 && (self.pen_active || now_ns < self.pen_suppress_until_ns) {
            return if self.tracker.active_contacts() > 0 {
                self.release_all_stamped(true, now_us)
            } else {
                Vec::new()
            };
        }

        let gated_multi_finger = (active_after == 3 && !self.three_finger_enabled)
            || (active_after >= 4 && !self.four_finger_enabled);
        if gated_multi_finger {
            if !self.multi_finger_suppressed {
                self.multi_finger_suppressed = true;
                return self.release_all_stamped(true, now_us);
            }
            return Vec::new();
        }
        if self.multi_finger_suppressed {
            if active_after == 0 {
                self.multi_finger_suppressed = false;
            }
            return Vec::new();
        }

        let events = self.tracker.update(samples, false);
        self.stamp_events(events, canvas_touch, now_us)
    }

    /// Processes a single-pointer event (`action`: 0=down, 1=move, 2=up, else cancel).
    pub fn process_touch_single(
        &mut self,
        action: i32,
        pointer_id: i32,
        x: f32,
        y: f32,
        now_ns: u64,
    ) -> Vec<InputEvent> {
        let now_us = now_ns / 1_000;
        match action {
            0 | 1 => {
                let sample = [TouchSample {
                    pointer_id,
                    x,
                    y,
                    pressed: true,
                }];
                self.process_touch_frame(&sample, false, false, now_ns)
            }
            2 => {
                let sample = [TouchSample {
                    pointer_id,
                    x,
                    y,
                    pressed: false,
                }];
                self.process_touch_frame(&sample, false, false, now_ns)
            }
            _ => {
                self.multi_finger_suppressed = false;
                self.release_all_stamped(true, now_us)
            }
        }
    }

    pub fn reset(&mut self) {
        self.tracker.reset();
        self.multi_finger_suppressed = false;
        self.pen_active = false;
        self.pen_tip_down = false;
        self.pen_suppress_until_ns = 0;
    }

    fn release_all_stamped(&mut self, cancel: bool, now_us: u64) -> Vec<InputEvent> {
        let events = self.tracker.release_all(cancel);
        self.stamp_events(events, false, now_us)
    }

    fn stamp_events(
        &self,
        mut events: Vec<InputEvent>,
        canvas_touch: bool,
        now_us: u64,
    ) -> Vec<InputEvent> {
        for event in &mut events {
            if canvas_touch {
                event.flags |= K_INPUT_FLAG_CANVAS_TOUCH;
            }
            event.keycode = self.trackpad_tuning;
            event.timestamp_us = now_us;
        }
        events
    }
}
