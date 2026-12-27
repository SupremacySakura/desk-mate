#include "deskmate/windows/trackpad_engine.hpp"
#include "deskmate_desktop_core.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <vector>

namespace deskmate::windows {
namespace {

constexpr double kSwipeVerticalThresholdMm = 18.0;
constexpr double kSwipeHorizontalThresholdMm = 22.0;
constexpr double kThreeFingerDragStartMm = 2.0;
constexpr double kMomentumStartThresholdUnitsPerS = 60.0;
constexpr double kMomentumStopThresholdUnitsPerS = 18.0;
constexpr double kMomentumDecayPerStep = 0.93;

std::uint64_t seconds_to_us(double seconds) noexcept {
  if (!std::isfinite(seconds) || seconds <= 0.0) {
    return 0;
  }
  return static_cast<std::uint64_t>(std::llround(seconds * 1.0e6));
}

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

std::uint16_t modifier_bit_for_hid(std::uint32_t hid_usage) noexcept {
  switch (hid_usage) {
    case 0xE0:
    case 0xE4:
      return deskmate::protocol::kKeyModCtrl;
    case 0xE1:
    case 0xE5:
      return deskmate::protocol::kKeyModShift;
    case 0xE2:
    case 0xE6:
      return deskmate::protocol::kKeyModAlt;
    case 0xE3:
    case 0xE7:
      return deskmate::protocol::kKeyModMeta;
    default:
      return 0;
  }
}

void modifier_scancodes_for_bit(
    std::uint16_t bit,
    std::pair<WindowsScanCode, WindowsScanCode>& out) noexcept {
  switch (bit) {
    case deskmate::protocol::kKeyModShift:
      out = {{0x2A, false}, {0x36, false}};
      break;
    case deskmate::protocol::kKeyModCtrl:
      out = {{0x1D, false}, {0x1D, true}};
      break;
    case deskmate::protocol::kKeyModAlt:
      out = {{0x38, false}, {0x38, true}};
      break;
    case deskmate::protocol::kKeyModMeta:
      out = {{0x5B, true}, {0x5C, true}};
      break;
    default:
      out = {{0, false}, {0, false}};
      break;
  }
}

DmTrackpadConfig build_dm_trackpad_config(const TrackpadEngineConfig& cfg,
                                          MultiFingerGestureMode mode,
                                          double surface_width_mm,
                                          bool suppress_taps) noexcept {
  DmTrackpadConfig out = dm_trackpad_config_default();
  out.width_mm = std::max(40.0, surface_width_mm);
  out.height_mm = std::max(30.0, cfg.height_mm);
  out.one_euro_min_cutoff = cfg.one_euro_min_cutoff;
  out.one_euro_beta = cfg.one_euro_beta;
  out.one_euro_d_cutoff = cfg.one_euro_d_cutoff;
  out.base_counts_per_mm = cfg.base_counts_per_mm;
  out.pointer_speed_multiplier = 1.8;
  out.host_pointer_speed_gain = 1.0;
  out.scroll_speed_multiplier = 1.0;
  out.scroll_units_per_mm = cfg.scroll_units_per_mm;
  out.momentum_start_threshold = kMomentumStartThresholdUnitsPerS;
  out.momentum_stop_threshold = kMomentumStopThresholdUnitsPerS;
  out.momentum_decay_per_step = kMomentumDecayPerStep;
  out.pinch_step_mm = 0.0;  // Windows emits continuous Ctrl + wheel zoom.
  out.invert_scroll_x = 1;
  out.enable_hold_drag = 1;
  out.suppress_tap_and_system_gestures = suppress_taps ? 1 : 0;

  DmGestureConfig& g = out.gesture_config;
  g = dm_gesture_config_default();
  g.mode = to_dm_mode(mode);
  g.enable_three_finger_drag = cfg.three_finger_drag ? 1 : 0;
  g.implicit_three_finger_drag_in_four_mode = 1;
  g.three_finger_alt_tab = cfg.three_finger_alt_tab ? 1 : 0;
  g.use_physical_mm = 1;
  g.invert_horizontal_swipe = 0;
  g.stabilize_three_finger_swipes = 0;
  g.reject_four_finger_into_cooldown = 0;
  g.enable_three_finger_tap = 1;
  g.stabilization_window_us = 45000;
  g.norm_swipe_threshold = 0.055;
  g.norm_drag_start_threshold = 0.008;
  g.norm_axis_dominance_ratio = 1.2;
  g.mm_vertical_threshold = kSwipeVerticalThresholdMm;
  g.mm_horizontal_threshold = kSwipeHorizontalThresholdMm;
  g.mm_drag_start_threshold = kThreeFingerDragStartMm;
  return out;
}

}  // namespace

WindowsScanCode hid_usage_to_windows_scancode(
    std::uint32_t hid_usage) noexcept {
  // USB HID Usage Page 0x07 (Keyboard/Keypad) -> IBM Set-1 Scan Code.
  static constexpr std::array<std::uint16_t, 26> kAlphaScan = {
      0x1E,  // A (0x04)
      0x30,  // B
      0x2E,  // C
      0x20,  // D
      0x12,  // E
      0x21,  // F
      0x22,  // G
      0x23,  // H
      0x17,  // I
      0x24,  // J
      0x25,  // K
      0x26,  // L
      0x32,  // M
      0x31,  // N
      0x18,  // O
      0x19,  // P
      0x10,  // Q
      0x13,  // R
      0x1F,  // S
      0x14,  // T
      0x16,  // U
      0x2F,  // V
      0x11,  // W
      0x2D,  // X
      0x15,  // Y
      0x2C,  // Z (0x1D)
  };
  if (hid_usage >= 0x04U && hid_usage <= 0x1DU) {
    return {kAlphaScan[hid_usage - 0x04U], false};
  }
  if (hid_usage >= 0x1EU && hid_usage <= 0x27U) {
    // 1..9 -> 0x02..0x0A, 0 -> 0x0B.
    return {static_cast<std::uint16_t>(0x02U + (hid_usage - 0x1EU)), false};
  }
  switch (hid_usage) {
    case 0x28: return {0x1C, false};  // Enter
    case 0x29: return {0x01, false};  // Escape
    case 0x2A: return {0x0E, false};  // Backspace
    case 0x2B: return {0x0F, false};  // Tab
    case 0x2C: return {0x39, false};  // Space
    case 0x2D: return {0x0C, false};  // - / _
    case 0x2E: return {0x0D, false};  // = / +
    case 0x2F: return {0x1A, false};  // [ / {
    case 0x30: return {0x1B, false};  // ] / }
    case 0x31: return {0x2B, false};  // \ / |
    case 0x32: return {0x2B, false};  // Non-US # / ~
    case 0x33: return {0x27, false};  // ; / :
    case 0x34: return {0x28, false};  // ' / "
    case 0x35: return {0x29, false};  // ` / ~
    case 0x36: return {0x33, false};  // , / <
    case 0x37: return {0x34, false};  // . / >
    case 0x38: return {0x35, false};  // / / ?
    case 0x39: return {0x3A, false};  // Caps Lock
    case 0x3A: return {0x3B, false};  // F1
    case 0x3B: return {0x3C, false};  // F2
    case 0x3C: return {0x3D, false};  // F3
    case 0x3D: return {0x3E, false};  // F4
    case 0x3E: return {0x3F, false};  // F5
    case 0x3F: return {0x40, false};  // F6
    case 0x40: return {0x41, false};  // F7
    case 0x41: return {0x42, false};  // F8
    case 0x42: return {0x43, false};  // F9
    case 0x43: return {0x44, false};  // F10
    case 0x44: return {0x57, false};  // F11
    case 0x45: return {0x58, false};  // F12
    case 0x68: return {0x64, false};  // F13
    case 0x69: return {0x65, false};  // F14
    case 0x6A: return {0x66, false};  // F15
    case 0x6B: return {0x67, false};  // F16
    case 0x6C: return {0x68, false};  // F17
    case 0x6D: return {0x69, false};  // F18
    case 0x6E: return {0x6A, false};  // F19
    case 0x6F: return {0x6B, false};  // F20
    case 0x46: return {0x37, true};   // PrintScreen
    case 0x47: return {0x46, false};  // ScrollLock
    case 0x48: return {0x45, false};  // Pause
    case 0x49: return {0x52, true};   // Insert
    case 0x4A: return {0x47, true};   // Home
    case 0x4B: return {0x49, true};   // PageUp
    case 0x4C: return {0x53, true};   // Delete
    case 0x4D: return {0x4F, true};   // End
    case 0x4E: return {0x51, true};   // PageDown
    case 0x4F: return {0x4D, true};   // RightArrow
    case 0x50: return {0x4B, true};   // LeftArrow
    case 0x51: return {0x50, true};   // DownArrow
    case 0x52: return {0x48, true};   // UpArrow
    case 0x53: return {0x45, false};  // NumLock
    case 0x54: return {0x35, true};   // Keypad /
    case 0x55: return {0x37, false};  // Keypad *
    case 0x56: return {0x4A, false};  // Keypad -
    case 0x57: return {0x4E, false};  // Keypad +
    case 0x58: return {0x1C, true};   // Keypad Enter
    case 0xE0: return {0x1D, false};  // Left Control
    case 0xE1: return {0x2A, false};  // Left Shift
    case 0xE2: return {0x38, false};  // Left Alt
    case 0xE3: return {0x5B, true};   // Left GUI (Win)
    case 0xE4: return {0x1D, true};   // Right Control
    case 0xE5: return {0x36, false};  // Right Shift
    case 0xE6: return {0x38, true};   // Right Alt
    case 0xE7: return {0x5C, true};   // Right GUI (Win)
    default: return {0, false};
  }
}

std::uint16_t hid_consumer_to_windows_vk(
    std::uint32_t consumer_usage) noexcept {
  switch (consumer_usage) {
    case 0xE9: return 0xAF;  // VK_VOLUME_UP
    case 0xEA: return 0xAE;  // VK_VOLUME_DOWN
    case 0xE2: return 0xAD;  // VK_VOLUME_MUTE
    case 0xCD: return 0xB3;  // VK_MEDIA_PLAY_PAUSE
    case 0xB5: return 0xB0;  // VK_MEDIA_NEXT_TRACK
    case 0xB6: return 0xB1;  // VK_MEDIA_PREV_TRACK
    case 0xB7: return 0xB2;  // VK_MEDIA_STOP
    case 0x223: return 0xAC; // VK_BROWSER_HOME
    case 0x20A:
    case 0x065: return 0x2C; // VK_SNAPSHOT
    default: return 0;
  }
}

void OneEuroFilter1D::reset() noexcept {
  initialized_ = false;
  prev_raw_ = 0.0;
  prev_hat_ = 0.0;
  prev_dhat_ = 0.0;
}

double OneEuroFilter1D::alpha(double cutoff_hz, double dt_seconds) noexcept {
  const double safe_dt = std::max(1.0e-4, dt_seconds);
  const double safe_cutoff = std::max(1.0e-3, cutoff_hz);
  const double tau = 1.0 / (2.0 * std::numbers::pi * safe_cutoff);
  return 1.0 / (1.0 + tau / safe_dt);
}

double OneEuroFilter1D::filter(double value, double dt_seconds) noexcept {
  if (!initialized_) {
    initialized_ = true;
    prev_raw_ = value;
    prev_hat_ = value;
    prev_dhat_ = 0.0;
    return value;
  }
  const double safe_dt = std::clamp(dt_seconds, 0.001, 0.1);
  const double dx = (value - prev_raw_) / safe_dt;
  const double a_d = alpha(d_cutoff_, safe_dt);
  const double dhat = a_d * dx + (1.0 - a_d) * prev_dhat_;
  const double cutoff = min_cutoff_ + beta_ * std::abs(dhat);
  const double a = alpha(cutoff, safe_dt);
  const double hat = a * value + (1.0 - a) * prev_hat_;
  prev_raw_ = value;
  prev_hat_ = hat;
  prev_dhat_ = dhat;
  return hat;
}

void TrackpadEngine::HandleDeleter::operator()(
    DmTrackpadEngine* ptr) const noexcept {
  if (ptr != nullptr) {
    dm_trackpad_destroy(ptr);
  }
}

TrackpadEngine::TrackpadEngine(TouchInputSink* sink,
                               TrackpadEngineConfig config)
    : sink_(sink),
      config_(config),
      surface_width_mm_(std::max(40.0, config.width_mm)) {
  const DmTrackpadConfig dm_cfg = build_dm_trackpad_config(
      config_, gesture_mode_, surface_width_mm_, suppress_taps_);
  handle_.reset(dm_trackpad_create(&dm_cfg));
}

TrackpadEngine::~TrackpadEngine() noexcept = default;

TrackpadEngine::TrackpadEngine(TrackpadEngine&& other) noexcept = default;

TrackpadEngine& TrackpadEngine::operator=(TrackpadEngine&& other) noexcept =
    default;

void TrackpadEngine::sync_engine_config() noexcept {
  if (handle_ == nullptr) {
    return;
  }
  const DmTrackpadConfig dm_cfg = build_dm_trackpad_config(
      config_, gesture_mode_, surface_width_mm_, suppress_taps_);
  dm_trackpad_set_config(handle_.get(), &dm_cfg);
}

void TrackpadEngine::set_config(TrackpadEngineConfig config) {
  config_ = config;
  surface_width_mm_ = std::max(40.0, config.width_mm);
  sync_engine_config();
}

void TrackpadEngine::set_multi_finger_gesture_mode(
    MultiFingerGestureMode mode) noexcept {
  gesture_mode_ = mode;
  sync_engine_config();
}

void TrackpadEngine::set_surface_width_mm(double width_mm) noexcept {
  surface_width_mm_ = std::max(40.0, width_mm);
  sync_engine_config();
}

void TrackpadEngine::set_suppress_taps(bool suppress) noexcept {
  suppress_taps_ = suppress;
  sync_engine_config();
}

double TrackpadEngine::pointer_gain_for_speed_mm_s(
    double speed_mm_s) noexcept {
  return dm_trackpad_pointer_gain_for_speed(speed_mm_s);
}

bool TrackpadEngine::has_active_momentum() const noexcept {
  return handle_ != nullptr &&
         dm_trackpad_is_momentum_active(handle_.get()) != 0;
}

bool TrackpadEngine::has_active_touch_or_momentum() const noexcept {
  return (handle_ != nullptr &&
          dm_trackpad_has_active_state(handle_.get()) != 0) ||
         left_button_held_ || right_button_held_ || pinch_ctrl_held_;
}

namespace {

template <typename ShortcutFn>
void dispatch_actions(const DmTrackpadAction* actions, std::size_t count,
                      TouchInputSink* sink, bool& left_held, bool& right_held,
                      bool& pinch_ctrl_held,
                      const std::set<std::pair<std::uint16_t, bool>>& pressed_scancodes,
                      ShortcutFn&& on_shortcut) {
  for (std::size_t i = 0; i < count; ++i) {
    const DmTrackpadAction& a = actions[i];
    switch (a.kind) {
      case DM_TP_ACTION_MOVE:
        if (sink != nullptr && (a.dx != 0 || a.dy != 0)) {
          sink->post_mouse_relative(a.dx, a.dy);
        }
        break;
      case DM_TP_ACTION_LEFT_DOWN:
        left_held = true;
        if (sink != nullptr) {
          sink->post_mouse_button(MouseButtonKind::Left, true);
        }
        break;
      case DM_TP_ACTION_LEFT_UP:
        left_held = false;
        if (sink != nullptr) {
          sink->post_mouse_button(MouseButtonKind::Left, false);
        }
        break;
      case DM_TP_ACTION_RIGHT_DOWN:
        right_held = true;
        if (sink != nullptr) {
          sink->post_mouse_button(MouseButtonKind::Right, true);
        }
        break;
      case DM_TP_ACTION_RIGHT_UP:
        right_held = false;
        if (sink != nullptr) {
          sink->post_mouse_button(MouseButtonKind::Right, false);
        }
        break;
      case DM_TP_ACTION_RIGHT_CLICK:
        if (sink != nullptr) {
          sink->post_mouse_button(MouseButtonKind::Right, true);
          sink->post_mouse_button(MouseButtonKind::Right, false);
        }
        break;
      case DM_TP_ACTION_MIDDLE_CLICK:
        if (sink != nullptr) {
          sink->post_mouse_button(MouseButtonKind::Middle, true);
          sink->post_mouse_button(MouseButtonKind::Middle, false);
        }
        break;
      case DM_TP_ACTION_SCROLL:
        if (sink != nullptr && (a.dx != 0 || a.dy != 0)) {
          sink->post_wheel_delta(a.dx, a.dy);
        }
        break;
      case DM_TP_ACTION_PINCH_BEGIN:
        if (!pinch_ctrl_held) {
          pinch_ctrl_held = true;
          if (sink != nullptr && !pressed_scancodes.contains({0x1D, false})) {
            sink->post_scancode_key(0x1D, false, true);
          }
        }
        break;
      case DM_TP_ACTION_PINCH_ZOOM:
        if (!pinch_ctrl_held) {
          pinch_ctrl_held = true;
          if (sink != nullptr && !pressed_scancodes.contains({0x1D, false})) {
            sink->post_scancode_key(0x1D, false, true);
          }
        }
        if (sink != nullptr && a.dx != 0) {
          sink->post_wheel_delta(0, a.dx);
        }
        break;
      case DM_TP_ACTION_PINCH_END:
        if (pinch_ctrl_held) {
          pinch_ctrl_held = false;
          if (sink != nullptr && !pressed_scancodes.contains({0x1D, false})) {
            sink->post_scancode_key(0x1D, false, false);
          }
        }
        break;
      case DM_TP_ACTION_THREE_FINGER_SWIPE:
      case DM_TP_ACTION_FOUR_FINGER_SWIPE:
        on_shortcut(a.shortcut);
        break;
      case DM_TP_ACTION_CANCEL_DRAG:
        if (left_held) {
          left_held = false;
          if (sink != nullptr) {
            sink->post_mouse_button(MouseButtonKind::Left, false);
          }
        }
        break;
      case DM_TP_ACTION_RELEASE_ALL:
        if (pinch_ctrl_held) {
          pinch_ctrl_held = false;
          if (sink != nullptr && !pressed_scancodes.contains({0x1D, false})) {
            sink->post_scancode_key(0x1D, false, false);
          }
        }
        if (left_held) {
          left_held = false;
          if (sink != nullptr) {
            sink->post_mouse_button(MouseButtonKind::Left, false);
          }
        }
        if (right_held) {
          right_held = false;
          if (sink != nullptr) {
            sink->post_mouse_button(MouseButtonKind::Right, false);
          }
        }
        break;
      case DM_TP_ACTION_NONE:
      default:
        break;
    }
  }
}

}  // namespace

void TrackpadEngine::dispatch_shortcut(int shortcut_code) {
  switch (shortcut_code) {
    case DM_GESTURE_SHORTCUT_OVERVIEW:
      if (sink_ != nullptr) {
        sink_->post_shortcut(ShortcutKey::TaskView);
      }
      break;
    case DM_GESTURE_SHORTCUT_EXPOSE_OR_DESKTOP:
      if (sink_ != nullptr) {
        sink_->post_shortcut(ShortcutKey::ShowDesktop);
      }
      break;
    case DM_GESTURE_SHORTCUT_PREV_WORKSPACE:
      if (sink_ != nullptr) {
        sink_->post_shortcut(ShortcutKey::PrevDesktop);
      }
      break;
    case DM_GESTURE_SHORTCUT_NEXT_WORKSPACE:
      if (sink_ != nullptr) {
        sink_->post_shortcut(ShortcutKey::NextDesktop);
      }
      break;
    case DM_GESTURE_SHORTCUT_ALT_TAB_NEXT:
      send_alt_tab(false);
      break;
    case DM_GESTURE_SHORTCUT_ALT_TAB_PREV:
      send_alt_tab(true);
      break;
    default:
      break;
  }
}

bool TrackpadEngine::process_event(const deskmate::protocol::InputEvent& event,
                                   double fallback_now_seconds) {
  using deskmate::protocol::InputKind;
  if (event.kind == InputKind::Key) {
    return handle_key_event(event);
  }
  if ((event.flags & deskmate::protocol::kInputFlagTrackpadSurface) == 0) {
    return false;
  }
  if (handle_ == nullptr) {
    return false;
  }

  DmTrackpadTouchInput input{};
  switch (event.kind) {
    case InputKind::TouchDown:
      input.kind = DM_TP_TOUCH_DOWN;
      break;
    case InputKind::TouchMove:
      input.kind = DM_TP_TOUCH_MOVE;
      break;
    case InputKind::TouchUp:
      input.kind = DM_TP_TOUCH_UP;
      break;
    case InputKind::TouchCancel:
      input.kind = DM_TP_TOUCH_CANCEL;
      break;
    case InputKind::Scroll:
    case InputKind::Key:
    case InputKind::Pen:
      return false;
  }

  input.pointer_id = static_cast<std::int32_t>(event.pointer_id);
  std::uint32_t flags = 0;
  if ((event.flags & deskmate::protocol::kInputFlagTrackpadButtonEvent) != 0) {
    flags |= DM_TP_FLAG_PHYSICAL_BUTTON;
  }
  if ((event.flags & deskmate::protocol::kInputFlagMultiTouchFrame) != 0) {
    flags |= DM_TP_FLAG_MULTI_TOUCH_FRAME | DM_TP_FLAG_HAS_CONTACT_COUNT;
    const std::uint32_t count =
        (static_cast<std::uint32_t>(event.flags) &
         deskmate::protocol::kInputFlagContactCountMask) >>
        deskmate::protocol::kInputFlagContactCountShift;
    flags |= (count << DM_TP_FLAG_CONTACT_COUNT_SHIFT) &
             DM_TP_FLAG_CONTACT_COUNT_MASK;
  }
  if ((event.flags & deskmate::protocol::kInputFlagFrameCommit) != 0) {
    flags |= DM_TP_FLAG_FRAME_COMMIT;
  }
  input.flags = flags;
  input.scroll_speed_milli = event.keycode;
  input.norm_x = event.x;
  input.norm_y = event.y;
  input.aspect_ratio = event.dx;
  input.pointer_speed_override = event.dy;
  input.client_timestamp_us = event.timestamp_us;
  input.host_timestamp_us = seconds_to_us(fallback_now_seconds);

  std::array<DmTrackpadAction, 16> actions{};
  const std::size_t n = dm_trackpad_process_touch(
      handle_.get(), &input, actions.data(), actions.size());
  dispatch_actions(actions.data(), std::min(n, actions.size()), sink_,
                   left_button_held_, right_button_held_, pinch_ctrl_held_,
                   pressed_scancodes_,
                   [this](int code) { dispatch_shortcut(code); });
  return true;
}

void TrackpadEngine::tick(double now_seconds) {
  if (handle_ == nullptr) {
    return;
  }
  std::array<DmTrackpadAction, 32> actions{};
  const std::uint64_t now_us = seconds_to_us(now_seconds);
  const std::size_t n = dm_trackpad_tick_momentum(
      handle_.get(), now_us, actions.data(), actions.size());
  dispatch_actions(actions.data(), std::min(n, actions.size()), sink_,
                   left_button_held_, right_button_held_, pinch_ctrl_held_,
                   pressed_scancodes_,
                   [this](int code) { dispatch_shortcut(code); });
}

void TrackpadEngine::release_pinch_ctrl() {
  if (!pinch_ctrl_held_) {
    return;
  }
  pinch_ctrl_held_ = false;
  if (sink_ != nullptr && !pressed_scancodes_.contains({0x1D, false})) {
    sink_->post_scancode_key(0x1D, false, false);
  }
}

void TrackpadEngine::send_alt_tab(bool reverse) {
  if (sink_ == nullptr) {
    return;
  }
  sink_->post_scancode_key(0x38, false, true);
  if (reverse) {
    sink_->post_scancode_key(0x2A, false, true);
  }
  sink_->post_scancode_key(0x0F, false, true);
  sink_->post_scancode_key(0x0F, false, false);
  if (reverse) {
    sink_->post_scancode_key(0x2A, false, false);
  }
  sink_->post_scancode_key(0x38, false, false);
}

void TrackpadEngine::release_modifier_by_bit(std::uint16_t mod_bit) {
  std::pair<WindowsScanCode, WindowsScanCode> pair{};
  modifier_scancodes_for_bit(mod_bit, pair);
  for (const auto& sc : {pair.first, pair.second}) {
    if (sc.scancode == 0) {
      continue;
    }
    const std::pair<std::uint16_t, bool> key{sc.scancode, sc.extended};
    if (pressed_scancodes_.erase(key) > 0 && sink_ != nullptr) {
      sink_->post_scancode_key(sc.scancode, sc.extended, false);
    }
  }
  held_mod_mask_ &= static_cast<std::uint16_t>(~mod_bit);
}

bool TrackpadEngine::handle_key_event(
    const deskmate::protocol::InputEvent& event) {
  if (sink_ == nullptr) {
    return false;
  }
  if ((event.flags & deskmate::protocol::kKeyFlagReleaseAll) != 0) {
    release_all();
    return true;
  }

  const bool down = (event.flags & deskmate::protocol::kKeyFlagDown) != 0;
  const bool is_consumer =
      (event.flags & deskmate::protocol::kKeyFlagConsumerPage) != 0;

  const std::uint16_t snapshot =
      event.flags & deskmate::protocol::kKeyModMask;
  const std::uint16_t pressed_now_bit =
      (!is_consumer && down) ? modifier_bit_for_hid(event.keycode) : 0;
  for (const std::uint16_t bit :
       {deskmate::protocol::kKeyModShift, deskmate::protocol::kKeyModCtrl,
        deskmate::protocol::kKeyModAlt, deskmate::protocol::kKeyModMeta}) {
    if ((held_mod_mask_ & bit) != 0 && (snapshot & bit) == 0 &&
        (pressed_now_bit & bit) == 0) {
      release_modifier_by_bit(bit);
    }
  }

  if (is_consumer) {
    const std::uint16_t vk = hid_consumer_to_windows_vk(event.keycode);
    if (vk == 0) {
      return false;
    }
    const bool ok = sink_->post_vk_key(vk, down);
    if (down) {
      pressed_consumer_vks_.insert(vk);
    } else {
      pressed_consumer_vks_.erase(vk);
    }
    return ok;
  }

  const WindowsScanCode sc = hid_usage_to_windows_scancode(event.keycode);
  if (sc.scancode == 0) {
    return false;
  }
  const std::pair<std::uint16_t, bool> key{sc.scancode, sc.extended};
  const bool ok = sink_->post_scancode_key(sc.scancode, sc.extended, down);
  const std::uint16_t mod_bit = modifier_bit_for_hid(event.keycode);
  if (down) {
    pressed_scancodes_.insert(key);
    if (mod_bit != 0) {
      held_mod_mask_ |= mod_bit;
    }
  } else {
    pressed_scancodes_.erase(key);
    if (mod_bit != 0) {
      std::pair<WindowsScanCode, WindowsScanCode> pair{};
      modifier_scancodes_for_bit(mod_bit, pair);
      const bool left_held =
          pressed_scancodes_.count({pair.first.scancode, pair.first.extended}) !=
          0;
      const bool right_held =
          pressed_scancodes_.count(
              {pair.second.scancode, pair.second.extended}) != 0;
      if (!left_held && !right_held) {
        held_mod_mask_ &= static_cast<std::uint16_t>(~mod_bit);
      }
    }
  }
  return ok;
}

void TrackpadEngine::reset_touch_only() {
  if (handle_ != nullptr) {
    std::array<DmTrackpadAction, 16> actions{};
    const std::size_t n =
        dm_trackpad_reset(handle_.get(), actions.data(), actions.size());
    dispatch_actions(actions.data(), std::min(n, actions.size()), sink_,
                     left_button_held_, right_button_held_, pinch_ctrl_held_,
                     pressed_scancodes_,
                     [this](int code) { dispatch_shortcut(code); });
  }
  release_pinch_ctrl();
  if (left_button_held_) {
    left_button_held_ = false;
    if (sink_ != nullptr) {
      sink_->post_mouse_button(MouseButtonKind::Left, false);
    }
  }
  if (right_button_held_) {
    right_button_held_ = false;
    if (sink_ != nullptr) {
      sink_->post_mouse_button(MouseButtonKind::Right, false);
    }
  }
}

void TrackpadEngine::release_all() {
  reset_touch_only();

  if (sink_ != nullptr) {
    for (const auto& [sc, ext] : pressed_scancodes_) {
      sink_->post_scancode_key(sc, ext, false);
    }
    for (const std::uint16_t vk : pressed_consumer_vks_) {
      sink_->post_vk_key(vk, false);
    }
  }
  pressed_scancodes_.clear();
  pressed_consumer_vks_.clear();
  held_mod_mask_ = 0;
}

}  // namespace deskmate::windows