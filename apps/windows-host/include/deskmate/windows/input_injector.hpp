#pragma once

#include "deskmate/protocol.hpp"
#include "deskmate/session.hpp"
#include "deskmate/windows/multi_finger_gesture.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace deskmate::windows {

class TrackpadEngine;

enum class TouchInputMode {
  NativeTouch,
  VirtualTrackpad,
  CompatibleGestures,
  SingleTouchOnly,
  GameTouch,
};

struct TouchGestureRow {
  std::string fingers;
  std::string description;
};

struct TouchCapabilityStatus {
  bool native_touch_available{};
  bool fallback_active{};
  std::string active_backend_label;
  std::string status_detail;
};

[[nodiscard]] const char* touch_mode_id(TouchInputMode mode) noexcept;
[[nodiscard]] TouchInputMode touch_mode_from_id(const std::string& id) noexcept;
[[nodiscard]] std::string touch_mode_display_name(TouchInputMode mode);
[[nodiscard]] std::string touch_mode_short_label(TouchInputMode mode);
[[nodiscard]] std::string touch_mode_summary_text(TouchInputMode mode);
[[nodiscard]] std::vector<TouchGestureRow> touch_mode_gesture_rows(
    TouchInputMode mode);
[[nodiscard]] std::vector<std::string> touch_mode_trackpad_guidance(
    TouchInputMode mode);
[[nodiscard]] inline bool touch_mode_uses_native_when_available(
    TouchInputMode mode) noexcept {
  return mode == TouchInputMode::NativeTouch;
}
[[nodiscard]] TouchCapabilityStatus describe_touch_capability(
    TouchInputMode mode, bool native_available);

struct InjectorTarget {
  // Virtual desktop bounds in physical pixels. Normalized input is mapped into
  // this rectangle so each device controls only its own extended display.
  int left{};
  int top{};
  int width{1920};
  int height{1200};
};

struct TouchContactSample {
  int id{};
  int screen_x{};
  int screen_y{};
};

struct PenContactSample {
  deskmate::protocol::PenPhase phase{deskmate::protocol::PenPhase::HoverMove};
  int screen_x{};
  int screen_y{};
  std::uint32_t pressure{};  // 0..1024 (Win32 POINTER_PEN_INFO range)
  std::int32_t tilt_x{};     // -90..90 degrees
  std::int32_t tilt_y{};     // -90..90 degrees
  std::uint32_t rotation{};  // 0..359 degrees
  bool in_contact{false};
  bool in_range{false};
  bool barrel{false};
  bool inverted{false};
  bool eraser{false};
};

enum class MouseButtonKind {
  Left,
  Right,
  Middle,
  Back,
  Forward,
};

enum class MouseActionKind {
  Move,
  LeftDown,
  LeftDrag,
  LeftUp,
  RightDown,
  RightUp,
  MiddleDown,
  MiddleUp,
};

struct DesktopRect {
  int left{};
  int top{};
  int width{1920};
  int height{1200};
};

struct SyntheticPoint {
  int x{};
  int y{};
};

// Describes a single Win32 POINTER_TYPE_INFO (PT_PEN) packet produced by the
// synthetic-pointer state machine. Kept platform-neutral so tests on any OS
// can verify Win32 flags, button-change transitions, and coordinate offsets.
struct SyntheticPenFrameSpec {
  std::uint32_t pointer_flags{};
  std::uint32_t pen_flags{};
  std::uint32_t pen_mask{};
  std::uint32_t pressure{};
  std::uint32_t rotation{};
  std::int32_t tilt_x{};
  std::int32_t tilt_y{};
  std::int32_t button_change_type{};
  bool next_in_range{false};
  bool next_in_contact{false};
};

// Translates a primary-relative virtual desktop pixel coordinate (such as
// MONITORINFO.rcMonitor or DXGI DesktopCoordinates) to the virtual-screen
// bounding-box-relative coordinate required by Win32
// InjectSyntheticPointerInput (offset from SM_XVIRTUALSCREEN / SM_YVIRTUALSCREEN).
[[nodiscard]] SyntheticPoint to_synthetic_pointer_pixel(
    int screen_x, int screen_y, const DesktopRect& virtual_bounds) noexcept;

[[nodiscard]] bool virtual_bounds_changed(const DesktopRect& prev,
                                          const DesktopRect& curr) noexcept;

struct SyntheticTouchFrameItem {
  std::uint32_t pointer_id{};
  std::uint32_t pointer_flags{};
  std::int32_t button_change_type{};
  int x{};
  int y{};
  int contact_left{};
  int contact_top{};
  int contact_right{};
  int contact_bottom{};
};

