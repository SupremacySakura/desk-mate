#pragma once

#include "deskmate/protocol.hpp"
#include "deskmate/windows/input_injector.hpp"

#include <cstdint>
#include <memory>
#include <set>
#include <utility>

struct DmTrackpadEngine;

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
// Backed by desktop-core (Rust) over the C-ABI with an RAII handle.
// Consumes `kInputFlagTrackpadSurface` multitouch frames and `InputKind::Key`
// USB HID Usage ID events, emitting relative SendInput events, smooth
// sub-120 wheel scroll with 120Hz inertia + instant brake, multi-finger
// gestures, scan-code keys, and leak-free ReleaseAll safety cleanup.
class TrackpadEngine {
 public:
  explicit TrackpadEngine(TouchInputSink* sink = nullptr,
                          TrackpadEngineConfig config = {});
  ~TrackpadEngine() noexcept;

  TrackpadEngine(const TrackpadEngine&) = delete;
  TrackpadEngine& operator=(const TrackpadEngine&) = delete;
  TrackpadEngine(TrackpadEngine&& other) noexcept;
  TrackpadEngine& operator=(TrackpadEngine&& other) noexcept;

  void set_sink(TouchInputSink* sink) noexcept { sink_ = sink; }
  void set_config(TrackpadEngineConfig config);
  void set_multi_finger_gesture_mode(MultiFingerGestureMode mode) noexcept;
  [[nodiscard]] MultiFingerGestureMode multi_finger_gesture_mode() const noexcept {
    return gesture_mode_;
  }
  void set_surface_width_mm(double width_mm) noexcept;
  void set_suppress_taps(bool suppress) noexcept;
  [[nodiscard]] const TrackpadEngineConfig& config() const noexcept {
    return config_;
  }

  bool process_event(const deskmate::protocol::InputEvent& event,
                     double fallback_now_seconds);
  void tick(double now_seconds);
  void reset_touch_only();
  void release_all();

  [[nodiscard]] bool has_active_momentum() const noexcept;
  [[nodiscard]] bool has_active_touch_or_momentum() const noexcept;
  [[nodiscard]] bool left_button_held() const noexcept {
    return left_button_held_;
  }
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
  [[nodiscard]] static double pointer_gain_for_speed_mm_s(
      double speed_mm_s) noexcept;

 private:
  struct HandleDeleter {
    void operator()(DmTrackpadEngine* ptr) const noexcept;
  };

  bool handle_key_event(const deskmate::protocol::InputEvent& event);
  void sync_engine_config() noexcept;
  void dispatch_shortcut(int shortcut_code);
  void release_pinch_ctrl();
  void release_modifier_by_bit(std::uint16_t mod_bit);
  void send_alt_tab(bool reverse);

  TouchInputSink* sink_{};
  TrackpadEngineConfig config_{};
  MultiFingerGestureMode gesture_mode_{
      MultiFingerGestureMode::ThreeOrFourFingers};
  double surface_width_mm_{120.0};
  bool suppress_taps_{false};
  bool left_button_held_{false};
  bool right_button_held_{false};
  bool pinch_ctrl_held_{false};

  std::unique_ptr<DmTrackpadEngine, HandleDeleter> handle_;

  // Keyboard pressed state + modifier snapshot healing.
  std::set<std::pair<std::uint16_t, bool>> pressed_scancodes_;
  std::set<std::uint16_t> pressed_consumer_vks_;
  std::uint16_t held_mod_mask_{0};
};

}  // namespace deskmate::windows