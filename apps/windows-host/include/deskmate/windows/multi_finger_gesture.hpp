#pragma once

#include <memory>
#include <string>

struct DmMultiFingerRouter;

namespace deskmate::windows {

enum class ShortcutKey {
  ZoomIn,         // Ctrl + '='
  ZoomOut,        // Ctrl + '-'
  PrevDesktop,    // Ctrl + Win + Left
  NextDesktop,    // Ctrl + Win + Right
  TaskView,       // Win + Tab
  ShowDesktop,    // Win + D
};

enum class MultiFingerGestureMode {
  ThreeOrFourFingers = 0,
  ThreeFingers = 1,
  FourFingers = 2,
};

[[nodiscard]] const char* multi_finger_gesture_mode_id(
    MultiFingerGestureMode mode) noexcept;
[[nodiscard]] MultiFingerGestureMode multi_finger_gesture_mode_from_id(
    const std::string& id) noexcept;
[[nodiscard]] std::string multi_finger_gesture_mode_label(
    MultiFingerGestureMode mode);

struct MultiFingerGestureConfig {
  MultiFingerGestureMode mode{MultiFingerGestureMode::ThreeOrFourFingers};
  bool enable_three_finger_drag{false};
  bool enable_three_finger_tap{false};
  bool three_finger_alt_tab{false};
  bool use_physical_mm{false};
  bool invert_horizontal_desktop_swipe{true};
  double stabilization_window_s{0.045};
  float norm_swipe_threshold{0.055F};
  double mm_vertical_threshold{18.0};
  double mm_horizontal_threshold{22.0};
  double mm_drag_start_threshold{2.0};
  float norm_drag_start_threshold{0.008F};
};

enum class MultiFingerActionKind {
  None = 0,
  CooldownOnly,
  TriggerShortcut,
  TriggerAltTab,
  ThreeFingerDragBegin,
  ThreeFingerDragMove,
  ThreeFingerDragEnd,
  ThreeFingerTap,
};

struct MultiFingerFrameResult {
  MultiFingerActionKind action{MultiFingerActionKind::None};
  ShortcutKey shortcut{ShortcutKey::TaskView};
  bool alt_tab_reverse{false};
  double drag_dx_mm{0.0};
  double drag_dy_mm{0.0};
  float drag_dx_norm{0.0F};
  float drag_dy_norm{0.0F};
  double dt_s{0.0};
  bool entered_cooldown{false};
};

// Shared pure state machine for 3-finger / 4-finger system gestures and
// 3-finger drag across all Windows display touch modes and TrackpadEngine.
// Backed by desktop-core (Rust) over the C-ABI with an RAII handle.
class MultiFingerGestureRouter {
 public:
  explicit MultiFingerGestureRouter(MultiFingerGestureConfig config = {}) noexcept;
  ~MultiFingerGestureRouter() noexcept;

  MultiFingerGestureRouter(const MultiFingerGestureRouter&) = delete;
  MultiFingerGestureRouter& operator=(const MultiFingerGestureRouter&) = delete;
  MultiFingerGestureRouter(MultiFingerGestureRouter&& other) noexcept;
  MultiFingerGestureRouter& operator=(MultiFingerGestureRouter&& other) noexcept;

  void set_config(MultiFingerGestureConfig config) noexcept;
  [[nodiscard]] const MultiFingerGestureConfig& config() const noexcept {
    return config_;
  }
  void set_mode(MultiFingerGestureMode mode) noexcept;
  [[nodiscard]] MultiFingerGestureMode mode() const noexcept {
    return config_.mode;
  }
  void set_three_finger_drag(bool enabled) noexcept;
  void set_three_finger_tap(bool enabled) noexcept;
  void set_three_finger_alt_tab(bool enabled) noexcept;

  // Returns true when NativeTouch should relinquish kernel PT_TOUCH contacts
  // and hand the multi-finger gesture to this router.
  [[nodiscard]] bool should_intercept_native_touch(int finger_count) const noexcept;

  // Processes a frame with `finger_count >= 3`.
  [[nodiscard]] MultiFingerFrameResult update(int finger_count,
                                              float centroid_x,
                                              float centroid_y,
                                              double width_mm,
                                              double height_mm,
                                              double now_s,
                                              bool suppressed = false) noexcept;

  // Called when contact count drops below 3 (or 0) so an active 3-finger drag
  // ends cleanly without stuck mouse buttons.
  [[nodiscard]] MultiFingerFrameResult end_or_drop(int remaining_fingers) noexcept;

  void reset() noexcept;

  [[nodiscard]] bool active() const noexcept;
  [[nodiscard]] bool dragging() const noexcept;
  [[nodiscard]] bool in_cooldown() const noexcept;
  [[nodiscard]] bool triggered() const noexcept { return triggered_; }
  [[nodiscard]] int active_finger_count() const noexcept {
    return active_finger_count_;
  }

 private:
  struct HandleDeleter {
    void operator()(DmMultiFingerRouter* ptr) const noexcept;
  };

  MultiFingerGestureConfig config_{};
  std::unique_ptr<DmMultiFingerRouter, HandleDeleter> handle_;
  bool triggered_{false};
  int active_finger_count_{0};
};

}  // namespace deskmate::windows