[[nodiscard]] std::vector<SyntheticTouchFrameItem> plan_synthetic_touch_frame(
    const std::map<int, TouchContactSample>& prev_contacts,
    const std::vector<TouchContactSample>& next_contacts,
    int& primary_contact_id, const DesktopRect& virtual_bounds,
    bool canceled = false);

[[nodiscard]] std::vector<SyntheticPenFrameSpec> plan_synthetic_pen_frames(
    bool prev_in_range, bool prev_in_contact, const PenContactSample& sample);

// ShortcutKey is defined in multi_finger_gesture.hpp.

struct UipiSignalCallbacks {
  bool self_elevated{false};
  std::function<bool(std::int64_t now_ms)> should_probe_target;
  std::function<void(const std::string& target_name, std::int64_t now_ms)>
      on_blocked;
  std::function<void(std::int64_t now_ms)> on_normal_input;
};

// Platform sink abstraction so the 4-mode touch state machine can be exercised
// deterministically on any host without calling Win32 SendInput.
class TouchInputSink {
 public:
  virtual ~TouchInputSink() = default;

  virtual void warp_cursor(int x, int y) = 0;
  [[nodiscard]] virtual bool current_cursor_location(int& x, int& y) = 0;
  virtual bool post_mouse(MouseActionKind action, int x, int y) = 0;
  virtual bool post_scroll(int x, int y, int delta_x, int delta_y) = 0;
  virtual bool post_shortcut(ShortcutKey shortcut) = 0;
  virtual bool post_key(std::uint32_t keycode, bool down) = 0;
  virtual bool post_mouse_relative(int dx, int dy) {
    (void)dx;
    (void)dy;
    return false;
  }
  virtual bool post_mouse_button(MouseButtonKind button, bool down) {
    (void)button;
    (void)down;
    return false;
  }
  virtual bool post_wheel_delta(int delta_x, int delta_y) {
    return post_scroll(0, 0, delta_x, delta_y);
  }
  virtual bool post_scancode_key(std::uint16_t scancode, bool extended,
                                 bool down) {
    (void)scancode;
    (void)extended;
    (void)down;
    return false;
  }
  virtual bool post_vk_key(std::uint16_t vk, bool down) {
    return post_key(static_cast<std::uint32_t>(vk), down);
  }
  [[nodiscard]] virtual DesktopRect desktop_union_bounds(
      const InjectorTarget& fallback) = 0;
  [[nodiscard]] virtual DesktopRect primary_screen_bounds(
      const InjectorTarget& fallback) {
    return desktop_union_bounds(fallback);
  }
  [[nodiscard]] virtual bool native_touch_available() const = 0;
  virtual bool send_native_touch(
      const std::vector<TouchContactSample>& contacts) = 0;
  virtual void reset_native_touch() = 0;
  [[nodiscard]] virtual bool pen_injection_available() const { return false; }
  virtual bool send_pen_input(const PenContactSample& sample) {
    (void)sample;
    return false;
  }
  virtual void reset_pen_input() {}
  virtual void notify_display_topology_changed() {}
  virtual void set_uipi_callbacks(UipiSignalCallbacks callbacks) {
    (void)callbacks;
  }
};

[[nodiscard]] std::unique_ptr<TouchInputSink> make_win32_touch_sink();
[[nodiscard]] std::vector<std::uint16_t> utf8_to_utf16_code_units(
    std::string_view utf8);
[[nodiscard]] bool inject_text_input(std::string_view utf8);

// Dispatches mixed ordered input/text and pen batches in FIFO order while
// re-evaluating `can_inject_now()` immediately before every single item.
template <typename CanInjectFn, typename InjectInputFn, typename InjectTextFn,
          typename InjectPenFn>
bool dispatch_ordered_input_and_pen_batch(
    const std::vector<deskmate::protocol::OrderedHostInputItem>& ordered_batch,
    const std::vector<deskmate::protocol::PenInputEvent>& pen_batch,
    CanInjectFn&& can_inject_now, InjectInputFn&& inject_input,
    InjectTextFn&& inject_text, InjectPenFn&& inject_pen) {
  bool injected_pointer = false;
  std::size_t ord_idx = 0;
  std::size_t pen_idx = 0;
  while (ord_idx < ordered_batch.size() && pen_idx < pen_batch.size()) {
    if (!can_inject_now()) {
      return injected_pointer;
    }
    if (ordered_batch[ord_idx].is_text) {
      inject_text(ordered_batch[ord_idx++].text.text);
    } else if (ordered_batch[ord_idx].input.timestamp_us <=
               pen_batch[pen_idx].timestamp_us) {
      inject_input(ordered_batch[ord_idx++].input);
      injected_pointer = true;
    } else {
      inject_pen(pen_batch[pen_idx++]);
      injected_pointer = true;
    }
  }
  while (ord_idx < ordered_batch.size()) {
    if (!can_inject_now()) {
      return injected_pointer;
    }
    const auto& item = ordered_batch[ord_idx++];
    if (item.is_text) {
      inject_text(item.text.text);
    } else {
      inject_input(item.input);
      injected_pointer = true;
    }
  }
  while (pen_idx < pen_batch.size()) {
    if (!can_inject_now()) {
      return injected_pointer;
    }
    inject_pen(pen_batch[pen_idx++]);
    injected_pointer = true;
  }
  return injected_pointer;
}

