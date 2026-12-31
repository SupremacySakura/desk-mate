#include "deskmate/windows/input_injector.hpp"

#include "deskmate/windows/trackpad_engine.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <vector>

namespace deskmate::windows {
namespace {

double monotonic_seconds() {
  return std::chrono::duration<double>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

float clamp01(float v) { return std::clamp(v, 0.0F, 1.0F); }

constexpr double kWheelDelta = 120.0;
constexpr double kSmoothScrollUnitsPerDelta = 4.0;
// Clamp wheel delta to a multiple of WHEEL_DELTA that fits in signed 16-bit
// GET_WHEEL_DELTA_WPARAM as well as int32_t without overflow.
constexpr double kMaxWheelDeltaAbs = 32760.0;
constexpr double kMaxRelativeDeltaAbs = 32767.0;

bool mouse_button_from_protocol(std::uint32_t code,
                                MouseButtonKind& out) noexcept {
  switch (code) {
    case deskmate::protocol::kMouseButtonLeft:
      out = MouseButtonKind::Left;
      return true;
    case deskmate::protocol::kMouseButtonRight:
      out = MouseButtonKind::Right;
      return true;
    case deskmate::protocol::kMouseButtonMiddle:
      out = MouseButtonKind::Middle;
      return true;
    case deskmate::protocol::kMouseButtonBack:
      out = MouseButtonKind::Back;
      return true;
    case deskmate::protocol::kMouseButtonForward:
      out = MouseButtonKind::Forward;
      return true;
    default:
      return false;
  }
}

std::uint8_t mouse_button_bit(std::uint32_t code) noexcept {
  if (code < deskmate::protocol::kMouseButtonLeft ||
      code > deskmate::protocol::kMouseButtonForward) {
    return 0;
  }
  return static_cast<std::uint8_t>(1U << (code - 1U));
}

int clamp_wheel_units(double value) noexcept {
  if (!std::isfinite(value)) {
    return 0;
  }
  return static_cast<int>(
      std::trunc(std::clamp(value, -kMaxWheelDeltaAbs, kMaxWheelDeltaAbs)));
}


}  // namespace

InputInjector::InputInjector(InjectorTarget target, TouchInputSink* custom_sink,
                             TouchInputMode mode)
    : target_(target), mode_(mode) {
  if (custom_sink != nullptr) {
    sink_ = custom_sink;
  } else {
    owned_sink_ = make_win32_touch_sink();
    sink_ = owned_sink_.get();
  }
  MultiFingerGestureConfig router_cfg{};
  router_cfg.mode = multi_finger_gesture_mode_;
  router_cfg.enable_three_finger_tap =
      (mode_ == TouchInputMode::VirtualTrackpad);
  router_cfg.use_physical_mm = false;
  router_cfg.invert_horizontal_desktop_swipe = true;
  multi_finger_router_.set_config(router_cfg);
  trackpad_ = std::make_unique<TrackpadEngine>(sink_);
  trackpad_->set_multi_finger_gesture_mode(multi_finger_gesture_mode_);
}

InputInjector::~InputInjector() = default;

bool InputInjector::has_active_momentum() const {
  return trackpad_ != nullptr && trackpad_->has_active_momentum();
}

void InputInjector::set_target(InjectorTarget target) {
  if (target.left == target_.left && target.top == target_.top &&
      target.width == target_.width && target.height == target_.height) {
    return;
  }
  target_ = target;
  has_last_cursor_ = false;
  reset();
  if (sink_ != nullptr) {
    sink_->notify_display_topology_changed();
  }
}

void InputInjector::notify_display_topology_changed() {
  if (sink_ != nullptr) {
    sink_->notify_display_topology_changed();
  }
}

void InputInjector::set_uipi_callbacks(UipiSignalCallbacks callbacks) {
  if (sink_ != nullptr) {
    sink_->set_uipi_callbacks(std::move(callbacks));
  }
}

bool InputInjector::primary_down() const {
  return primary_down_ ||
         (trackpad_ != nullptr && trackpad_->left_button_held());
}

void InputInjector::set_mode(TouchInputMode mode) {
  if (mode == mode_) {
    return;
  }
  reset();
  mode_ = mode;
  multi_finger_router_.set_three_finger_tap(
      mode_ == TouchInputMode::VirtualTrackpad);
}

void InputInjector::set_multi_finger_gesture_mode(
    MultiFingerGestureMode mode) {
  if (mode == multi_finger_gesture_mode_) {
    return;
  }
  multi_finger_gesture_mode_ = mode;
  multi_finger_router_.set_mode(mode);
  if (trackpad_ != nullptr) {
    trackpad_->set_multi_finger_gesture_mode(mode);
  }
}

void InputInjector::set_game_touch_multi_finger_gestures(bool enabled) {
  game_touch_multi_finger_gestures_ = enabled;
}

void InputInjector::set_drawing_tablet_mode(bool enabled) {
  if (drawing_tablet_mode_ == enabled) {
    return;
  }
  drawing_tablet_mode_ = enabled;
  if (trackpad_ != nullptr) {
    trackpad_->set_suppress_taps(enabled);
  }
  reset();
}

void InputInjector::set_pointer_speed_gain(double gain) {
  if (!std::isfinite(gain)) {
    return;
  }
  pointer_speed_gain_ = std::clamp(gain, 0.1, 5.0);
}

TouchCapabilityStatus InputInjector::capability_status() const {
  const bool native_ok = sink_ != nullptr && sink_->native_touch_available();
  return describe_touch_capability(mode_, native_ok);
}

bool InputInjector::pen_injection_available() const {
  return sink_ != nullptr && sink_->pen_injection_available();
}

void InputInjector::release_canvas_pinch_ctrl() {
  if (!canvas_pinch_ctrl_held_) {
    return;
  }
  canvas_pinch_ctrl_held_ = false;
  if (sink_ != nullptr &&
      (trackpad_ == nullptr || !trackpad_->is_ctrl_held())) {
    (void)sink_->post_scancode_key(0x1D, false, false);
  }
}

void InputInjector::flush_pending_game_release() {
  if (!pending_game_release_) {
    return;
  }
  pending_game_release_ = false;
  if (sink_ != nullptr) {
    sink_->post_mouse(MouseActionKind::LeftUp, pending_game_release_x_,
                      pending_game_release_y_);
  }
  primary_down_ = false;
}

void InputInjector::flush_pending_game_right_release() {
  if (!pending_game_right_release_) {
    return;
  }
  pending_game_right_release_ = false;
  if (sink_ != nullptr) {
    sink_->post_mouse(MouseActionKind::RightUp, pending_game_right_release_x_,
                      pending_game_right_release_y_);
  }
}

void InputInjector::start_game_right_click(int x, int y, double now) {
  flush_pending_game_right_release();
  last_cursor_x_ = x;
  last_cursor_y_ = y;
  has_last_cursor_ = true;
  sink_->warp_cursor(x, y);
  sink_->post_mouse(MouseActionKind::Move, x, y);
  sink_->post_mouse(MouseActionKind::RightDown, x, y);
  pending_game_right_release_ = true;
  pending_game_right_release_time_ = now + 0.032;
  pending_game_right_release_x_ = x;
  pending_game_right_release_y_ = y;
}

void InputInjector::commit_game_single_press(double now) {
  if (!has_pending_single_ || single_dragging_) {
    return;
  }
  flush_pending_game_release();
  flush_pending_game_right_release();
  last_cursor_x_ = pending_single_.start_x;
  last_cursor_y_ = pending_single_.start_y;
  has_last_cursor_ = true;
  sink_->warp_cursor(pending_single_.start_x, pending_single_.start_y);
  sink_->post_mouse(MouseActionKind::Move, pending_single_.start_x,
                    pending_single_.start_y);
  sink_->post_mouse(MouseActionKind::LeftDown, pending_single_.start_x,
                    pending_single_.start_y);
  has_pending_single_ = false;
  single_dragging_ = true;
  primary_down_ = true;
  game_press_down_time_ = now;
  game_press_x_ = pending_single_.start_x;
  game_press_y_ = pending_single_.start_y;
}

void InputInjector::release_sink_button_and_touch_locked() {
  if (sink_ != nullptr) {
    if (single_dragging_ || trackpad_latch_dragging_ || primary_down_) {
      const int x =
          has_last_cursor_ ? last_cursor_x_ : target_.left + target_.width / 2;
      const int y =
          has_last_cursor_ ? last_cursor_y_ : target_.top + target_.height / 2;
      sink_->post_mouse(MouseActionKind::LeftUp, x, y);
    }
    if (native_touch_active_) {
      sink_->reset_native_touch();
    }
  }
}

void InputInjector::release_latched_left_drag() {
  if (trackpad_latch_dragging_ || single_dragging_) {
    int cx = 0;
    int cy = 0;
    current_trackpad_cursor(cx, cy);
    sink_->post_mouse(MouseActionKind::LeftUp, cx, cy);
    trackpad_latch_dragging_ = false;
    single_dragging_ = false;
    primary_down_ = false;
  }
}

void InputInjector::release_single_drag_if_active() {
  if (single_dragging_) {
    const int x =
        has_last_cursor_ ? last_cursor_x_ : target_.left + target_.width / 2;
    const int y =
        has_last_cursor_ ? last_cursor_y_ : target_.top + target_.height / 2;
    sink_->post_mouse(MouseActionKind::LeftUp, x, y);
    single_dragging_ = false;
    primary_down_ = false;
  }
}

void InputInjector::release_residual_single_finger_press() {
  if (contacts_.size() > 1 || two_finger_active_ || two_finger_did_scroll_ ||
      multi_swipe_active_ || canvas_touch_active_ ||
      max_fingers_in_gesture_ > 1) {
    return;
  }
  flush_pending_game_release();
  flush_pending_game_right_release();
  release_sink_button_and_touch_locked();
  if (trackpad_ != nullptr && trackpad_->left_button_held()) {
    trackpad_->reset_touch_only();
  }
  contacts_.clear();
  frame_touched_ids_.clear();
  frame_saw_up_or_cancel_ = false;
  primary_id_ = -1;
  max_fingers_in_gesture_ = 0;
  has_pending_single_ = false;
  single_dragging_ = false;
  trackpad_latch_dragging_ = false;
  native_touch_active_ = false;
  primary_down_ = false;
  primary_pointer_ = 0xFFU;
}

bool InputInjector::is_pen_palm_protected(double now) const noexcept {
  if (pen_active_) {
    return true;
  }
  if (!has_pen_last_inactive_) {
    return false;
  }
  const double elapsed = now - pen_last_inactive_time_;
  return elapsed >= 0.0 && elapsed < (0.450 - 1.0e-6);
}

void InputInjector::reset_touch_state_only(bool release_keys) {
  release_canvas_pinch_ctrl();
  flush_pending_game_release();
  flush_pending_game_right_release();
  if (trackpad_ != nullptr) {
    if (release_keys) {
      trackpad_->release_all();
    } else {
      trackpad_->reset_touch_only();
    }
  }
  release_sink_button_and_touch_locked();
  contacts_.clear();
  frame_touched_ids_.clear();
  frame_saw_up_or_cancel_ = false;
  primary_id_ = -1;
  max_fingers_in_gesture_ = 0;
  gesture_cooldown_until_zero_ = false;
  has_pending_single_ = false;
  single_dragging_ = false;
  trackpad_latch_dragging_ = false;
  has_trackpad_cursor_ = false;
  has_trackpad_last_norm_ = false;
  two_finger_active_ = false;
  two_finger_locked_pinch_ = false;
  two_finger_did_scroll_ = false;
  multi_swipe_active_ = false;
  multi_finger_dragging_ = false;
  multi_finger_router_.reset();
  scroll_rem_x_ = 0.0;
  scroll_rem_y_ = 0.0;
  native_touch_active_ = false;
  canvas_touch_active_ = false;
  canvas_touch_fallback_active_ = false;
  canvas_prev_dist_px_ = 0.0;
  canvas_zoom_rem_ = 0.0;
  primary_down_ = false;
  primary_pointer_ = 0xFFU;
}

void InputInjector::release_pen_contact_if_down() {
  if (!pen_contact_down_ || sink_ == nullptr) {
    return;
  }
  const int x =
      has_last_cursor_ ? last_cursor_x_ : target_.left + target_.width / 2;
  const int y =
      has_last_cursor_ ? last_cursor_y_ : target_.top + target_.height / 2;
  if (sink_->pen_injection_available()) {
    PenContactSample up_sample{};
    up_sample.phase = deskmate::protocol::PenPhase::Up;
    up_sample.screen_x = x;
    up_sample.screen_y = y;
    up_sample.pressure = 0U;
    up_sample.in_range = true;
    up_sample.in_contact = false;
    (void)sink_->send_pen_input(up_sample);
  } else {
    (void)sink_->post_mouse(MouseActionKind::LeftUp, x, y);
  }
  pen_contact_down_ = false;
}

void InputInjector::release_all_external_mouse_buttons() {
  static constexpr std::array<std::pair<std::uint32_t, MouseButtonKind>, 5>
      kButtons = {{
          {deskmate::protocol::kMouseButtonLeft, MouseButtonKind::Left},
          {deskmate::protocol::kMouseButtonRight, MouseButtonKind::Right},
          {deskmate::protocol::kMouseButtonMiddle, MouseButtonKind::Middle},
          {deskmate::protocol::kMouseButtonBack, MouseButtonKind::Back},
          {deskmate::protocol::kMouseButtonForward, MouseButtonKind::Forward},
      }};
  if (sink_ != nullptr) {
    for (const auto& [code, kind] : kButtons) {
      const std::uint8_t bit = mouse_button_bit(code);
      if ((pressed_mouse_buttons_ & bit) != 0) {
        (void)sink_->post_mouse_button(kind, false);
      }
    }
  }
  pressed_mouse_buttons_ = 0;
  mouse_rel_rem_x_ = 0.0;
  mouse_rel_rem_y_ = 0.0;
  mouse_scroll_rem_x_ = 0.0;
  mouse_scroll_rem_y_ = 0.0;
}

DesktopRect InputInjector::resolve_mouse_target_bounds(
    bool prefer_primary_screen) const {
  if (!prefer_primary_screen && target_.width > 0 && target_.height > 0) {
    return {target_.left, target_.top, target_.width, target_.height};
  }
  if (sink_ != nullptr) {
    const DesktopRect primary = sink_->primary_screen_bounds(target_);
    if (primary.width > 0 && primary.height > 0) {
      return primary;
    }
    const DesktopRect union_bounds = sink_->desktop_union_bounds(target_);
    if (union_bounds.width > 0 && union_bounds.height > 0) {
      return union_bounds;
    }
  }
  if (target_.width > 0 && target_.height > 0) {
    return {target_.left, target_.top, target_.width, target_.height};
  }
  return {0, 0, 0, 0};
}

void InputInjector::map_point_in_rect(float nx, float ny,
                                      const DesktopRect& rect, int& x,
                                      int& y) const {
  x = rect.left +
      static_cast<int>(std::lround(clamp01(nx) * std::max(0, rect.width - 1)));
  y = rect.top +
      static_cast<int>(std::lround(clamp01(ny) * std::max(0, rect.height - 1)));
  clamp_to_rect(x, y, rect);
}

bool InputInjector::handle_external_mouse(
    const deskmate::protocol::InputEvent& event) {
  const std::uint8_t action = event.pointer_id;
  const std::uint16_t flags = event.flags;
  const bool relative = (flags & deskmate::protocol::kMouseFlagRelative) != 0;
  const bool has_position =
      (flags & deskmate::protocol::kMouseFlagHasPosition) != 0;
  const bool prefer_primary =
      (flags & deskmate::protocol::kMouseFlagPrimaryScreen) != 0;

  auto move_absolute_if_possible = [&]() -> bool {
    const DesktopRect bounds = resolve_mouse_target_bounds(prefer_primary);
    if (bounds.width <= 0 || bounds.height <= 0) {
      return false;
    }
    int sx = 0;
    int sy = 0;
    map_point_in_rect(event.x, event.y, bounds, sx, sy);
    last_cursor_x_ = sx;
    last_cursor_y_ = sy;
    has_last_cursor_ = true;
    return sink_->post_mouse(MouseActionKind::Move, sx, sy);
  };

  switch (action) {
    case deskmate::protocol::kMouseActionMove: {
      if (relative) {
        const double scaled_x =
            static_cast<double>(event.dx) * pointer_speed_gain_ +
            mouse_rel_rem_x_;
        const double scaled_y =
            static_cast<double>(event.dy) * pointer_speed_gain_ +
            mouse_rel_rem_y_;
        const double clamped_x =
            std::clamp(scaled_x, -kMaxRelativeDeltaAbs, kMaxRelativeDeltaAbs);
        const double clamped_y =
            std::clamp(scaled_y, -kMaxRelativeDeltaAbs, kMaxRelativeDeltaAbs);
        const int ix = static_cast<int>(std::trunc(clamped_x));
        const int iy = static_cast<int>(std::trunc(clamped_y));
        mouse_rel_rem_x_ = (scaled_x == clamped_x)
                               ? (scaled_x - static_cast<double>(ix))
                               : 0.0;
        mouse_rel_rem_y_ = (scaled_y == clamped_y)
                               ? (scaled_y - static_cast<double>(iy))
                               : 0.0;
        if (ix == 0 && iy == 0) {
          return true;
        }
        return sink_->post_mouse_relative(ix, iy);
      }
      return move_absolute_if_possible();
    }
    case deskmate::protocol::kMouseActionButtonDown:
    case deskmate::protocol::kMouseActionButtonUp: {
      MouseButtonKind button = MouseButtonKind::Left;
      if (!mouse_button_from_protocol(event.keycode, button)) {
        return false;
      }
      const std::uint8_t bit = mouse_button_bit(event.keycode);
      const bool down = (action == deskmate::protocol::kMouseActionButtonDown);
      if (!relative && has_position) {
        const DesktopRect bounds = resolve_mouse_target_bounds(prefer_primary);
        if (bounds.width > 0 && bounds.height > 0) {
          int sx = 0;
          int sy = 0;
          map_point_in_rect(event.x, event.y, bounds, sx, sy);
          last_cursor_x_ = sx;
          last_cursor_y_ = sy;
          has_last_cursor_ = true;
          (void)sink_->post_mouse(MouseActionKind::Move, sx, sy);
        }
      }
      if (down) {
        if ((pressed_mouse_buttons_ & bit) != 0) {
          return true;
        }
        if (!sink_->post_mouse_button(button, true)) {
          return false;
        }
        pressed_mouse_buttons_ |= bit;
        return true;
      }
      if ((pressed_mouse_buttons_ & bit) == 0) {
        return true;
      }
      if (!sink_->post_mouse_button(button, false)) {
        return false;
      }
      pressed_mouse_buttons_ =
          static_cast<std::uint8_t>(pressed_mouse_buttons_ & ~bit);
      return true;
    }
    case deskmate::protocol::kMouseActionScroll: {
      if (!relative && has_position) {
        const DesktopRect bounds = resolve_mouse_target_bounds(prefer_primary);
        if (bounds.width > 0 && bounds.height > 0) {
          int sx = 0;
          int sy = 0;
          map_point_in_rect(event.x, event.y, bounds, sx, sy);
          last_cursor_x_ = sx;
          last_cursor_y_ = sy;
          has_last_cursor_ = true;
          (void)sink_->post_mouse(MouseActionKind::Move, sx, sy);
        }
      }
      const bool smooth =
          (flags & deskmate::protocol::kMouseFlagSmoothScroll) != 0;
      int wheel_x = 0;
      int wheel_y = 0;
      if (smooth) {
        const double scaled_x =
            static_cast<double>(event.dx) * kSmoothScrollUnitsPerDelta +
            mouse_scroll_rem_x_;
        const double scaled_y =
            static_cast<double>(event.dy) * kSmoothScrollUnitsPerDelta +
            mouse_scroll_rem_y_;
        const double clamped_x =
            std::clamp(scaled_x, -kMaxWheelDeltaAbs, kMaxWheelDeltaAbs);
        const double clamped_y =
            std::clamp(scaled_y, -kMaxWheelDeltaAbs, kMaxWheelDeltaAbs);
        wheel_x = static_cast<int>(std::trunc(clamped_x));
        wheel_y = static_cast<int>(std::trunc(clamped_y));
        mouse_scroll_rem_x_ = (scaled_x == clamped_x)
                                  ? (scaled_x - static_cast<double>(wheel_x))
                                  : 0.0;
        mouse_scroll_rem_y_ = (scaled_y == clamped_y)
                                  ? (scaled_y - static_cast<double>(wheel_y))
                                  : 0.0;
      } else {
        wheel_x = clamp_wheel_units(static_cast<double>(event.dx) * kWheelDelta);
        wheel_y = clamp_wheel_units(static_cast<double>(event.dy) * kWheelDelta);
      }
      if (wheel_x == 0 && wheel_y == 0) {
        return true;
      }
      return sink_->post_wheel_delta(wheel_x, wheel_y);
    }
    case deskmate::protocol::kMouseActionReleaseAll: {
      release_all_external_mouse_buttons();
      return true;
    }
    default:
      return false;
  }
}

void InputInjector::reset() {
  reset_touch_state_only(true);
  release_all_external_mouse_buttons();
  if ((pen_active_ || pen_in_proximity_ || pen_contact_down_) &&
      sink_ != nullptr) {
    if (sink_->pen_injection_available()) {
      sink_->reset_pen_input();
    } else if (pen_contact_down_) {
      const int x =
          has_last_cursor_ ? last_cursor_x_ : target_.left + target_.width / 2;
      const int y =
          has_last_cursor_ ? last_cursor_y_ : target_.top + target_.height / 2;
      sink_->post_mouse(MouseActionKind::LeftUp, x, y);
    }
  }
  pen_active_ = false;
  pen_in_proximity_ = false;
  pen_contact_down_ = false;
  has_pen_last_inactive_ = false;
  pen_last_inactive_time_ = 0.0;
}

bool InputInjector::inject_pen(const deskmate::protocol::PenInputEvent& event,
                               double now_seconds) {
  using deskmate::protocol::PenPhase;
  if (!std::isfinite(event.x) || !std::isfinite(event.y) ||
      !std::isfinite(event.pressure) || !std::isfinite(event.tilt_x) ||
      !std::isfinite(event.tilt_y) || !std::isfinite(event.twist) ||
      sink_ == nullptr || target_.width <= 0 || target_.height <= 0) {
    ++dropped_;
    return false;
  }
  const double now = now_seconds >= 0.0 ? now_seconds : monotonic_seconds();
  // Stylus always takes highest priority and bypasses all 4 touch modes
  // (including VirtualTrackpad). Cancel any active finger drag/gesture first
  // without releasing held ExpressKeys (e.g. Space/Shift) on tip contact.
  const bool is_hover_or_active =
      (event.phase == PenPhase::HoverEnter ||
       event.phase == PenPhase::HoverMove ||
       event.phase == PenPhase::Down ||
       event.phase == PenPhase::Move);
  const bool is_tip_contact =
      (event.phase == PenPhase::Down) ||
      (event.phase == PenPhase::Move &&
       (event.flags & deskmate::protocol::kPenFlagTipDown) != 0);
  if (is_tip_contact) {
    if (!contacts_.empty() || single_dragging_ || trackpad_latch_dragging_ ||
        primary_down_ || native_touch_active_ || canvas_touch_active_ ||
        canvas_pinch_ctrl_held_ ||
        (trackpad_ != nullptr && trackpad_->has_active_touch_or_momentum())) {
      reset_touch_state_only(false);
    }
  } else if (is_hover_or_active) {
    // Preserve active multi-finger gestures while hovering, but safely release
    // any lingering single-finger press so left mouse button never sticks.
    release_residual_single_finger_press();
  }

  int sx = 0;
  int sy = 0;
  if ((event.phase == PenPhase::HoverExit || event.phase == PenPhase::Cancel) &&
      has_last_cursor_) {
    sx = last_cursor_x_;
    sy = last_cursor_y_;
  } else {
    map_point(event.x, event.y, sx, sy);
    last_cursor_x_ = sx;
    last_cursor_y_ = sy;
    has_last_cursor_ = true;
  }

  PenContactSample sample{};
  sample.phase = event.phase;
  sample.screen_x = sx;
  sample.screen_y = sy;
  sample.pressure = static_cast<std::uint32_t>(
      std::lround(std::clamp(event.pressure, 0.0F, 1.0F) * 1024.0F));
  sample.tilt_x = static_cast<std::int32_t>(
      std::lround(std::clamp(event.tilt_x, -90.0F, 90.0F)));
  sample.tilt_y = static_cast<std::int32_t>(
      std::lround(std::clamp(event.tilt_y, -90.0F, 90.0F)));
  const float twist_mod = std::fmod(event.twist, 360.0F);
  sample.rotation = static_cast<std::uint32_t>(
      std::lround(twist_mod < 0.0F ? twist_mod + 360.0F : twist_mod)) % 360U;
  sample.in_range =
      (event.phase != PenPhase::HoverExit && event.phase != PenPhase::Cancel);
  sample.in_contact =
      (event.phase == PenPhase::Down || event.phase == PenPhase::Move);
  sample.barrel =
      (event.flags & deskmate::protocol::kPenFlagBarrelPrimary) != 0 ||
      (event.flags & deskmate::protocol::kPenFlagBarrelSecondary) != 0;
  sample.eraser = (event.flags & deskmate::protocol::kPenFlagEraser) != 0;
  sample.inverted = sample.eraser;

  bool ok = false;
  const bool use_pen_api = sink_->pen_injection_available();
  if (use_pen_api) {
    if ((event.phase == PenPhase::HoverExit ||
         event.phase == PenPhase::HoverEnter ||
         event.phase == PenPhase::HoverMove) &&
        pen_contact_down_) {
      PenContactSample up_sample = sample;
      up_sample.phase = PenPhase::Up;
      up_sample.pressure = 0U;
      up_sample.in_range = true;
      up_sample.in_contact = false;
      if (!sink_->send_pen_input(up_sample)) {
        if (event.phase == PenPhase::HoverExit) {
          sink_->reset_pen_input();
          pen_contact_down_ = false;
          pen_in_proximity_ = false;
          pen_active_ = false;
          has_pen_last_inactive_ = true;
          pen_last_inactive_time_ = now;
        }
        ++dropped_;
        return false;
      }
      pen_contact_down_ = false;
      pen_active_ = true;
      pen_in_proximity_ = true;
    }
    ok = sink_->send_pen_input(sample);
  } else {
    // Fallback for Windows builds older than 1809 without synthetic pen API.
    switch (event.phase) {
      case PenPhase::Down:
        ok = sink_->post_mouse(MouseActionKind::LeftDown, sx, sy);
        break;
      case PenPhase::Move:
        if (pen_contact_down_) {
          ok = sink_->post_mouse(MouseActionKind::LeftDrag, sx, sy);
        } else if ((event.flags & deskmate::protocol::kPenFlagTipDown) != 0) {
          ok = sink_->post_mouse(MouseActionKind::LeftDown, sx, sy);
        } else {
          ok = sink_->post_mouse(MouseActionKind::Move, sx, sy);
        }
        break;
      case PenPhase::Up:
      case PenPhase::Cancel:
      case PenPhase::HoverExit:
        ok = pen_contact_down_
                 ? sink_->post_mouse(MouseActionKind::LeftUp, sx, sy)
                 : true;
        break;
      case PenPhase::HoverEnter:
      case PenPhase::HoverMove:
        if (pen_contact_down_) {
          if (!sink_->post_mouse(MouseActionKind::LeftUp, sx, sy)) {
            ++dropped_;
            return false;
          }
          pen_contact_down_ = false;
        }
        ok = sink_->post_mouse(MouseActionKind::Move, sx, sy);
        break;
    }
  }
  const bool is_exit_or_cancel =
      (event.phase == PenPhase::HoverExit || event.phase == PenPhase::Cancel);
  if (is_hover_or_active) {
    pen_active_ = true;
    pen_in_proximity_ = true;
  } else {
    pen_active_ = false;
    has_pen_last_inactive_ = true;
    pen_last_inactive_time_ = now;
    if (is_exit_or_cancel) {
      pen_in_proximity_ = false;
    }
  }
  if (ok) {
    if (use_pen_api) {
      pen_contact_down_ = sample.in_contact;
    } else if (event.phase == PenPhase::Down) {
      pen_contact_down_ = true;
    } else if (event.phase == PenPhase::Move) {
      pen_contact_down_ =
          pen_contact_down_ ||
          ((event.flags & deskmate::protocol::kPenFlagTipDown) != 0);
    } else {
      pen_contact_down_ = false;
    }
    ++injected_;
  } else {
    if (is_exit_or_cancel) {
      if (use_pen_api) {
        sink_->reset_pen_input();
      } else if (pen_contact_down_) {
        (void)sink_->post_mouse(MouseActionKind::LeftUp, sx, sy);
      }
      pen_contact_down_ = false;
      pen_in_proximity_ = false;
      pen_active_ = false;
    }
    ++dropped_;
  }
  return ok;
}

bool InputInjector::inject(const deskmate::protocol::InputEvent& event,
                           double now_seconds) {
  using deskmate::protocol::InputKind;
  if (!std::isfinite(event.x) || !std::isfinite(event.y) ||
      !std::isfinite(event.dx) || !std::isfinite(event.dy)) {
    ++dropped_;
    return false;
  }
  if (sink_ == nullptr) {
    ++dropped_;
    return false;
  }
  const double now = now_seconds >= 0.0 ? now_seconds : monotonic_seconds();

  if (event.kind == InputKind::Mouse) {
    const bool ok = handle_external_mouse(event);
    ok ? ++injected_ : ++dropped_;
    return ok;
  }

  if (event.kind == InputKind::Key ||
      (event.flags & deskmate::protocol::kInputFlagTrackpadSurface) != 0) {
    if (event.kind != InputKind::Key) {
      if (pen_contact_down_ && (event.kind == InputKind::TouchDown ||
                                event.kind == InputKind::TouchMove)) {
        release_pen_contact_if_down();
      }
      if (trackpad_ != nullptr) {
        trackpad_->set_surface_width_mm(120.0);
      }
    }
    const bool ok =
        trackpad_ != nullptr && trackpad_->process_event(event, now);
    ok ? ++injected_ : ++dropped_;
    return ok;
  }

  if (target_.width <= 0 || target_.height <= 0) {
    ++dropped_;
    return false;
  }

  const bool has_canvas_touch =
      (event.flags & deskmate::protocol::kInputFlagCanvasTouch) != 0;
  const int reported_contact_count = static_cast<int>(
      (event.flags & deskmate::protocol::kInputFlagContactCountMask) >>
      deskmate::protocol::kInputFlagContactCountShift);
  const bool is_touch_pointer =
      (event.kind == InputKind::TouchDown ||
       event.kind == InputKind::TouchMove ||
       event.kind == InputKind::TouchUp ||
       event.kind == InputKind::TouchCancel);
  const bool is_single_finger_touch =
      is_touch_pointer && !has_canvas_touch && reported_contact_count <= 1;
  const bool is_active_multitouch_gesture =
      contacts_.size() >= 2 || two_finger_active_ || two_finger_did_scroll_ ||
      multi_swipe_active_ || max_fingers_in_gesture_ >= 2 ||
      canvas_touch_active_;
  if (is_single_finger_touch && !is_active_multitouch_gesture &&
      is_pen_palm_protected(now)) {
    release_residual_single_finger_press();
    ++dropped_;
    return false;
  }

  if (has_canvas_touch && !canvas_touch_active_) {
    release_residual_single_finger_press();
    canvas_touch_active_ = true;
    canvas_touch_fallback_active_ = false;
    canvas_prev_dist_px_ = 0.0;
    canvas_zoom_rem_ = 0.0;
  }

  if (!has_canvas_touch && !canvas_touch_active_ &&
      mode_ == TouchInputMode::VirtualTrackpad) {
    if (event.kind == InputKind::TouchDown && trackpad_ != nullptr &&
        !trackpad_->has_active_touch_or_momentum()) {
      int cx = 0;
      int cy = 0;
      if (sink_->current_cursor_location(cx, cy)) {
        const bool outside =
            cx < target_.left || cx >= target_.left + target_.width ||
            cy < target_.top || cy >= target_.top + target_.height;
        if (outside) {
          const int mid_x = target_.left + target_.width / 2;
          const int mid_y = target_.top + target_.height / 2;
          sink_->warp_cursor(mid_x, mid_y);
        }
      }
    }
    deskmate::protocol::InputEvent adapted = event;
    adapted.flags = static_cast<std::uint16_t>(
        adapted.flags | deskmate::protocol::kInputFlagTrackpadSurface);
    adapted.dx = static_cast<float>(target_.width) /
                 static_cast<float>(std::max(1, target_.height));
    const std::uint32_t pointer_wire = (event.keycode >> 16) & 0xFFFFU;
    const std::uint32_t scroll_wire = event.keycode & 0xFFFFU;
    adapted.dy = (pointer_wire >= 400U && pointer_wire <= 4000U)
                     ? (static_cast<float>(pointer_wire) / 1000.0F)
                     : 0.0F;
    adapted.keycode =
        (scroll_wire >= 250U && scroll_wire <= 4000U) ? scroll_wire : 0U;
    if (trackpad_ != nullptr) {
      // Full-screen tablet display is ~1.9x wider than the half-width keyboard trackpad box.
      trackpad_->set_surface_width_mm(230.0);
    }
    const bool ok =
        trackpad_ != nullptr && trackpad_->process_event(adapted, now);
    ok ? ++injected_ : ++dropped_;
    return ok;
  }

  const bool is_multitouch =
      (event.flags & deskmate::protocol::kInputFlagMultiTouchFrame) != 0;
  if (!is_multitouch) {
    return process_legacy(event, now);
  }

  const float nx = clamp01(event.x);
  const float ny = clamp01(event.y);
  const int id = static_cast<int>(event.pointer_id);
  const bool commit =
      (event.flags & deskmate::protocol::kInputFlagFrameCommit) != 0;

  switch (event.kind) {
    case InputKind::TouchDown: {
      contacts_[id] =
          ActiveContact{id, nx, ny, nx, ny, now, now, nx, ny};
      frame_touched_ids_.push_back(id);
      if (primary_id_ < 0) {
        primary_id_ = id;
      }
      break;
    }
    case InputKind::TouchMove: {
      auto it = contacts_.find(id);
      if (it != contacts_.end()) {
        it->second.last_norm_x = it->second.norm_x;
        it->second.last_norm_y = it->second.norm_y;
        it->second.norm_x = nx;
        it->second.norm_y = ny;
        it->second.last_update_time = now;
      } else {
        contacts_[id] =
            ActiveContact{id, nx, ny, nx, ny, now, now, nx, ny};
        if (primary_id_ < 0) {
          primary_id_ = id;
        }
      }
      frame_touched_ids_.push_back(id);
      break;
    }
    case InputKind::TouchUp:
      contacts_.erase(id);
      frame_saw_up_or_cancel_ = true;
      break;
    case InputKind::TouchCancel:
      if (has_canvas_touch || canvas_touch_active_) {
        frame_saw_up_or_cancel_ = true;
        if (commit) {
          contacts_.clear();
        } else {
          contacts_.erase(id);
        }
      } else {
        reset_touch_state_only(false);
        ++injected_;
        return true;
      }
      break;
    case InputKind::Scroll:
    case InputKind::Key:
    case InputKind::Pen:
    case InputKind::Mouse:
      ++dropped_;
      return false;
  }

  if (!commit) {
    ++injected_;
    return true;
  }

  if (reported_contact_count == 0) {
    if (frame_saw_up_or_cancel_ && !contacts_.empty()) {
      contacts_.clear();
    }
  } else if (reported_contact_count > 0 &&
             static_cast<int>(contacts_.size()) > reported_contact_count) {
    auto was_touched_this_frame = [&](int cid) {
      return std::find(frame_touched_ids_.begin(), frame_touched_ids_.end(),
                       cid) != frame_touched_ids_.end();
    };
    while (static_cast<int>(contacts_.size()) > reported_contact_count) {
      auto victim = contacts_.end();
      bool victim_touched = true;
      for (auto it = contacts_.begin(); it != contacts_.end(); ++it) {
        const bool touched = was_touched_this_frame(it->first);
        if (victim == contacts_.end() || (!touched && victim_touched) ||
            (touched == victim_touched &&
             it->second.last_update_time < victim->second.last_update_time)) {
          victim = it;
          victim_touched = touched;
        }
      }
      if (victim == contacts_.end()) {
        break;
      }
      const int erased_id = victim->first;
      contacts_.erase(victim);
      if (primary_id_ == erased_id) {
        primary_id_ = contacts_.empty() ? -1 : contacts_.begin()->first;
      }
    }
  }
  frame_touched_ids_.clear();
  frame_saw_up_or_cancel_ = false;

  max_fingers_in_gesture_ =
      std::max(max_fingers_in_gesture_, static_cast<int>(contacts_.size()));

  const bool ok = evaluate_frame(now);
  ok ? ++injected_ : ++dropped_;
  return ok;
}

void InputInjector::tick(double now_seconds) {
  if (sink_ == nullptr) {
    return;
  }
  const double now = now_seconds >= 0.0 ? now_seconds : monotonic_seconds();
  if (trackpad_ != nullptr) {
    trackpad_->tick(now);
  }
  if (pending_game_release_ && now >= pending_game_release_time_) {
    flush_pending_game_release();
  }
  if (pending_game_right_release_ && now >= pending_game_right_release_time_) {
    flush_pending_game_right_release();
  }
  if (target_.width <= 0 || target_.height <= 0) {
    return;
  }
  if (gesture_cooldown_until_zero_ || canvas_touch_active_ ||
      contacts_.size() != 1 || is_pen_palm_protected(now)) {
    return;
  }

  switch (mode_) {
    case TouchInputMode::CompatibleGestures:
      if (has_pending_single_ && (now - pending_single_.start_time) >= 0.045) {
        commit_single_press_if_needed(now);
      }
      break;
    case TouchInputMode::NativeTouch:
      if (!sink_->native_touch_available() && has_pending_single_ &&
          (now - pending_single_.start_time) >= 0.045) {
        commit_single_press_if_needed(now);
      }
      break;
    case TouchInputMode::VirtualTrackpad:
      // Handled by trackpad_->tick(now) above.
      break;
    case TouchInputMode::SingleTouchOnly:
      break;
    case TouchInputMode::GameTouch:
      if (has_pending_single_ && (now - pending_single_.start_time) >= 0.024) {
        commit_game_single_press(now);
      }
      break;
  }
}

bool InputInjector::evaluate_frame(double now) {
  if (canvas_touch_active_) {
    if (!canvas_touch_fallback_active_ && sink_->native_touch_available()) {
      if (dispatch_native_touch()) {
        if (contacts_.empty()) {
          canvas_touch_active_ = false;
          canvas_touch_fallback_active_ = false;
        }
        return true;
      }
      // Native PT_TOUCH failed (e.g. UIPI on an elevated window): reset any
      // active kernel contacts and smoothly degrade for this gesture.
      sink_->reset_native_touch();
      native_touch_active_ = false;
      canvas_touch_fallback_active_ = true;
    } else {
      canvas_touch_fallback_active_ = true;
    }
    return evaluate_canvas_touch_fallback(now);
  }

  switch (mode_) {
    case TouchInputMode::NativeTouch:
      if (sink_->native_touch_available()) {
        const int count = static_cast<int>(contacts_.size());
        if (count == 0) {
          if (multi_swipe_active_ || gesture_cooldown_until_zero_) {
            end_multi_finger_drag_if_active();
            reset_gesture_tracking_only();
            if (native_touch_active_) {
              sink_->reset_native_touch();
              native_touch_active_ = false;
            }
            return true;
          }
          if (native_touch_active_) {
            if (dispatch_native_touch()) {
              return true;
            }
            sink_->reset_native_touch();
            native_touch_active_ = false;
          }
          return evaluate_compatible_gestures(now);
        }
        if (gesture_cooldown_until_zero_) {
          return true;
        }
        if (count >= 3 &&
            multi_finger_router_.should_intercept_native_touch(count)) {
          if (native_touch_active_) {
            sink_->reset_native_touch();
            native_touch_active_ = false;
          }
          return handle_multi_finger_swipe(count, now);
        }
        if (multi_swipe_active_) {
          (void)multi_finger_router_.end_or_drop(count);
          end_multi_finger_drag_if_active();
          multi_swipe_active_ = false;
          gesture_cooldown_until_zero_ = true;
          return true;
        }
        if (dispatch_native_touch()) {
          return true;
        }
        sink_->reset_native_touch();
        native_touch_active_ = false;
      }
      return evaluate_compatible_gestures(now);
    case TouchInputMode::VirtualTrackpad:
      return evaluate_relative_trackpad(now);
    case TouchInputMode::CompatibleGestures:
      return evaluate_compatible_gestures(now);
    case TouchInputMode::SingleTouchOnly:
      return evaluate_single_touch_only(now);
    case TouchInputMode::GameTouch:
      return evaluate_game_touch(now);
  }
  return false;
}

bool InputInjector::evaluate_canvas_touch_fallback(double now) {
  const int count = static_cast<int>(contacts_.size());
  if (count == 0) {
    release_canvas_pinch_ctrl();
    reset_gesture_tracking_only();
    canvas_touch_active_ = false;
    canvas_touch_fallback_active_ = false;
    canvas_prev_dist_px_ = 0.0;
    canvas_zoom_rem_ = 0.0;
    return true;
  }

  if (count != 2) {
    release_canvas_pinch_ctrl();
    two_finger_active_ = false;
    two_finger_locked_pinch_ = false;
    two_finger_did_scroll_ = false;
    gesture_cooldown_until_zero_ = true;
    return true;
  }

  if (gesture_cooldown_until_zero_) {
    return true;
  }

  auto it = contacts_.begin();
  const auto& c0 = it->second;
  ++it;
  const auto& c1 = it->second;

  const float mx = (c0.norm_x + c1.norm_x) * 0.5F;
  const float my = (c0.norm_y + c1.norm_y) * 0.5F;
  const double dist_px =
      std::hypot(static_cast<double>(c0.norm_x - c1.norm_x) * target_.width,
                 static_cast<double>(c0.norm_y - c1.norm_y) * target_.height);

  int sx = 0;
  int sy = 0;
  map_point(mx, my, sx, sy);

  if (!two_finger_active_) {
    two_finger_active_ = true;
    two_finger_start_time_ = now;
    two_finger_start_mid_x_ = mx;
    two_finger_start_mid_y_ = my;
    two_finger_prev_mid_x_ = mx;
    two_finger_prev_mid_y_ = my;
    two_finger_start_dist_px_ = dist_px;
    canvas_prev_dist_px_ = dist_px;
    canvas_zoom_rem_ = 0.0;
    two_finger_locked_pinch_ = false;
    two_finger_did_scroll_ = false;
    scroll_rem_x_ = 0.0;
    scroll_rem_y_ = 0.0;
    sink_->warp_cursor(sx, sy);
    sink_->post_mouse(MouseActionKind::Move, sx, sy);
    last_cursor_x_ = sx;
    last_cursor_y_ = sy;
    has_last_cursor_ = true;
    return true;
  }

  if (!has_last_cursor_ || last_cursor_x_ != sx || last_cursor_y_ != sy) {
    sink_->warp_cursor(sx, sy);
    sink_->post_mouse(MouseActionKind::Move, sx, sy);
    last_cursor_x_ = sx;
    last_cursor_y_ = sy;
    has_last_cursor_ = true;
  }

  const double center_px = std::hypot(
      static_cast<double>(mx - two_finger_start_mid_x_) * target_.width,
      static_cast<double>(my - two_finger_start_mid_y_) * target_.height);
  const double dist_change_px = std::abs(dist_px - two_finger_start_dist_px_);
  const double step_dist_px = dist_px - canvas_prev_dist_px_;

  if (!two_finger_did_scroll_ &&
      (two_finger_locked_pinch_ ||
       (dist_change_px > 14.0 && dist_change_px > center_px * 1.15))) {
    two_finger_locked_pinch_ = true;
    if (!canvas_pinch_ctrl_held_) {
      if (trackpad_ == nullptr || !trackpad_->is_ctrl_held()) {
        (void)sink_->post_scancode_key(0x1D, false, true);
      }
      canvas_pinch_ctrl_held_ = true;
    }
    canvas_zoom_rem_ += step_dist_px;
    canvas_prev_dist_px_ = dist_px;
    const int wheel = static_cast<int>(std::trunc(canvas_zoom_rem_));
    if (wheel != 0) {
      canvas_zoom_rem_ -= static_cast<double>(wheel);
      (void)sink_->post_wheel_delta(0, wheel);
    }
    return true;
  }

  if (!two_finger_locked_pinch_ &&
      (two_finger_did_scroll_ || center_px > 6.0)) {
    const float dx_norm = mx - two_finger_prev_mid_x_;
    const float dy_norm = my - two_finger_prev_mid_y_;
    two_finger_prev_mid_x_ = mx;
    two_finger_prev_mid_y_ = my;
    canvas_prev_dist_px_ = dist_px;

    scroll_rem_y_ += static_cast<double>(dy_norm) * target_.height * 0.75;
    scroll_rem_x_ += static_cast<double>(dx_norm) * target_.width * 0.75;
    const int vert = static_cast<int>(std::trunc(scroll_rem_y_));
    const int horiz = static_cast<int>(std::trunc(scroll_rem_x_));
    scroll_rem_y_ -= vert;
    scroll_rem_x_ -= horiz;
    if (vert != 0 || horiz != 0) {
      (void)sink_->post_scroll(sx, sy, -horiz, vert);
      two_finger_did_scroll_ = true;
    }
  }
  return true;
}

bool InputInjector::dispatch_native_touch() {
  std::vector<TouchContactSample> samples;
  samples.reserve(std::min<std::size_t>(10, contacts_.size()));
  for (const auto& [id, c] : contacts_) {
    if (samples.size() >= 10) {
      break;
    }
    int sx = 0;
    int sy = 0;
    map_point(c.norm_x, c.norm_y, sx, sy);
    samples.push_back(TouchContactSample{id, sx, sy});
  }
  native_touch_active_ = !samples.empty();
  if (contacts_.empty()) {
    gesture_cooldown_until_zero_ = false;
    max_fingers_in_gesture_ = 0;
    primary_id_ = -1;
  }
  return sink_->send_native_touch(samples);
}

bool InputInjector::evaluate_relative_trackpad(double now) {
  const int count = static_cast<int>(contacts_.size());
  if (count == 0) {
    if (multi_swipe_active_ || multi_finger_router_.active() ||
        multi_finger_router_.in_cooldown()) {
      const MultiFingerFrameResult res = multi_finger_router_.update(
          0, 0.0F, 0.0F, static_cast<double>(target_.width),
          static_cast<double>(target_.height), now, drawing_tablet_mode_);
      if (res.action == MultiFingerActionKind::ThreeFingerDragEnd) {
        end_multi_finger_drag_if_active();
      } else if (res.action == MultiFingerActionKind::ThreeFingerTap) {
        int cx = 0;
        int cy = 0;
        current_trackpad_cursor(cx, cy);
        perform_middle_click(cx, cy);
      }
      multi_swipe_active_ = false;
    }
    end_multi_finger_drag_if_active();
    if (trackpad_latch_dragging_ || single_dragging_) {
      int cx = 0;
      int cy = 0;
      current_trackpad_cursor(cx, cy);
      sink_->post_mouse(MouseActionKind::LeftUp, cx, cy);
      trackpad_latch_dragging_ = false;
      single_dragging_ = false;
      primary_down_ = false;
    } else if (has_pending_single_ && !pending_single_.moved_exceeds_tap &&
               !gesture_cooldown_until_zero_ && max_fingers_in_gesture_ <= 1 &&
               (now - pending_single_.start_time) < 0.26) {
      int cx = 0;
      int cy = 0;
      current_trackpad_cursor(cx, cy);
      perform_left_click(cx, cy, now);
    } else if (two_finger_active_ && max_fingers_in_gesture_ == 2 &&
               !gesture_cooldown_until_zero_ && !two_finger_did_scroll_ &&
               !two_finger_locked_pinch_ &&
               (now - two_finger_start_time_) < 0.30) {
      int cx = 0;
      int cy = 0;
      current_trackpad_cursor(cx, cy);
      perform_right_click(cx, cy);
    }
    reset_gesture_tracking_only();
    return true;
  }

  if (gesture_cooldown_until_zero_) {
    return true;
  }

  if (count >= 3) {
    release_latched_left_drag();
    has_pending_single_ = false;
    two_finger_active_ = false;
    two_finger_locked_pinch_ = false;
    return handle_multi_finger_swipe(count, now);
  }

  if (count == 2) {
    if (max_fingers_in_gesture_ > 2) {
      if (multi_swipe_active_) {
        (void)multi_finger_router_.end_or_drop(count);
        end_multi_finger_drag_if_active();
        multi_swipe_active_ = false;
      }
      gesture_cooldown_until_zero_ = true;
      return true;
    }
    has_pending_single_ = false;
    release_latched_left_drag();
    return handle_two_finger_frame(true, now);
  }

  // count == 1
  if (max_fingers_in_gesture_ > 1) {
    if (multi_swipe_active_) {
      (void)multi_finger_router_.end_or_drop(count);
      end_multi_finger_drag_if_active();
      multi_swipe_active_ = false;
    }
    two_finger_active_ = false;
    two_finger_locked_pinch_ = false;
    gesture_cooldown_until_zero_ = true;
    return true;
  }

  const auto& c = contacts_.begin()->second;
  const DesktopRect desktop = sink_->desktop_union_bounds(target_);

  if (has_pending_single_ && pending_single_.id == c.id) {
    int prev_x = 0;
    int prev_y = 0;
    current_trackpad_cursor(prev_x, prev_y);
    const float prev_nx =
        has_trackpad_last_norm_ ? trackpad_last_norm_x_ : c.last_norm_x;
    const float prev_ny =
        has_trackpad_last_norm_ ? trackpad_last_norm_y_ : c.last_norm_y;
    trackpad_last_norm_x_ = c.norm_x;
    trackpad_last_norm_y_ = c.norm_y;
    has_trackpad_last_norm_ = true;

    constexpr double kGain = 1.25;
    int next_x = prev_x + static_cast<int>(std::lround(
                              static_cast<double>(c.norm_x - prev_nx) *
                              target_.width * kGain));
    int next_y = prev_y + static_cast<int>(std::lround(
                              static_cast<double>(c.norm_y - prev_ny) *
                              target_.height * kGain));
    clamp_to_rect(next_x, next_y, desktop);
    trackpad_cursor_x_ = next_x;
    trackpad_cursor_y_ = next_y;
    has_trackpad_cursor_ = true;
    last_cursor_x_ = next_x;
    last_cursor_y_ = next_y;
    has_last_cursor_ = true;

    const double total_move = std::hypot(
        static_cast<double>(c.norm_x - pending_single_.start_norm_x) *
            target_.width,
        static_cast<double>(c.norm_y - pending_single_.start_norm_y) *
            target_.height);
    if (total_move >= 10.0) {
      pending_single_.moved_exceeds_tap = true;
    }

    if (!trackpad_latch_dragging_ && !pending_single_.moved_exceeds_tap &&
        (now - pending_single_.start_time) >= 0.36) {
      trackpad_latch_dragging_ = true;
      sink_->post_mouse(MouseActionKind::LeftDown, next_x, next_y);
      single_dragging_ = true;
      primary_down_ = true;
    } else if (trackpad_latch_dragging_ || single_dragging_) {
      if (next_x != prev_x || next_y != prev_y) {
        sink_->post_mouse(MouseActionKind::LeftDrag, next_x, next_y);
      }
    } else if (next_x != prev_x || next_y != prev_y) {
      sink_->post_mouse(MouseActionKind::Move, next_x, next_y);
    }
  } else {
    int cx = 0;
    int cy = 0;
    current_trackpad_cursor(cx, cy);
    trackpad_cursor_x_ = cx;
    trackpad_cursor_y_ = cy;
    has_trackpad_cursor_ = true;
    last_cursor_x_ = cx;
    last_cursor_y_ = cy;
    has_last_cursor_ = true;
    trackpad_last_norm_x_ = c.norm_x;
    trackpad_last_norm_y_ = c.norm_y;
    has_trackpad_last_norm_ = true;
    int sx = 0;
    int sy = 0;
    map_point(c.norm_x, c.norm_y, sx, sy);
    pending_single_ = PendingSinglePress{
        c.id, sx, sy, c.norm_x, c.norm_y, now, false};
    has_pending_single_ = true;
  }
  return true;
}

bool InputInjector::evaluate_compatible_gestures(double now) {
  const int count = static_cast<int>(contacts_.size());
  if (count == 0) {
    end_multi_finger_drag_if_active();
    if (single_dragging_) {
      const int x =
          has_last_cursor_ ? last_cursor_x_ : target_.left + target_.width / 2;
      const int y =
          has_last_cursor_ ? last_cursor_y_ : target_.top + target_.height / 2;
      sink_->post_mouse(MouseActionKind::LeftUp, x, y);
      single_dragging_ = false;
      primary_down_ = false;
    } else if (has_pending_single_ && !gesture_cooldown_until_zero_ &&
               max_fingers_in_gesture_ <= 1) {
      perform_left_click(pending_single_.start_x, pending_single_.start_y, now);
    } else if (two_finger_active_ && max_fingers_in_gesture_ == 2 &&
               !gesture_cooldown_until_zero_ && !two_finger_did_scroll_ &&
               !two_finger_locked_pinch_ &&
               (now - two_finger_start_time_) < 0.30) {
      int rx = 0;
      int ry = 0;
      map_point(two_finger_start_mid_x_, two_finger_start_mid_y_, rx, ry);
      perform_right_click(rx, ry);
    }
    reset_gesture_tracking_only();
    return true;
  }

  if (gesture_cooldown_until_zero_) {
    return true;
  }

  if (count >= 3) {
    release_single_drag_if_active();
    has_pending_single_ = false;
    two_finger_active_ = false;
    two_finger_locked_pinch_ = false;
    return handle_multi_finger_swipe(count, now);
  }

  if (count == 2) {
    if (max_fingers_in_gesture_ > 2) {
      if (multi_swipe_active_) {
        (void)multi_finger_router_.end_or_drop(count);
        end_multi_finger_drag_if_active();
        multi_swipe_active_ = false;
      }
      gesture_cooldown_until_zero_ = true;
      return true;
    }
    release_single_drag_if_active();
    has_pending_single_ = false;
    return handle_two_finger_frame(false, now);
  }

  // count == 1
  if (max_fingers_in_gesture_ > 1) {
    if (multi_swipe_active_) {
      (void)multi_finger_router_.end_or_drop(count);
      end_multi_finger_drag_if_active();
      multi_swipe_active_ = false;
    }
    two_finger_active_ = false;
    two_finger_locked_pinch_ = false;
    gesture_cooldown_until_zero_ = true;
    return true;
  }

  const auto& c = contacts_.begin()->second;
  int px = 0;
  int py = 0;
  map_point(c.norm_x, c.norm_y, px, py);

  if (single_dragging_) {
    last_cursor_x_ = px;
    last_cursor_y_ = py;
    has_last_cursor_ = true;
    sink_->post_mouse(MouseActionKind::LeftDrag, px, py);
  } else if (has_pending_single_ && pending_single_.id == c.id) {
    const double travel = std::hypot(px - pending_single_.start_x,
                                     py - pending_single_.start_y);
    if (travel >= 8.0 || (now - pending_single_.start_time) >= 0.045) {
      commit_single_press_if_needed(pending_single_.start_time);
      if (single_dragging_ &&
          (px != pending_single_.start_x || py != pending_single_.start_y)) {
        last_cursor_x_ = px;
        last_cursor_y_ = py;
        has_last_cursor_ = true;
        sink_->post_mouse(MouseActionKind::LeftDrag, px, py);
      }
    }
  } else {
    pending_single_ = PendingSinglePress{
        c.id, px, py, c.norm_x, c.norm_y, now, false};
    has_pending_single_ = true;
  }
  return true;
}

void InputInjector::commit_single_press_if_needed(double now) {
  (void)now;
  if (!has_pending_single_ || single_dragging_) {
    return;
  }
  last_cursor_x_ = pending_single_.start_x;
  last_cursor_y_ = pending_single_.start_y;
  has_last_cursor_ = true;
  sink_->warp_cursor(pending_single_.start_x, pending_single_.start_y);
  sink_->post_mouse(MouseActionKind::Move, pending_single_.start_x,
                    pending_single_.start_y);
  sink_->post_mouse(MouseActionKind::LeftDown, pending_single_.start_x,
                    pending_single_.start_y);
  single_dragging_ = true;
  primary_down_ = true;
  has_pending_single_ = false;
}

bool InputInjector::handle_two_finger_frame(bool use_trackpad_cursor,
                                            double now) {
  if (contacts_.size() < 2) {
    return false;
  }
  auto it = contacts_.begin();
  const auto& c0 = it->second;
  ++it;
  const auto& c1 = it->second;

  const float mx = (c0.norm_x + c1.norm_x) * 0.5F;
  const float my = (c0.norm_y + c1.norm_y) * 0.5F;
  const float norm_dist = std::hypot(c0.norm_x - c1.norm_x, c0.norm_y - c1.norm_y);
  const double dist_px =
      std::hypot(static_cast<double>(c0.norm_x - c1.norm_x) * target_.width,
                 static_cast<double>(c0.norm_y - c1.norm_y) * target_.height);

  if (!two_finger_active_) {
    two_finger_active_ = true;
    two_finger_start_time_ = now;
    two_finger_start_mid_x_ = mx;
    two_finger_start_mid_y_ = my;
    two_finger_prev_mid_x_ = mx;
    two_finger_prev_mid_y_ = my;
    two_finger_start_dist_px_ = dist_px;
    two_finger_pinch_ref_dist_norm_ = norm_dist;
    two_finger_locked_pinch_ = false;
    two_finger_did_scroll_ = false;
    scroll_rem_x_ = 0.0;
    scroll_rem_y_ = 0.0;
    return true;
  }

  const double center_px = std::hypot(
      static_cast<double>(mx - two_finger_start_mid_x_) * target_.width,
      static_cast<double>(my - two_finger_start_mid_y_) * target_.height);
  const double dist_change_px = std::abs(dist_px - two_finger_start_dist_px_);

  if (!two_finger_did_scroll_ &&
      (two_finger_locked_pinch_ ||
       (dist_change_px > 22.0 && dist_change_px > center_px * 1.25))) {
    two_finger_locked_pinch_ = true;
    if (two_finger_pinch_ref_dist_norm_ > 0.001F) {
      const float ratio = norm_dist / two_finger_pinch_ref_dist_norm_;
      const float delta = norm_dist - two_finger_pinch_ref_dist_norm_;
      if (ratio >= 1.11F || delta >= 0.042F) {
        sink_->post_shortcut(ShortcutKey::ZoomIn);
        two_finger_pinch_ref_dist_norm_ = norm_dist;
      } else if (ratio <= 0.90F || delta <= -0.042F) {
        sink_->post_shortcut(ShortcutKey::ZoomOut);
        two_finger_pinch_ref_dist_norm_ = norm_dist;
      }
    } else {
      two_finger_pinch_ref_dist_norm_ = norm_dist;
    }
    return true;
  }

  if (!two_finger_locked_pinch_ &&
      (two_finger_did_scroll_ || center_px > 10.0)) {
    const float dx_norm = mx - two_finger_prev_mid_x_;
    const float dy_norm = my - two_finger_prev_mid_y_;
    two_finger_prev_mid_x_ = mx;
    two_finger_prev_mid_y_ = my;

    int sx = 0;
    int sy = 0;
    if (use_trackpad_cursor) {
      current_trackpad_cursor(sx, sy);
    } else {
      map_point(mx, my, sx, sy);
      if (!has_last_cursor_ || last_cursor_x_ < target_.left ||
          last_cursor_x_ >= target_.left + target_.width ||
          last_cursor_y_ < target_.top ||
          last_cursor_y_ >= target_.top + target_.height) {
        sink_->warp_cursor(sx, sy);
        sink_->post_mouse(MouseActionKind::Move, sx, sy);
        last_cursor_x_ = sx;
        last_cursor_y_ = sy;
        has_last_cursor_ = true;
      }
    }

    // Scale normalized motion to Win32 WHEEL_DELTA (120) notches.
    scroll_rem_y_ += static_cast<double>(dy_norm) * target_.height * 0.75;
    scroll_rem_x_ += static_cast<double>(dx_norm) * target_.width * 0.75;
    const int vert = static_cast<int>(std::trunc(scroll_rem_y_));
    const int horiz = static_cast<int>(std::trunc(scroll_rem_x_));
    scroll_rem_y_ -= vert;
    scroll_rem_x_ -= horiz;
    if (vert != 0 || horiz != 0) {
      sink_->post_scroll(sx, sy, -horiz, vert);
      two_finger_did_scroll_ = true;
    }
  }
  return true;
}

void InputInjector::end_multi_finger_drag_if_active() {
  if (!multi_finger_dragging_) {
    return;
  }
  multi_finger_dragging_ = false;
  if (sink_ != nullptr) {
    const int x =
        has_last_cursor_ ? last_cursor_x_ : target_.left + target_.width / 2;
    const int y =
        has_last_cursor_ ? last_cursor_y_ : target_.top + target_.height / 2;
    sink_->post_mouse(MouseActionKind::LeftUp, x, y);
  }
  primary_down_ = false;
}

bool InputInjector::handle_multi_finger_swipe(int count, double now) {
  if (count < 3 || contacts_.empty()) {
    return false;
  }
  float sum_x = 0.0F;
  float sum_y = 0.0F;
  for (const auto& [id, c] : contacts_) {
    (void)id;
    sum_x += c.norm_x;
    sum_y += c.norm_y;
  }
  const float cx = sum_x / static_cast<float>(contacts_.size());
  const float cy = sum_y / static_cast<float>(contacts_.size());
  multi_swipe_active_ = true;

  const MultiFingerFrameResult res = multi_finger_router_.update(
      count, cx, cy, static_cast<double>(target_.width),
      static_cast<double>(target_.height), now, drawing_tablet_mode_);
  switch (res.action) {
    case MultiFingerActionKind::None:
    case MultiFingerActionKind::CooldownOnly:
      break;
    case MultiFingerActionKind::TriggerShortcut:
      sink_->post_shortcut(res.shortcut);
      break;
    case MultiFingerActionKind::TriggerAltTab:
      break;
    case MultiFingerActionKind::ThreeFingerDragBegin: {
      int px = 0;
      int py = 0;
      map_point(cx, cy, px, py);
      last_cursor_x_ = px;
      last_cursor_y_ = py;
      has_last_cursor_ = true;
      sink_->warp_cursor(px, py);
      sink_->post_mouse(MouseActionKind::LeftDown, px, py);
      multi_finger_dragging_ = true;
      primary_down_ = true;
      break;
    }
    case MultiFingerActionKind::ThreeFingerDragMove:
      if (multi_finger_dragging_) {
        int px = 0;
        int py = 0;
        map_point(cx, cy, px, py);
        last_cursor_x_ = px;
        last_cursor_y_ = py;
        has_last_cursor_ = true;
        sink_->post_mouse(MouseActionKind::LeftDrag, px, py);
      }
      break;
    case MultiFingerActionKind::ThreeFingerDragEnd:
      end_multi_finger_drag_if_active();
      break;
    case MultiFingerActionKind::ThreeFingerTap: {
      int cx = 0;
      int cy = 0;
      current_trackpad_cursor(cx, cy);
      perform_middle_click(cx, cy);
      break;
    }
  }
  if (res.entered_cooldown) {
    gesture_cooldown_until_zero_ = true;
  }
  return true;
}

bool InputInjector::evaluate_single_touch_only(double now) {
  const int count = static_cast<int>(contacts_.size());
  if (count == 0) {
    end_multi_finger_drag_if_active();
    release_single_drag_if_active();
    reset_gesture_tracking_only();
    return true;
  }
  if (gesture_cooldown_until_zero_) {
    return true;
  }
  if (count >= 3) {
    release_single_drag_if_active();
    return handle_multi_finger_swipe(count, now);
  }
  if (multi_swipe_active_) {
    (void)multi_finger_router_.end_or_drop(count);
    end_multi_finger_drag_if_active();
    multi_swipe_active_ = false;
    gesture_cooldown_until_zero_ = true;
    return true;
  }
  if (primary_id_ < 0) {
    primary_id_ = contacts_.begin()->first;
  }
  auto it = contacts_.find(primary_id_);
  if (it == contacts_.end()) {
    release_single_drag_if_active();
    gesture_cooldown_until_zero_ = true;
    return true;
  }

  int px = 0;
  int py = 0;
  map_point(it->second.norm_x, it->second.norm_y, px, py);
  if (!single_dragging_) {
    last_cursor_x_ = px;
    last_cursor_y_ = py;
    has_last_cursor_ = true;
    sink_->warp_cursor(px, py);
    sink_->post_mouse(MouseActionKind::Move, px, py);
    sink_->post_mouse(MouseActionKind::LeftDown, px, py);
    single_dragging_ = true;
    primary_down_ = true;
  } else if (!has_last_cursor_ || last_cursor_x_ != px ||
             last_cursor_y_ != py) {
    last_cursor_x_ = px;
    last_cursor_y_ = py;
    has_last_cursor_ = true;
    sink_->post_mouse(MouseActionKind::LeftDrag, px, py);
  }
  return true;
}

bool InputInjector::evaluate_game_touch(double now) {
  constexpr double kMinHoldSec = 0.028;
  constexpr double kGameTwoFingerGraceSec = 0.024;
  constexpr double kGameRightClickMaxSec = 0.40;
  const double min_dim =
      static_cast<double>(std::min(target_.width, target_.height));
  const double drag_break_px = std::max(10.0, min_dim * 0.008);
  const double scroll_threshold_px = std::max(28.0, min_dim * 0.018);
  const int count = static_cast<int>(contacts_.size());

  if (count == 0) {
    end_multi_finger_drag_if_active();
    if (has_pending_single_) {
      flush_pending_game_release();
      flush_pending_game_right_release();
      const int x = pending_single_.start_x;
      const int y = pending_single_.start_y;
      last_cursor_x_ = x;
      last_cursor_y_ = y;
      has_last_cursor_ = true;
      sink_->warp_cursor(x, y);
      sink_->post_mouse(MouseActionKind::Move, x, y);
      sink_->post_mouse(MouseActionKind::LeftDown, x, y);
      has_pending_single_ = false;
      primary_down_ = true;
      game_press_down_time_ = now;
      game_press_x_ = x;
      game_press_y_ = y;
      pending_game_release_ = true;
      pending_game_release_time_ = now + kMinHoldSec;
      pending_game_release_x_ = x;
      pending_game_release_y_ = y;
    } else if (single_dragging_) {
      const int x = has_last_cursor_ ? last_cursor_x_ : game_press_x_;
      const int y = has_last_cursor_ ? last_cursor_y_ : game_press_y_;
      const double held = now - game_press_down_time_;
      single_dragging_ = false;
      if (held >= kMinHoldSec) {
        sink_->post_mouse(MouseActionKind::LeftUp, x, y);
        primary_down_ = false;
      } else {
        pending_game_release_ = true;
        pending_game_release_time_ = game_press_down_time_ + kMinHoldSec;
        pending_game_release_x_ = x;
        pending_game_release_y_ = y;
      }
    } else if (two_finger_active_ && max_fingers_in_gesture_ == 2 &&
               !gesture_cooldown_until_zero_ && !two_finger_did_scroll_ &&
               (now - two_finger_start_time_) < kGameRightClickMaxSec) {
      int rx = 0;
      int ry = 0;
      map_point(two_finger_start_mid_x_, two_finger_start_mid_y_, rx, ry);
      start_game_right_click(rx, ry, now);
    }
    reset_gesture_tracking_only();
    return true;
  }

  if (count >= 3) {
    flush_pending_game_release();
    flush_pending_game_right_release();
    has_pending_single_ = false;
    if (single_dragging_) {
      const int x = has_last_cursor_ ? last_cursor_x_ : game_press_x_;
      const int y = has_last_cursor_ ? last_cursor_y_ : game_press_y_;
      sink_->post_mouse(MouseActionKind::LeftUp, x, y);
      single_dragging_ = false;
      primary_down_ = false;
    }
    two_finger_active_ = false;
    if (game_touch_multi_finger_gestures_ && !gesture_cooldown_until_zero_) {
      return handle_multi_finger_swipe(count, now);
    }
    gesture_cooldown_until_zero_ = true;
    // By default never emit 3/4-finger OS shortcuts in game mode so players
    // are not switched out to desktop mid-game.
    return true;
  }

  if (count == 2) {
    if (pending_game_release_) {
      flush_pending_game_release();
    }
    if (has_pending_single_) {
      has_pending_single_ = false;
    } else if (single_dragging_) {
      const int x = has_last_cursor_ ? last_cursor_x_ : game_press_x_;
      const int y = has_last_cursor_ ? last_cursor_y_ : game_press_y_;
      start_game_right_click(x, y, now);
      sink_->post_mouse(MouseActionKind::LeftUp, x, y);
      single_dragging_ = false;
      primary_down_ = false;
      two_finger_active_ = false;
      gesture_cooldown_until_zero_ = true;
      return true;
    }
    if (gesture_cooldown_until_zero_) {
      return true;
    }
    if (max_fingers_in_gesture_ > 2) {
      if (multi_swipe_active_) {
        (void)multi_finger_router_.end_or_drop(count);
        end_multi_finger_drag_if_active();
        multi_swipe_active_ = false;
      }
      gesture_cooldown_until_zero_ = true;
      return true;
    }
    auto it = contacts_.begin();
    const auto& c0 = it->second;
    ++it;
    const auto& c1 = it->second;
    const float mx = (c0.norm_x + c1.norm_x) * 0.5F;
    const float my = (c0.norm_y + c1.norm_y) * 0.5F;
    if (!two_finger_active_) {
      two_finger_active_ = true;
      two_finger_start_time_ = now;
      two_finger_start_mid_x_ = mx;
      two_finger_start_mid_y_ = my;
      two_finger_prev_mid_x_ = mx;
      two_finger_prev_mid_y_ = my;
      two_finger_did_scroll_ = false;
      two_finger_locked_pinch_ = false;
      scroll_rem_x_ = 0.0;
      scroll_rem_y_ = 0.0;
      return true;
    }
    const double center_px = std::hypot(
        static_cast<double>(mx - two_finger_start_mid_x_) * target_.width,
        static_cast<double>(my - two_finger_start_mid_y_) * target_.height);
    if (two_finger_did_scroll_ || center_px > scroll_threshold_px) {
      const float dx_norm = mx - two_finger_prev_mid_x_;
      const float dy_norm = my - two_finger_prev_mid_y_;
      two_finger_prev_mid_x_ = mx;
      two_finger_prev_mid_y_ = my;
      int sx = 0;
      int sy = 0;
      map_point(mx, my, sx, sy);
      scroll_rem_y_ += static_cast<double>(dy_norm) * target_.height * 0.75;
      scroll_rem_x_ += static_cast<double>(dx_norm) * target_.width * 0.75;
      const int vert = static_cast<int>(std::trunc(scroll_rem_y_));
      const int horiz = static_cast<int>(std::trunc(scroll_rem_x_));
      scroll_rem_y_ -= vert;
      scroll_rem_x_ -= horiz;
      if (vert != 0 || horiz != 0) {
        if (pending_game_right_release_) {
          flush_pending_game_right_release();
        }
        sink_->post_scroll(sx, sy, -horiz, vert);
        two_finger_did_scroll_ = true;
      }
    }
    return true;
  }

  // count == 1
  if (gesture_cooldown_until_zero_) {
    return true;
  }
  if (max_fingers_in_gesture_ > 1) {
    if (multi_swipe_active_) {
      (void)multi_finger_router_.end_or_drop(count);
      end_multi_finger_drag_if_active();
      multi_swipe_active_ = false;
    }
    if (!two_finger_active_ || two_finger_did_scroll_ ||
        max_fingers_in_gesture_ > 2) {
      two_finger_active_ = false;
      gesture_cooldown_until_zero_ = true;
    }
    return true;
  }

  const auto& c = contacts_.begin()->second;
  int px = 0;
  int py = 0;
  map_point(c.norm_x, c.norm_y, px, py);

  if (!single_dragging_ && !has_pending_single_) {
    flush_pending_game_release();
    flush_pending_game_right_release();
    last_cursor_x_ = px;
    last_cursor_y_ = py;
    has_last_cursor_ = true;
    sink_->warp_cursor(px, py);
    sink_->post_mouse(MouseActionKind::Move, px, py);
    pending_single_ =
        PendingSinglePress{c.id, px, py, c.norm_x, c.norm_y, now, false};
    has_pending_single_ = true;
  } else if (has_pending_single_) {
    const double travel = std::hypot(px - pending_single_.start_x,
                                     py - pending_single_.start_y);
    if (travel >= drag_break_px ||
        (now - pending_single_.start_time) >= kGameTwoFingerGraceSec) {
      commit_game_single_press(now);
      if (single_dragging_ &&
          (px != pending_single_.start_x || py != pending_single_.start_y)) {
        last_cursor_x_ = px;
        last_cursor_y_ = py;
        has_last_cursor_ = true;
        sink_->post_mouse(MouseActionKind::LeftDrag, px, py);
      }
    }
  } else if (!has_last_cursor_ || last_cursor_x_ != px ||
             last_cursor_y_ != py) {
    last_cursor_x_ = px;
    last_cursor_y_ = py;
    has_last_cursor_ = true;
    sink_->post_mouse(MouseActionKind::LeftDrag, px, py);
  }
  return true;
}

bool InputInjector::process_legacy(const deskmate::protocol::InputEvent& event,
                                   double now) {
  (void)now;
  using deskmate::protocol::InputKind;
  if (event.kind == InputKind::Scroll) {
    if (mode_ == TouchInputMode::SingleTouchOnly) {
      ++dropped_;
      return false;
    }
    const int delta_y = static_cast<int>(
        std::lround(-static_cast<double>(event.dy) * target_.height * 0.5));
    const int delta_x = static_cast<int>(
        std::lround(static_cast<double>(event.dx) * target_.width * 0.5));
    int sx = 0;
    int sy = 0;
    map_point(event.x, event.y, sx, sy);
    const bool ok = sink_->post_scroll(sx, sy, delta_x, delta_y);
    ok ? ++injected_ : ++dropped_;
    return ok;
  }
  if (event.kind == InputKind::TouchCancel) {
    reset();
    ++injected_;
    return true;
  }

  int sx = 0;
  int sy = 0;
  map_point(event.x, event.y, sx, sy);
  last_cursor_x_ = sx;
  last_cursor_y_ = sy;
  has_last_cursor_ = true;

  const bool primary =
      (event.flags & deskmate::protocol::kInputFlagPrimaryButton) != 0;
  MouseActionKind action = MouseActionKind::Move;
  if (event.kind == InputKind::TouchDown && primary && !primary_down_) {
    action = MouseActionKind::LeftDown;
    primary_down_ = true;
    primary_pointer_ = event.pointer_id;
  } else if (event.kind == InputKind::TouchUp && primary_down_ &&
             event.pointer_id == primary_pointer_) {
    action = MouseActionKind::LeftUp;
    primary_down_ = false;
    primary_pointer_ = 0xFFU;
  } else if (primary_down_) {
    action = MouseActionKind::LeftDrag;
  }

  const bool ok = sink_->post_mouse(action, sx, sy);
  ok ? ++injected_ : ++dropped_;
  return ok;
}

void InputInjector::perform_left_click(int x, int y, double now) {
  (void)now;
  last_cursor_x_ = x;
  last_cursor_y_ = y;
  has_last_cursor_ = true;
  sink_->warp_cursor(x, y);
  sink_->post_mouse(MouseActionKind::Move, x, y);
  sink_->post_mouse(MouseActionKind::LeftDown, x, y);
  sink_->post_mouse(MouseActionKind::LeftUp, x, y);
}

void InputInjector::perform_right_click(int x, int y) {
  last_cursor_x_ = x;
  last_cursor_y_ = y;
  has_last_cursor_ = true;
  sink_->warp_cursor(x, y);
  sink_->post_mouse(MouseActionKind::Move, x, y);
  sink_->post_mouse(MouseActionKind::RightDown, x, y);
  sink_->post_mouse(MouseActionKind::RightUp, x, y);
}

void InputInjector::perform_middle_click(int x, int y) {
  last_cursor_x_ = x;
  last_cursor_y_ = y;
  has_last_cursor_ = true;
  sink_->warp_cursor(x, y);
  sink_->post_mouse(MouseActionKind::Move, x, y);
  sink_->post_mouse(MouseActionKind::MiddleDown, x, y);
  sink_->post_mouse(MouseActionKind::MiddleUp, x, y);
}

void InputInjector::reset_gesture_tracking_only() {
  has_pending_single_ = false;
  has_trackpad_last_norm_ = false;
  two_finger_active_ = false;
  two_finger_locked_pinch_ = false;
  two_finger_did_scroll_ = false;
  multi_swipe_active_ = false;
  multi_finger_dragging_ = false;
  multi_finger_router_.reset();
  gesture_cooldown_until_zero_ = false;
  max_fingers_in_gesture_ = 0;
  primary_id_ = -1;
  scroll_rem_x_ = 0.0;
  scroll_rem_y_ = 0.0;
}

void InputInjector::current_trackpad_cursor(int& x, int& y) {
  if (has_trackpad_cursor_) {
    x = trackpad_cursor_x_;
    y = trackpad_cursor_y_;
    return;
  }
  if (sink_->current_cursor_location(x, y)) {
    return;
  }
  if (has_last_cursor_) {
    x = last_cursor_x_;
    y = last_cursor_y_;
    return;
  }
  x = target_.left + target_.width / 2;
  y = target_.top + target_.height / 2;
}

void InputInjector::map_point(float nx, float ny, int& x, int& y) const {
  x = target_.left +
      static_cast<int>(std::lround(clamp01(nx) * target_.width));
  y = target_.top +
      static_cast<int>(std::lround(clamp01(ny) * target_.height));
  clamp_to_rect(x, y, {target_.left, target_.top, target_.width, target_.height});
}

void InputInjector::clamp_to_rect(int& x, int& y,
                                  const DesktopRect& rect) const {
  const int max_x = std::max(rect.left, rect.left + rect.width - 1);
  const int max_y = std::max(rect.top, rect.top + rect.height - 1);
  x = std::clamp(x, rect.left, max_x);
  y = std::clamp(y, rect.top, max_y);
}


}  // namespace deskmate::windows
