#include "deskmate/windows/multi_finger_gesture.hpp"

#include <algorithm>
#include <cmath>

namespace deskmate::windows {

const char* multi_finger_gesture_mode_id(MultiFingerGestureMode mode) noexcept {
  switch (mode) {
    case MultiFingerGestureMode::ThreeOrFourFingers:
      return "three_or_four_fingers";
    case MultiFingerGestureMode::ThreeFingers:
      return "three_fingers";
    case MultiFingerGestureMode::FourFingers:
      return "four_fingers";
  }
  return "three_or_four_fingers";
}

MultiFingerGestureMode multi_finger_gesture_mode_from_id(
    const std::string& id) noexcept {
  if (id == "three_fingers") {
    return MultiFingerGestureMode::ThreeFingers;
  }
  if (id == "four_fingers") {
    return MultiFingerGestureMode::FourFingers;
  }
  return MultiFingerGestureMode::ThreeOrFourFingers;
}

std::string multi_finger_gesture_mode_label(MultiFingerGestureMode mode) {
  switch (mode) {
    case MultiFingerGestureMode::ThreeOrFourFingers:
      return "三指 / 四指均可";
    case MultiFingerGestureMode::ThreeFingers:
      return "仅三指";
    case MultiFingerGestureMode::FourFingers:
      return "四指系统手势（三指拖移）";
  }
  return "三指 / 四指均可";
}

bool MultiFingerGestureRouter::should_intercept_native_touch(
    int finger_count) const noexcept {
  if (finger_count < 3) {
    return false;
  }
  if (active_ || cooldown_) {
    return true;
  }
  switch (config_.mode) {
    case MultiFingerGestureMode::ThreeOrFourFingers:
      return finger_count >= 3;
    case MultiFingerGestureMode::ThreeFingers:
      return finger_count == 3;
    case MultiFingerGestureMode::FourFingers:
      return finger_count >= 4 ||
             (finger_count == 3 && config_.enable_three_finger_drag);
  }
  return false;
}

bool MultiFingerGestureRouter::allows_three_finger_drag() const noexcept {
  return config_.enable_three_finger_drag ||
         (config_.use_physical_mm &&
          config_.mode == MultiFingerGestureMode::FourFingers);
}

bool MultiFingerGestureRouter::can_upgrade_to_four() const noexcept {
  return config_.mode == MultiFingerGestureMode::FourFingers ||
         config_.mode == MultiFingerGestureMode::ThreeOrFourFingers;
}

bool MultiFingerGestureRouter::allows_system_shortcut_for(
    int finger_count) const noexcept {
  if (finger_count == 3) {
    if (allows_three_finger_drag()) {
      return false;
    }
    return config_.mode == MultiFingerGestureMode::ThreeFingers ||
           config_.mode == MultiFingerGestureMode::ThreeOrFourFingers;
  }
  if (finger_count >= 4) {
    return config_.mode == MultiFingerGestureMode::FourFingers ||
           config_.mode == MultiFingerGestureMode::ThreeOrFourFingers;
  }
  return false;
}

MultiFingerFrameResult MultiFingerGestureRouter::update(
    int finger_count, float centroid_x, float centroid_y, double width_mm,
    double height_mm, double now_s, bool suppressed) noexcept {
  MultiFingerFrameResult res{};
  if (finger_count < 3) {
    return end_or_drop(finger_count);
  }

  if (suppressed) {
    if (dragging_) {
      dragging_ = false;
      active_ = true;
      triggered_ = true;
      cooldown_ = true;
      res.action = MultiFingerActionKind::ThreeFingerDragEnd;
      res.entered_cooldown = true;
      return res;
    }
    active_ = true;
    triggered_ = true;
    cooldown_ = true;
    res.action = MultiFingerActionKind::CooldownOnly;
    res.entered_cooldown = true;
    return res;
  }

  if (cooldown_ || triggered_) {
    res.action = MultiFingerActionKind::CooldownOnly;
    res.entered_cooldown = true;
    return res;
  }

  if (!active_) {
    active_ = true;
    dragging_ = false;
    triggered_ = false;
    cooldown_ = false;
    active_finger_count_ = finger_count;
    gesture_start_time_s_ = now_s;
    prev_time_s_ = now_s;
    start_cx_ = centroid_x;
    start_cy_ = centroid_y;
    prev_cx_ = centroid_x;
    prev_cy_ = centroid_y;
    return res;
  }

  // Handle finger count changes while active (e.g. 3 -> 4 upgrade or 4 -> 3 drop).
  if (finger_count != active_finger_count_) {
    if (finger_count > active_finger_count_) {
      if (dragging_) {
        // Already dragging with 3 fingers; cleanly end drag and cool down so
        // no stuck button or accidental shortcut occurs.
        dragging_ = false;
        cooldown_ = true;
        res.action = MultiFingerActionKind::ThreeFingerDragEnd;
        res.entered_cooldown = true;
        return res;
      }
      // Smoothly upgrade finger count (e.g. 3 -> 4 during stabilization window)
      // and reset baseline centroid to avoid jump from the newly landed finger.
      active_finger_count_ = finger_count;
      start_cx_ = centroid_x;
      start_cy_ = centroid_y;
      prev_cx_ = centroid_x;
      prev_cy_ = centroid_y;
      prev_time_s_ = now_s;
      return res;
    }
    // Finger count decreased (e.g. 4 -> 3 while lifting): enter cooldown so we
    // never fire a secondary 3-finger gesture on the way up.
    if (dragging_) {
      dragging_ = false;
      cooldown_ = true;
      res.action = MultiFingerActionKind::ThreeFingerDragEnd;
      res.entered_cooldown = true;
      return res;
    }
    cooldown_ = true;
    res.action = MultiFingerActionKind::CooldownOnly;
    res.entered_cooldown = true;
    return res;
  }

  const double dt = std::clamp(now_s - prev_time_s_, 0.001, 0.1);
  const float step_dx_norm = centroid_x - prev_cx_;
  const float step_dy_norm = centroid_y - prev_cy_;
  const double step_dx_mm = static_cast<double>(step_dx_norm) * width_mm;
  const double step_dy_mm = static_cast<double>(step_dy_norm) * height_mm;
  prev_cx_ = centroid_x;
  prev_cy_ = centroid_y;
  prev_time_s_ = now_s;

  const float total_dx_norm = centroid_x - start_cx_;
  const float total_dy_norm = centroid_y - start_cy_;
  const double total_dx_mm = static_cast<double>(total_dx_norm) * width_mm;
  const double total_dy_mm = static_cast<double>(total_dy_norm) * height_mm;
  const double elapsed_s = std::max(0.0, now_s - gesture_start_time_s_);

  // 3-finger drag path (when enabled). Strictly gate start behind the 45 ms
  // stabilization window whenever 4-finger upgrade is possible so landing
  // 3 -> 4 fingers never triggers an unwanted 3-finger drag.
  if (finger_count == 3 && allows_three_finger_drag()) {
    if (!dragging_) {
      if (can_upgrade_to_four() &&
          elapsed_s + 1.0e-6 < config_.stabilization_window_s) {
        return res;
      }
      const bool exceeded =
          config_.use_physical_mm
              ? (std::hypot(total_dx_mm, total_dy_mm) >=
                 config_.mm_drag_start_threshold)
              : (std::hypot(static_cast<double>(total_dx_norm),
                            static_cast<double>(total_dy_norm)) >=
                 static_cast<double>(config_.norm_drag_start_threshold));
      if (!exceeded) {
        return res;
      }
      dragging_ = true;
      res.action = MultiFingerActionKind::ThreeFingerDragBegin;
      res.drag_dx_mm = step_dx_mm;
      res.drag_dy_mm = step_dy_mm;
      res.drag_dx_norm = step_dx_norm;
      res.drag_dy_norm = step_dy_norm;
      res.dt_s = dt;
      return res;
    }
    res.action = MultiFingerActionKind::ThreeFingerDragMove;
    res.drag_dx_mm = step_dx_mm;
    res.drag_dy_mm = step_dy_mm;
    res.drag_dx_norm = step_dx_norm;
    res.drag_dy_norm = step_dy_norm;
    res.dt_s = dt;
    return res;
  }

  // System shortcut path (3 or 4 fingers depending on mode).
  if (!allows_system_shortcut_for(finger_count)) {
    // Still waiting inside stabilization window (e.g. FourFingers mode with 3
    // fingers currently down, awaiting possible 4th finger).
    return res;
  }

  if (config_.use_physical_mm) {
    const double abs_x = std::abs(total_dx_mm);
    const double abs_y = std::abs(total_dy_mm);
    if (abs_y >= abs_x) {
      if (total_dy_mm < -config_.mm_vertical_threshold) {
        triggered_ = true;
        cooldown_ = true;
        res.action = MultiFingerActionKind::TriggerShortcut;
        res.shortcut = ShortcutKey::TaskView;
        res.entered_cooldown = true;
        return res;
      }
      if (total_dy_mm > config_.mm_vertical_threshold) {
        triggered_ = true;
        cooldown_ = true;
        res.action = MultiFingerActionKind::TriggerShortcut;
        res.shortcut = ShortcutKey::ShowDesktop;
        res.entered_cooldown = true;
        return res;
      }
    } else {
      if (total_dx_mm < -config_.mm_horizontal_threshold) {
        triggered_ = true;
        cooldown_ = true;
        if (config_.three_finger_alt_tab && finger_count == 3) {
          res.action = MultiFingerActionKind::TriggerAltTab;
          res.alt_tab_reverse = true;
        } else {
          res.action = MultiFingerActionKind::TriggerShortcut;
          res.shortcut = config_.invert_horizontal_desktop_swipe
                             ? ShortcutKey::NextDesktop
                             : ShortcutKey::PrevDesktop;
        }
        res.entered_cooldown = true;
        return res;
      }
      if (total_dx_mm > config_.mm_horizontal_threshold) {
        triggered_ = true;
        cooldown_ = true;
        if (config_.three_finger_alt_tab && finger_count == 3) {
          res.action = MultiFingerActionKind::TriggerAltTab;
          res.alt_tab_reverse = false;
        } else {
          res.action = MultiFingerActionKind::TriggerShortcut;
          res.shortcut = config_.invert_horizontal_desktop_swipe
                             ? ShortcutKey::PrevDesktop
                             : ShortcutKey::NextDesktop;
        }
        res.entered_cooldown = true;
        return res;
      }
    }
    return res;
  }

  const float abs_x = std::abs(total_dx_norm);
  const float abs_y = std::abs(total_dy_norm);
  if (abs_x >= config_.norm_swipe_threshold && abs_x >= abs_y * 1.2F) {
    triggered_ = true;
    cooldown_ = true;
    res.action = MultiFingerActionKind::TriggerShortcut;
    if (total_dx_norm < 0.0F) {
      res.shortcut = config_.invert_horizontal_desktop_swipe
                         ? ShortcutKey::NextDesktop
                         : ShortcutKey::PrevDesktop;
    } else {
      res.shortcut = config_.invert_horizontal_desktop_swipe
                         ? ShortcutKey::PrevDesktop
                         : ShortcutKey::NextDesktop;
    }
    res.entered_cooldown = true;
    return res;
  }
  if (abs_y >= config_.norm_swipe_threshold && abs_y >= abs_x * 1.2F) {
    triggered_ = true;
    cooldown_ = true;
    res.action = MultiFingerActionKind::TriggerShortcut;
    res.shortcut =
        total_dy_norm < 0.0F ? ShortcutKey::TaskView : ShortcutKey::ShowDesktop;
    res.entered_cooldown = true;
    return res;
  }
  return res;
}

MultiFingerFrameResult MultiFingerGestureRouter::end_or_drop(
    int remaining_fingers) noexcept {
  MultiFingerFrameResult res{};
  const bool was_dragging = dragging_;
  if (was_dragging) {
    dragging_ = false;
    res.action = MultiFingerActionKind::ThreeFingerDragEnd;
  }
  if (remaining_fingers <= 0) {
    reset();
  } else if (active_) {
    cooldown_ = true;
    res.entered_cooldown = true;
  }
  return res;
}

void MultiFingerGestureRouter::reset() noexcept {
  active_ = false;
  dragging_ = false;
  triggered_ = false;
  cooldown_ = false;
  active_finger_count_ = 0;
  gesture_start_time_s_ = 0.0;
  prev_time_s_ = 0.0;
  start_cx_ = 0.0F;
  start_cy_ = 0.0F;
  prev_cx_ = 0.0F;
  prev_cy_ = 0.0F;
}

}  // namespace deskmate::windows