// Translates normalized client touch/scroll/key events into Windows input via
// the 4 selectable interaction modes (Compatible Gestures, Single-Touch Only,
// Virtual Trackpad, and Native Screen Touch via InitializeTouchInjection).
class InputInjector {
 public:
  explicit InputInjector(InjectorTarget target = {},
                         TouchInputSink* custom_sink = nullptr,
                         TouchInputMode mode = TouchInputMode::CompatibleGestures);
  ~InputInjector();

  InputInjector(const InputInjector&) = delete;
  InputInjector& operator=(const InputInjector&) = delete;

  void set_target(InjectorTarget target);
  [[nodiscard]] const InjectorTarget& target() const { return target_; }

  void set_mode(TouchInputMode mode);
  [[nodiscard]] TouchInputMode mode() const { return mode_; }
  void set_multi_finger_gesture_mode(MultiFingerGestureMode mode);
  [[nodiscard]] MultiFingerGestureMode multi_finger_gesture_mode() const noexcept {
    return multi_finger_gesture_mode_;
  }
  void set_game_touch_multi_finger_gestures(bool enabled);
  [[nodiscard]] bool game_touch_multi_finger_gestures() const noexcept {
    return game_touch_multi_finger_gestures_;
  }
  void set_drawing_tablet_mode(bool enabled);
  [[nodiscard]] bool drawing_tablet_mode() const { return drawing_tablet_mode_; }
  void set_pointer_speed_gain(double gain);
  [[nodiscard]] double pointer_speed_gain() const noexcept {
    return pointer_speed_gain_;
  }
  [[nodiscard]] std::uint8_t pressed_mouse_button_mask() const noexcept {
    return pressed_mouse_buttons_;
  }
  [[nodiscard]] TouchCapabilityStatus capability_status() const;
  [[nodiscard]] bool pen_injection_available() const;

  bool inject(const deskmate::protocol::InputEvent& event,
              double now_seconds = -1.0);
  bool inject_pen(const deskmate::protocol::PenInputEvent& event,
                  double now_seconds = -1.0);
  void tick(double now_seconds = -1.0);
  void reset();
  void notify_display_topology_changed();
  void set_uipi_callbacks(UipiSignalCallbacks callbacks);

  [[nodiscard]] bool has_active_momentum() const;
  [[nodiscard]] bool has_pending_release() const noexcept {
    return pending_game_release_ || pending_game_right_release_ ||
           (mode_ == TouchInputMode::GameTouch && has_pending_single_);
  }
  [[nodiscard]] bool primary_down() const;
  [[nodiscard]] std::uint64_t injected_events() const { return injected_; }
  [[nodiscard]] std::uint64_t dropped_events() const { return dropped_; }

 private:
  struct ActiveContact {
    int id{};
    float norm_x{};
    float norm_y{};
    float down_x{};
    float down_y{};
    double down_time{};
    double last_update_time{};
    float last_norm_x{};
    float last_norm_y{};
  };

  struct PendingSinglePress {
    int id{};
    int start_x{};
    int start_y{};
    float start_norm_x{};
    float start_norm_y{};
    double start_time{};
    bool moved_exceeds_tap{};
  };

