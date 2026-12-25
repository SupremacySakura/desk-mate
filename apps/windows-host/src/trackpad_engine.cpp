#include "deskmate/windows/trackpad_engine.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace deskmate::windows {
namespace {

constexpr double kTapMaxDurationS = 0.180;
constexpr double kTapMaxTravelMm = 3.0;
constexpr double kTapDragDoubleWindowS = 0.220;
constexpr double kTapDragReleaseGraceS = 0.150;
constexpr double kHoldDragDelayS = 0.300;
constexpr double kHoldDragMaxTravelMm = 2.0;
constexpr double kTwoFingerTapJoinWindowS = 0.060;
constexpr double kTwoFingerTapMaxDurationS = 0.220;
constexpr double kTwoFingerTapMaxTravelMm = 4.0;
constexpr double kSwipeVerticalThresholdMm = 18.0;
constexpr double kSwipeHorizontalThresholdMm = 22.0;
constexpr double kPinchLockDeltaMm = 6.5;
constexpr double kThreeFingerDragStartMm = 2.0;
constexpr double kMomentumStepS = 1.0 / 120.0;
constexpr double kMomentumDecayPerStep = 0.93;
constexpr double kMomentumStartThresholdUnitsPerS = 60.0;
constexpr double kMomentumStopThresholdUnitsPerS = 18.0;
constexpr double kVelocityWindowS = 0.050;

float clamp01(float v) noexcept { return std::clamp(v, 0.0F, 1.0F); }

double smoothstep(double edge0, double edge1, double x) noexcept {
  if (edge1 <= edge0) {
    return x >= edge1 ? 1.0 : 0.0;
  }
  const double t = std::clamp((x - edge0) / (edge1 - edge0), 0.0, 1.0);
  return t * t * (3.0 - 2.0 * t);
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

void modifier_scancodes_for_bit(std::uint16_t bit,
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

}  // namespace

WindowsScanCode hid_usage_to_windows_scancode(std::uint32_t hid_usage) noexcept {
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

std::uint16_t hid_consumer_to_windows_vk(std::uint32_t consumer_usage) noexcept {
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

TrackpadEngine::TrackpadEngine(TouchInputSink* sink, TrackpadEngineConfig config)
    : sink_(sink),
      config_(config),
      surface_width_mm_(std::max(40.0, config.width_mm)),
      active_width_mm_(std::max(40.0, config.width_mm)),
      active_height_mm_(std::max(30.0, config.height_mm)),
      filter_x_(config.one_euro_min_cutoff, config.one_euro_beta,
                config.one_euro_d_cutoff),
      filter_y_(config.one_euro_min_cutoff, config.one_euro_beta,
                config.one_euro_d_cutoff) {
  sync_multi_finger_router_config();
}

void TrackpadEngine::sync_multi_finger_router_config() noexcept {
  MultiFingerGestureConfig cfg = multi_finger_router_.config();
  cfg.use_physical_mm = true;
  cfg.invert_horizontal_desktop_swipe = false;
  cfg.enable_three_finger_drag = config_.three_finger_drag;
  cfg.three_finger_alt_tab = config_.three_finger_alt_tab;
  cfg.mm_vertical_threshold = kSwipeVerticalThresholdMm;
  cfg.mm_horizontal_threshold = kSwipeHorizontalThresholdMm;
  cfg.mm_drag_start_threshold = kThreeFingerDragStartMm;
  multi_finger_router_.set_config(cfg);
}

void TrackpadEngine::set_config(TrackpadEngineConfig config) {
  config_ = config;
  surface_width_mm_ = std::max(40.0, config.width_mm);
  active_width_mm_ = std::max(40.0, config.width_mm);
  active_height_mm_ = std::max(30.0, config.height_mm);
  filter_x_ = OneEuroFilter1D(config.one_euro_min_cutoff, config.one_euro_beta,
                              config.one_euro_d_cutoff);
  filter_y_ = OneEuroFilter1D(config.one_euro_min_cutoff, config.one_euro_beta,
                              config.one_euro_d_cutoff);
  sync_multi_finger_router_config();
}

void TrackpadEngine::set_multi_finger_gesture_mode(
    MultiFingerGestureMode mode) noexcept {
  multi_finger_router_.set_mode(mode);
}

double TrackpadEngine::pointer_gain_for_speed_mm_s(double speed_mm_s) noexcept {
  const double v = std::max(0.0, speed_mm_s);
  if (v < 30.0) {
    return 0.8 + 0.2 * smoothstep(0.0, 30.0, v);
  }
  if (v <= 250.0) {
    const double t = (v - 30.0) / 220.0;
    return 1.0 + 2.2 * std::pow(t, 1.35);
  }
  return std::min(4.5, 3.2 + 1.3 * (1.0 - std::exp(-(v - 250.0) / 140.0)));
}

double TrackpadEngine::mm_distance(float x1, float y1, float x2,
                                   float y2) const noexcept {
  const double dx = static_cast<double>(x2 - x1) * active_width_mm_;
  const double dy = static_cast<double>(y2 - y1) * active_height_mm_;
  return std::hypot(dx, dy);
}

void TrackpadEngine::update_aspect_if_present(float dx_field) noexcept {
  if (dx_field > 0.25F && dx_field < 4.5F) {
    active_width_mm_ = std::max(40.0, surface_width_mm_);
    active_height_mm_ =
        std::clamp(active_width_mm_ / static_cast<double>(dx_field), 40.0,
                   active_width_mm_ * 1.2);
  }
}

double TrackpadEngine::compute_event_time_seconds(
    const deskmate::protocol::InputEvent& event,
    double fallback_now_seconds) noexcept {
  if (event.timestamp_us != 0) {
    const double ts = static_cast<double>(event.timestamp_us) * 1.0e-6;
    if (last_client_ts_us_ == 0 || event.timestamp_us >= last_client_ts_us_) {
      last_client_ts_us_ = event.timestamp_us;
      last_ts_seconds_ = ts;
      return ts;
    }
    // Clock jumped backward -> rebase cleanly.
    last_client_ts_us_ = event.timestamp_us;
    last_ts_seconds_ = ts;
    return ts;
  }
  last_ts_seconds_ = fallback_now_seconds;
  return fallback_now_seconds;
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

  if ((event.flags & deskmate::protocol::kInputFlagTrackpadButtonEvent) != 0) {
    const bool down = (event.kind == InputKind::TouchDown);
    const bool is_right = (event.pointer_id == 1U);
    if (is_right) {
      if (physical_right_held_ != down) {
        physical_right_held_ = down;
        right_button_held_ = down;
        if (sink_ != nullptr) {
          sink_->post_mouse_button(MouseButtonKind::Right, down);
        }
      }
    } else {
      if (down) {
        stop_momentum();
        drag_release_pending_ = false;
        drag_release_deadline_s_ = 0.0;
        tap_drag_armed_ = false;
        hold_drag_eligible_ = false;
      }
      if (physical_left_held_ != down) {
        physical_left_held_ = down;
        set_left_button(down || tap_dragging_ || hold_dragging_ || three_dragging_);
      }
    }
    return true;
  }

  const double host_now_s = fallback_now_seconds;
  const double now_s = compute_event_time_seconds(event, fallback_now_seconds);
  if (event.kind == InputKind::TouchCancel) {
    reset_touch_only();
    return true;
  }

  update_aspect_if_present(event.dx);
  if (event.dy >= 0.4F && event.dy <= 4.0F) {
    pointer_speed_multiplier_ = static_cast<double>(event.dy);
  }
  if (event.keycode >= 250U && event.keycode <= 4000U) {
    scroll_speed_multiplier_ = static_cast<double>(event.keycode) / 1000.0;
  }
  const float nx = clamp01(event.x);
  const float ny = clamp01(event.y);
  const int id = static_cast<int>(event.pointer_id);

  const bool is_mt =
      (event.flags & deskmate::protocol::kInputFlagMultiTouchFrame) != 0;
  const int reported_contact_count = static_cast<int>(
      (event.flags & deskmate::protocol::kInputFlagContactCountMask) >>
      deskmate::protocol::kInputFlagContactCountShift);

  switch (event.kind) {
    case InputKind::TouchDown: {
      // Spec: instant brake on any new TouchDown while momentum is active.
      stop_momentum();
      if (contacts_.empty()) {
        gesture_start_time_s_ = now_s;
        gesture_cooldown_until_zero_ = false;
        max_fingers_in_gesture_ = 0;
        max_lifted_travel_in_gesture_mm_ = 0.0;
        if (drag_release_pending_) {
          // Relay drag resumed within 150ms grace period.
          drag_release_pending_ = false;
          drag_release_deadline_s_ = 0.0;
          hold_drag_eligible_ = false;
        } else if ((now_s - recent_tap_up_time_s_) <= kTapDragDoubleWindowS) {
          tap_drag_armed_ = true;
          hold_drag_eligible_ = false;
        } else {
          tap_drag_armed_ = false;
          single_down_host_time_s_ = host_now_s;
          hold_drag_eligible_ = true;
        }
      }
      contacts_[id] = ContactState{id, nx, ny, nx, ny, now_s, 0.0};
      if (is_mt) {
        frame_touched_ids_.push_back(id);
      }
      break;
    }
    case InputKind::TouchMove: {
      auto it = contacts_.find(id);
      if (it != contacts_.end()) {
        it->second.travel_mm +=
            mm_distance(it->second.norm_x, it->second.norm_y, nx, ny);
        it->second.norm_x = nx;
        it->second.norm_y = ny;
      } else {
        if (contacts_.empty()) {
          gesture_start_time_s_ = now_s;
        }
        contacts_[id] = ContactState{id, nx, ny, nx, ny, now_s, 0.0};
      }
      if (is_mt) {
        frame_touched_ids_.push_back(id);
      }
      break;
    }
    case InputKind::TouchUp: {
      auto it = contacts_.find(id);
      if (it != contacts_.end()) {
        max_lifted_travel_in_gesture_mm_ = std::max(
            max_lifted_travel_in_gesture_mm_, it->second.travel_mm);
        contacts_.erase(it);
      }
      if (is_mt) {
        frame_saw_up_or_cancel_ = true;
      }
      break;
    }
    case InputKind::Scroll:
    case InputKind::Key:
    case InputKind::Pen:
    case InputKind::TouchCancel:
      return false;
  }

  const bool commit =
      !is_mt || (event.flags & deskmate::protocol::kInputFlagFrameCommit) != 0;
  if (!commit) {
    return true;
  }

  // Reconcile orphaned contacts when a TouchUp was dropped on the wire.
  if (is_mt) {
    if (reported_contact_count == 0) {
      if (frame_saw_up_or_cancel_ && !contacts_.empty()) {
        for (const auto& [cid, c] : contacts_) {
          (void)cid;
          max_lifted_travel_in_gesture_mm_ =
              std::max(max_lifted_travel_in_gesture_mm_, c.travel_mm);
        }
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
               it->second.start_time_s < victim->second.start_time_s)) {
            victim = it;
            victim_touched = touched;
          }
        }
        if (victim == contacts_.end()) {
          break;
        }
        max_lifted_travel_in_gesture_mm_ =
            std::max(max_lifted_travel_in_gesture_mm_, victim->second.travel_mm);
        contacts_.erase(victim);
      }
    }
    frame_touched_ids_.clear();
    frame_saw_up_or_cancel_ = false;
  }

  max_fingers_in_gesture_ =
      std::max(max_fingers_in_gesture_, static_cast<int>(contacts_.size()));

  return evaluate_frame(now_s, host_now_s);
}

bool TrackpadEngine::evaluate_frame(double client_now_s, double host_now_s) {
  const std::size_t count = contacts_.size();
  if (count == 0) {
    handle_zero_contacts(client_now_s, host_now_s);
    return true;
  }
  if (gesture_cooldown_until_zero_) {
    return true;
  }
  if (count == 1) {
    if (two_finger_active_) {
      pending_two_finger_tap_ = two_finger_tap_eligible_;
      pending_two_finger_momentum_ =
          two_finger_did_scroll_ && !two_finger_pinch_locked_;
      two_finger_active_ = false;
      release_pinch_ctrl();
      gesture_cooldown_until_zero_ = true;
      return true;
    }
    if (multi_finger_router_.active()) {
      (void)multi_finger_router_.end_or_drop(1);
      if (three_dragging_) {
        set_left_button(false);
        three_dragging_ = false;
      }
      gesture_cooldown_until_zero_ = true;
      return true;
    }
    handle_one_finger(client_now_s, host_now_s);
    return true;
  }
  if (count == 2) {
    if (multi_finger_router_.active() || max_fingers_in_gesture_ >= 3) {
      (void)multi_finger_router_.end_or_drop(2);
      if (three_dragging_) {
        set_left_button(false);
        three_dragging_ = false;
      }
      gesture_cooldown_until_zero_ = true;
      return true;
    }
    if (tap_dragging_ || hold_dragging_) {
      set_left_button(false);
      tap_dragging_ = false;
      hold_dragging_ = false;
    }
    tap_drag_armed_ = false;
    hold_drag_eligible_ = false;
    drag_release_pending_ = false;
    has_single_prev_ = false;
    handle_two_fingers(client_now_s);
    return true;
  }
  // 3+ contacts: route through unified MultiFingerGestureRouter (supports
  // 3/4-finger system shortcuts, 45ms stabilization window, and 3-finger drag).
  if (tap_dragging_ || hold_dragging_) {
    set_left_button(false);
    tap_dragging_ = false;
    hold_dragging_ = false;
  }
  tap_drag_armed_ = false;
  hold_drag_eligible_ = false;
  drag_release_pending_ = false;
  two_finger_active_ = false;
  release_pinch_ctrl();
  has_single_prev_ = false;
  handle_multi_fingers(client_now_s);
  return true;
}

void TrackpadEngine::handle_zero_contacts(double client_now_s,
                                          double host_now_s) {
  release_pinch_ctrl();
  if (three_dragging_) {
    set_left_button(false);
    three_dragging_ = false;
  }
  if (hold_dragging_) {
    if (!physical_left_held_) {
      set_left_button(false);
    }
    hold_dragging_ = false;
    hold_drag_eligible_ = false;
  } else if (tap_dragging_) {
    // Allow 150ms relay drag grace period before releasing left button (host clock).
    drag_release_pending_ = true;
    drag_release_deadline_s_ = host_now_s + kTapDragReleaseGraceS;
  } else if (physical_left_held_) {
    // Physical left button is still held: keep left button down across finger
    // lifts so users can reposition their finger while dragging.
  } else if (!suppress_taps_ &&
             ((two_finger_active_ && two_finger_tap_eligible_) ||
              pending_two_finger_tap_)) {
    if ((client_now_s - gesture_start_time_s_) < kTwoFingerTapMaxDurationS &&
        max_lifted_travel_in_gesture_mm_ < kTwoFingerTapMaxTravelMm &&
        sink_ != nullptr) {
      sink_->post_mouse_button(MouseButtonKind::Right, true);
      sink_->post_mouse_button(MouseButtonKind::Right, false);
    }
  } else if ((two_finger_active_ && two_finger_did_scroll_ &&
              !two_finger_pinch_locked_) ||
             pending_two_finger_momentum_) {
    launch_momentum(client_now_s, host_now_s);
  } else if (!suppress_taps_ && max_fingers_in_gesture_ == 1 &&
             !gesture_cooldown_until_zero_) {
    const double dur = client_now_s - gesture_start_time_s_;
    if (dur < kTapMaxDurationS &&
        max_lifted_travel_in_gesture_mm_ < kTapMaxTravelMm &&
        sink_ != nullptr) {
      sink_->post_mouse_button(MouseButtonKind::Left, true);
      sink_->post_mouse_button(MouseButtonKind::Left, false);
      recent_tap_up_time_s_ = client_now_s;
    }
  }

  has_single_prev_ = false;
  single_contact_id_ = -1;
  rem_x_ = 0.0;
  rem_y_ = 0.0;
  filter_x_.reset();
  filter_y_.reset();
  two_finger_active_ = false;
  two_finger_tap_eligible_ = false;
  two_finger_did_scroll_ = false;
  two_finger_pinch_locked_ = false;
  pending_two_finger_tap_ = false;
  pending_two_finger_momentum_ = false;
  scroll_samples_.clear();
  multi_finger_router_.reset();
  three_dragging_ = false;
  gesture_cooldown_until_zero_ = false;
  max_fingers_in_gesture_ = 0;
  max_lifted_travel_in_gesture_mm_ = 0.0;
  tap_drag_armed_ = false;
  hold_drag_eligible_ = false;
}

void TrackpadEngine::handle_one_finger(double client_now_s,
                                       double host_now_s) {
  const auto& c = contacts_.begin()->second;
  if (c.travel_mm >= kHoldDragMaxTravelMm) {
    hold_drag_eligible_ = false;
  } else if (hold_drag_eligible_ && !hold_dragging_ && !tap_dragging_ &&
             (host_now_s - single_down_host_time_s_) >= kHoldDragDelayS) {
    hold_drag_eligible_ = false;
    hold_dragging_ = true;
    set_left_button(true);
  }

  const double raw_x_mm = static_cast<double>(c.norm_x) * active_width_mm_;
  const double raw_y_mm = static_cast<double>(c.norm_y) * active_height_mm_;
  if (!has_single_prev_ || single_contact_id_ != c.id) {
    has_single_prev_ = true;
    single_contact_id_ = c.id;
    filter_x_.reset();
    filter_y_.reset();
    (void)filter_x_.filter(raw_x_mm, kMomentumStepS);
    (void)filter_y_.filter(raw_y_mm, kMomentumStepS);
    single_prev_filt_x_ = raw_x_mm;
    single_prev_filt_y_ = raw_y_mm;
    single_prev_time_s_ = client_now_s;
    return;
  }

  const double dt = std::clamp(client_now_s - single_prev_time_s_, 0.001, 0.1);
  const double filt_x = filter_x_.filter(raw_x_mm, dt);
  const double filt_y = filter_y_.filter(raw_y_mm, dt);
  const double fx_mm = filt_x - single_prev_filt_x_;
  const double fy_mm = filt_y - single_prev_filt_y_;
  single_prev_filt_x_ = filt_x;
  single_prev_filt_y_ = filt_y;
  single_prev_time_s_ = client_now_s;

  if (tap_drag_armed_ && !tap_dragging_ &&
      (c.travel_mm >= 0.4 || std::hypot(fx_mm, fy_mm) >= 0.25)) {
    tap_drag_armed_ = false;
    hold_drag_eligible_ = false;
    tap_dragging_ = true;
    set_left_button(true);
  }

  if (std::abs(fx_mm) > 1.0e-6 || std::abs(fy_mm) > 1.0e-6) {
    apply_relative_move_mm(fx_mm, fy_mm, dt);
  }
}

void TrackpadEngine::apply_relative_move_mm(double fx_mm, double fy_mm,
                                            double dt_s) {
  if (sink_ == nullptr) {
    return;
  }
  const double dist_mm = std::hypot(fx_mm, fy_mm);
  const double speed_mm_s = dist_mm / std::max(0.001, dt_s);
  const double gain = pointer_gain_for_speed_mm_s(speed_mm_s);
  const double scale =
      config_.base_counts_per_mm * pointer_speed_multiplier_ * gain;
  rem_x_ += fx_mm * scale;
  rem_y_ += fy_mm * scale;
  const int ix = static_cast<int>(std::trunc(rem_x_));
  const int iy = static_cast<int>(std::trunc(rem_y_));
  if (ix != 0 || iy != 0) {
    rem_x_ -= static_cast<double>(ix);
    rem_y_ -= static_cast<double>(iy);
    sink_->post_mouse_relative(ix, iy);
  }
}

void TrackpadEngine::handle_two_fingers(double now_s) {
  auto it = contacts_.begin();
  const auto& a = it->second;
  ++it;
  const auto& b = it->second;
  const float mid_x = 0.5F * (a.norm_x + b.norm_x);
  const float mid_y = 0.5F * (a.norm_y + b.norm_y);
  const double dist_mm = mm_distance(a.norm_x, a.norm_y, b.norm_x, b.norm_y);

  if (!two_finger_active_) {
    two_finger_active_ = true;
    two_finger_did_scroll_ = false;
    two_finger_pinch_locked_ = false;
    const double join_delta = std::abs(a.start_time_s - b.start_time_s);
    two_finger_tap_eligible_ = join_delta <= kTwoFingerTapJoinWindowS &&
                               a.travel_mm < kTwoFingerTapMaxTravelMm &&
                               b.travel_mm < kTwoFingerTapMaxTravelMm;
    two_start_mid_x_ = mid_x;
    two_start_mid_y_ = mid_y;
    two_prev_mid_x_ = mid_x;
    two_prev_mid_y_ = mid_y;
    two_prev_time_s_ = now_s;
    two_start_dist_mm_ = dist_mm;
    two_prev_dist_mm_ = dist_mm;
    scroll_samples_.clear();
    pinch_rem_ = 0.0;
    return;
  }

  if (a.travel_mm >= kTwoFingerTapMaxTravelMm ||
      b.travel_mm >= kTwoFingerTapMaxTravelMm) {
    two_finger_tap_eligible_ = false;
  }

  const double dt = std::clamp(now_s - two_prev_time_s_, 0.001, 0.1);
  const double dx_mm =
      static_cast<double>(mid_x - two_prev_mid_x_) * active_width_mm_;
  const double dy_mm =
      static_cast<double>(mid_y - two_prev_mid_y_) * active_height_mm_;
  const double total_centroid_mm =
      mm_distance(two_start_mid_x_, two_start_mid_y_, mid_x, mid_y);
  const double total_dist_delta_mm = std::abs(dist_mm - two_start_dist_mm_);
  const double step_dist_delta_mm = dist_mm - two_prev_dist_mm_;

  two_prev_mid_x_ = mid_x;
  two_prev_mid_y_ = mid_y;
  two_prev_dist_mm_ = dist_mm;
  two_prev_time_s_ = now_s;

  if (!two_finger_pinch_locked_ && !two_finger_did_scroll_ &&
      total_dist_delta_mm > kPinchLockDeltaMm &&
      total_dist_delta_mm > total_centroid_mm * 1.15) {
    two_finger_pinch_locked_ = true;
    two_finger_tap_eligible_ = false;
  }

  if (two_finger_pinch_locked_) {
    if (!pinch_ctrl_held_ && sink_ != nullptr) {
      if (!pressed_scancodes_.contains({0x1D, false})) {
        sink_->post_scancode_key(0x1D, false, true);
      }
      pinch_ctrl_held_ = true;
    }
    pinch_rem_ += step_dist_delta_mm * config_.scroll_units_per_mm;
    const int wheel = static_cast<int>(std::trunc(pinch_rem_));
    if (wheel != 0 && sink_ != nullptr) {
      pinch_rem_ -= static_cast<double>(wheel);
      sink_->post_wheel_delta(0, wheel);
    }
    return;
  }

  const double units_x =
      -dx_mm * config_.scroll_units_per_mm * scroll_speed_multiplier_;
  const double units_y =
      dy_mm * config_.scroll_units_per_mm * scroll_speed_multiplier_;
  if (std::hypot(dx_mm, dy_mm) > 0.25 || total_centroid_mm > 1.5) {
    two_finger_did_scroll_ = true;
    two_finger_tap_eligible_ = false;
    emit_scroll_units(units_x, units_y);
    scroll_samples_.push_back(
        ScrollVelocitySample{now_s, units_x / dt, units_y / dt});
    while (!scroll_samples_.empty() &&
           (now_s - scroll_samples_.front().timestamp_s) > kVelocityWindowS) {
      scroll_samples_.pop_front();
    }
  }
}

void TrackpadEngine::handle_multi_fingers(double now_s) {
  if (contacts_.empty()) {
    return;
  }
  double sum_x = 0.0;
  double sum_y = 0.0;
  for (const auto& [id, c] : contacts_) {
    (void)id;
    sum_x += c.norm_x;
    sum_y += c.norm_y;
  }
  const float cx =
      static_cast<float>(sum_x / static_cast<double>(contacts_.size()));
  const float cy =
      static_cast<float>(sum_y / static_cast<double>(contacts_.size()));

  const MultiFingerFrameResult res = multi_finger_router_.update(
      static_cast<int>(contacts_.size()), cx, cy, active_width_mm_,
      active_height_mm_, now_s, suppress_taps_);

  switch (res.action) {
    case MultiFingerActionKind::None:
    case MultiFingerActionKind::CooldownOnly:
      break;
    case MultiFingerActionKind::TriggerShortcut:
      if (sink_ != nullptr) {
        sink_->post_shortcut(res.shortcut);
      }
      break;
    case MultiFingerActionKind::TriggerAltTab:
      send_alt_tab(res.alt_tab_reverse);
      break;
    case MultiFingerActionKind::ThreeFingerDragBegin:
      three_dragging_ = true;
      set_left_button(true);
      if (std::abs(res.drag_dx_mm) > 1.0e-6 ||
          std::abs(res.drag_dy_mm) > 1.0e-6) {
        apply_relative_move_mm(res.drag_dx_mm, res.drag_dy_mm, res.dt_s);
      }
      break;
    case MultiFingerActionKind::ThreeFingerDragMove:
      if (three_dragging_) {
        apply_relative_move_mm(res.drag_dx_mm, res.drag_dy_mm, res.dt_s);
      }
      break;
    case MultiFingerActionKind::ThreeFingerDragEnd:
      if (three_dragging_) {
        set_left_button(false);
        three_dragging_ = false;
      }
      break;
  }
  if (res.entered_cooldown) {
    gesture_cooldown_until_zero_ = true;
  }
}

void TrackpadEngine::emit_scroll_units(double units_x, double units_y) {
  if (sink_ == nullptr) {
    return;
  }
  scroll_rem_x_ += units_x;
  scroll_rem_y_ += units_y;
  const int ix = static_cast<int>(std::trunc(scroll_rem_x_));
  const int iy = static_cast<int>(std::trunc(scroll_rem_y_));
  if (ix != 0 || iy != 0) {
    scroll_rem_x_ -= static_cast<double>(ix);
    scroll_rem_y_ -= static_cast<double>(iy);
    sink_->post_wheel_delta(ix, iy);
  }
}

void TrackpadEngine::launch_momentum(double client_now_s, double host_now_s) {
  double sum_w = 0.0;
  double sum_vx = 0.0;
  double sum_vy = 0.0;
  for (const auto& s : scroll_samples_) {
    const double age = std::max(0.0, client_now_s - s.timestamp_s);
    if (age > kVelocityWindowS) {
      continue;
    }
    const double w = 1.0 + (kVelocityWindowS - age) / kVelocityWindowS;
    sum_w += w;
    sum_vx += w * s.vx_units_s;
    sum_vy += w * s.vy_units_s;
  }
  scroll_samples_.clear();
  if (sum_w <= 0.0) {
    return;
  }
  const double vx = sum_vx / sum_w;
  const double vy = sum_vy / sum_w;
  if (std::hypot(vx, vy) < kMomentumStartThresholdUnitsPerS) {
    return;
  }
  momentum_active_ = true;
  momentum_vx_ = vx;
  momentum_vy_ = vy;
  momentum_last_tick_s_ = host_now_s;
  momentum_step_accum_s_ = 0.0;
}

void TrackpadEngine::stop_momentum() noexcept {
  momentum_active_ = false;
  momentum_vx_ = 0.0;
  momentum_vy_ = 0.0;
  momentum_step_accum_s_ = 0.0;
  scroll_rem_x_ = 0.0;
  scroll_rem_y_ = 0.0;
}

void TrackpadEngine::tick(double now_seconds) {
  if (contacts_.size() == 1 && hold_drag_eligible_ && !hold_dragging_ &&
      !tap_dragging_ && !gesture_cooldown_until_zero_ &&
      (now_seconds - single_down_host_time_s_) >= kHoldDragDelayS &&
      contacts_.begin()->second.travel_mm < kHoldDragMaxTravelMm) {
    hold_drag_eligible_ = false;
    hold_dragging_ = true;
    set_left_button(true);
  }

  if (drag_release_pending_ && now_seconds >= drag_release_deadline_s_) {
    drag_release_pending_ = false;
    drag_release_deadline_s_ = 0.0;
    tap_dragging_ = false;
    set_left_button(false);
  }

  if (!momentum_active_) {
    return;
  }
  if (now_seconds <= momentum_last_tick_s_) {
    return;
  }
  const double elapsed =
      std::min(0.1, now_seconds - momentum_last_tick_s_);
  momentum_last_tick_s_ = now_seconds;
  momentum_step_accum_s_ += elapsed;

  while (momentum_step_accum_s_ >= kMomentumStepS && momentum_active_) {
    momentum_step_accum_s_ -= kMomentumStepS;
    emit_scroll_units(momentum_vx_ * kMomentumStepS,
                      momentum_vy_ * kMomentumStepS);
    momentum_vx_ *= kMomentumDecayPerStep;
    momentum_vy_ *= kMomentumDecayPerStep;
    if (std::hypot(momentum_vx_, momentum_vy_) <
        kMomentumStopThresholdUnitsPerS) {
      stop_momentum();
    }
  }
}

void TrackpadEngine::set_left_button(bool down) {
  if (left_button_held_ == down) {
    return;
  }
  left_button_held_ = down;
  if (sink_ != nullptr) {
    sink_->post_mouse_button(MouseButtonKind::Left, down);
  }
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
  stop_momentum();
  release_pinch_ctrl();

  physical_left_held_ = false;
  physical_right_held_ = false;
  if (left_button_held_) {
    set_left_button(false);
  }
  if (right_button_held_) {
    right_button_held_ = false;
    if (sink_ != nullptr) {
      sink_->post_mouse_button(MouseButtonKind::Right, false);
    }
  }

  contacts_.clear();
  frame_touched_ids_.clear();
  frame_saw_up_or_cancel_ = false;
  has_single_prev_ = false;
  single_contact_id_ = -1;
  two_finger_active_ = false;
  two_finger_tap_eligible_ = false;
  two_finger_did_scroll_ = false;
  two_finger_pinch_locked_ = false;
  pending_two_finger_tap_ = false;
  pending_two_finger_momentum_ = false;
  scroll_samples_.clear();
  multi_finger_router_.reset();
  three_dragging_ = false;
  tap_drag_armed_ = false;
  tap_dragging_ = false;
  drag_release_pending_ = false;
  drag_release_deadline_s_ = 0.0;
  hold_drag_eligible_ = false;
  hold_dragging_ = false;
  gesture_cooldown_until_zero_ = false;
  max_fingers_in_gesture_ = 0;
  max_lifted_travel_in_gesture_mm_ = 0.0;
  rem_x_ = 0.0;
  rem_y_ = 0.0;
  pinch_rem_ = 0.0;
  filter_x_.reset();
  filter_y_.reset();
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
