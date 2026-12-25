#pragma once

#include "deskmate/protocol.hpp"
#include "deskmate/windows/input_injector.hpp"

#include <array>
#include <cstdint>
#include <deque>
#include <map>
#include <set>
#include <utility>
#include <vector>

namespace deskmate::windows {

struct WindowsScanCode {
  std::uint16_t scancode{};
  bool extended{false};
};

// Maps USB HID Usage ID (Page 0x07 Keyboard/Keypad) to a Windows Set-1
// hardware scan code + extended-key bit. Returns `{0, false}` if unmapped.
[[nodiscard]] WindowsScanCode hid_usage_to_windows_scancode(
    std::uint32_t hid_usage) noexcept;

// Maps USB HID Usage ID (Page 0x0C Consumer) to a Windows Virtual-Key code.
// Returns 0 if unmapped.
[[nodiscard]] std::uint16_t hid_consumer_to_windows_vk(
    std::uint32_t consumer_usage) noexcept;

// One-Euro low-pass filter with adaptive derivative cutoff for jitter-free
// trackpad velocity/position smoothing.
class OneEuroFilter1D {
 public:
  OneEuroFilter1D(double min_cutoff = 12.0, double beta = 0.35,
                  double d_cutoff = 1.0) noexcept
      : min_cutoff_(min_cutoff), beta_(beta), d_cutoff_(d_cutoff) {}

  void reset() noexcept;
  [[nodiscard]] double filter(double value, double dt_seconds) noexcept;

 private:
  [[nodiscard]] static double alpha(double cutoff_hz, double dt_seconds) noexcept;

  double min_cutoff_{12.0};
  double beta_{0.35};
  double d_cutoff_{1.0};
  bool initialized_{false};
  double prev_raw_{0.0};
  double prev_hat_{0.0};
  double prev_dhat_{0.0};
};

struct TrackpadEngineConfig {
  double width_mm{120.0};
  double height_mm{72.0};
  double one_euro_min_cutoff{12.0};
  double one_euro_beta{0.35};
  double one_euro_d_cutoff{1.0};
  double base_counts_per_mm{6.5};
  double scroll_units_per_mm{18.0};
  bool three_finger_drag{false};
  bool three_finger_alt_tab{false};
};

// Pure user-mode trackpad physics engine & HID keyboard state tracker.
// Consumes `kInputFlagTrackpadSurface` multitouch frames and `InputKind::Key`
// USB HID Usage ID events, emitting relative SendInput events, smooth
// sub-120 wheel scroll with 120Hz inertia + instant brake, multi-finger
// gestures, scan-code keys, and leak-free ReleaseAll safety cleanup.
class TrackpadEngine {
 public:
  explicit TrackpadEngine(TouchInputSink* sink = nullptr,
                          TrackpadEngineConfig config = {});

  void set_sink(TouchInputSink* sink) noexcept { sink_ = sink; }
  void set_config(TrackpadEngineConfig config);
  void set_multi_finger_gesture_mode(MultiFingerGestureMode mode) noexcept;
  [[nodiscard]] MultiFingerGestureMode multi_finger_gesture_mode() const noexcept {
    return multi_finger_router_.mode();
  }
  void set_surface_width_mm(double width_mm) noexcept {
    surface_width_mm_ = std::max(40.0, width_mm);
  }
  void set_suppress_taps(bool suppress) noexcept { suppress_taps_ = suppress; }
  [[nodiscard]] const TrackpadEngineConfig& config() const noexcept {
    return config_;
  }

  bool process_event(const deskmate::protocol::InputEvent& event,
                     double fallback_now_seconds);
  void tick(double now_seconds);
  void reset_touch_only();
  void release_all();

  [[nodiscard]] bool has_active_momentum() const noexcept {
    return momentum_active_ || drag_release_pending_;
  }
  [[nodiscard]] bool has_active_touch_or_momentum() const noexcept {
    return !contacts_.empty() || two_finger_did_scroll_ ||
           two_finger_pinch_locked_ || pinch_ctrl_held_ || left_button_held_ ||
           right_button_held_ || momentum_active_ || drag_release_pending_ ||
           multi_finger_router_.active();
  }
  [[nodiscard]] bool left_button_held() const noexcept { return left_button_held_; }
  [[nodiscard]] bool right_button_held() const noexcept {
    return right_button_held_;
  }
  [[nodiscard]] bool is_ctrl_held() const noexcept {
    return pressed_scancodes_.contains({0x1D, false}) ||
           pressed_scancodes_.contains({0x1D, true});
  }
  [[nodiscard]] std::size_t pressed_key_count() const noexcept {
    return pressed_scancodes_.size() + pressed_consumer_vks_.size();
  }

  // Exposed for deterministic verification in unit tests.
  [[nodiscard]] static double pointer_gain_for_speed_mm_s(double speed_mm_s) noexcept;

