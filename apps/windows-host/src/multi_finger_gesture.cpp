#include "deskmate/windows/multi_finger_gesture.hpp"
#include "deskmate_desktop_core.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace deskmate::windows {
namespace {

std::int32_t to_dm_mode(MultiFingerGestureMode mode) noexcept {
  switch (mode) {
    case MultiFingerGestureMode::ThreeOrFourFingers:
      return DM_GESTURE_MODE_THREE_OR_FOUR;
    case MultiFingerGestureMode::ThreeFingers:
      return DM_GESTURE_MODE_THREE_ONLY;
    case MultiFingerGestureMode::FourFingers:
      return DM_GESTURE_MODE_FOUR_ONLY;
  }
  return DM_GESTURE_MODE_THREE_OR_FOUR;
}

std::uint64_t seconds_to_us(double seconds) noexcept {
  if (!std::isfinite(seconds) || seconds <= 0.0) {
    return 0;
  }
  return static_cast<std::uint64_t>(std::llround(seconds * 1.0e6));
}

DmGestureConfig to_dm_gesture_config(
    const MultiFingerGestureConfig& cfg) noexcept {
  DmGestureConfig out = dm_gesture_config_default();
  out.mode = to_dm_mode(cfg.mode);
  out.enable_three_finger_drag = cfg.enable_three_finger_drag ? 1 : 0;
  out.implicit_three_finger_drag_in_four_mode = 1;
  out.three_finger_alt_tab = cfg.three_finger_alt_tab ? 1 : 0;
  out.use_physical_mm = cfg.use_physical_mm ? 1 : 0;
  out.invert_horizontal_swipe = cfg.invert_horizontal_desktop_swipe ? 1 : 0;
  out.stabilize_three_finger_swipes = 0;
  out.reject_four_finger_into_cooldown = 0;
  out.enable_three_finger_tap = cfg.enable_three_finger_tap ? 1 : 0;
  out.stabilization_window_us = seconds_to_us(cfg.stabilization_window_s);
  out.norm_swipe_threshold = static_cast<double>(cfg.norm_swipe_threshold);
  out.norm_drag_start_threshold =
      static_cast<double>(cfg.norm_drag_start_threshold);
  out.norm_axis_dominance_ratio = 1.2;
  out.mm_vertical_threshold = cfg.mm_vertical_threshold;
  out.mm_horizontal_threshold = cfg.mm_horizontal_threshold;
  out.mm_drag_start_threshold = cfg.mm_drag_start_threshold;
  return out;
}

MultiFingerFrameResult map_action(const DmGestureAction& act) noexcept {
  MultiFingerFrameResult res{};
  res.entered_cooldown = act.entered_cooldown != 0;
  res.drag_dx_mm = act.drag_dx_mm;
  res.drag_dy_mm = act.drag_dy_mm;
  res.drag_dx_norm = static_cast<float>(act.drag_dx_norm);
  res.drag_dy_norm = static_cast<float>(act.drag_dy_norm);
  res.dt_s = act.dt_s;

  switch (act.kind) {
    case DM_GESTURE_ACTION_COOLDOWN:
      res.action = MultiFingerActionKind::CooldownOnly;
      break;
    case DM_GESTURE_ACTION_THREE_FINGER_DRAG_BEGIN:
      res.action = MultiFingerActionKind::ThreeFingerDragBegin;
      break;
    case DM_GESTURE_ACTION_THREE_FINGER_DRAG_MOVE:
      res.action = MultiFingerActionKind::ThreeFingerDragMove;
      break;
    case DM_GESTURE_ACTION_THREE_FINGER_DRAG_END:
      res.action = MultiFingerActionKind::ThreeFingerDragEnd;
      break;
    case DM_GESTURE_ACTION_THREE_FINGER_TAP:
      res.action = MultiFingerActionKind::ThreeFingerTap;
      break;
    case DM_GESTURE_ACTION_SHORTCUT:
      switch (act.shortcut) {
        case DM_GESTURE_SHORTCUT_ALT_TAB_NEXT:
          res.action = MultiFingerActionKind::TriggerAltTab;
          res.alt_tab_reverse = false;
          break;
        case DM_GESTURE_SHORTCUT_ALT_TAB_PREV:
          res.action = MultiFingerActionKind::TriggerAltTab;
          res.alt_tab_reverse = true;
          break;
        case DM_GESTURE_SHORTCUT_OVERVIEW:
          res.action = MultiFingerActionKind::TriggerShortcut;
          res.shortcut = ShortcutKey::TaskView;
          break;
        case DM_GESTURE_SHORTCUT_EXPOSE_OR_DESKTOP:
          res.action = MultiFingerActionKind::TriggerShortcut;
          res.shortcut = ShortcutKey::ShowDesktop;
          break;
        case DM_GESTURE_SHORTCUT_PREV_WORKSPACE:
          res.action = MultiFingerActionKind::TriggerShortcut;
          res.shortcut = ShortcutKey::PrevDesktop;
          break;
        case DM_GESTURE_SHORTCUT_NEXT_WORKSPACE:
          res.action = MultiFingerActionKind::TriggerShortcut;
          res.shortcut = ShortcutKey::NextDesktop;
          break;
        default:
          res.action = MultiFingerActionKind::CooldownOnly;
          break;
      }
      break;
    case DM_GESTURE_ACTION_NONE:
    case DM_GESTURE_ACTION_PENDING:
    default:
      res.action = MultiFingerActionKind::None;
      break;
  }
  return res;
}

}  // namespace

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