  bool process_legacy(const deskmate::protocol::InputEvent& event, double now);
  bool handle_external_mouse(const deskmate::protocol::InputEvent& event);
  void release_all_external_mouse_buttons();
  [[nodiscard]] DesktopRect resolve_mouse_target_bounds(
      bool prefer_primary_screen) const;
  void map_point_in_rect(float nx, float ny, const DesktopRect& rect, int& x,
                         int& y) const;
  bool evaluate_frame(double now);
  bool dispatch_native_touch();
  bool evaluate_canvas_touch_fallback(double now);
  bool evaluate_relative_trackpad(double now);
  bool evaluate_compatible_gestures(double now);
  bool evaluate_single_touch_only(double now);
  bool evaluate_game_touch(double now);
  bool handle_two_finger_frame(bool use_trackpad_cursor, double now);
  bool handle_multi_finger_swipe(int count, double now);
  void end_multi_finger_drag_if_active();
  void commit_single_press_if_needed(double now);
  void commit_game_single_press(double now);
  void flush_pending_game_release();
  void start_game_right_click(int x, int y, double now);
  void flush_pending_game_right_release();
  void perform_left_click(int x, int y, double now);
  void perform_right_click(int x, int y);
  void perform_middle_click(int x, int y);
  void reset_touch_state_only(bool release_keys = true);
  void release_residual_single_finger_press();
  void release_sink_button_and_touch_locked();
  void release_latched_left_drag();
  void release_single_drag_if_active();
  void release_canvas_pinch_ctrl();
  void release_pen_contact_if_down();
  void reset_gesture_tracking_only();
  [[nodiscard]] bool is_pen_palm_protected(double now) const noexcept;
  void current_trackpad_cursor(int& x, int& y);
  void map_point(float nx, float ny, int& x, int& y) const;
  void clamp_to_rect(int& x, int& y, const DesktopRect& rect) const;

  InjectorTarget target_;
  std::unique_ptr<TouchInputSink> owned_sink_;
  TouchInputSink* sink_{};
  std::unique_ptr<TrackpadEngine> trackpad_;
  TouchInputMode mode_{TouchInputMode::CompatibleGestures};
  MultiFingerGestureMode multi_finger_gesture_mode_{
      MultiFingerGestureMode::ThreeOrFourFingers};
  bool game_touch_multi_finger_gestures_{false};
  MultiFingerGestureRouter multi_finger_router_;

  std::map<int, ActiveContact> contacts_;
  std::vector<int> frame_touched_ids_;
  bool frame_saw_up_or_cancel_{false};
  int primary_id_{-1};
  int max_fingers_in_gesture_{0};
  bool gesture_cooldown_until_zero_{false};

  double game_press_down_time_{0.0};
  int game_press_x_{0};
  int game_press_y_{0};
  bool pending_game_release_{false};
  double pending_game_release_time_{0.0};
  int pending_game_release_x_{0};
  int pending_game_release_y_{0};
  bool pending_game_right_release_{false};
  double pending_game_right_release_time_{0.0};
  int pending_game_right_release_x_{0};
  int pending_game_right_release_y_{0};

  bool has_last_cursor_{false};
  int last_cursor_x_{};
  int last_cursor_y_{};

  bool has_pending_single_{false};
  PendingSinglePress pending_single_{};
  bool single_dragging_{false};
  bool trackpad_latch_dragging_{false};
  bool has_trackpad_cursor_{false};
  int trackpad_cursor_x_{};
  int trackpad_cursor_y_{};
  bool has_trackpad_last_norm_{false};
  float trackpad_last_norm_x_{};
  float trackpad_last_norm_y_{};

  bool two_finger_active_{false};
  double two_finger_start_time_{};
  float two_finger_start_mid_x_{};
  float two_finger_start_mid_y_{};
  float two_finger_prev_mid_x_{};
  float two_finger_prev_mid_y_{};
  double two_finger_start_dist_px_{};
  float two_finger_pinch_ref_dist_norm_{};
  bool two_finger_locked_pinch_{false};
  bool two_finger_did_scroll_{false};

  double scroll_rem_x_{0.0};
  double scroll_rem_y_{0.0};

  bool multi_swipe_active_{false};
  bool multi_finger_dragging_{false};

  bool native_touch_active_{false};
  bool canvas_touch_active_{false};
  bool canvas_touch_fallback_active_{false};
  bool canvas_pinch_ctrl_held_{false};
  double canvas_prev_dist_px_{0.0};
  double canvas_zoom_rem_{0.0};
  bool drawing_tablet_mode_{false};
  bool pen_active_{false};
  bool pen_in_proximity_{false};
  bool pen_contact_down_{false};
  bool has_pen_last_inactive_{false};
  double pen_last_inactive_time_{0.0};

  // Legacy non-multitouch wire fallback state.
  bool primary_down_{false};
  std::uint8_t primary_pointer_{0xFFU};
  // External mouse state (InputKind::Mouse).
  double pointer_speed_gain_{1.0};
  double mouse_rel_rem_x_{0.0};
  double mouse_rel_rem_y_{0.0};
  double mouse_scroll_rem_x_{0.0};
  double mouse_scroll_rem_y_{0.0};
  std::uint8_t pressed_mouse_buttons_{0};
  std::uint64_t injected_{};
  std::uint64_t dropped_{};
};

}  // namespace deskmate::windows