 private:
  struct ContactState {
    int id{};
    float norm_x{};
    float norm_y{};
    float start_x{};
    float start_y{};
    double start_time_s{};
    double travel_mm{0.0};
  };

  struct ScrollVelocitySample {
    double timestamp_s{};
    double vx_units_s{};
    double vy_units_s{};
  };

  bool handle_key_event(const deskmate::protocol::InputEvent& event);
  bool evaluate_frame(double client_now_s, double host_now_s);
  void handle_zero_contacts(double client_now_s, double host_now_s);
  void handle_one_finger(double client_now_s, double host_now_s);
  void handle_two_fingers(double client_now_s);
  void handle_multi_fingers(double client_now_s);
  void sync_multi_finger_router_config() noexcept;

  void apply_relative_move_mm(double fx_mm, double fy_mm, double dt_s);
  void emit_scroll_units(double units_x, double units_y);
  void launch_momentum(double client_now_s, double host_now_s);
  void stop_momentum() noexcept;

  void set_left_button(bool down);
  void release_pinch_ctrl();
  void release_modifier_by_bit(std::uint16_t mod_bit);
  void send_alt_tab(bool reverse);

  [[nodiscard]] double compute_event_time_seconds(
      const deskmate::protocol::InputEvent& event,
      double fallback_now_seconds) noexcept;
  [[nodiscard]] double mm_distance(float x1, float y1, float x2,
                                     float y2) const noexcept;
  void update_aspect_if_present(float dx_field) noexcept;

  TouchInputSink* sink_{};
  TrackpadEngineConfig config_{};
  double surface_width_mm_{120.0};
  double active_width_mm_{120.0};
  double active_height_mm_{72.0};
  double pointer_speed_multiplier_{1.8};
  double scroll_speed_multiplier_{1.0};
  bool suppress_taps_{false};

  // Multi-touch contacts on the trackpad surface.
  std::map<int, ContactState> contacts_;
  std::vector<int> frame_touched_ids_;
  bool frame_saw_up_or_cancel_{false};
  int max_fingers_in_gesture_{0};
  double max_lifted_travel_in_gesture_mm_{0.0};
  double gesture_start_time_s_{0.0};
  bool gesture_cooldown_until_zero_{false};

  // Single-finger move + tap / tap-and-drag state.
  OneEuroFilter1D filter_x_;
  OneEuroFilter1D filter_y_;
  bool has_single_prev_{false};
  int single_contact_id_{-1};
  double single_prev_filt_x_{0.0};
  double single_prev_filt_y_{0.0};
  double single_prev_time_s_{0.0};
  double rem_x_{0.0};
  double rem_y_{0.0};

  double recent_tap_up_time_s_{-10.0};
  bool tap_drag_armed_{false};
  bool tap_dragging_{false};
  bool drag_release_pending_{false};
  double drag_release_deadline_s_{0.0};
  double single_down_host_time_s_{0.0};
  bool hold_drag_eligible_{false};
  bool hold_dragging_{false};
  bool physical_left_held_{false};
  bool physical_right_held_{false};
  bool left_button_held_{false};
  bool right_button_held_{false};

  // Two-finger tap / scroll / pinch + 120Hz inertia state.
  bool two_finger_active_{false};
  bool two_finger_tap_eligible_{false};
  bool two_finger_did_scroll_{false};
  bool two_finger_pinch_locked_{false};
  bool pending_two_finger_tap_{false};
  bool pending_two_finger_momentum_{false};
  bool pinch_ctrl_held_{false};
  float two_prev_mid_x_{0.0F};
  float two_prev_mid_y_{0.0F};
  double two_prev_time_s_{0.0};
  double two_start_dist_mm_{0.0};
  double two_prev_dist_mm_{0.0};
  float two_start_mid_x_{0.0F};
  float two_start_mid_y_{0.0F};
  double scroll_rem_x_{0.0};
  double scroll_rem_y_{0.0};
  double pinch_rem_{0.0};
  std::deque<ScrollVelocitySample> scroll_samples_;

  bool momentum_active_{false};
  double momentum_vx_{0.0};
  double momentum_vy_{0.0};
  double momentum_last_tick_s_{0.0};
  double momentum_step_accum_s_{0.0};

  // Unified 3/4-finger drag and system shortcut state.
  MultiFingerGestureRouter multi_finger_router_;
  bool three_dragging_{false};

  // Client timestamp synchronization.
  std::uint64_t last_client_ts_us_{0};
  double last_ts_seconds_{0.0};

  // Keyboard pressed state + modifier snapshot healing.
  std::set<std::pair<std::uint16_t, bool>> pressed_scancodes_;
  std::set<std::uint16_t> pressed_consumer_vks_;
  std::uint16_t held_mod_mask_{0};
};

}  // namespace deskmate::windows