void MultiFingerGestureRouter::HandleDeleter::operator()(
    DmMultiFingerRouter* ptr) const noexcept {
  if (ptr != nullptr) {
    dm_gesture_router_destroy(ptr);
  }
}

MultiFingerGestureRouter::MultiFingerGestureRouter(
    MultiFingerGestureConfig config) noexcept
    : config_(config) {
  const DmGestureConfig dm_cfg = to_dm_gesture_config(config_);
  handle_.reset(dm_gesture_router_create(&dm_cfg));
}

MultiFingerGestureRouter::~MultiFingerGestureRouter() noexcept = default;

MultiFingerGestureRouter::MultiFingerGestureRouter(
    MultiFingerGestureRouter&& other) noexcept = default;

MultiFingerGestureRouter& MultiFingerGestureRouter::operator=(
    MultiFingerGestureRouter&& other) noexcept = default;

void MultiFingerGestureRouter::set_config(
    MultiFingerGestureConfig config) noexcept {
  config_ = config;
  const DmGestureConfig dm_cfg = to_dm_gesture_config(config_);
  if (handle_ != nullptr) {
    dm_gesture_router_set_config(handle_.get(), &dm_cfg);
  }
}

void MultiFingerGestureRouter::set_mode(MultiFingerGestureMode mode) noexcept {
  config_.mode = mode;
  set_config(config_);
}

void MultiFingerGestureRouter::set_three_finger_drag(bool enabled) noexcept {
  config_.enable_three_finger_drag = enabled;
  set_config(config_);
}

void MultiFingerGestureRouter::set_three_finger_tap(bool enabled) noexcept {
  config_.enable_three_finger_tap = enabled;
  set_config(config_);
}

void MultiFingerGestureRouter::set_three_finger_alt_tab(bool enabled) noexcept {
  config_.three_finger_alt_tab = enabled;
  set_config(config_);
}

bool MultiFingerGestureRouter::should_intercept_native_touch(
    int finger_count) const noexcept {
  if (handle_ == nullptr) {
    return false;
  }
  return dm_gesture_router_should_intercept(handle_.get(), finger_count) != 0;
}

MultiFingerFrameResult MultiFingerGestureRouter::update(
    int finger_count, float centroid_x, float centroid_y, double width_mm,
    double height_mm, double now_s, bool suppressed) noexcept {
  if (handle_ == nullptr) {
    return {};
  }
  if (finger_count > 0 && finger_count < 3) {
    return end_or_drop(finger_count);
  }

  DmGestureTouchEvent ev{};
  ev.contact_count = std::max(0, finger_count);
  ev.allow_three_finger_drag = 1;
  ev.suppressed = suppressed ? 1 : 0;
  ev.centroid_x = static_cast<double>(centroid_x);
  ev.centroid_y = static_cast<double>(centroid_y);
  ev.width_mm = width_mm;
  ev.height_mm = height_mm;
  ev.timestamp_us = seconds_to_us(now_s);

  DmGestureAction act{};
  const std::size_t n =
      dm_gesture_router_process_event(handle_.get(), &ev, &act, 1);
  if (finger_count <= 0) {
    triggered_ = false;
    active_finger_count_ = 0;
  }
  if (n == 0) {
    return {};
  }

  const MultiFingerFrameResult res = map_action(act);
  if (finger_count > 0) {
    if (suppressed) {
      triggered_ = true;
    } else if (res.action == MultiFingerActionKind::TriggerShortcut ||
               res.action == MultiFingerActionKind::TriggerAltTab) {
      triggered_ = true;
    }
    if (act.finger_count > 0) {
      active_finger_count_ = act.finger_count;
    } else if (dm_gesture_router_is_active(handle_.get()) != 0) {
      active_finger_count_ = std::max(active_finger_count_, finger_count);
    }
  }
  return res;
}

MultiFingerFrameResult MultiFingerGestureRouter::end_or_drop(
    int remaining_fingers) noexcept {
  if (handle_ == nullptr) {
    return {};
  }
  DmGestureAction act{};
  const std::size_t n =
      dm_gesture_router_end_or_drop(handle_.get(), remaining_fingers, &act, 1);
  if (remaining_fingers <= 0) {
    triggered_ = false;
    active_finger_count_ = 0;
  }
  if (n == 0) {
    return {};
  }
  return map_action(act);
}

void MultiFingerGestureRouter::reset() noexcept {
  if (handle_ != nullptr) {
    (void)dm_gesture_router_reset(handle_.get());
  }
  triggered_ = false;
  active_finger_count_ = 0;
}

bool MultiFingerGestureRouter::active() const noexcept {
  return handle_ != nullptr && dm_gesture_router_is_active(handle_.get()) != 0;
}

bool MultiFingerGestureRouter::dragging() const noexcept {
  return handle_ != nullptr &&
         dm_gesture_router_is_dragging(handle_.get()) != 0;
}

bool MultiFingerGestureRouter::in_cooldown() const noexcept {
  return handle_ != nullptr &&
         dm_gesture_router_is_cooldown(handle_.get()) != 0;
}

}  // namespace deskmate::windows