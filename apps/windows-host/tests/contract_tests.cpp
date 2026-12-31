#include "../src/capture_encoder_async.hpp"
#include "../src/touchbar_lyrics.hpp"
#include "../src/json_dom.hpp"
#include "deskmate/clock.hpp"
#include "deskmate/lan_policy.hpp"
#include "deskmate/platform/aoa.hpp"
#include "deskmate/platform/clipboard_sync.hpp"
#include "deskmate/platform/connection_diagnostics.hpp"
#include "deskmate/platform/session_profile.hpp"
#include "deskmate/platform/update_manifest.hpp"
#include "deskmate/platform/utf8_path.hpp"
#include "deskmate/windows/aoa_links.hpp"
#include "deskmate/windows/audio_capture.hpp"
#include "deskmate/windows/capture_encoder.hpp"
#include "deskmate/windows/capture_sync_worker.hpp"
#include "deskmate/windows/color_convert.hpp"
#include "deskmate/windows/display_path_planner.hpp"
#include "deskmate/windows/display_topology.hpp"
#include "deskmate/windows/host_controller.hpp"
#include "deskmate/windows/host_session.hpp"
#include "deskmate/windows/host_state.hpp"
#include "deskmate/windows/input_injector.hpp"
#include "deskmate/windows/lan_link_transport.hpp"
#include "deskmate/windows/qr_encoder.hpp"
#include "deskmate/windows/studio_ui_model.hpp"
#include "deskmate/windows/touchbar_coordinator.hpp"
#include "deskmate/windows/trackpad_engine.hpp"
#include "deskmate/windows/libusb_aoa.hpp"
#include "deskmate/windows/uipi_guard.hpp"
#include "deskmate/windows/updater.hpp"
#include "deskmate/windows/usb_onboarding.hpp"
#include "deskmate/windows/virtual_display.hpp"
#include "deskmate/windows/virtual_mic.hpp"
#include "deskmate/windows/window_snapback.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <future>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <dxgi.h>
#include <wrl/client.h>
#endif

namespace deskmate::windows {

struct VirtualDisplayManagerTestAccess {
  using DriverHooks = VirtualDisplayManager::DriverHooks;

  static void use_driver(VirtualDisplayManager& manager, const DriverHooks& hooks) {
    manager.owned_driver_hooks_ = hooks;
    manager.driver_hooks_ = &*manager.owned_driver_hooks_;
  }

  static int mtt_display_count(const VirtualDisplayManager& manager) {
    std::lock_guard lock(manager.mutex_);
    return manager.mtt_managed_count_;
  }

  // Must only be called from a DriverHooks callback while manager.mutex_ is
  // already held (e.g., add_parsec) to deterministically simulate an exiting
  // keepalive thread created by a concurrent destroy_display().
  static void inject_exiting_keepalive_locked(VirtualDisplayManager& manager,
                                              std::thread exiting_thread) {
    manager.keepalive_stop_.store(true, std::memory_order_release);
    manager.keepalive_thread_ = std::move(exiting_thread);
  }

  static bool keepalive_thread_joinable(const VirtualDisplayManager& manager) {
    std::lock_guard lock(manager.mutex_);
    return manager.keepalive_thread_.joinable();
  }
};

#ifndef _WIN32
struct HostControllerDisplayTestAccess {
  using Channel = HostController::LinkChannel;
  using Operations = HostController::DisplayOperations;
  using MicAcquireResult = HostController::MicAcquireResult;

  static void setup(HostController& controller, Operations ops,
                    const VirtualDisplayManagerTestAccess::DriverHooks& driver) {
    controller.display_operations_ = std::move(ops);
    controller.auto_virtual_display_ = true;
    VirtualDisplayManagerTestAccess::use_driver(controller.vdd_, driver);
  }

  static void add(HostController& controller, const std::shared_ptr<Channel>& ch) {
    controller.channels_.emplace(ch->link_id, ch);
  }

  static void sync_transports(HostController& controller) {
    controller.sync_lan_silence_states();
  }

  static void sync(HostController& controller, const std::shared_ptr<Channel>& ch) {
    ch->capture_force_restart.store(true);
    controller.ensure_capture_for_channel(ch);
  }

  static void sync_natural(HostController& controller,
                           const std::shared_ptr<Channel>& ch) {
    controller.ensure_capture_for_channel(ch);
  }

  static void clear_retry_after(const std::shared_ptr<Channel>& ch) {
    ch->retry_after = {};
    ch->retry_after_ns.store(0, std::memory_order_release);
  }

  static VirtualDisplayManager& vdd(HostController& controller) {
    return controller.vdd_;
  }

  static VirtualMicOutput& virtual_mic(HostController& controller) {
    return controller.virtual_mic_;
  }

  static void set_manual_selection(HostController& controller,
                                   const MonitorInfo& monitor) {
    controller.auto_virtual_display_ = false;
    controller.selected_monitor_ = monitor.handle;
    controller.manual_monitor_selection_ = monitor;
  }

  static HostController::MicAcquireResult acquire_mic(
      HostController& controller, const std::shared_ptr<Channel>& ch,
      const deskmate::protocol::MicControlMessage& msg) {
    return controller.acquire_mic_ownership_for_link(ch, msg, true);
  }

  static void release_mic(HostController& controller,
                          const std::shared_ptr<Channel>& ch) {
    controller.release_mic_ownership_for_link(ch);
  }

  static bool release_mic_and_send_stop(HostController& controller,
                                        const std::shared_ptr<Channel>& ch,
                                        bool* stop_deferred_out = nullptr) {
    return controller.release_mic_ownership_and_send_stop(ch, stop_deferred_out);
  }

  static bool flush_pending_mic_stop(HostController& controller,
                                     const std::shared_ptr<Channel>& ch) {
    return controller.flush_pending_mic_stop_for_channel(ch);
  }

  static std::uint64_t active_mic_link_id(const HostController& controller) {
    return controller.active_mic_link_id_.load(std::memory_order_acquire);
  }

  static std::uint64_t mic_owner_gen(const HostController& controller) {
    std::lock_guard lock(controller.mic_owner_mutex_);
    return controller.mic_owner_gen_;
  }

  static bool is_mic_owner_current(const HostController& controller,
                                   std::uint64_t link_id,
                                   std::uint64_t gen) {
    return controller.is_mic_owner_current(link_id, gen);
  }

  static std::mutex& mutex(HostController& controller) {
    return controller.mutex_;
  }

  static void set_session_lock_query(
      HostController& controller,
      std::function<std::optional<bool>()> query_fn) {
    controller.session_lock_query_ = std::move(query_fn);
  }

  static void set_lan_trust_store(
      HostController& controller,
      std::unique_ptr<deskmate::platform::LanIdentityStore> store) {
    std::lock_guard lock(controller.lan_mutex_);
    controller.lan_trust_store_ = std::move(store);
  }

  static deskmate::platform::LanIdentityStore* lan_trust_store(
      HostController& controller) {
    std::lock_guard lock(controller.lan_mutex_);
    return controller.lan_trust_store_.get();
  }
};
#endif

}  // namespace deskmate::windows

namespace {

int failures = 0;

#define CHECK(condition)                                                       \
  do {                                                                         \
    if (!(condition)) {                                                        \
      std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__,    \
                   #condition);                                                \
      ++failures;                                                              \
      return;                                                                  \
    }                                                                          \
  } while (false)

class MockTouchSink final : public deskmate::windows::TouchInputSink {
 public:
  bool native_available{false};
  bool send_native_touch_ok{true};
  bool pen_available{false};
  bool pen_send_ok{true};
  bool mouse_post_ok{true};
  std::vector<deskmate::windows::PenContactSample> pen_samples;
  bool pen_reset_called{false};
  int topology_notify_count{0};
  std::function<void()> on_topology_notify;
  std::vector<std::pair<deskmate::windows::MouseActionKind, std::pair<int, int>>>
      mouse_events;
  std::vector<std::pair<int, int>> scrolls;
  std::vector<deskmate::windows::ShortcutKey> shortcuts;
  std::vector<std::vector<deskmate::windows::TouchContactSample>> native_frames;
  std::vector<std::pair<int, int>> relative_moves;
  std::vector<std::pair<deskmate::windows::MouseButtonKind, bool>> button_events;
  std::vector<std::pair<int, int>> wheel_deltas;
  struct ScancodeEvent {
    std::uint16_t scancode{};
    bool extended{};
    bool down{};
  };
  std::vector<ScancodeEvent> scancode_events;
  std::vector<std::pair<std::uint16_t, bool>> vk_events;
  bool native_reset_called{false};

  void warp_cursor(int x, int y) override {
    cursor_x = x;
    cursor_y = y;
  }
  bool current_cursor_location(int& x, int& y) override {
    x = cursor_x;
    y = cursor_y;
    return true;
  }
  bool post_mouse(deskmate::windows::MouseActionKind action, int x,
                  int y) override {
    if (!mouse_post_ok) {
      return false;
    }
    mouse_events.push_back({action, {x, y}});
    cursor_x = x;
    cursor_y = y;
    return true;
  }
  bool post_scroll(int, int, int dx, int dy) override {
    scrolls.emplace_back(dx, dy);
    return true;
  }
  bool post_shortcut(deskmate::windows::ShortcutKey s) override {
    shortcuts.push_back(s);
    return true;
  }
  bool post_key(std::uint32_t, bool) override { return true; }
  bool post_mouse_relative(int dx, int dy) override {
    relative_moves.emplace_back(dx, dy);
    return true;
  }
  bool post_mouse_button(deskmate::windows::MouseButtonKind button,
                         bool down) override {
    button_events.emplace_back(button, down);
    return true;
  }
  bool post_wheel_delta(int dx, int dy) override {
    wheel_deltas.emplace_back(dx, dy);
    return true;
  }
  bool post_scancode_key(std::uint16_t scancode, bool extended,
                         bool down) override {
    scancode_events.push_back(ScancodeEvent{scancode, extended, down});
    return true;
  }
  bool post_vk_key(std::uint16_t vk, bool down) override {
    vk_events.emplace_back(vk, down);
    return true;
  }
  deskmate::windows::DesktopRect desktop_union_bounds(
      const deskmate::windows::InjectorTarget& fallback) override {
    return {fallback.left, fallback.top, fallback.width, fallback.height};
  }
  deskmate::windows::DesktopRect primary_bounds{0, 0, 1920, 1080};
  deskmate::windows::DesktopRect primary_screen_bounds(
      const deskmate::windows::InjectorTarget&) override {
    return primary_bounds;
  }
  [[nodiscard]] bool native_touch_available() const override {
    return native_available;
  }
  bool send_native_touch(
      const std::vector<deskmate::windows::TouchContactSample>& contacts)
      override {
    native_frames.push_back(contacts);
    return native_available && send_native_touch_ok;
  }
  void reset_native_touch() override { native_reset_called = true; }
  [[nodiscard]] bool pen_injection_available() const override {
    return pen_available;
  }
  bool send_pen_input(const deskmate::windows::PenContactSample& sample)
      override {
    if (!pen_available || !pen_send_ok) {
      return false;
    }
    pen_samples.push_back(sample);
    cursor_x = sample.screen_x;
    cursor_y = sample.screen_y;
    return true;
  }
  void reset_pen_input() override { pen_reset_called = true; }
  void notify_display_topology_changed() override {
    ++topology_notify_count;
    if (on_topology_notify) {
      on_topology_notify();
    }
  }

  int cursor_x{500};
  int cursor_y{500};
};

deskmate::protocol::InputEvent make_mt(deskmate::protocol::InputKind kind,
                                       std::uint8_t id, float x, float y,
                                       bool commit) {
  deskmate::protocol::InputEvent ev;
  ev.kind = kind;
  ev.pointer_id = id;
  ev.x = x;
  ev.y = y;
  ev.flags = deskmate::protocol::kInputFlagMultiTouchFrame |
             (commit ? deskmate::protocol::kInputFlagFrameCommit : 0U) |
             deskmate::protocol::kInputFlagPrimaryButton;
  return ev;
}

void test_12k_budget_is_shared() {
  const auto config = deskmate::platform::make_host_session_config(
      1U, 1U, 1920, 1200, 60, true, true);
  CHECK(config.limits.video_fragment_payload == 12U * 1024U);
  CHECK(config.scheduler.max_video_urbs == 8U);
  CHECK(config.limits.stage_timeout_ns == 20'000'000'000ULL);
}

void test_injector_rejects_non_finite_input() {
  deskmate::windows::InputInjector injector;
  deskmate::protocol::InputEvent event;
  event.kind = deskmate::protocol::InputKind::TouchMove;
  event.x = std::numeric_limits<float>::quiet_NaN();
  event.y = 0.5F;
  CHECK(!injector.inject(event));
  CHECK(injector.dropped_events() == 1U);
}

void test_injector_target_can_be_updated() {
  deskmate::windows::InputInjector injector;
  deskmate::windows::InjectorTarget target;
  target.left = 1920;
  target.width = 1280;
  target.height = 800;
  injector.set_target(target);
  CHECK(injector.target().left == 1920);
  CHECK(injector.target().width == 1280);
}

// Regression: every TouchMove used to re-send LEFTDOWN (one click per frame),
// and any finger's TouchUp released the drag. The primary button must be held
// by the contact that pressed it and released only by that contact.
void test_primary_button_is_owned_by_the_first_contact() {
  MockTouchSink sink;
  deskmate::windows::InputInjector injector({0, 0, 1920, 1080}, &sink);
  deskmate::protocol::InputEvent down;
  down.kind = deskmate::protocol::InputKind::TouchDown;
  down.pointer_id = 0;
  down.flags = deskmate::protocol::kInputFlagPrimaryButton;
  down.x = 0.5F;
  down.y = 0.5F;
  CHECK(injector.inject(down));
  CHECK(injector.primary_down());

  deskmate::protocol::InputEvent move;
  move.kind = deskmate::protocol::InputKind::TouchMove;
  move.pointer_id = 0;
  move.flags = deskmate::protocol::kInputFlagPrimaryButton;
  move.x = 0.6F;
  move.y = 0.6F;
  CHECK(injector.inject(move));
  CHECK(injector.primary_down());

  // A secondary finger lifting must not end the drag.
  deskmate::protocol::InputEvent secondary_up;
  secondary_up.kind = deskmate::protocol::InputKind::TouchUp;
  secondary_up.pointer_id = 1;
  CHECK(injector.inject(secondary_up));
  CHECK(injector.primary_down());

  deskmate::protocol::InputEvent primary_up;
  primary_up.kind = deskmate::protocol::InputKind::TouchUp;
  primary_up.pointer_id = 0;
  CHECK(injector.inject(primary_up));
  CHECK(!injector.primary_down());

  // Cancel must release a stuck button.
  CHECK(injector.inject(down));
  CHECK(injector.primary_down());
  deskmate::protocol::InputEvent cancel;
  cancel.kind = deskmate::protocol::InputKind::TouchCancel;
  CHECK(injector.inject(cancel));
  CHECK(!injector.primary_down());
}

void test_compatible_gestures_tap_scroll_pinch_and_swipe() {
  using namespace deskmate::windows;
  using deskmate::protocol::InputKind;
  MockTouchSink sink;
  InputInjector inj({1000, 0, 1000, 1000}, &sink,
                    TouchInputMode::CompatibleGestures);

  // 1. Quick single-finger tap -> LeftDown + LeftUp at mapped coordinates.
  CHECK(inj.inject(make_mt(InputKind::TouchDown, 0, 0.5F, 0.5F, true), 1.00));
  CHECK(inj.inject(make_mt(InputKind::TouchUp, 0, 0.5F, 0.5F, true), 1.02));
  CHECK(sink.mouse_events.size() >= 3U);
  CHECK(sink.mouse_events[sink.mouse_events.size() - 2].first ==
        MouseActionKind::LeftDown);
  CHECK(sink.mouse_events.back().first == MouseActionKind::LeftUp);
  CHECK(sink.mouse_events.back().second.first == 1500);

  // 2. Two-finger tap -> RightDown + RightUp.
  sink.mouse_events.clear();
  CHECK(inj.inject(make_mt(InputKind::TouchDown, 0, 0.4F, 0.4F, false), 2.00));
  CHECK(inj.inject(make_mt(InputKind::TouchDown, 1, 0.45F, 0.4F, true), 2.00));
  CHECK(inj.inject(make_mt(InputKind::TouchUp, 0, 0.4F, 0.4F, false), 2.05));
  CHECK(inj.inject(make_mt(InputKind::TouchUp, 1, 0.45F, 0.4F, true), 2.05));
  CHECK(sink.mouse_events.size() >= 2U);
  CHECK(sink.mouse_events[sink.mouse_events.size() - 2].first ==
        MouseActionKind::RightDown);
  CHECK(sink.mouse_events.back().first == MouseActionKind::RightUp);

  // 3. Two-finger pinch out -> ZoomIn shortcut.
  sink.shortcuts.clear();
  CHECK(inj.inject(make_mt(InputKind::TouchDown, 0, 0.45F, 0.5F, false), 3.00));
  CHECK(inj.inject(make_mt(InputKind::TouchDown, 1, 0.55F, 0.5F, true), 3.00));
  CHECK(inj.inject(make_mt(InputKind::TouchMove, 0, 0.30F, 0.5F, false), 3.02));
  CHECK(inj.inject(make_mt(InputKind::TouchMove, 1, 0.70F, 0.5F, true), 3.02));
  CHECK(inj.inject(make_mt(InputKind::TouchUp, 0, 0.30F, 0.5F, false), 3.05));
  CHECK(inj.inject(make_mt(InputKind::TouchUp, 1, 0.70F, 0.5F, true), 3.05));
  CHECK(!sink.shortcuts.empty());
  CHECK(sink.shortcuts.front() == ShortcutKey::ZoomIn);

  // 4. Three-finger swipe up -> TaskView shortcut.
  sink.shortcuts.clear();
  CHECK(inj.inject(make_mt(InputKind::TouchDown, 0, 0.3F, 0.6F, false), 4.00));
  CHECK(inj.inject(make_mt(InputKind::TouchDown, 1, 0.5F, 0.6F, false), 4.00));
  CHECK(inj.inject(make_mt(InputKind::TouchDown, 2, 0.7F, 0.6F, true), 4.00));
  CHECK(inj.inject(make_mt(InputKind::TouchMove, 0, 0.3F, 0.4F, false), 4.02));
  CHECK(inj.inject(make_mt(InputKind::TouchMove, 1, 0.5F, 0.4F, false), 4.02));
  CHECK(inj.inject(make_mt(InputKind::TouchMove, 2, 0.7F, 0.4F, true), 4.02));
  CHECK(inj.inject(make_mt(InputKind::TouchUp, 0, 0.3F, 0.4F, false), 4.05));
  CHECK(inj.inject(make_mt(InputKind::TouchUp, 1, 0.5F, 0.4F, false), 4.05));
  CHECK(inj.inject(make_mt(InputKind::TouchUp, 2, 0.7F, 0.4F, true), 4.05));
  CHECK(sink.shortcuts.size() == 1U);
  CHECK(sink.shortcuts.front() == ShortcutKey::TaskView);
}

void test_virtual_trackpad_long_press_drag_and_native_touch() {
  using namespace deskmate::windows;
  using deskmate::protocol::InputKind;
  MockTouchSink sink;
  InputInjector trackpad({0, 0, 1000, 1000}, &sink,
                         TouchInputMode::VirtualTrackpad);
  CHECK(trackpad.inject(make_mt(InputKind::TouchDown, 0, 0.5F, 0.5F, true),
                        10.00));
  CHECK(!trackpad.primary_down());
  trackpad.tick(10.40);
  CHECK(trackpad.primary_down());
  CHECK(trackpad.inject(make_mt(InputKind::TouchUp, 0, 0.5F, 0.5F, true),
                        10.45));
  CHECK(!trackpad.primary_down());

  // Native touch mode forwards contacts when available, and falls back when not.
  sink.native_available = true;
  InputInjector native_inj({100, 200, 800, 600}, &sink,
                           TouchInputMode::NativeTouch);
  CHECK(!native_inj.capability_status().fallback_active);
  CHECK(native_inj.inject(make_mt(InputKind::TouchDown, 3, 0.5F, 0.5F, true),
                          1.0));
  CHECK(sink.native_frames.size() == 1U);
  CHECK(sink.native_frames[0].size() == 1U);
  CHECK(sink.native_frames[0][0].screen_x == 500);
  CHECK(sink.native_frames[0][0].screen_y == 500);

  sink.native_available = false;
  CHECK(native_inj.capability_status().fallback_active);
}

void test_settings_store_round_trip() {
  using namespace deskmate::windows;
#ifdef _WIN32
  const std::string tmp =
      (std::filesystem::temp_directory_path() / "deskmate_test_settings.json")
          .string();
#else
  const std::string tmp = "/tmp/deskmate_test_settings.json";
#endif
  std::error_code ec;
  std::filesystem::remove(tmp, ec);

  {
    SettingsStore store(tmp);
    CHECK(store.prefs().clipboard_sync_enabled);
    CHECK(store.prefs().idle_fps_policy_enabled);
    CHECK(store.prefs().idle_fps == 15);
    store.prefs().auto_virtual_display = false;
    store.prefs().idle_fps = 45;
    store.prefs().default_position = DisplayPosition::Left;
    store.prefs().allow_input = false;
    store.prefs().clipboard_sync_enabled = false;
    store.prefs().touch_input_mode = TouchInputMode::VirtualTrackpad;
    store.prefs().auto_start_service = false;
    store.prefs().preferred_monitor_name = "\\\\.\\DISPLAY2";
    store.record_seen_device("usb:SN123", "HUAWEI MatePad", "HUAWEI", "SN123",
                             "HEVC 2800X1840@120", true);
    store.rename("usb:SN123", "我的副屏");
    store.set_allowed("usb:SN123", false);
    store.set_preferred_position("usb:SN123", DisplayPosition::Top);
    CHECK(store.save());
  }

  {
    std::ifstream raw_in(tmp);
    std::string raw_json((std::istreambuf_iterator<char>(raw_in)),
                         std::istreambuf_iterator<char>());
    CHECK(raw_json.find("\"clipboardSyncEnabled\": false") !=
          std::string::npos);
  }

  {
    SettingsStore reloaded(tmp);
    CHECK(!reloaded.prefs().auto_virtual_display);
    CHECK(reloaded.prefs().idle_fps_policy_enabled);
    CHECK(reloaded.prefs().idle_fps == 45);
    CHECK(reloaded.prefs().default_position == DisplayPosition::Left);
    CHECK(!reloaded.prefs().allow_input);
    CHECK(!reloaded.prefs().clipboard_sync_enabled);
    CHECK(reloaded.prefs().touch_input_mode == TouchInputMode::VirtualTrackpad);
    CHECK(!reloaded.prefs().auto_start_service);
    CHECK(reloaded.prefs().preferred_monitor_name == "\\\\.\\DISPLAY2");
    CHECK(reloaded.prefs().paired_devices.size() == 1U);
    CHECK(reloaded.display_name_for("usb:SN123") == "我的副屏");
    CHECK(!reloaded.is_allowed("usb:SN123"));
    CHECK(reloaded.preferred_position_for("usb:SN123") ==
          DisplayPosition::Top);
  }
  {
    SettingsStore store(tmp);
    store.prefs().idle_fps_policy_enabled = false;
    store.prefs().idle_fps = 0;
    CHECK(store.save());
    SettingsStore reloaded(tmp);
    CHECK(!reloaded.prefs().idle_fps_policy_enabled);
    CHECK(reloaded.prefs().idle_fps == 0);
    store.prefs().idle_fps_policy_enabled = true;
    store.prefs().idle_fps = -1;
    CHECK(store.save());
    SettingsStore match_target(tmp);
    CHECK(match_target.prefs().idle_fps_policy_enabled);
    CHECK(match_target.prefs().idle_fps == -1);
  }
  std::filesystem::remove(tmp);
}

void test_session_link_restart_increments_reconnects() {
  class InertTransport final : public deskmate::windows::LinkTransport {
   public:
    deskmate::protocol::IoResult read(std::span<std::uint8_t>) override {
      return {deskmate::protocol::IoStatus::WouldBlock, 0};
    }
    deskmate::protocol::IoResult write(
        std::span<const std::uint8_t> source) override {
      return {deskmate::protocol::IoStatus::Ok, source.size()};
    }
    [[nodiscard]] bool alive() const override { return true; }
  };

  deskmate::platform::AoaIdentity id;
  id.product = "MatePad";
  id.port_path = "1:2";
  deskmate::windows::SessionLink link(std::make_unique<InertTransport>(), id,
                                      1U, 100U, 1U, 1920, 1200, 60, true);
  CHECK(link.reconnect_count() == 0U);
  link.restart_session();
  CHECK(link.reconnect_count() == 1U);
  CHECK(link.state() == deskmate::protocol::SessionState::AwaitingClientHello);
  link.stop();
}

void test_session_link_pumps_terminal_transport_and_reports_error() {
  class FailingTransport final : public deskmate::windows::LinkTransport {
   public:
    deskmate::protocol::IoResult read(std::span<std::uint8_t>) override {
      if (alive_now) {
        return {deskmate::protocol::IoStatus::WouldBlock, 0};
      }
      return {close_instead ? deskmate::protocol::IoStatus::Closed
                            : deskmate::protocol::IoStatus::Error,
              0};
    }
    deskmate::protocol::IoResult write(
        std::span<const std::uint8_t> source) override {
      if (!alive_now) {
        return {deskmate::protocol::IoStatus::Error, 0};
      }
      return {deskmate::protocol::IoStatus::Ok, source.size()};
    }
    [[nodiscard]] bool alive() const override { return alive_now; }
    [[nodiscard]] std::string last_error() const override { return err; }

    bool alive_now{true};
    bool close_instead{false};
    std::string err;
  };

  for (bool close_instead : {false, true}) {
    auto transport = std::make_unique<FailingTransport>();
    transport->close_instead = close_instead;
    transport->err = close_instead ? "device unplugged" : "bulk IN failed (13): LIBUSB_ERROR_PIPE";
    auto* raw = transport.get();

    deskmate::platform::AoaIdentity id;
    id.product = "MatePad";
    id.port_path = "1:1";
    deskmate::windows::SessionLink link(std::move(transport), id, 1U, 100U, 1U,
                                        1920, 1200, 60, false);
    CHECK(!link.is_terminal());
    raw->alive_now = false;
    link.pump();
    CHECK(link.is_terminal());
    CHECK(link.failure_reason() == "io_error");
    CHECK(link.transport_last_error() == raw->err);
  }
}

void test_virtual_display_adapter_matching_and_mode_selection() {
  using namespace deskmate::windows;
  CHECK(is_virtual_display_adapter_name("Parsec Virtual Display Adapter"));
  CHECK(is_virtual_display_adapter_name("MONITOR\\PSCN0001\\{4d36e96e}"));
  CHECK(is_virtual_display_adapter_name("Virtual Display Driver (MttVDD)"));
  CHECK(is_virtual_display_adapter_name("IddSampleDriver Device"));
  CHECK(is_virtual_display_adapter_name("SudoMaker Virtual Display"));
  CHECK(!is_virtual_display_adapter_name("NVIDIA GeForce RTX 4070"));
  CHECK(!is_virtual_display_adapter_name("Intel(R) UHD Graphics"));
  CHECK(!is_virtual_display_adapter_name("Dell U2723QE"));

  const std::vector<DisplayModeCandidate> modes{
      {1920, 1080, 60},
      {1920, 1200, 60},
      {2560, 1440, 60},
      {2560, 1440, 120},
      {2848, 1320, 60},
      {2848, 1320, 120},
  };

  const auto exact = pick_best_display_mode(modes, 2848, 1320, 60);
  CHECK(exact.has_value());
  CHECK(exact->width == 2848 && exact->height == 1320 && exact->refresh_hz == 60);

  const auto closest_hz = pick_best_display_mode(modes, 2560, 1440, 90);
  CHECK(closest_hz.has_value());
  CHECK(closest_hz->width == 2560 && closest_hz->height == 1440 &&
        closest_hz->refresh_hz == 120);

  const std::vector<DisplayModeCandidate> limited{
      {1920, 1080, 60},
      {1920, 1200, 60},
      {2560, 1200, 60},
  };
  const auto aspect_fallback = pick_best_display_mode(limited, 2848, 1320, 60);
  CHECK(aspect_fallback.has_value());
  CHECK(aspect_fallback->width == 2560 && aspect_fallback->height == 1200);

  VirtualDisplayManager mgr;
  const auto status = mgr.probe_status();
#ifndef _WIN32
  CHECK(!status.driver_installed);
#else
  if (status.driver_installed) {
    CHECK(status.backend != VirtualDisplayBackend::None &&
          !status.backend_name.empty());
  } else {
    CHECK(status.backend == VirtualDisplayBackend::None);
  }
#endif
}

void test_display_topology_snap_swap_and_normalize() {
  using namespace deskmate::windows;
  TopologyDisplayItem p;
  p.id = 1;
  p.index_number = 1;
  p.name = "Primary";
  p.x = 0.0;
  p.y = 0.0;
  p.width = 1920.0;
  p.height = 1080.0;
  p.is_primary = true;

  TopologyDisplayItem ext1;
  ext1.id = 2;
  ext1.index_number = 2;
  ext1.name = "Physical";
  ext1.x = 1920.0;
  ext1.y = 0.0;
  ext1.width = 2560.0;
  ext1.height = 1440.0;

  TopologyDisplayItem ext2;
  ext2.id = 3;
  ext2.index_number = 3;
  ext2.name = "MatePad";
  ext2.x = 4480.0;
  ext2.y = 100.0;
  ext2.width = 1400.0;
  ext2.height = 920.0;
  ext2.is_virtual = true;
  ext2.is_deskmate_virtual = true;

  const std::vector<TopologyDisplayItem> all = {p, ext1, ext2};

  // Viewport maps bounding box cleanly inside canvas.
  const auto vp = compute_topology_viewport(all, 368.0, 248.0, 20.0);
  CHECK(vp.scale > 0.0 && vp.scale < 1.0);
  CHECK(vp.to_canvas_x(0.0) >= 19.0);
  CHECK(vp.to_canvas_x(5880.0) <= 349.0);

  // Magnetic snapping aligns top edge when dragged near Primary's left side.
  const auto snapped_left =
      snap_dragged_display(all, 3, -1420.0, 25.0, 90.0);
  CHECK(!snapped_left.is_swap);
  CHECK(std::abs(snapped_left.items[2].x - (-1400.0)) < 1.0);
  CHECK(std::abs(snapped_left.items[2].y - 0.0) < 1.0);

  // Dropping ext2 onto the center of ext1 swaps their order without overlap.
  const auto swapped = snap_dragged_display(
      all, 3, ext1.x + ext1.width * 0.5 - ext2.width * 0.5,
      ext1.y + ext1.height * 0.5 - ext2.height * 0.5, 90.0);
  CHECK(swapped.is_swap);
  for (std::size_t i = 0; i < swapped.items.size(); ++i) {
    for (std::size_t j = i + 1; j < swapped.items.size(); ++j) {
      const auto& a = swapped.items[i];
      const auto& b = swapped.items[j];
      const double ix =
          std::min(a.max_x(), b.max_x()) - std::max(a.x, b.x);
      const double iy =
          std::min(a.max_y(), b.max_y()) - std::max(a.y, b.y);
      CHECK(!(ix > 0.5 && iy > 0.5));
    }
  }

  // Dragging primary screen moves it and normalization restores primary to (0,0).
  auto moved_primary = snap_dragged_display(all, 1, 2200.0, -1080.0, 90.0);
  const auto norm = normalize_to_primary_origin(moved_primary.items);
  CHECK(std::abs(norm[0].x - 0.0) < 1e-6);
  CHECK(std::abs(norm[0].y - 0.0) < 1e-6);
  CHECK(infer_cardinal_position_code(norm[0], norm[1]) == 0 ||
        infer_cardinal_position_code(norm[0], norm[1]) == 1 ||
        infer_cardinal_position_code(norm[0], norm[1]) == 2 ||
        infer_cardinal_position_code(norm[0], norm[1]) == 3);
}

void test_legacy_update_artifact_scan_and_cleanup() {
  using namespace deskmate::windows;
  const auto root = std::filesystem::temp_directory_path() /
                    std::filesystem::path(u8"deskmate_legacy_中文_😀_test");
  std::error_code ec;
  std::filesystem::remove_all(root, ec);
  const auto app_dir = root / std::filesystem::path(u8"app_测试");
  const auto tmp_dir = root / std::filesystem::path(u8"tmp_目录");
  std::filesystem::create_directories(app_dir, ec);

  const std::filesystem::path dir_empty = tmp_dir / "DeskMateUpdate-";
  const std::filesystem::path dir_notes = tmp_dir / "DeskMateUpdate-notes";
  const std::filesystem::path dir_zero = tmp_dir / "DeskMateUpdate-0";
  const std::filesystem::path dir_u32_ovf =
      tmp_dir / "DeskMateUpdate-4294967296";
  const std::filesystem::path dir_huge_ovf =
      tmp_dir / "DeskMateUpdate-999999999999999999999";
  const std::filesystem::path dir_self = tmp_dir / "DeskMateUpdate-123456";
  const std::filesystem::path dir_alive = tmp_dir / "DeskMateUpdate-222222";
  const std::filesystem::path dir_unknown = tmp_dir / "DeskMateUpdate-333333";
  const std::filesystem::path dir_exited = tmp_dir / "DeskMateUpdate-999999";
  const std::filesystem::path dir_emoji =
      tmp_dir / std::filesystem::path(u8"_test_😀");
  const std::filesystem::path dir_mojibake =
      tmp_dir / std::filesystem::path(u8"Battlefieldâ„¢ 6 Open Beta");

  for (const auto& d : {dir_empty, dir_notes, dir_zero, dir_u32_ovf,
                        dir_huge_ovf, dir_self, dir_alive, dir_unknown,
                        dir_exited, tmp_dir / "UnrelatedTemp", dir_emoji,
                        dir_mojibake}) {
    std::filesystem::create_directories(d, ec);
  }
  // Broken symlink inside an exited dir must not crash or throw during scan.
  std::filesystem::create_directory_symlink(
      tmp_dir / "does_not_exist_target", dir_exited / "dangling_link", ec);

  auto write_dummy = [](const std::filesystem::path& p, const std::string& s) {
    std::ofstream out(p, std::ios::binary);
    out << s;
  };
  auto read_dummy = [](const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in),
                       std::istreambuf_iterator<char>());
  };

  const auto cur_exe = app_dir / "DeskMateHost.exe";
  write_dummy(cur_exe, "current");
  write_dummy(app_dir / "DeskMateHost.exe.old", "old-exe-backup");
  write_dummy(app_dir / std::filesystem::path(u8"桌伴副屏.exe.old"),
              "cn-old-exe-backup");
  write_dummy(app_dir / "DeskMateHost.exe.bak", "bak-exe-backup");
  write_dummy(app_dir / "DeskMateHost-v1.2.0.exe", "old-version-exe");
  write_dummy(app_dir / "DeskMate-v1.2.0-windows-x64.zip", "old-zip");
  write_dummy(app_dir / "settings.json", "{}");
  write_dummy(app_dir / "README.txt", "keep");

  write_dummy(dir_empty / "sentinel.txt", "keep-empty");
  write_dummy(dir_notes / "sentinel.txt", "keep-notes");
  write_dummy(dir_zero / "sentinel.txt", "keep-zero");
  write_dummy(dir_u32_ovf / "sentinel.txt", "keep-u32-ovf");
  write_dummy(dir_huge_ovf / "sentinel.txt", "keep-huge-ovf");
  write_dummy(dir_self / "active.zip", "keep-self");
  write_dummy(dir_alive / "alive.zip", "keep-alive");
  write_dummy(dir_unknown / "unknown.zip", "keep-unknown");
  write_dummy(dir_exited / "update.zip", "stale-zip");
  write_dummy(dir_emoji / "user.txt", "keep-emoji");
  write_dummy(dir_mojibake / "cache.bin", "keep-mojibake");

  // Deterministic process state query covering Exited, Alive, and Unknown.
  const ProcessStateQueryFn fake_proc_query = [](std::uint32_t pid) {
    if (pid == 222222U) return UpdateProcessState::Alive;
    if (pid == 333333U) return UpdateProcessState::Unknown;
    if (pid == 999999U) return UpdateProcessState::Exited;
    return UpdateProcessState::Unknown;
  };

  // Missing directories must return empty cleanly without throwing.
  CHECK(scan_legacy_update_files_in_dirs(
            root / "missing_app", cur_exe, root / "missing_tmp", 123456,
            fake_proc_query)
            .empty());

  const auto scanned = scan_legacy_update_files_in_dirs(
      app_dir, cur_exe, tmp_dir, 123456, fake_proc_query);
  // Only the 5 legacy app files + DeskMateUpdate-999999 (confirmed Exited).
  CHECK(scanned.size() == 6U);
  auto has_scanned = [&](const std::filesystem::path& p) {
    return std::any_of(scanned.begin(), scanned.end(),
                       [&](const LegacyUpdateArtifact& a) {
                         return a.path == p;
                       });
  };
  CHECK(has_scanned(dir_exited));
  CHECK(!has_scanned(dir_empty));
  CHECK(!has_scanned(dir_notes));
  CHECK(!has_scanned(dir_zero));
  CHECK(!has_scanned(dir_u32_ovf));
  CHECK(!has_scanned(dir_huge_ovf));
  CHECK(!has_scanned(dir_self));
  CHECK(!has_scanned(dir_alive));
  CHECK(!has_scanned(dir_unknown));

  const auto summary = cleanup_legacy_update_files_in_dirs(
      app_dir, cur_exe, tmp_dir, 123456, fake_proc_query);
  CHECK(summary.scanned_count == 6U);
  CHECK(summary.deleted_count == 6U);
  CHECK(summary.failed_count == 0U);
  CHECK(std::filesystem::exists(cur_exe));
  CHECK(std::filesystem::exists(app_dir / "settings.json"));
  CHECK(std::filesystem::exists(app_dir / "README.txt"));
  CHECK(std::filesystem::exists(tmp_dir / "UnrelatedTemp"));
  CHECK(read_dummy(dir_empty / "sentinel.txt") == "keep-empty");
  CHECK(read_dummy(dir_notes / "sentinel.txt") == "keep-notes");
  CHECK(read_dummy(dir_zero / "sentinel.txt") == "keep-zero");
  CHECK(read_dummy(dir_u32_ovf / "sentinel.txt") == "keep-u32-ovf");
  CHECK(read_dummy(dir_huge_ovf / "sentinel.txt") == "keep-huge-ovf");
  CHECK(read_dummy(dir_self / "active.zip") == "keep-self");
  CHECK(read_dummy(dir_alive / "alive.zip") == "keep-alive");
  CHECK(read_dummy(dir_unknown / "unknown.zip") == "keep-unknown");
  CHECK(read_dummy(dir_emoji / "user.txt") == "keep-emoji");
  CHECK(read_dummy(dir_mojibake / "cache.bin") == "keep-mojibake");
  CHECK(!std::filesystem::exists(app_dir / "DeskMateHost.exe.old"));
  CHECK(!std::filesystem::exists(app_dir /
                                 std::filesystem::path(u8"桌伴副屏.exe.old")));
  CHECK(!std::filesystem::exists(app_dir / "DeskMateHost.exe.bak"));
  CHECK(!std::filesystem::exists(app_dir / "DeskMateHost-v1.2.0.exe"));
  CHECK(!std::filesystem::exists(app_dir / "DeskMate-v1.2.0-windows-x64.zip"));
  CHECK(!std::filesystem::exists(dir_exited));

  std::filesystem::remove_all(root, ec);
}

void test_aoa_switch_candidate_policy_and_target_matching() {
  using namespace deskmate::windows;

  struct Case {
    const char* name;
    AoaCandidateDescriptor desc;
    bool expect_probe;
    bool expect_usbdk;
    bool expect_wireless;
  };

  const std::vector<Case> cases{
      {"MediaTek RZ616 BT (0E8D:0616, class 0xE0)",
       {0x0E8D, 0x0616, 0xEF, 0x02, 0x01, true, false,
        {{0xE0, 0x01, 0x01}, {0xE0, 0x01, 0x01}}},
       false, false, true},
      {"MediaTek RZ616 BT (0E8D:0616, missing descriptor)",
       {0x0E8D, 0x0616, 0x00, 0x00, 0x00, false, false, {}},
       false, false, true},
      {"Composite BT with device_class=0 and interface E0/01/01",
       {0x0E8D, 0x9999, 0x00, 0x00, 0x00, true, false,
        {{0xFF, 0xFF, 0xFF}, {0xE0, 0x01, 0x01}}},
       false, false, true},
      {"Generic wireless class E0/00/00 on mobile VID without ADB/MTP/RNDIS",
       {0x0E8D, 0x0617, 0x00, 0x00, 0x00, true, false, {{0xE0, 0x00, 0x00}}},
       false, false, true},
      {"Device-level Bluetooth controller (E0/01/01)",
       {0x8087, 0x0032, 0xE0, 0x01, 0x01, false, false, {}},
       false, false, true},
      {"Pure USB Hub",
       {0x1D6B, 0x0003, 0x09, 0x00, 0x03, true, false, {{0x09, 0x00, 0x00}}},
       false, false, false},
      {"HID-only peripheral on known mobile VID",
       {0x0B05, 0x19B6, 0x00, 0x00, 0x00, true, false, {{0x03, 0x01, 0x01}}},
       false, false, false},
      {"Known mobile VID with missing config descriptor (no UsbDk takeover)",
       {0x0E8D, 0x2008, 0x00, 0x00, 0x00, false, false, {}},
       true, false, false},
      {"Legitimate MediaTek phone in MTP mode",
       {0x0E8D, 0x2008, 0x00, 0x00, 0x00, true, false, {{0x06, 0x01, 0x01}}},
       true, true, false},
      {"Legitimate MediaTek phone with ADB",
       {0x0E8D, 0x201D, 0x00, 0x00, 0x00, true, false,
        {{0x06, 0x01, 0x01}, {0xFF, 0x42, 0x01}}},
       true, true, false},
      {"Android USB tethering RNDIS (E0/01/03) is skipped for IP-over-USB",
       {0x0E8D, 0x2004, 0x00, 0x00, 0x00, true, false,
        {{0xE0, 0x01, 0x03}, {0x0A, 0x00, 0x00}}},
       false, false, false},
      {"Standard AOA accessory is never re-switched",
       {0x18D1, 0x2D01, 0x00, 0x00, 0x00, true, true, {{0xFF, 0xFF, 0x00}}},
       false, false, false},
      {"Huawei HDC candidate remains allowed",
       {0x12D1, 0x107E, 0x00, 0x00, 0x00, true, false, {{0xFF, 0x50, 0x01}}},
       true, true, false},
      {"Huawei already switched with AOA bulk interface",
       {0x12D1, 0x107E, 0x00, 0x00, 0x00, true, true, {{0xFF, 0xFF, 0x00}}},
       false, false, false},
      {"Unknown vendor without ADB/HDC",
       {0x1234, 0x5678, 0x00, 0x00, 0x00, true, false, {{0xFF, 0x00, 0x00}}},
       false, false, false},
  };

  for (const auto& tc : cases) {
    const auto d = evaluate_aoa_switch_candidate(tc.desc);
    CHECK(d.allow_probe == tc.expect_probe);
    CHECK(d.allow_usbdk_takeover == tc.expect_usbdk);
    CHECK(d.is_wireless_or_bt == tc.expect_wireless);
    if (!d.allow_probe) {
      CHECK(!d.allow_usbdk_takeover);
    }
  }

  // USB network / tethering (IP-over-USB) anti-hijack contract: must NEVER be
  // probed, switched, or claimed via AOA/UsbDk, even in composite devices with
  // HDC or AOA interfaces.
  const std::vector<AoaCandidateDescriptor> usb_tether_cases{
      // CDC NCM (02/0D)
      {0x12D1, 0x107E, 0x00, 0x00, 0x00, true, false,
       {{0x02, 0x0D, 0x00}, {0x0A, 0x00, 0x01}}},
      // CDC ECM (02/06)
      {0x18D1, 0x4EE7, 0x00, 0x00, 0x00, true, false,
       {{0x02, 0x06, 0x00}, {0x0A, 0x00, 0x00}}},
      // CDC EEM (02/0C)
      {0x2717, 0xFF88, 0x00, 0x00, 0x00, true, false, {{0x02, 0x0C, 0x07}}},
      // RNDIS (02/02/FF, E0/01/03, EF/04/01)
      {0x0E8D, 0x2004, 0x00, 0x00, 0x00, true, false, {{0x02, 0x02, 0xFF}}},
      {0x0E8D, 0x2004, 0x00, 0x00, 0x00, true, false, {{0xE0, 0x01, 0x03}}},
      {0x0E8D, 0x2004, 0x00, 0x00, 0x00, true, false, {{0xEF, 0x04, 0x01}}},
      // Huawei/HiSilicon vendor USB tethering (FF/01/03, FF/02/03, FF/02/16,
      // FF/03/16)
      {0x12D1, 0x108A, 0x00, 0x00, 0x00, true, false, {{0xFF, 0x01, 0x03}}},
      {0x12D1, 0x108A, 0x00, 0x00, 0x00, true, false, {{0xFF, 0x02, 0x03}}},
      {0x12D1, 0x108A, 0x00, 0x00, 0x00, true, false, {{0xFF, 0x02, 0x16}}},
      {0x12D1, 0x108A, 0x00, 0x00, 0x00, true, false, {{0xFF, 0x03, 0x16}}},
      // Composite RNDIS + HDC
      {0x12D1, 0x107E, 0xEF, 0x02, 0x01, true, false,
       {{0xFF, 0x50, 0x01}, {0xE0, 0x01, 0x03}}},
      // Composite RNDIS + AOA (already_accessory must NOT shadow usb_tether)
      {0x18D1, 0x2D01, 0xEF, 0x02, 0x01, true, true,
       {{0xFF, 0xFF, 0x00}, {0xE0, 0x01, 0x03}}},
  };
  for (const auto& tc : usb_tether_cases) {
    const auto d = evaluate_aoa_switch_candidate(tc);
    CHECK(d.is_usb_tether);
    CHECK(!d.allow_probe);
    CHECK(!d.allow_usbdk_takeover);
    CHECK(d.reason == "usb_tethering_active");
  }
  {
    LanLinkTransport usb_ip_transport(nullptr, nullptr, nullptr,
                                      "192.168.42.129", "fp-test", true);
    CHECK(usb_ip_transport.is_lan_transport());
    CHECK(usb_ip_transport.is_usb_ip_transport());
    CHECK(usb_ip_transport.usb_speed_label() == "USB 共享网络 (TCP)");
    LanLinkTransport wifi_transport(nullptr, nullptr, nullptr, "192.168.1.50",
                                    "fp-test", false);
    CHECK(wifi_transport.is_lan_transport());
    CHECK(!wifi_transport.is_usb_ip_transport());
    CHECK(wifi_transport.usb_speed_label() == "LAN TCP");
  }

  // Target matching across WinUSB/UsbDk re-enumeration and multi-device ambiguity.
  const std::vector<AoaTargetMatchCandidate> single_phone{
      {0x2717, 0xFF40, 2, 7, "2:1.4"},
  };
  auto m = select_aoa_switch_target_index(single_phone, 0x2717, 0xFF40, 1, 5,
                                          "1:1.4", /*allow_vidpid_fallback=*/true);
  CHECK(m.index.has_value() && *m.index == 0U && !m.ambiguous);

  const std::vector<AoaTargetMatchCandidate> two_same_phones{
      {0x2717, 0xFF40, 2, 7, "2:1.4"},
      {0x2717, 0xFF40, 2, 8, "2:1.5"},
  };
  m = select_aoa_switch_target_index(two_same_phones, 0x2717, 0xFF40, 1, 5,
                                     "1:2.1", /*allow_vidpid_fallback=*/true);
  CHECK(!m.index.has_value() && m.ambiguous);

  m = select_aoa_switch_target_index(two_same_phones, 0x2717, 0xFF40, 2, 8,
                                     "2:1.5", /*allow_vidpid_fallback=*/true);
  CHECK(m.index.has_value() && *m.index == 1U && !m.ambiguous);

  m = select_aoa_switch_target_index(two_same_phones, 0x2717, 0xFF40, 1, 5,
                                     "1:1.4", /*allow_vidpid_fallback=*/true);
  CHECK(m.index.has_value() && *m.index == 0U && !m.ambiguous);

  // Rework P2-1: enumeration order must never let an address match with a
  // conflicting port override an exact physical port match.
  const AoaTargetMatchCandidate conflict_a{0x2717, 0xFF40, 2, 7, "2:1.5"};
  const AoaTargetMatchCandidate port_b{0x2717, 0xFF40, 2, 8, "2:1.4"};
  const auto order_ab = select_aoa_switch_target_index(
      {conflict_a, port_b}, 0x2717, 0xFF40, 2, 7, "2:1.4", true);
  const auto order_ba = select_aoa_switch_target_index(
      {port_b, conflict_a}, 0x2717, 0xFF40, 2, 7, "2:1.4", true);
  CHECK(order_ab.index.has_value() && *order_ab.index == 1U &&
        !order_ab.ambiguous);
  CHECK(order_ba.index.has_value() && *order_ba.index == 0U &&
        !order_ba.ambiguous);

  // Duplicate port suffixes and same-VID/PID devices without ports are ambiguous.
  const auto dup_suffix = select_aoa_switch_target_index(
      {{0x2717, 0xFF40, 1, 3, "1:1.4"}, {0x2717, 0xFF40, 2, 4, "2:1.4"}},
      0x2717, 0xFF40, 3, 9, "3:1.4", true);
  CHECK(!dup_suffix.index.has_value() && dup_suffix.ambiguous);

  const auto no_port_dup = select_aoa_switch_target_index(
      {{0x2717, 0xFF40, 1, 3, ""}, {0x2717, 0xFF40, 2, 4, ""}},
      0x2717, 0xFF40, 3, 9, "", true);
  CHECK(!no_port_dup.index.has_value() && no_port_dup.ambiguous);

  // Verify UsbDk open count is strictly 0 for ambiguous targets, RZ616,
  // explicit Bluetooth interfaces, and missing-descriptor candidates.
  int usbdk_open_count = 0;
  std::string gate_reason;
  const AoaCandidateDescriptor valid_phone_desc{
      0x2717, 0xFF40, 0x00, 0x00, 0x00, true, false, {{0x06, 0x01, 0x01}}};
  CHECK(!try_open_aoa_switch_target(
      {{0x2717, 0xFF40, 1, 3, "1:1.4"}, {0x2717, 0xFF40, 2, 4, "2:1.4"}},
      {valid_phone_desc, valid_phone_desc}, 0x2717, 0xFF40, 3, 9, "3:1.4",
      true, true, true,
      [&](std::size_t) {
        ++usbdk_open_count;
        return true;
      },
      gate_reason));
  CHECK(usbdk_open_count == 0);

  const AoaCandidateDescriptor rz616_desc{
      0x0E8D, 0x0616, 0xEF, 0x02, 0x01, true, false, {{0xE0, 0x01, 0x01}}};
  CHECK(!try_open_aoa_switch_target(
      {{0x0E8D, 0x0616, 1, 2, "1:2.1"}}, {rz616_desc}, 0x0E8D, 0x0616, 1, 2,
      "1:2.1", true, true, true,
      [&](std::size_t) {
        ++usbdk_open_count;
        return true;
      },
      gate_reason));
  CHECK(usbdk_open_count == 0);

  const AoaCandidateDescriptor bt_iface_desc{
      0x0E8D, 0x9999, 0x00, 0x00, 0x00, true, false, {{0xE0, 0x01, 0x01}}};
  CHECK(!try_open_aoa_switch_target(
      {{0x0E8D, 0x9999, 1, 2, "1:2.2"}}, {bt_iface_desc}, 0x0E8D, 0x9999, 1, 2,
      "1:2.2", true, true, true,
      [&](std::size_t) {
        ++usbdk_open_count;
        return true;
      },
      gate_reason));
  CHECK(usbdk_open_count == 0);

  const AoaCandidateDescriptor missing_cfg_desc{
      0x0E8D, 0x2008, 0x00, 0x00, 0x00, false, false, {}};
  CHECK(!try_open_aoa_switch_target(
      {{0x0E8D, 0x2008, 1, 2, "1:2.3"}}, {missing_cfg_desc}, 0x0E8D, 0x2008, 1,
      2, "1:2.3", false, true, true,
      [&](std::size_t) {
        ++usbdk_open_count;
        return true;
      },
      gate_reason));
  CHECK(usbdk_open_count == 0);
}

void test_aoa_cooldown_tracker_and_port_swap() {
  using namespace deskmate::windows;
  AoaCooldownTracker tracker;
  std::int64_t backoff_ms = 0;

  // Device A fails protocol twice on port 1:1.4 (no serial) -> 30s backoff.
  const std::string key_a =
      make_aoa_cooldown_key(0x0E8D, 0x2008, "", "1:1.4", 1, 5);
  CHECK(tracker.record_protocol_failure(key_a, "DevA", 1000, backoff_ms) == 1U);
  CHECK(backoff_ms == AoaCooldownTracker::kFirstUnsupportedBackoffMs);
  CHECK(tracker.record_protocol_failure(key_a, "DevA", 3000, backoff_ms) == 2U);
  CHECK(backoff_ms == AoaCooldownTracker::kRepeatedUnsupportedBackoffMs);
  CHECK(tracker.is_in_cooldown(key_a, 4000));

  // Unplug A; 1s later plug Device B (different VID:PID) on the same port.
  const std::string key_b =
      make_aoa_cooldown_key(0x2717, 0xFF40, "", "1:1.4", 1, 6);
  CHECK(key_b != key_a);
  tracker.prune({key_b}, 4000);
  CHECK(!tracker.is_in_cooldown(key_b, 4000));
  // Device A keeps its backoff across transient 1s absence / address change.
  const std::string key_a_new_addr =
      make_aoa_cooldown_key(0x0E8D, 0x2008, "", "1:1.4", 1, 9);
  CHECK(key_a_new_addr == key_a);
  CHECK(tracker.is_in_cooldown(key_a_new_addr, 4000));

  // Same VID/PID on same port with different reliable serials get distinct keys.
  const std::string sn1 =
      make_aoa_cooldown_key(0x2717, 0xFF40, "SN-001", "1:1.4", 1, 6);
  const std::string sn2 =
      make_aoa_cooldown_key(0x2717, 0xFF40, "SN-002", "1:1.4", 1, 7);
  CHECK(sn1 != sn2);
  tracker.record_protocol_failure(sn1, "Phone1", 4000, backoff_ms);
  CHECK(tracker.is_in_cooldown(sn1, 4500));
  CHECK(!tracker.is_in_cooldown(sn2, 4500));

  // After backoff expires and absence exceeds grace window, prune evicts all maps.
  tracker.prune({}, 40000);
  CHECK(tracker.tracked_last_seen_count() == 0U);
  CHECK(tracker.tracked_label_count() == 0U);
  CHECK(tracker.tracked_switch_cooldown_count() == 0U);

  // Success and manual clear immediately drop active cooldowns.
  tracker.record_protocol_failure(key_a, "DevA", 50000, backoff_ms);
  tracker.record_success(key_a);
  CHECK(!tracker.is_in_cooldown(key_a, 50100));
  tracker.record_switch_cooldown(key_b, 50000, 8000);
  tracker.clear();
  CHECK(!tracker.is_in_cooldown(key_b, 50100));
}

void test_frame_rate_and_bitrate_policy() {
  using namespace deskmate::windows;

  CHECK(std::abs(resolve_effective_refresh_hz(120.0, 60.0) - 120.0) < 0.001);
  CHECK(std::abs(resolve_effective_refresh_hz(119.88, 60.0) - 119.88) < 0.001);
  CHECK(std::abs(resolve_effective_refresh_hz(59.94, 60.0) - 59.94) < 0.001);
  CHECK(std::abs(resolve_effective_refresh_hz(144.0, 60.0) - 144.0) < 0.001);
  CHECK(std::abs(resolve_effective_refresh_hz(0.0, 60.0) - 60.0) < 0.001);
  CHECK(resolve_advertised_refresh_hz(false, 60) == 144);
  CHECK(resolve_advertised_refresh_hz(true, 120) == 120);
  CHECK(resolve_advertised_refresh_hz(true, 60) == 60);

  CHECK(deskmate::protocol::encode_refresh_hz(59.94) == 5994U);
  CHECK(deskmate::protocol::encode_refresh_hz(119.88) == 11988U);
  CHECK(deskmate::protocol::encode_refresh_hz(144.0) == 144U);
  CHECK(std::abs(deskmate::protocol::decode_refresh_hz(5994U) - 59.94) < 0.001);
  CHECK(std::abs(deskmate::protocol::decode_refresh_hz(11988U) - 119.88) < 0.001);
  CHECK(deskmate::protocol::format_refresh_hz(5994U) == "59.94");
  CHECK(deskmate::protocol::format_refresh_hz(11988U) == "119.88");
  CHECK(deskmate::protocol::format_refresh_hz(144U) == "144");

  const auto bps_hevc_60 = compute_target_bitrate_bps(2800, 1840, 60, true);
  const auto bps_hevc_120 = compute_target_bitrate_bps(2800, 1840, 120, true);
  const auto bps_hevc_144 = compute_target_bitrate_bps(2800, 1840, 144, true);
  const auto bps_h264_60 = compute_target_bitrate_bps(1920, 1200, 60, false);
  const auto bps_low = compute_target_bitrate_bps(640, 480, 30, true);
  // Bitrate policy clamps to [8M, 24M] to stay comfortably inside USB 2.0 AOA.
  CHECK(bps_low == 8'000'000U);
  CHECK(bps_hevc_60 >= 8'000'000U && bps_hevc_60 <= 24'000'000U);
  CHECK(bps_hevc_120 >= bps_hevc_60 && bps_hevc_120 <= 24'000'000U);
  CHECK(bps_hevc_144 >= bps_hevc_120 && bps_hevc_144 <= 24'000'000U);
  CHECK(bps_h264_60 >= 8'000'000U && bps_h264_60 <= 24'000'000U);
}

void test_high_fps_pacing_uses_absolute_deadlines() {
  using deskmate::windows::FramePacer;
  FramePacer pacer_120(120);
  CHECK(pacer_120.next_deadline_us(0) == 8333);
  CHECK(pacer_120.next_deadline_us(1000) == 16666);
  CHECK(pacer_120.next_deadline_us(2000) == 24999);
  // Falling behind by >= 1 period re-anchors immediately instead of bursting.
  CHECK(pacer_120.next_deadline_us(40000) == 48333);
  CHECK(pacer_120.next_deadline_us(41000) == 56666);
  CHECK(pacer_120.next_deadline_us(66666) == 74999);

  FramePacer pacer_90(90);
  CHECK(pacer_90.next_deadline_us(0) == 11111);
  CHECK(pacer_90.next_deadline_us(1000) == 22222);
  CHECK(pacer_90.next_deadline_us(2000) == 33333);

  FramePacer pacer_5994(59.94);
  CHECK(pacer_5994.next_deadline_us(0) == 16683);
  FramePacer pacer_11988(119.88);
  CHECK(pacer_11988.next_deadline_us(0) == 8342);
  FramePacer pacer_144(144.0);
  CHECK(pacer_144.next_deadline_us(0) == 6944);
}

void test_encoder_queue_retries_and_counts_only_replaced_frames() {
  deskmate::windows::LatestFrameQueue<int> queue;
  CHECK(!queue.peek().has_value());
  CHECK(!queue.push(7));
  CHECK(queue.peek() == 7);
  CHECK(queue.peek() == 7);
  queue.discard();
  CHECK(!queue.peek().has_value());
  CHECK(!queue.push(8));
  CHECK(queue.take() == 8);
  CHECK(!queue.peek().has_value());
  CHECK(queue.restore_if_empty(8));
  CHECK(!queue.restore_if_empty(7));
  CHECK(queue.peek() == 8);
  CHECK(queue.push(9));
  CHECK(queue.peek() == 9);
  CHECK(queue.push(10));
  CHECK(queue.peek() == 10);
}

void test_session_link_oversized_keyframe_requests_local_idr() {
  class Pipe {
   public:
    deskmate::protocol::IoResult read(std::span<std::uint8_t> destination) {
      std::lock_guard lock(mutex_);
      if (offset_ == bytes_.size()) {
        return {deskmate::protocol::IoStatus::WouldBlock, 0};
      }
      const std::size_t take =
          std::min(destination.size(), bytes_.size() - offset_);
      std::copy_n(bytes_.begin() + static_cast<std::ptrdiff_t>(offset_), take,
                  destination.begin());
      offset_ += take;
      return {deskmate::protocol::IoStatus::Ok, take};
    }

    deskmate::protocol::IoResult write(std::span<const std::uint8_t> source) {
      std::lock_guard lock(mutex_);
      bytes_.insert(bytes_.end(), source.begin(), source.end());
      return {deskmate::protocol::IoStatus::Ok, source.size()};
    }

   private:
    std::mutex mutex_;
    std::vector<std::uint8_t> bytes_;
    std::size_t offset_{};
  };

  class PipeTransport final : public deskmate::windows::LinkTransport {
   public:
    PipeTransport(std::shared_ptr<Pipe> inbound,
                  std::shared_ptr<Pipe> outbound)
        : inbound_(std::move(inbound)), outbound_(std::move(outbound)) {}

    deskmate::protocol::IoResult read(
        std::span<std::uint8_t> destination) override {
      return inbound_->read(destination);
    }
    deskmate::protocol::IoResult write(
        std::span<const std::uint8_t> source) override {
      return outbound_->write(source);
    }
    [[nodiscard]] bool alive() const override { return true; }

   private:
    std::shared_ptr<Pipe> inbound_;
    std::shared_ptr<Pipe> outbound_;
  };

  auto host_to_device = std::make_shared<Pipe>();
  auto device_to_host = std::make_shared<Pipe>();
  deskmate::platform::AoaIdentity identity;
  identity.product = "MatePad";
  identity.port_path = "7:1";

  deskmate::windows::SessionLink link(
      std::make_unique<PipeTransport>(device_to_host, host_to_device), identity,
      21U, 0x01020309U, 1U, 1920, 1200, 120, false, true);
  deskmate::protocol::SteadyClock clock;
  PipeTransport device_transport(host_to_device, device_to_host);
  deskmate::protocol::DeviceSession device(
      device_transport, clock,
      deskmate::platform::make_device_session_config(
          0xC1D2E3F4U, 1920, 1200, 120, false),
      nullptr);
  device.start();
  for (int i = 0; i < 6; ++i) {
    device.pump();
    link.pump();
  }
  CHECK(link.state() == deskmate::protocol::SessionState::Streaming);
  CHECK(!link.consume_local_keyframe_request());

  // Oversized (> 3060 KiB = 255 x 12 KiB) keyframe is rejected by the scheduler;
  // SessionLink must still gate subsequent P-frames and request a fresh IDR.
  std::vector<std::uint8_t> oversized_idr(3061U * 1024U, 0x65);
  link.submit_video(std::move(oversized_idr), 1000U, true);
  link.pump();
  CHECK(link.stats().frames_sent == 0U);
  CHECK(link.stats().frames_dropped == 1U);
  CHECK(link.consume_local_keyframe_request());
  CHECK(link.local_keyframe_request_source() ==
        deskmate::platform::RecoveryRequestSource::QueueOverflow);
  CHECK(!link.consume_local_keyframe_request());

  // While drop_until_keyframe_ remains true, consume_local_keyframe_request()
  // must re-trigger every 250 ms so a missed IDR never stalls at 0 Mbps.
  std::this_thread::sleep_for(std::chrono::milliseconds(90));
  CHECK(!link.consume_local_keyframe_request());
  std::this_thread::sleep_for(std::chrono::milliseconds(170));
  CHECK(link.consume_local_keyframe_request());
  CHECK(!link.consume_local_keyframe_request());

  // Subsequent P-frame is suppressed until a valid keyframe arrives.
  link.submit_video(std::vector<std::uint8_t>{0x41}, 2000U, false);
  link.pump();
  CHECK(link.stats().frames_sent == 0U);
  CHECK(link.stats().frames_dropped == 2U);

  // Normal-sized keyframe clears the gate once pump() confirms it was Sent.
  link.submit_video(std::vector<std::uint8_t>{0x65, 0x88}, 3000U, true);
  link.pump();
  CHECK(link.stats().frames_sent == 1U);
  std::this_thread::sleep_for(std::chrono::milliseconds(260));
  CHECK(!link.consume_local_keyframe_request());

  link.stop();
  device.stop();
}

void test_bulk_out_chunking_avoids_usb_packet_multiples() {
  using deskmate::windows::select_bulk_out_chunk_bytes;
  CHECK(select_bulk_out_chunk_bytes(0) == 0U);
  CHECK(select_bulk_out_chunk_bytes(12320) == 12320U);

  const std::vector<std::size_t> critical_sizes{
      1,    64,   511,  512,   513,   1024,  4096,
      5120, 8192, 12288, 12320, 15360, 16384, 24576, 32768};
  for (std::size_t total : critical_sizes) {
    std::size_t sent = 0;
    while (sent < total) {
      const std::size_t chunk = select_bulk_out_chunk_bytes(total - sent, 16384);
      CHECK(chunk > 0U);
      CHECK(chunk <= 16384U);
      CHECK((chunk % 512U) != 0U);
      CHECK((chunk % 1024U) != 0U);
      sent += chunk;
    }
    CHECK(sent == total);
  }
}

void test_two_slot_frame_queue_and_touch_capability_helper() {
  deskmate::windows::LatestFrameQueue<int, 2> queue;
  CHECK(queue.empty());
  CHECK(!queue.replace(10).has_value());
  CHECK(!queue.replace(20).has_value());
  auto evicted = queue.replace(30);
  CHECK(evicted.has_value() && *evicted == 10);
  auto first = queue.take();
  CHECK(first.has_value() && *first == 20);
  CHECK(queue.restore_front(20));
  CHECK(!queue.restore_front(99));
  auto restored = queue.take();
  CHECK(restored.has_value() && *restored == 20);
  auto last = queue.take();
  CHECK(last.has_value() && *last == 30);
  CHECK(queue.empty());

  using deskmate::windows::TouchInputMode;
  using deskmate::windows::describe_touch_capability;
  const auto native_ok =
      describe_touch_capability(TouchInputMode::NativeTouch, true);
  CHECK(native_ok.native_touch_available && !native_ok.fallback_active);
  const auto native_fb =
      describe_touch_capability(TouchInputMode::NativeTouch, false);
  CHECK(!native_fb.native_touch_available && native_fb.fallback_active);
  const auto compat =
      describe_touch_capability(TouchInputMode::CompatibleGestures, true);
  CHECK(compat.native_touch_available && !compat.fallback_active);
}

void test_idle_keepalive_policy_and_pacing() {
  using deskmate::windows::compute_idle_acquire_wait_ms;
  using deskmate::windows::resolve_idle_keepalive_hz;

  CHECK(resolve_idle_keepalive_hz(120, true, -1) == 120);
  CHECK(resolve_idle_keepalive_hz(90, true, -1) == 90);
  CHECK(resolve_idle_keepalive_hz(120, false, 0) == 0);
  CHECK(resolve_idle_keepalive_hz(120, true, 60) == 60);
  CHECK(resolve_idle_keepalive_hz(30, true, 120) == 30);
  CHECK(resolve_idle_keepalive_hz(0, true, -1) == 1);

  CHECK(compute_idle_acquire_wait_ms(100'000, 116'667, true) == 4U);
  CHECK(compute_idle_acquire_wait_ms(100'000, 0, false) == 8U);
  CHECK(compute_idle_acquire_wait_ms(100'000, 116'667, false) == 8U);
  CHECK(compute_idle_acquire_wait_ms(109'167, 116'667, false) == 4U);
  CHECK(compute_idle_acquire_wait_ms(112'167, 116'667, false) == 0U);
  CHECK(compute_idle_acquire_wait_ms(114'667, 116'667, false) == 0U);
  CHECK(compute_idle_acquire_wait_ms(120'000, 116'667, false) == 0U);

  // Simulated 60 Hz idle loop: short DXGI slices step down into the <=4.5 ms
  // high-resolution pacing_timer_ tail (return 0U) so every tick lands at 16.67 ms.
  constexpr std::int64_t kPeriodUs = 16'667;
  std::int64_t now_us = 1'000'000;
  std::int64_t deadline_us = now_us + kPeriodUs;
  for (int i = 0; i < 60; ++i) {
    int iterations = 0;
    while (iterations++ < 10) {
      const auto wait_ms =
          compute_idle_acquire_wait_ms(now_us, deadline_us, false);
      if (wait_ms == 0U) {
        now_us = std::max(now_us, deadline_us);
        break;
      }
      CHECK(wait_ms <= 8U);
      now_us += static_cast<std::int64_t>(wait_ms) * 1000;
    }
    CHECK(now_us >= deadline_us);
    CHECK(now_us - deadline_us < 1000);
    deadline_us += kPeriodUs;
  }
}

void test_annex_b_vcl_detection_filters_parameter_sets() {
  using deskmate::windows::annex_b_has_vcl_nal;
  const std::vector<std::uint8_t> h264_sps_pps{
      0x00, 0x00, 0x00, 0x01, 0x67, 0x42, 0x80, 0x1E,
      0x00, 0x00, 0x00, 0x01, 0x68, 0xCE, 0x3C, 0x80,
      0x00, 0x00, 0x00, 0x01, 0x06, 0x05, 0x01};
  CHECK(!annex_b_has_vcl_nal(h264_sps_pps, false));

  const std::vector<std::uint8_t> h264_idr{
      0x00, 0x00, 0x00, 0x01, 0x67, 0x42,
      0x00, 0x00, 0x00, 0x01, 0x65, 0x88};
  CHECK(annex_b_has_vcl_nal(h264_idr, false));

  const std::vector<std::uint8_t> h264_p{0x00, 0x00, 0x00, 0x01, 0x41, 0x9A};
  CHECK(annex_b_has_vcl_nal(h264_p, false));

  const std::vector<std::uint8_t> hevc_param_only{
      0x00, 0x00, 0x00, 0x01, 0x40, 0x01, 0x0C,
      0x00, 0x00, 0x00, 0x01, 0x42, 0x01, 0x01,
      0x00, 0x00, 0x00, 0x01, 0x44, 0x01, 0xC0,
      0x00, 0x00, 0x00, 0x01, 0x46, 0x01, 0x50};
  CHECK(!annex_b_has_vcl_nal(hevc_param_only, true));

  const std::vector<std::uint8_t> hevc_idr{
      0x00, 0x00, 0x00, 0x01, 0x26, 0x01, 0xAF};
  CHECK(annex_b_has_vcl_nal(hevc_idr, true));

  const std::vector<std::uint8_t> hevc_trail{
      0x00, 0x00, 0x00, 0x01, 0x02, 0x01, 0xD0};
  CHECK(annex_b_has_vcl_nal(hevc_trail, true));
}

void test_session_link_video_congestion_probe() {
  class InertTransport final : public deskmate::windows::LinkTransport {
   public:
    deskmate::protocol::IoResult read(std::span<std::uint8_t>) override {
      return {deskmate::protocol::IoStatus::WouldBlock, 0};
    }
    deskmate::protocol::IoResult write(
        std::span<const std::uint8_t> source) override {
      return {deskmate::protocol::IoStatus::Ok, source.size()};
    }
    [[nodiscard]] bool alive() const override { return true; }
  };

  deskmate::platform::AoaIdentity id;
  id.product = "MatePad";
  id.port_path = "7:2";
  deskmate::windows::SessionLink link(std::make_unique<InertTransport>(), id,
                                      22U, 0x11223344U, 1U, 1920, 1200, 120,
                                      true, true);
  CHECK(!link.video_congested());
  for (int i = 0; i < 3; ++i) {
    link.submit_video(std::vector<std::uint8_t>{0x00, 0x00, 0x01, 0x65},
                      static_cast<std::uint64_t>(1000 + i), i == 0);
    CHECK(!link.video_congested());
  }
  link.submit_video(std::vector<std::uint8_t>{0x00, 0x00, 0x01, 0x41}, 1003,
                    false);
  CHECK(link.video_congested());
  link.pump();
  CHECK(!link.video_congested());
  link.stop();
}

void test_bt709_limited_bgra_to_nv12() {
  using deskmate::windows::convert_bgra_to_nv12_bt709_limited;

  // 2x2 BGRA frame; the converter must emit studio-swing BT.709.
  auto convert = [](std::uint8_t b, std::uint8_t g, std::uint8_t r,
                    std::vector<std::uint8_t>& nv12) {
    const std::uint8_t bgra[4] = {b, g, r, 255};
    convert_bgra_to_nv12_bt709_limited(bgra, 4, 1, 1, 2, 2, nv12);
  };

  std::vector<std::uint8_t> nv12;
  convert(0, 0, 0, nv12);
  CHECK(nv12.size() == 2U * 2U * 3U / 2U);
  CHECK(nv12[0] == 16 && nv12[1] == 16);
  CHECK(nv12[4] == 128 && nv12[5] == 128);

  convert(255, 255, 255, nv12);
  CHECK(nv12[0] == 235);
  CHECK(nv12[4] == 128 && nv12[5] == 128);

  // Pure primaries exercise both the luma and the chroma matrices.
  convert(0, 0, 255, nv12);  // red
  CHECK(nv12[0] == 63);
  CHECK(nv12[4] == 102);
  CHECK(nv12[5] == 240);
  convert(0, 255, 0, nv12);  // green
  CHECK(nv12[0] == 172);
  CHECK(nv12[4] == 42);
  CHECK(nv12[5] == 26);
  convert(255, 0, 0, nv12);  // blue
  CHECK(nv12[0] == 32);
  CHECK(nv12[4] == 240);
  CHECK(nv12[5] == 118);

  // Every sample must stay inside the declared limited ranges.
  for (int b = 0; b <= 255; b += 15) {
    for (int g = 0; g <= 255; g += 15) {
      for (int r = 0; r <= 255; r += 15) {
        convert(static_cast<std::uint8_t>(b), static_cast<std::uint8_t>(g),
                static_cast<std::uint8_t>(r), nv12);
        CHECK(nv12[0] >= 16 && nv12[0] <= 235);
        CHECK(nv12[4] >= 16 && nv12[4] <= 240);
        CHECK(nv12[5] >= 16 && nv12[5] <= 240);
      }
    }
  }

  // Invalid input clears the destination instead of producing garbage.
  convert_bgra_to_nv12_bt709_limited(nullptr, 4, 1, 1, 2, 2, nv12);
  CHECK(nv12.empty());
  const std::uint8_t bgra[4] = {0, 0, 0, 255};
  convert_bgra_to_nv12_bt709_limited(bgra, 4, 0, 1, 2, 2, nv12);
  CHECK(nv12.empty());
}

void test_display_path_activation_planner() {
  using namespace deskmate::windows;

  auto make_path = [](std::uint32_t adapter_low, std::uint32_t target,
                      std::uint32_t source, bool active, DisplayPathKind kind) {
    DisplayPathState path;
    path.address.adapter_low = adapter_low;
    path.address.target_id = target;
    path.source_adapter_low = adapter_low;
    path.source_id = source;
    path.active = active;
    path.target_available = true;
    path.kind = kind;
    return path;
  };

  // "Second screen only": one active physical HDMI monitor, the laptop panel
  // and the virtual display are both inactive/available. A blind
  // SDC_TOPOLOGY_EXTEND would light up the laptop panel.
  std::vector<DisplayPathState> paths{
      make_path(1, 10, 0, true, DisplayPathKind::Physical),
      make_path(1, 11, 0, false, DisplayPathKind::Physical),
      make_path(2, 20, 0, false, DisplayPathKind::Virtual),
  };
  DisplayPathPlan plan = plan_display_path_activation(paths, false);
  CHECK(!plan.changed);
  CHECK(plan.paths[0].active);
  CHECK(!plan.paths[1].active);
  CHECK(!plan.paths[2].active);

  plan = plan_display_path_activation(paths, true);
  CHECK(plan.changed);
  CHECK(plan.paths[0].active);
  CHECK(!plan.paths[1].active);
  CHECK(plan.paths[2].active);
  CHECK(plan.paths[2].source_mode_index == kDisplayPathModeIndexInvalid);
  CHECK(plan.paths[2].target_mode_index == kDisplayPathModeIndexInvalid);
  // Inactive paths report an unreliable source adapter; activation must
  // re-point the new path at the adapter that owns its target.
  CHECK(plan.paths[2].source_adapter_low == 2);

  // Cloned topology: physical + virtual share adapter 1/source 0. The split
  // must keep the physical path as source owner and give the virtual path a
  // free source id, without touching inactive physical panels.
  std::vector<DisplayPathState> clone{
      make_path(1, 10, 0, true, DisplayPathKind::Physical),
      make_path(1, 20, 0, true, DisplayPathKind::Virtual),
      make_path(1, 11, 0, false, DisplayPathKind::Physical),
  };
  plan = plan_display_path_activation(clone, false);
  CHECK(plan.changed);
  CHECK(plan.paths[0].source_id == 0);
  CHECK(plan.paths[1].active);
  CHECK(plan.paths[1].source_id != 0);
  CHECK(plan.paths[1].source_mode_index == kDisplayPathModeIndexInvalid);
  CHECK(!plan.paths[2].active);

  // Source-id collision on an inactive virtual target gets re-allocated
  // instead of silently mirroring an existing active path.
  std::vector<DisplayPathState> collision{
      make_path(1, 10, 0, true, DisplayPathKind::Physical),
      make_path(1, 20, 0, false, DisplayPathKind::Virtual),
  };
  plan = plan_display_path_activation(collision, true);
  CHECK(plan.changed);
  CHECK(plan.paths[1].active);
  CHECK(plan.paths[1].source_id != plan.paths[0].source_id);

  // Clone detection uses the *source* adapter, not the target adapter: a
  // multi-GPU path can be sourced from adapter 1 while its target sits on
  // adapter 2.
  std::vector<DisplayPathState> cross_adapter{
      make_path(1, 10, 0, true, DisplayPathKind::Physical),
      make_path(2, 20, 0, true, DisplayPathKind::Virtual),
  };
  cross_adapter[1].source_adapter_low = 1;
  plan = plan_display_path_activation(cross_adapter, false);
  CHECK(plan.changed);
  CHECK(plan.paths[1].source_adapter_low == 1);
  CHECK(plan.paths[1].source_id != plan.paths[0].source_id);

  // An unavailable virtual target must never be activated.
  std::vector<DisplayPathState> unavailable{
      make_path(1, 10, 0, true, DisplayPathKind::Physical),
      make_path(2, 20, 0, false, DisplayPathKind::Virtual),
  };
  unavailable[1].target_available = false;
  plan = plan_display_path_activation(unavailable, true);
  CHECK(!plan.changed);
  CHECK(!plan.paths[1].active);

  // Already-extended topology is a no-op.
  std::vector<DisplayPathState> extended{
      make_path(1, 10, 0, true, DisplayPathKind::Physical),
      make_path(2, 20, 0, true, DisplayPathKind::Virtual),
  };
  plan = plan_display_path_activation(extended, true);
  CHECK(!plan.changed);

  // QDC_ALL_PATHS returns the Cartesian product (source x target) for each
  // adapter. A single inactive virtual target listed on many source rows must
  // be activated on exactly one row; every other row stays inactive.
  std::vector<DisplayPathState> cartesian_inactive{
      make_path(1, 10, 0, true, DisplayPathKind::Physical),
      make_path(2, 20, 0, false, DisplayPathKind::Virtual),
      make_path(2, 20, 1, false, DisplayPathKind::Virtual),
      make_path(2, 20, 2, false, DisplayPathKind::Virtual),
      make_path(2, 20, 3, false, DisplayPathKind::Virtual),
  };
  plan = plan_display_path_activation(cartesian_inactive, true);
  CHECK(plan.changed);
  int active_virtual_rows = 0;
  for (const auto& p : plan.paths) {
    if (p.kind == DisplayPathKind::Virtual && p.active) {
      ++active_virtual_rows;
    }
  }
  CHECK(active_virtual_rows == 1);
  CHECK(plan.paths[1].active);
  CHECK(!plan.paths[2].active);
  CHECK(!plan.paths[3].active);
  CHECK(!plan.paths[4].active);

  // An already-active virtual target must not be activated again through its
  // other (inactive) source rows.
  std::vector<DisplayPathState> cartesian_already_active{
      make_path(1, 10, 0, true, DisplayPathKind::Physical),
      make_path(2, 20, 0, true, DisplayPathKind::Virtual),
      make_path(2, 20, 1, false, DisplayPathKind::Virtual),
      make_path(2, 20, 2, false, DisplayPathKind::Virtual),
  };
  plan = plan_display_path_activation(cartesian_already_active, true);
  CHECK(!plan.changed);
  CHECK(plan.paths[1].active);
  CHECK(!plan.paths[2].active);
  CHECK(!plan.paths[3].active);

  // Pre-existing physical-physical clone group must never be broken.
  std::vector<DisplayPathState> phys_clone{
      make_path(1, 10, 0, true, DisplayPathKind::Physical),
      make_path(1, 11, 0, true, DisplayPathKind::Physical),
  };
  plan = plan_display_path_activation(phys_clone, false);
  CHECK(!plan.changed);
  CHECK(plan.paths[0].active && plan.paths[0].source_id == 0);
  CHECK(plan.paths[1].active && plan.paths[1].source_id == 0);

  // Issue #73 / P1-1 rework matrix: A=external active (71518:17043201),
  // B=internal closed before ADD (71518:17043204), V=virtual (71518:83886336).
  {
    const std::vector<DisplayPathState> before{
        make_path(71518, 17043201, 0, true, DisplayPathKind::Physical),
        make_path(71518, 17043204, 0, false, DisplayPathKind::Physical),
    };
    const auto snapshot = build_display_path_snapshot(before);
    CHECK(snapshot.valid);

    auto make_opts = [&](const std::vector<DisplayPathAddress>& wl,
                         bool activate_inactive) {
      DisplayPathPlanOptions o;
      o.activate_inactive_virtuals = activate_inactive;
      o.restore_transient_physicals = true;
      o.target_whitelist = wl;
      o.protected_targets = snapshot.active_targets;
      o.protected_physical_bindings = snapshot.active_physical_bindings;
      o.inactive_physical_to_restore = snapshot.inactive_physical_targets;
      return o;
    };

    auto find_path = [](const std::vector<DisplayPathState>& list,
                        std::uint32_t target) -> const DisplayPathState* {
      for (const auto& p : list) {
        if (p.address.target_id == target) return &p;
      }
      return nullptr;
    };

    // Row 1: 0 / 0 / 0 -> A=0, B=off, V independent.
    const std::vector<DisplayPathState> row1{
        make_path(71518, 17043201, 0, true, DisplayPathKind::Physical),
        make_path(71518, 17043204, 0, true, DisplayPathKind::Physical),
        make_path(71518, 83886336, 0, true, DisplayPathKind::Virtual),
    };
    const auto added_virtuals = find_new_virtual_targets(snapshot, row1);
    CHECK(added_virtuals.size() == 1U &&
          added_virtuals[0].target_id == 83886336U);
    const auto scoped1 =
        plan_display_path_activation(row1, make_opts(added_virtuals, true));
    CHECK(scoped1.changed);
    CHECK(find_path(scoped1.paths, 17043201)->active &&
          find_path(scoped1.paths, 17043201)->source_id == 0);
    CHECK(!find_path(scoped1.paths, 17043204)->active);
    CHECK(find_path(scoped1.paths, 83886336)->active &&
          find_path(scoped1.paths, 83886336)->source_id != 0);

    // Same Row 1 with reversed path order [V, B, A].
    const std::vector<DisplayPathState> row1_rev{row1[2], row1[1], row1[0]};
    const auto scoped1_rev =
        plan_display_path_activation(row1_rev, make_opts(added_virtuals, true));
    CHECK(find_path(scoped1_rev.paths, 17043201)->active &&
          find_path(scoped1_rev.paths, 17043201)->source_id == 0);
    CHECK(!find_path(scoped1_rev.paths, 17043204)->active);
    CHECK(find_path(scoped1_rev.paths, 83886336)->active &&
          find_path(scoped1_rev.paths, 83886336)->source_id != 0);

    // Row 2: V already independent (1), A & B transiently cloned (0 / 0 / 1)
    // -> A=0, B=off, V=1.
    const std::vector<DisplayPathState> row2{
        make_path(71518, 17043201, 0, true, DisplayPathKind::Physical),
        make_path(71518, 17043204, 0, true, DisplayPathKind::Physical),
        make_path(71518, 83886336, 1, true, DisplayPathKind::Virtual),
    };
    const auto scoped2 =
        plan_display_path_activation(row2, make_opts(added_virtuals, false));
    CHECK(scoped2.changed);
    CHECK(find_path(scoped2.paths, 17043201)->active &&
          find_path(scoped2.paths, 17043201)->source_id == 0);
    CHECK(!find_path(scoped2.paths, 17043204)->active);
    CHECK(find_path(scoped2.paths, 83886336)->active &&
          find_path(scoped2.paths, 83886336)->source_id == 1);

    // Row 3: V inactive (pending activation), A & B transiently cloned
    // (0 / 0 / off) -> A=0, B=off, V independent.
    const std::vector<DisplayPathState> row3{
        make_path(71518, 17043201, 0, true, DisplayPathKind::Physical),
        make_path(71518, 17043204, 0, true, DisplayPathKind::Physical),
        make_path(71518, 83886336, 0, false, DisplayPathKind::Virtual),
    };
    const auto scoped3 =
        plan_display_path_activation(row3, make_opts(added_virtuals, true));
    CHECK(scoped3.changed);
    CHECK(find_path(scoped3.paths, 17043201)->active &&
          find_path(scoped3.paths, 17043201)->source_id == 0);
    CHECK(!find_path(scoped3.paths, 17043204)->active);
    CHECK(find_path(scoped3.paths, 83886336)->active &&
          find_path(scoped3.paths, 83886336)->source_id != 0);

    // Row 4: Reusing existing V without whitelist while user intentionally
    // cloned A & B -> keep A & B sharing source 0, move ONLY V!
    const std::vector<DisplayPathState> row4{
        make_path(71518, 17043201, 0, true, DisplayPathKind::Physical),
        make_path(71518, 17043204, 0, true, DisplayPathKind::Physical),
        make_path(71518, 83886336, 0, true, DisplayPathKind::Virtual),
    };
    const auto reuse_plan = plan_display_path_activation(row4, false);
    CHECK(reuse_plan.changed);
    CHECK(find_path(reuse_plan.paths, 17043201)->active &&
          find_path(reuse_plan.paths, 17043201)->source_id == 0);
    CHECK(find_path(reuse_plan.paths, 17043204)->active &&
          find_path(reuse_plan.paths, 17043204)->source_id == 0);
    CHECK(find_path(reuse_plan.paths, 83886336)->active &&
          find_path(reuse_plan.paths, 83886336)->source_id != 0);

    // Concurrent user layout change (AOC unplugged, B sole physical): keep B ON!
    const std::vector<DisplayPathState> after_unplug{
        make_path(71518, 17043204, 0, true, DisplayPathKind::Physical),
        make_path(71518, 83886336, 0, true, DisplayPathKind::Virtual),
    };
    const auto scoped_unplug = plan_display_path_activation(
        after_unplug, make_opts(added_virtuals, true));
    CHECK(scoped_unplug.changed);
    CHECK(find_path(scoped_unplug.paths, 17043204)->active);
    CHECK(find_path(scoped_unplug.paths, 83886336)->active &&
          find_path(scoped_unplug.paths, 83886336)->source_id != 0);

    // Concurrent user layout change (A source ID changed 0 -> 2): keep B ON!
    const std::vector<DisplayPathState> after_rearrange{
        make_path(71518, 17043201, 2, true, DisplayPathKind::Physical),
        make_path(71518, 17043204, 2, true, DisplayPathKind::Physical),
        make_path(71518, 83886336, 2, true, DisplayPathKind::Virtual),
    };
    const auto scoped_rearrange = plan_display_path_activation(
        after_rearrange, make_opts(added_virtuals, true));
    CHECK(find_path(scoped_rearrange.paths, 17043204)->active);
    CHECK(find_path(scoped_rearrange.paths, 83886336)->active &&
          find_path(scoped_rearrange.paths, 83886336)->source_id != 2);

    // Invalid baseline snapshot must never classify existing virtuals as new.
    const DisplayPathSnapshot invalid_snap;
    CHECK(!invalid_snap.valid);
    CHECK(find_new_virtual_targets(invalid_snap, row1).empty());
    const auto inv_res = resolve_new_virtual_target(invalid_snap, row1);
    CHECK(!inv_res.target.has_value() && inv_res.reason == "snapshot_invalid");

    // Multiple newly exposed virtual targets are flagged ambiguous.
    const std::vector<DisplayPathState> two_new_virtuals{
        make_path(71518, 17043201, 0, true, DisplayPathKind::Physical),
        make_path(2, 500, 0, false, DisplayPathKind::Virtual),
        make_path(2, 501, 0, false, DisplayPathKind::Virtual),
    };
    const auto amb = resolve_new_virtual_target(snapshot, two_new_virtuals);
    CHECK(!amb.target.has_value() && amb.ambiguous);

    // Two tablets / existing session virtual target: scoped plan leaves the
    // existing virtual target untouched and only activates the new target.
    const std::vector<DisplayPathState> two_tablets_before{
        make_path(71518, 17043201, 0, true, DisplayPathKind::Physical),
        make_path(2, 500, 0, true, DisplayPathKind::Virtual),
    };
    const auto two_snap = build_display_path_snapshot(two_tablets_before);
    const std::vector<DisplayPathState> two_tablets_after{
        make_path(71518, 17043201, 0, true, DisplayPathKind::Physical),
        make_path(2, 500, 0, true, DisplayPathKind::Virtual),
        make_path(2, 501, 0, false, DisplayPathKind::Virtual),
    };
    const auto second_added =
        find_new_virtual_targets(two_snap, two_tablets_after);
    CHECK(second_added.size() == 1U && second_added[0].target_id == 501U);
    DisplayPathPlanOptions two_opts;
    two_opts.activate_inactive_virtuals = true;
    two_opts.target_whitelist = second_added;
    two_opts.protected_targets = two_snap.active_targets;
    const auto two_plan =
        plan_display_path_activation(two_tablets_after, two_opts);
    CHECK(two_plan.changed);
    CHECK(two_plan.paths[0].active && two_plan.paths[0].source_id == 0);
    CHECK(two_plan.paths[1].active && two_plan.paths[1].source_id == 0);
    CHECK(two_plan.paths[2].active && two_plan.paths[2].source_id != 0);

    // verify_extended_topology_result checks target independence & physical integrity.
    CHECK(verify_extended_topology_result(
              snapshot, scoped1.paths, DisplayPathAddress{71518, 0, 83886336})
              .ok);
    CHECK(!verify_extended_topology_result(
               snapshot, row1, DisplayPathAddress{71518, 0, 83886336})
               .ok);
    CHECK(!verify_extended_topology_result(
               snapshot, after_unplug, DisplayPathAddress{71518, 0, 83886336})
               .ok);
  }

  // Issue #73 writeback regression: verify apply_display_path_state preserves
  // the full 32-bit modeInfoIdx (both non-zero valid index 3 and 0xFFFFFFFF)
  // without corrupting the low 16 bits via cloneGroupId.
  {
    struct MockLuid {
      std::uint32_t LowPart{};
      std::int32_t HighPart{};
    };
    struct MockSourceInfo {
      MockLuid adapterId{};
      std::uint32_t id{};
      struct CloneGroupBits {
        std::uint32_t cloneGroupId : 16;
        std::uint32_t sourceModeInfoIdx : 16;
      };
      union {
        std::uint32_t modeInfoIdx;
        CloneGroupBits bits;
      };
    };
    struct MockTargetInfo {
      MockLuid adapterId{};
      std::uint32_t id{};
      std::uint32_t modeInfoIdx{};
    };
    struct MockPathInfo {
      MockSourceInfo sourceInfo{};
      MockTargetInfo targetInfo{};
      std::uint32_t flags{};
    };

    MockPathInfo p_valid{};
    p_valid.flags = 0x00000002U;  // BOOT_PERSISTENT
    DisplayPathState s_valid =
        make_path(71518, 17043201, 0, true, DisplayPathKind::Physical);
    s_valid.source_mode_index = 3U;
    s_valid.target_mode_index = 7U;
    apply_display_path_state(s_valid, p_valid);
    CHECK(p_valid.sourceInfo.modeInfoIdx == 3U);
    CHECK(p_valid.targetInfo.modeInfoIdx == 7U);
    CHECK((p_valid.flags & 0x00000003U) == 0x00000003U);

    MockPathInfo p_invalid{};
    DisplayPathState s_invalid =
        make_path(71518, 83886336, 1, true, DisplayPathKind::Virtual);
    s_invalid.source_mode_index = kDisplayPathModeIndexInvalid;
    s_invalid.target_mode_index = kDisplayPathModeIndexInvalid;
    apply_display_path_state(s_invalid, p_invalid);
    CHECK(p_invalid.sourceInfo.modeInfoIdx == 0xFFFFFFFFU);
    CHECK(p_invalid.targetInfo.modeInfoIdx == 0xFFFFFFFFU);

#ifdef _WIN32
    DISPLAYCONFIG_PATH_INFO win_valid{};
    win_valid.flags = 0x00000002U;
    apply_display_path_state(s_valid, win_valid, DISPLAYCONFIG_PATH_ACTIVE);
    CHECK(win_valid.sourceInfo.modeInfoIdx == 3U);
    CHECK(win_valid.targetInfo.modeInfoIdx == 7U);
    CHECK((win_valid.flags & (DISPLAYCONFIG_PATH_ACTIVE | 0x2U)) ==
          (DISPLAYCONFIG_PATH_ACTIVE | 0x2U));

    DISPLAYCONFIG_PATH_INFO win_invalid{};
    apply_display_path_state(s_invalid, win_invalid, DISPLAYCONFIG_PATH_ACTIVE);
    CHECK(win_invalid.sourceInfo.modeInfoIdx == DISPLAYCONFIG_PATH_MODE_IDX_INVALID);
    CHECK(win_invalid.targetInfo.modeInfoIdx == DISPLAYCONFIG_PATH_MODE_IDX_INVALID);
#endif
  }

  // P2-2: Scoped deterministic configuration failure backoff retries once
  // after backoff, pauses only the matching (physical topology, request scope,
  // stage, error code) after 2 consecutive identical failures, never blocks
  // unrelated devices/specs, ignores VDD-only churn, and resets on manual
  // retry or genuine external physical topology change.
  {
    const std::vector<DisplayPathState> topo_a{
        make_path(71518, 17043201, 0, true, DisplayPathKind::Physical),
    };
    const std::vector<DisplayPathState> topo_a_with_vdd{
        make_path(71518, 17043201, 0, true, DisplayPathKind::Physical),
        make_path(71518, 83886336, 1, true, DisplayPathKind::Virtual),
    };
    const std::vector<DisplayPathState> topo_b{
        make_path(71518, 17043201, 0, true, DisplayPathKind::Physical),
        make_path(71518, 17043204, 1, true, DisplayPathKind::Physical),
    };
    const std::string fp_a = build_physical_topology_fingerprint(topo_a);
    const std::string fp_a_vdd =
        build_physical_topology_fingerprint(topo_a_with_vdd);
    const std::string fp_b = build_physical_topology_fingerprint(topo_b);
    CHECK(fp_a == fp_a_vdd);
    CHECK(fp_a != fp_b);

    VirtualDisplayCreateBackoff backoff;
    // First failure: exponential backoff only, NOT paused!
    backoff.record_deterministic_failure_scoped(1000, true, fp_a, "1280x720@60",
                                                "validate", 87);
    CHECK(!backoff.allows_scoped(1500, fp_a, "1280x720@60"));
    CHECK(backoff.allows_scoped(20000, fp_a, "1280x720@60"));
    // Unrelated device/spec on the same topology is NOT blocked.
    CHECK(backoff.allows_scoped(1500, fp_a, "2560x1600@120"));

    // Second identical failure: pauses ONLY this scope on fp_a.
    backoff.record_deterministic_failure_scoped(20000, true, fp_a,
                                                "1280x720@60", "validate", 87);
    CHECK(!backoff.allows_scoped(999999, fp_a, "1280x720@60"));
    CHECK(!backoff.allows_scoped(999999, fp_a_vdd, "1280x720@60"));
    CHECK(backoff.allows_scoped(999999, fp_a, "2560x1600@120"));
    // External physical change clears the pause automatically.
    CHECK(backoff.allows_scoped(999999, fp_b, "1280x720@60"));

    // Manual retry clears pause immediately.
    backoff.record_deterministic_failure_scoped(1000, true, fp_a, "1280x720@60",
                                                "validate", 87);
    backoff.record_deterministic_failure_scoped(2000, true, fp_a, "1280x720@60",
                                                "validate", 87);
    CHECK(!backoff.allows_scoped(999999, fp_a, "1280x720@60"));
    backoff.record_success();
    CHECK(backoff.allows_scoped(2001, fp_a, "1280x720@60"));
  }

  // Multiple inactive virtual targets plus an inactive physical panel: only
  // the virtual targets are activated, each exactly once.
  std::vector<DisplayPathState> multi_virtual{
      make_path(1, 10, 0, true, DisplayPathKind::Physical),
      make_path(1, 11, 0, false, DisplayPathKind::Physical),
      make_path(2, 20, 0, false, DisplayPathKind::Virtual),
      make_path(2, 20, 1, false, DisplayPathKind::Virtual),
      make_path(2, 21, 0, false, DisplayPathKind::Virtual),
      make_path(2, 21, 1, false, DisplayPathKind::Virtual),
  };
  plan = plan_display_path_activation(multi_virtual, true);
  CHECK(plan.changed);
  CHECK(!plan.paths[1].active);
  CHECK(plan.paths[2].active);
  CHECK(!plan.paths[3].active);
  CHECK(plan.paths[4].active);
  CHECK(!plan.paths[5].active);
  CHECK(plan.paths[2].source_id != plan.paths[4].source_id);

  // A duplicate inactive virtual target with target_available=false must
  // never be activated on any row.
  std::vector<DisplayPathState> unavailable_duplicates{
      make_path(1, 10, 0, true, DisplayPathKind::Physical),
      make_path(2, 20, 0, false, DisplayPathKind::Virtual),
      make_path(2, 20, 1, false, DisplayPathKind::Virtual),
  };
  unavailable_duplicates[1].target_available = false;
  unavailable_duplicates[2].target_available = false;
  plan = plan_display_path_activation(unavailable_duplicates, true);
  CHECK(!plan.changed);
  CHECK(!plan.paths[1].active);
  CHECK(!plan.paths[2].active);
}

void test_parsec_failed_display_survives_disconnect_and_reconnects() {
  using namespace deskmate::windows;
  constexpr std::uint64_t healthy_link = 100;
  constexpr std::uint64_t failed_link = 101;
  int add_calls = 0;
  bool remove_fails = true;
  bool update_fails = false;
  std::vector<std::uint16_t> removed_indices;
  const auto test_thread = std::this_thread::get_id();
  std::mutex keepalive_mutex;
  std::condition_variable keepalive_cv;
  int keepalive_updates = 0;
  VirtualDisplayManagerTestAccess::DriverHooks hooks{};
  hooks.add_parsec = [&] { return ++add_calls; };
  hooks.remove_parsec = [&](std::uint16_t index, std::uint32_t& error) {
    removed_indices.push_back(index);
    error = remove_fails ? 5 : 0;
    return !remove_fails;
  };
  hooks.update_parsec = [&](std::uint32_t& error) {
    if (std::this_thread::get_id() != test_thread) {
      {
        std::lock_guard lock(keepalive_mutex);
        ++keepalive_updates;
      }
      keepalive_cv.notify_one();
      return true;
    }
    error = update_fails ? 31 : 0;
    return !update_fails;
  };
  hooks.mtt_available = [] { return false; };
  hooks.expose_monitor = [&] {
    MonitorInfo monitor;
    if (add_calls == 1) {
      monitor.handle = 42;
      monitor.is_virtual = true;
      monitor.name = "Healthy Parsec monitor";
    }
    return monitor;
  };
  VirtualDisplayManager manager;
  VirtualDisplayManagerTestAccess::use_driver(manager, hooks);
  std::string log;
  CHECK(manager.create_display(healthy_link, 1920, 1080, 60, log) == 42);
  CHECK(manager.create_display(failed_link, 1920, 1080, 60, log) == 0);
  CHECK(log.find("回滚失败") != std::string::npos);
  CHECK(log.find("Win32=5") != std::string::npos);
  CHECK(manager.has_managed_display(failed_link));
  CHECK(manager.destroy_display(failed_link, log) ==
        VirtualDisplayDestroyResult::Retained);
  CHECK(log.find("VDD_IOCTL_REMOVE 失败，Win32=5") != std::string::npos);
  CHECK(log.find("已移除") == std::string::npos);
  CHECK(log.find("已回滚") == std::string::npos);
  CHECK(manager.has_managed_display(failed_link));
  CHECK(removed_indices.size() == 2);
  CHECK(removed_indices.back() == parsec_vdd_index_wire(2));

  {
    std::unique_lock lock(keepalive_mutex);
    const int before = keepalive_updates;
    CHECK(keepalive_cv.wait_for(lock, std::chrono::seconds(2),
                               [&] { return keepalive_updates > before; }));
  }
  for (const std::uint64_t reconnect_link : {102, 103}) {
    // Exercise the explicit retry entry point so the blocker must be the
    // retained instance even after the cooldown is cleared.
    manager.reset_create_backoff();
    CHECK(manager.create_display(reconnect_link, 1920, 1080, 60, log) == 0);
    CHECK(log.find("其他连接遗留") != std::string::npos);
    CHECK(add_calls == 2);
    CHECK(manager.has_managed_display(failed_link));
    CHECK(manager.monitor_for_link(healthy_link) == 42);
    CHECK(manager.destroy_display(reconnect_link, log) ==
          VirtualDisplayDestroyResult::NotManaged);
  }

  log.clear();
  CHECK(manager.verify_and_recover_after_resume({}, log).empty());
  CHECK(log.find("resume cleanup failed; retained link=101") != std::string::npos);
  CHECK(log.find("VDD_IOCTL_REMOVE 失败，Win32=5") != std::string::npos);
  CHECK(manager.has_managed_display(failed_link));
  CHECK(manager.has_managed_display(healthy_link));
  CHECK(manager.create_display(104, 1920, 1080, 60, log) == 0);
  CHECK(add_calls == 2);

  remove_fails = false;
  update_fails = true;
  const auto removes_before_update_failure = removed_indices.size();
  CHECK(manager.destroy_display(failed_link, log) ==
        VirtualDisplayDestroyResult::Retained);
  CHECK(manager.has_managed_display(failed_link));
  CHECK(log.find("VDD_IOCTL_UPDATE 失败，Win32=31") != std::string::npos);
  CHECK(log.find("已移除") == std::string::npos);
  CHECK(log.find("已回滚") == std::string::npos);
  CHECK(removed_indices.size() == removes_before_update_failure + 1);
  update_fails = false;
  CHECK(manager.destroy_display(failed_link, log) ==
        VirtualDisplayDestroyResult::Removed);
  CHECK(removed_indices.size() == removes_before_update_failure + 1);
  CHECK(!manager.has_managed_display(failed_link));
  CHECK(manager.destroy_display(healthy_link, log) ==
        VirtualDisplayDestroyResult::Removed);
  CHECK(!manager.has_managed_display(healthy_link));
  CHECK(manager.create_display(105, 1920, 1080, 60, log) == 0);
  CHECK(add_calls == 3);
  CHECK(log.find("已回滚") != std::string::npos);
  CHECK(!manager.has_managed_display(105));
}

void test_mtt_failed_cleanup_preserves_count_after_resume() {
  using namespace deskmate::windows;
  bool command_fails = false;
  bool expose_monitor = true;
  std::vector<int> requests;
  VirtualDisplayManagerTestAccess::DriverHooks hooks{};
  hooks.add_parsec = [] { return std::nullopt; };
  hooks.mtt_available = [] { return true; };
  hooks.set_mtt_count = [&](int count, std::string& response, std::uint32_t& error) {
    requests.push_back(count);
    response = command_fails ? "ERR busy" : "OK";
    return mtt_vdd_response_succeeded(response, error);
  };
  hooks.expose_monitor = [&] {
    MonitorInfo monitor;
    if (expose_monitor) {
      monitor.handle = 42;
      monitor.is_virtual = true;
      monitor.name = "Healthy MttVDD monitor";
    } else {
      command_fails = true;
    }
    return monitor;
  };
  VirtualDisplayManager manager;
  VirtualDisplayManagerTestAccess::use_driver(manager, hooks);
  std::string log;
  CHECK(manager.create_display(1, 1920, 1080, 60, log) == 42);
  expose_monitor = false;
  CHECK(manager.create_display(2, 1920, 1080, 60, log) == 0);
  CHECK(log.find("回滚失败") != std::string::npos);
  CHECK(manager.has_managed_display(2));
  CHECK(VirtualDisplayManagerTestAccess::mtt_display_count(manager) == 2);
  CHECK(manager.destroy_display(2, log) == VirtualDisplayDestroyResult::Retained);
  CHECK(VirtualDisplayManagerTestAccess::mtt_display_count(manager) == 2);
  CHECK(log.find("SETDISPLAYCOUNT 失败，Win32=13") != std::string::npos);
  CHECK(log.find("ERR busy") != std::string::npos);
  CHECK(log.find("已移除") == std::string::npos);
  CHECK(log.find("已回滚") == std::string::npos);

  log.clear();
  CHECK(manager.verify_and_recover_after_resume({}, log).empty());
  CHECK(manager.has_managed_display(2));
  CHECK(manager.has_managed_display(1));
  CHECK(VirtualDisplayManagerTestAccess::mtt_display_count(manager) == 2);
  CHECK(log.find("resume cleanup failed; retained link=2") != std::string::npos);
  CHECK(log.find("ERR busy") != std::string::npos);
  manager.reset_create_backoff();
  CHECK(manager.create_display(3, 1920, 1080, 60, log) == 0);
  CHECK(log.find("其他连接遗留") != std::string::npos);
  CHECK((requests == std::vector<int>{1, 2, 1, 1, 1, 1}));

  command_fails = false;
  CHECK(manager.destroy_display(2, log) == VirtualDisplayDestroyResult::Removed);
  CHECK(!manager.has_managed_display(2));
  CHECK(VirtualDisplayManagerTestAccess::mtt_display_count(manager) == 1);
  CHECK(requests.back() == 1);
  log.clear();
  CHECK((manager.verify_and_recover_after_resume({}, log) ==
         std::vector<std::uint64_t>{1}));
  CHECK(!manager.has_managed_display(1));
  CHECK(VirtualDisplayManagerTestAccess::mtt_display_count(manager) == 0);
  CHECK(requests.back() == 0);
}

void test_virtual_display_rollback_and_backoff_helpers() {
  CHECK(deskmate::windows::virtual_display_retry_blocked(true, 0));
  CHECK(!deskmate::windows::virtual_display_retry_blocked(true, 42));
  CHECK(!deskmate::windows::virtual_display_retry_blocked(false, 0));
  std::uint32_t response_error = 99;
  CHECK(deskmate::windows::mtt_vdd_response_succeeded("OK\n", response_error));
  CHECK(response_error == 0);
  using namespace deskmate::windows;
  auto command = evaluate_mtt_vdd_command_result(false, 4, 0, false, "");
  CHECK(!command.succeeded);
  command = evaluate_mtt_vdd_command_result(true, 4, 3, false, "");
  CHECK(!command.succeeded);
  command = evaluate_mtt_vdd_command_result(true, 4, 4, false, "");
  CHECK(!command.succeeded && command.error_code == 232);
  command = evaluate_mtt_vdd_command_result(true, 4, 4, true, "");
  CHECK(!command.succeeded && command.error_code == 232);
  command = evaluate_mtt_vdd_command_result(true, 4, 4, true, "ERR busy\n");
  CHECK(!command.succeeded && command.error_code == 13);
  CHECK(!deskmate::windows::mtt_vdd_response_succeeded("", response_error, false));
  CHECK(response_error == 232);
  CHECK(!deskmate::windows::mtt_vdd_response_succeeded("", response_error));
  CHECK(response_error == 232);
  CHECK(!deskmate::windows::mtt_vdd_response_succeeded("ERR busy\n", response_error));
  CHECK(response_error == 13);
  CHECK(!deskmate::windows::mtt_vdd_response_succeeded("err invalid\n", response_error));
  CHECK(response_error == 13);
  using namespace deskmate::windows;

  // Parsec VDD expects the 16-bit instance index in big-endian byte order.
  CHECK(parsec_vdd_index_wire(0x0000) == 0x0000);
  CHECK(parsec_vdd_index_wire(0x0001) == 0x0100);
  CHECK(parsec_vdd_index_wire(0x0102) == 0x0201);
  CHECK(parsec_vdd_index_wire(0x1234) == 0x3412);

  // Failure attribution: missing driver vs installed driver whose path
  // activation / new monitor exposure failed must be distinct.
  const std::string missing_driver = virtual_display_create_failure_text(false);
  const std::string exposure_failed =
      virtual_display_create_failure_text(true);
  CHECK(missing_driver.find("未检测到") != std::string::npos);
  CHECK(exposure_failed.find("未检测到") == std::string::npos);
  CHECK(exposure_failed.find("已安装") != std::string::npos);
  CHECK(exposure_failed.find("回滚") != std::string::npos);
  CHECK(exposure_failed.find("已回滚") == std::string::npos);

  // Rollback decisions are pure and are called by the real Parsec VDD and
  // MttVDD failure paths. Only a fully successful cleanup may drop the
  // managed entry and report success; any failure must preserve tracking.
  VirtualDisplayRollbackInput parsec_ok;
  parsec_ok.backend = VirtualDisplayBackend::ParsecVdd;
  parsec_ok.instance_tracked = true;
  parsec_ok.handle_available = true;
  parsec_ok.remove_ok = true;
  parsec_ok.update_ok = true;
  parsec_ok.parsec_index = 3;
  const VirtualDisplayRollbackDecision parsec_ok_decision =
      decide_virtual_display_rollback(parsec_ok);
  CHECK(parsec_ok_decision.attempted);
  CHECK(parsec_ok_decision.erase_managed);
  CHECK(!parsec_ok_decision.keep_managed);
  CHECK(parsec_ok_decision.rolled_back);
  CHECK(parsec_ok_decision.log_suffix.find("已回滚该实例") !=
        std::string::npos);
  CHECK(parsec_ok_decision.log_suffix.find("VDD_IOCTL_REMOVE") !=
        std::string::npos);
  CHECK(parsec_ok_decision.log_suffix.find("VDD_IOCTL_UPDATE") !=
        std::string::npos);

  VirtualDisplayRollbackInput parsec_remove_failed = parsec_ok;
  parsec_remove_failed.remove_ok = false;
  parsec_remove_failed.remove_error_code = 5;
  const VirtualDisplayRollbackDecision parsec_remove_failed_decision =
      decide_virtual_display_rollback(parsec_remove_failed);
  CHECK(parsec_remove_failed_decision.attempted);
  CHECK(!parsec_remove_failed_decision.erase_managed);
  CHECK(parsec_remove_failed_decision.keep_managed);
  CHECK(!parsec_remove_failed_decision.rolled_back);
  CHECK(parsec_remove_failed_decision.log_suffix.find("回滚失败") !=
        std::string::npos);
  CHECK(parsec_remove_failed_decision.log_suffix.find("保留在托管列表中") !=
        std::string::npos);
  CHECK(parsec_remove_failed_decision.log_suffix.find("Win32=5") !=
        std::string::npos);
  CHECK(parsec_remove_failed_decision.log_suffix.find("已回滚") ==
        std::string::npos);
  CHECK((exposure_failed + parsec_remove_failed_decision.log_suffix)
            .find("已回滚") == std::string::npos);

  VirtualDisplayRollbackInput parsec_update_failed = parsec_ok;
  parsec_update_failed.update_ok = false;
  parsec_update_failed.update_error_code = 31;
  const VirtualDisplayRollbackDecision parsec_update_failed_decision =
      decide_virtual_display_rollback(parsec_update_failed);
  CHECK(!parsec_update_failed_decision.erase_managed);
  CHECK(parsec_update_failed_decision.keep_managed);
  CHECK(!parsec_update_failed_decision.rolled_back);
  CHECK(parsec_update_failed_decision.log_suffix.find("回滚失败") !=
        std::string::npos);
  CHECK(parsec_update_failed_decision.log_suffix.find("Win32=31") !=
        std::string::npos);
  CHECK(parsec_update_failed_decision.log_suffix.find("已回滚") ==
        std::string::npos);

  VirtualDisplayRollbackInput parsec_no_handle = parsec_ok;
  parsec_no_handle.handle_available = false;
  const VirtualDisplayRollbackDecision parsec_no_handle_decision =
      decide_virtual_display_rollback(parsec_no_handle);
  CHECK(!parsec_no_handle_decision.attempted);
  CHECK(!parsec_no_handle_decision.erase_managed);
  CHECK(parsec_no_handle_decision.keep_managed);
  CHECK(!parsec_no_handle_decision.rolled_back);
  CHECK(parsec_no_handle_decision.log_suffix.find("回滚失败") !=
        std::string::npos);
  CHECK(parsec_no_handle_decision.log_suffix.find("句柄不可用") !=
        std::string::npos);
  CHECK(parsec_no_handle_decision.log_suffix.find("已回滚") ==
        std::string::npos);

  VirtualDisplayRollbackInput parsec_untracked = parsec_ok;
  parsec_untracked.instance_tracked = false;
  const VirtualDisplayRollbackDecision parsec_untracked_decision =
      decide_virtual_display_rollback(parsec_untracked);
  CHECK(!parsec_untracked_decision.attempted);
  CHECK(!parsec_untracked_decision.erase_managed);
  CHECK(!parsec_untracked_decision.keep_managed);
  CHECK(!parsec_untracked_decision.rolled_back);
  CHECK(parsec_untracked_decision.log_suffix.find("回滚失败") !=
        std::string::npos);
  CHECK(parsec_untracked_decision.log_suffix.find("已回滚") ==
        std::string::npos);

  VirtualDisplayRollbackInput mtt_ok;
  mtt_ok.backend = VirtualDisplayBackend::MttVdd;
  mtt_ok.instance_tracked = true;
  mtt_ok.mtt_command_ok = true;
  mtt_ok.mtt_count_before = 3;
  const VirtualDisplayRollbackDecision mtt_ok_decision =
      decide_virtual_display_rollback(mtt_ok);
  CHECK(mtt_ok_decision.attempted);
  CHECK(mtt_ok_decision.erase_managed);
  CHECK(!mtt_ok_decision.keep_managed);
  CHECK(mtt_ok_decision.decrement_mtt_count);
  CHECK(mtt_ok_decision.rolled_back);
  CHECK(mtt_ok_decision.mtt_count_after == 2);
  CHECK(mtt_ok_decision.log_suffix.find("已回滚") != std::string::npos);
  CHECK(mtt_ok_decision.log_suffix.find("SETDISPLAYCOUNT 2") !=
        std::string::npos);

  VirtualDisplayRollbackInput mtt_failed = mtt_ok;
  mtt_failed.mtt_command_ok = false;
  mtt_failed.mtt_error_code = 109;
  mtt_failed.mtt_response = "ERR busy";
  const VirtualDisplayRollbackDecision mtt_failed_decision =
      decide_virtual_display_rollback(mtt_failed);
  CHECK(mtt_failed_decision.attempted);
  CHECK(!mtt_failed_decision.erase_managed);
  CHECK(mtt_failed_decision.keep_managed);
  CHECK(!mtt_failed_decision.decrement_mtt_count);
  CHECK(!mtt_failed_decision.rolled_back);
  CHECK(mtt_failed_decision.mtt_count_after == 3);
  CHECK(mtt_failed_decision.log_suffix.find("回滚失败") !=
        std::string::npos);
  CHECK(mtt_failed_decision.log_suffix.find("Win32=109") !=
        std::string::npos);
  CHECK(mtt_failed_decision.log_suffix.find("ERR busy") !=
        std::string::npos);
  CHECK(mtt_failed_decision.log_suffix.find("已回滚") ==
        std::string::npos);

  VirtualDisplayRollbackInput mtt_untracked = mtt_ok;
  mtt_untracked.instance_tracked = false;
  const VirtualDisplayRollbackDecision mtt_untracked_decision =
      decide_virtual_display_rollback(mtt_untracked);
  CHECK(!mtt_untracked_decision.attempted);
  CHECK(!mtt_untracked_decision.erase_managed);
  CHECK(!mtt_untracked_decision.decrement_mtt_count);
  CHECK(!mtt_untracked_decision.rolled_back);
  CHECK(mtt_untracked_decision.log_suffix.find("回滚失败") !=
        std::string::npos);
  CHECK(mtt_untracked_decision.log_suffix.find("已回滚") ==
        std::string::npos);

  // Backoff: consecutive failures grow the delay (capped), a fresh failure
  // blocks immediate retries, and success resets the state.
  VirtualDisplayCreateBackoff backoff;
  CHECK(backoff.allows(0));
  backoff.record_failure(1000, true);
  CHECK(backoff.consecutive_failures == 1);
  CHECK(backoff.last_driver_installed);
  CHECK(!backoff.allows(1000));
  CHECK(!backoff.allows(10999));
  CHECK(backoff.allows(11000));
  const std::int64_t first_delay = backoff.retry_after_ms - 1000;
  CHECK(first_delay == 10000);
  backoff.record_failure(11000, true);
  const std::int64_t second_delay = backoff.retry_after_ms - 11000;
  CHECK(second_delay > first_delay);
  for (int i = 0; i < 32; ++i) {
    backoff.record_failure(100000 + i, true);
  }
  CHECK(virtual_display_create_backoff_ms(1) == 10000);
  CHECK(virtual_display_create_backoff_ms(2) == 20000);
  CHECK(virtual_display_create_backoff_ms(64) == 120000);
  backoff.record_success();
  CHECK(backoff.consecutive_failures == 0);
  CHECK(backoff.retry_after_ms == 0);
  CHECK(backoff.allows(0));
  CHECK(!backoff.last_driver_installed);
}

void test_monitor_identity_resolution() {
  using namespace deskmate::windows;

  MonitorInfo physical;
  physical.handle = 0x1001;
  physical.name = "\\\\.\\DISPLAY1";
  physical.adapter_low = 0xAAAA;
  physical.adapter_high = 0;
  physical.target_id = 4352;
  physical.is_virtual = false;

  // After create_display() + mode change Windows renumbered the virtual
  // display and gave it a new HMONITOR; only the stable ids survive.
  MonitorInfo virtual_renumbered;
  virtual_renumbered.handle = 0x7777;
  virtual_renumbered.name = "\\\\.\\DISPLAY3";
  virtual_renumbered.adapter_low = 0xBBBB;
  virtual_renumbered.adapter_high = 0;
  virtual_renumbered.target_id = 65000;
  virtual_renumbered.is_virtual = true;

  const std::vector<MonitorInfo> monitors{physical, virtual_renumbered};
  const MonitorInfo* resolved =
      find_monitor_by_identity(monitors, 0xBBBB, 0, 65000, "\\\\.\\DISPLAY2",
                               0x2001);
  CHECK(resolved != nullptr && resolved->handle == 0x7777);

  // No identity (e.g. older cached link) still falls back to the refreshed
  // device name, and then to the handle.
  resolved = find_monitor_by_identity(monitors, 0, 0, 0, "\\\\.\\display3", 0);
  CHECK(resolved != nullptr && resolved->handle == 0x7777);
  resolved = find_monitor_by_identity(monitors, 0, 0, 0, "", 0x1001);
  CHECK(resolved != nullptr && resolved->name == "\\\\.\\DISPLAY1");
  CHECK(find_monitor_by_identity(monitors, 0, 0, 0, "", 0xDEAD) == nullptr);
}

void test_virtual_display_selection_and_mode_change_guard() {
  using namespace deskmate::windows;

  MonitorInfo phys_primary;
  phys_primary.handle = 0x1001;
  phys_primary.name = "\\\\.\\DISPLAY1";
  phys_primary.friendly_name = "Dell U2723QE";
  phys_primary.width = 2560;
  phys_primary.height = 1440;
  phys_primary.refresh_hz = 60;
  phys_primary.primary = true;
  phys_primary.is_virtual = false;

  MonitorInfo virt_secondary;
  virt_secondary.handle = 0x2001;
  virt_secondary.name = "\\\\.\\DISPLAY2";
  virt_secondary.friendly_name = "Parsec Virtual Display Adapter";
  virt_secondary.width = 2800;
  virt_secondary.height = 1840;
  virt_secondary.refresh_hz = 120;
  virt_secondary.primary = false;
  virt_secondary.is_virtual = true;

  MonitorInfo virt_primary;
  virt_primary.handle = 0x3001;
  virt_primary.name = "\\\\.\\DISPLAY1";
  virt_primary.friendly_name = "Parsec Virtual Display Adapter";
  virt_primary.width = 2800;
  virt_primary.height = 1840;
  virt_primary.refresh_hz = 120;
  virt_primary.primary = true;
  virt_primary.is_virtual = true;

  // 1. Even if Windows reassigns the physical primary monitor's HMONITOR
  //    handle during topology change, create_display diffing must NEVER pick
  //    the physical monitor as a newly created virtual display.
  MonitorInfo phys_reassigned = phys_primary;
  phys_reassigned.handle = 0x9999;
  const std::unordered_set<std::string> before_with_phys{"\\\\.\\DISPLAY1"};
  CHECK(!find_newly_created_virtual_monitor({phys_reassigned}, before_with_phys)
             .has_value());

  // 2. Normal PC: newly added virtual display is detected cleanly.
  const auto added_normal = find_newly_created_virtual_monitor(
      {phys_reassigned, virt_secondary}, before_with_phys);
  CHECK(added_normal.has_value());
  CHECK(added_normal->handle == virt_secondary.handle);

  // 3. Headless PC: newly added virtual display becomes primary; still detected.
  const std::unordered_set<std::string> before_empty{};
  const auto added_headless =
      find_newly_created_virtual_monitor({virt_primary}, before_empty);
  CHECK(added_headless.has_value());
  CHECK(added_headless->handle == virt_primary.handle);
  CHECK(added_headless->primary);

  // 4. pick_unused_virtual_monitor prefers non-primary virtual, falls back to
  //    primary virtual (headless or user-promoted primary), and never picks
  //    physical displays.
  const std::vector<MonitorInfo> phys_only{phys_primary};
  CHECK(pick_unused_virtual_monitor(phys_only, {}) == nullptr);
  const std::vector<MonitorInfo> mixed{phys_primary, virt_primary,
                                       virt_secondary};
  const auto* picked_sec = pick_unused_virtual_monitor(mixed, {});
  CHECK(picked_sec != nullptr && picked_sec->handle == virt_secondary.handle);
  const auto* picked_prim_virt =
      pick_unused_virtual_monitor(mixed, {virt_secondary.handle});
  CHECK(picked_prim_virt != nullptr &&
        picked_prim_virt->handle == virt_primary.handle);
  const std::vector<MonitorInfo> headless_only{virt_primary};
  const auto* picked_headless = pick_unused_virtual_monitor(headless_only, {});
  CHECK(picked_headless != nullptr &&
        picked_headless->handle == virt_primary.handle);

  // 5. Mode/refresh changes are NEVER allowed on physical monitors, even when
  //    the tablet switches resolution or refresh rate.
  CHECK(!should_apply_virtual_display_mode(false, false, 2560, 1440, 1920, 1080,
                                           60, 120, 60.0, 120.0));
  CHECK(!should_apply_virtual_display_mode(false, false, 2560, 1440, 1920, 1200,
                                           60, 60, 120.0, 60.0));
  CHECK(!should_apply_virtual_display_mode(true, true, 2800, 1840, 1920, 1080,
                                           60, 120, 0.0, 120.0));
  CHECK(should_apply_virtual_display_mode(true, false, 2800, 1840, 2800, 1840,
                                          60, 120, 0.0, 120.0));
  CHECK(should_apply_virtual_display_mode(true, false, 2800, 1840, 1920, 1080,
                                          120, 120, 120.0, 120.0));
  CHECK(should_apply_virtual_display_mode(true, false, 2800, 1840, 2800, 1840,
                                          120, 120, 60.0, 119.88));
  CHECK(!should_apply_virtual_display_mode(true, false, 2800, 1840, 2800, 1840,
                                           120, 120, 120.0, 120.0));
}

deskmate::protocol::InputEvent make_tp(
    deskmate::protocol::InputKind kind, std::uint8_t id, float x, float y,
    std::uint64_t ts_us, bool commit = true, std::uint8_t count = 1,
    float aspect = 1.6667F) {
  deskmate::protocol::InputEvent ev;
  ev.kind = kind;
  ev.pointer_id = id;
  ev.x = x;
  ev.y = y;
  ev.dx = aspect;
  ev.timestamp_us = ts_us;
  ev.flags = deskmate::protocol::kInputFlagTrackpadSurface |
             deskmate::protocol::kInputFlagMultiTouchFrame |
             (commit ? deskmate::protocol::kInputFlagFrameCommit : 0U) |
             (static_cast<std::uint16_t>(count)
              << deskmate::protocol::kInputFlagContactCountShift);
  return ev;
}

void test_windows_trackpad_engine_physics_and_hid_keyboard() {
  using namespace deskmate::protocol;
  using namespace deskmate::windows;

  MockTouchSink sink;
  InputInjector injector({0, 0, 1920, 1080}, &sink);

  // 1. S-curve acceleration monotonicity & sub-pixel remainder accumulation.
  const double g_slow = TrackpadEngine::pointer_gain_for_speed_mm_s(10.0);
  const double g_mid = TrackpadEngine::pointer_gain_for_speed_mm_s(120.0);
  const double g_fast = TrackpadEngine::pointer_gain_for_speed_mm_s(500.0);
  CHECK(g_slow >= 0.8 && g_slow <= 1.0);
  CHECK(g_mid > 1.0 && g_mid <= 3.2);
  CHECK(g_fast > g_mid && g_fast <= 4.5);

  CHECK(injector.inject(make_tp(InputKind::TouchDown, 1, 0.20F, 0.50F, 1'000'000)));
  // Micro-movements that accumulate remainder before crossing integer pixel.
  CHECK(injector.inject(make_tp(InputKind::TouchMove, 1, 0.201F, 0.50F, 1'016'000)));
  CHECK(injector.inject(make_tp(InputKind::TouchMove, 1, 0.205F, 0.50F, 1'032'000)));
  CHECK(injector.inject(make_tp(InputKind::TouchMove, 1, 0.35F, 0.50F, 1'048'000)));
  CHECK(!sink.relative_moves.empty());
  CHECK(sink.relative_moves.back().first > 0);
  // Cancel cleanly without triggering tap.
  CHECK(injector.inject(make_tp(InputKind::TouchCancel, 1, 0.35F, 0.50F, 1'060'000)));

  // 2. Single tap -> Left click, then tap-and-drag -> LeftDown + relative drag +
  // 150ms grace release.
  sink.button_events.clear();
  sink.relative_moves.clear();
  CHECK(injector.inject(make_tp(InputKind::TouchDown, 1, 0.50F, 0.50F, 2'000'000)));
  CHECK(injector.inject(make_tp(InputKind::TouchUp, 1, 0.501F, 0.501F, 2'080'000)));
  CHECK(sink.button_events.size() == 2U);
  CHECK(sink.button_events[0].first == MouseButtonKind::Left &&
        sink.button_events[0].second == true);
  CHECK(sink.button_events[1].first == MouseButtonKind::Left &&
        sink.button_events[1].second == false);

  sink.button_events.clear();
  CHECK(injector.inject(make_tp(InputKind::TouchDown, 1, 0.50F, 0.50F, 2'160'000), 2.160));
  CHECK(injector.inject(make_tp(InputKind::TouchMove, 1, 0.55F, 0.52F, 2'180'000), 2.180));
  CHECK(sink.button_events.size() == 1U &&
        sink.button_events[0].first == MouseButtonKind::Left &&
        sink.button_events[0].second == true);
  CHECK(injector.inject(make_tp(InputKind::TouchUp, 1, 0.55F, 0.52F, 2'220'000), 2.220));
  // Within 150ms grace: left button stays held.
  injector.tick(2.300);
  CHECK(sink.button_events.size() == 1U);
  // Past 150ms grace: left button releases.
  injector.tick(2.380);
  CHECK(sink.button_events.size() == 2U && sink.button_events[1].second == false);

  // 3. Sequential 2->1->0 two-finger tap -> Right click.
  sink.button_events.clear();
  CHECK(injector.inject(make_tp(InputKind::TouchDown, 1, 0.40F, 0.40F, 3'000'000, false, 2)));
  CHECK(injector.inject(make_tp(InputKind::TouchDown, 2, 0.45F, 0.40F, 3'010'000, true, 2)));
  CHECK(injector.inject(make_tp(InputKind::TouchUp, 1, 0.40F, 0.40F, 3'080'000, false, 1)));
  CHECK(injector.inject(make_tp(InputKind::TouchMove, 2, 0.45F, 0.40F, 3'080'000, true, 1)));
  CHECK(injector.inject(make_tp(InputKind::TouchUp, 2, 0.45F, 0.40F, 3'100'000, true, 0)));
  CHECK(sink.button_events.size() == 2U);
  CHECK(sink.button_events[0].first == MouseButtonKind::Right &&
        sink.button_events[0].second == true);
  CHECK(sink.button_events[1].first == MouseButtonKind::Right &&
        sink.button_events[1].second == false);

  // 4. Two-finger high-res sub-120 scroll + 120Hz inertia + instant brake on TouchDown.
  sink.wheel_deltas.clear();
  CHECK(injector.inject(make_tp(InputKind::TouchDown, 1, 0.50F, 0.80F, 4'000'000, false, 2), 4.000));
  CHECK(injector.inject(make_tp(InputKind::TouchDown, 2, 0.55F, 0.80F, 4'000'000, true, 2), 4.000));
  CHECK(injector.inject(make_tp(InputKind::TouchMove, 1, 0.50F, 0.72F, 4'016'000, false, 2), 4.016));
  CHECK(injector.inject(make_tp(InputKind::TouchMove, 2, 0.55F, 0.72F, 4'016'000, true, 2), 4.016));
  CHECK(injector.inject(make_tp(InputKind::TouchMove, 1, 0.50F, 0.62F, 4'032'000, false, 2), 4.032));
  CHECK(injector.inject(make_tp(InputKind::TouchMove, 2, 0.55F, 0.62F, 4'032'000, true, 2), 4.032));
  CHECK(!sink.wheel_deltas.empty());
  bool saw_sub_120_delta = false;
  for (const auto& [wx, wy] : sink.wheel_deltas) {
    (void)wx;
    if (wy != 0 && std::abs(wy) < 120) {
      saw_sub_120_delta = true;
    }
  }
  CHECK(saw_sub_120_delta);
  CHECK(injector.inject(make_tp(InputKind::TouchUp, 1, 0.50F, 0.62F, 4'040'000, false, 0), 4.040));
  CHECK(injector.inject(make_tp(InputKind::TouchUp, 2, 0.55F, 0.62F, 4'040'000, true, 0), 4.040));
  CHECK(injector.has_active_momentum());
  const std::size_t before_inertia = sink.wheel_deltas.size();
  injector.tick(4.060);
  CHECK(sink.wheel_deltas.size() > before_inertia);
  // Instant brake on any TouchDown:
  CHECK(injector.inject(make_tp(InputKind::TouchDown, 3, 0.50F, 0.50F, 4'065'000, true, 1), 4.065));
  CHECK(!injector.has_active_momentum());
  CHECK(injector.inject(make_tp(InputKind::TouchCancel, 3, 0.50F, 0.50F, 4'070'000, true, 0), 4.070));

  // 5. Three-finger swipe up -> TaskView (Win+Tab).
  sink.shortcuts.clear();
  CHECK(injector.inject(make_tp(InputKind::TouchDown, 1, 0.3F, 0.7F, 5'000'000, false, 3)));
  CHECK(injector.inject(make_tp(InputKind::TouchDown, 2, 0.5F, 0.7F, 5'000'000, false, 3)));
  CHECK(injector.inject(make_tp(InputKind::TouchDown, 3, 0.7F, 0.7F, 5'000'000, true, 3)));
  CHECK(injector.inject(make_tp(InputKind::TouchMove, 1, 0.3F, 0.3F, 5'020'000, false, 3)));
  CHECK(injector.inject(make_tp(InputKind::TouchMove, 2, 0.5F, 0.3F, 5'020'000, false, 3)));
  CHECK(injector.inject(make_tp(InputKind::TouchMove, 3, 0.7F, 0.3F, 5'020'000, true, 3)));
  CHECK(sink.shortcuts.size() == 1U &&
        sink.shortcuts[0] == ShortcutKey::TaskView);
  CHECK(injector.inject(make_tp(InputKind::TouchCancel, 1, 0.3F, 0.3F, 5'030'000, true, 0)));

  // 6. HID Usage ID -> Windows ScanCode + Consumer VK + Modifier Snapshot
  // self-healing + ReleaseAll on disconnect.
  sink.scancode_events.clear();
  sink.vk_events.clear();
  InputEvent shift_down{};
  shift_down.kind = InputKind::Key;
  shift_down.keycode = 0xE1;  // Left Shift -> scan 0x2A, ext=false
  shift_down.flags = kKeyFlagDown | kKeyModShift;
  CHECK(injector.inject(shift_down));
  CHECK(sink.scancode_events.size() == 1U &&
        sink.scancode_events[0].scancode == 0x2AU &&
        !sink.scancode_events[0].extended && sink.scancode_events[0].down);

  // Missed Shift-Up simulated: A-Down arrives with modifier snapshot == 0!
  // Self-healing must emit Left/Right Shift KeyUp before/alongside A.
  InputEvent a_down{};
  a_down.kind = InputKind::Key;
  a_down.keycode = 0x04;  // A -> scan 0x1E
  a_down.flags = kKeyFlagDown;
  CHECK(injector.inject(a_down));
  bool saw_shift_healed = false;
  for (const auto& ev : sink.scancode_events) {
    if (ev.scancode == 0x2AU && !ev.down) {
      saw_shift_healed = true;
    }
  }
  CHECK(saw_shift_healed);

  // Consumer Volume Up (0xE9 -> VK_VOLUME_UP 0xAF).
  InputEvent vol_up{};
  vol_up.kind = InputKind::Key;
  vol_up.keycode = 0xE9;
  vol_up.flags = kKeyFlagDown | kKeyFlagConsumerPage;
  CHECK(injector.inject(vol_up));
  CHECK(sink.vk_events.size() == 1U && sink.vk_events[0].first == 0xAFU &&
        sink.vk_events[0].second == true);

  // ReleaseAll clears A (0x1E) and VolumeUp (0xAF).
  sink.scancode_events.clear();
  sink.vk_events.clear();
  InputEvent rel_all{};
  rel_all.kind = InputKind::Key;
  rel_all.flags = kKeyFlagReleaseAll;
  rel_all.keycode = 0;
  CHECK(injector.inject(rel_all));
  bool released_a = false;
  for (const auto& ev : sink.scancode_events) {
    if (ev.scancode == 0x1EU && !ev.down) {
      released_a = true;
    }
  }
  CHECK(released_a);
  CHECK(sink.vk_events.size() == 1U && sink.vk_events[0].first == 0xAFU &&
        sink.vk_events[0].second == false);

  // 7. One-Euro position filter responsiveness: steady 120Hz motion delivers
  // unattenuated pointer deltas within 5 frames.
  sink.relative_moves.clear();
  CHECK(injector.inject(
      make_tp(InputKind::TouchDown, 1, 0.20F, 0.50F, 6'000'000), 100.0));
  int last_dx = 0;
  for (int step = 1; step <= 5; ++step) {
    const float nx = 0.20F + static_cast<float>(step) * 0.01F;
    CHECK(injector.inject(
        make_tp(InputKind::TouchMove, 1, nx, 0.50F,
                6'000'000ULL + static_cast<std::uint64_t>(step) * 8'333ULL),
        100.0 + static_cast<double>(step) * 0.008333));
    if (!sink.relative_moves.empty()) {
      last_dx = sink.relative_moves.back().first;
    }
  }
  CHECK(last_dx >= 10);
  CHECK(injector.inject(
      make_tp(InputKind::TouchCancel, 1, 0.25F, 0.50F, 6'050'000), 100.05));

  // 8. Mismatched clock epochs: client ts (500s) vs host tick() clock (10s).
  sink.wheel_deltas.clear();
  CHECK(injector.inject(
      make_tp(InputKind::TouchDown, 1, 0.50F, 0.80F, 500'000'000, false, 2),
      10.0));
  CHECK(injector.inject(
      make_tp(InputKind::TouchDown, 2, 0.55F, 0.80F, 500'000'000, true, 2),
      10.0));
  CHECK(injector.inject(
      make_tp(InputKind::TouchMove, 1, 0.50F, 0.65F, 500'016'000, false, 2),
      10.016));
  CHECK(injector.inject(
      make_tp(InputKind::TouchMove, 2, 0.55F, 0.65F, 500'016'000, true, 2),
      10.016));
  CHECK(injector.inject(
      make_tp(InputKind::TouchUp, 1, 0.50F, 0.65F, 500'025'000, false, 0),
      10.025));
  CHECK(injector.inject(
      make_tp(InputKind::TouchUp, 2, 0.55F, 0.65F, 500'025'000, true, 0),
      10.025));
  CHECK(injector.has_active_momentum());
  const std::size_t wheel_before_epoch_tick = sink.wheel_deltas.size();
  injector.tick(10.045);
  CHECK(sink.wheel_deltas.size() > wheel_before_epoch_tick);
  CHECK(injector.inject(
      make_tp(InputKind::TouchCancel, 1, 0.50F, 0.65F, 500'050'000, true, 0),
      10.05));

  // 9. Single-finger press-and-hold drag (~0.30s stationary): emits a single
  // LeftDown without a preceding click (preventing WM_NCLBUTTONDBLCLK titlebar
  // maximize on Windows), drags cleanly, and releases immediately on TouchUp.
  sink.button_events.clear();
  sink.relative_moves.clear();
  CHECK(injector.inject(
      make_tp(InputKind::TouchDown, 1, 0.40F, 0.50F, 600'000'000), 20.00));
  injector.tick(20.15);
  CHECK(sink.button_events.empty());
  injector.tick(20.32);
  CHECK(sink.button_events.size() == 1U);
  CHECK(sink.button_events[0].first == MouseButtonKind::Left &&
        sink.button_events[0].second == true);
  CHECK(injector.inject(
      make_tp(InputKind::TouchMove, 1, 0.55F, 0.52F, 600'350'000), 20.35));
  CHECK(!sink.relative_moves.empty());
  CHECK(sink.button_events.size() == 1U);
  CHECK(injector.inject(
      make_tp(InputKind::TouchUp, 1, 0.55F, 0.52F, 600'400'000), 20.40));
  CHECK(sink.button_events.size() == 2U);
  CHECK(sink.button_events[1].first == MouseButtonKind::Left &&
        sink.button_events[1].second == false);

  // Moving >= 2mm before 0.30s cancels hold-drag eligibility (normal cursor move).
  sink.button_events.clear();
  CHECK(injector.inject(
      make_tp(InputKind::TouchDown, 2, 0.30F, 0.50F, 601'000'000), 21.00));
  CHECK(injector.inject(
      make_tp(InputKind::TouchMove, 2, 0.35F, 0.50F, 601'050'000), 21.05));
  injector.tick(21.40);
  CHECK(sink.button_events.empty());
  CHECK(injector.inject(
      make_tp(InputKind::TouchUp, 2, 0.35F, 0.50F, 601'420'000), 21.42));
  CHECK(sink.button_events.empty());
}

void test_usb_onboarding_classifiers_and_aoa_whitelist() {
  using namespace deskmate::windows;

  // 1. Whitelist strictly matches 18D1:2D00..2D05 (and MI_00 for composite),
  //    and NEVER matches Huawei HDC (12D1:5000) or non-MI_00 interfaces.
  CHECK(is_whitelisted_aoa_hardware_id("USB\\VID_18D1&PID_2D00\\SN123"));
  CHECK(is_whitelisted_aoa_hardware_id("USB\\VID_18D1&PID_2D01&MI_00\\7&1A"));
  CHECK(is_whitelisted_aoa_hardware_id("usb\\vid_18d1&pid_2d05\\abc"));
  CHECK(!is_whitelisted_aoa_hardware_id("USB\\VID_18D1&PID_2D01&MI_01\\7&1A"));
  CHECK(!is_whitelisted_aoa_hardware_id("USB\\VID_18D1&PID_2D06\\SN123"));
  CHECK(!is_whitelisted_aoa_hardware_id("USB\\VID_12D1&PID_5000\\SN123"));
  CHECK(!is_whitelisted_aoa_hardware_id("USB\\VID_12D1&PID_107E&MI_00\\7&2B"));

  // 2. Known USB-occupying process & service classification.
  const auto adb = classify_usb_conflict_process("ADB.EXE");
  CHECK(adb.has_value() && adb->kind == UsbConflictKind::Adb);
  const auto hdc = classify_usb_conflict_process("hdc.exe");
  CHECK(hdc.has_value() && hdc->kind == UsbConflictKind::Hdc);
  const auto hisuite = classify_usb_conflict_process("HiSuite.exe");
  CHECK(hisuite.has_value() && hisuite->kind == UsbConflictKind::HuaweiAssistant);
  CHECK(!classify_usb_conflict_process("explorer.exe").has_value());
  CHECK(!classify_usb_conflict_process("chrome.exe").has_value());

  const auto hsvc = classify_usb_conflict_service("HwOs2ex", "Huawei Service");
  CHECK(hsvc.has_value() && hsvc->is_service &&
        hsvc->kind == UsbConflictKind::HuaweiAssistant);
  CHECK(!classify_usb_conflict_service("Spooler", "Print Spooler").has_value());

  const std::string joined = format_usb_conflict_names({*hdc, *adb});
  CHECK(joined.find("hdc.exe") != std::string::npos);
  CHECK(joined.find("adb.exe") != std::string::npos);
}

void test_pro_display_quality_mirror_and_dpi_scaling() {
  using namespace deskmate::windows;
  using deskmate::protocol::StreamQualityPreset;

  // 1. TextSharp increases auto bitrate over Standard, and manual bitrate
  //    targets take direct effect without being clipped by the auto bpp formula.
  const auto std_auto = compute_target_bitrate_bps(
      2800, 1840, 60, true, StreamQualityPreset::Standard, 0);
  const auto sharp_auto = compute_target_bitrate_bps(
      2800, 1840, 60, true, StreamQualityPreset::TextSharp, 0);
  CHECK(std_auto <= 24'000'000U);
  CHECK(sharp_auto > std_auto && sharp_auto <= 60'000'000U);

  const auto capped_15 = compute_target_bitrate_bps(
      2800, 1840, 60, true, StreamQualityPreset::TextSharp, 15);
  CHECK(capped_15 == 15'000'000U);
  const auto manual_80 = compute_target_bitrate_bps(
      2800, 1840, 120, true, StreamQualityPreset::TextSharp, 80);
  CHECK(manual_80 == 80'000'000U);

  // 2. VBV buffer ceiling stays safely below 64 * 12 KiB = 768 KiB (~600 KiB).
  CHECK(compute_vbv_buffer_bytes(80'000'000U) <= 600'000U);
  CHECK(compute_vbv_buffer_bytes(8'000'000U) >= 128'000U);

  // 3. Proportional mirror output size (even-aligned, no upscaling).
  const auto [m1_w, m1_h] = compute_mirror_output_size(3840, 2160, 2800, 1840);
  CHECK(m1_w == 2800 && m1_h == 1574);
  CHECK((m1_w % 2) == 0 && (m1_h % 2) == 0);
  const auto [m2_w, m2_h] = compute_mirror_output_size(1920, 1080, 2800, 1840);
  CHECK(m2_w == 1920 && m2_h == 1080);

  // 4. Relative DPI step and native percentage mapping clamp safely within driver range.
  CHECK(compute_dpi_relative_step(DisplayScalePreset::Standard, -2, 3) == 0);
  CHECK(compute_dpi_relative_step(DisplayScalePreset::LargerText, -2, 3) == 1);
  CHECK(compute_dpi_relative_step(DisplayScalePreset::MoreSpace, -2, 3) == -1);
  CHECK(compute_dpi_relative_step(DisplayScalePreset::MoreSpace, 0, 2) == 0);
  CHECK(compute_dpi_relative_step(DisplayScalePreset::LargerText, -2, 0) == 0);

  CHECK(normalize_dpi_scale_percent(0) == 0);
  CHECK(normalize_dpi_scale_percent(148) == 150);
  CHECK(normalize_dpi_scale_percent(200) == 200);
  CHECK(normalize_dpi_scale_percent(290) == 300);

  // Typical Parsec VDD virtual monitor: recommended=100% (min_rel=0), max=300% (max_rel=7).
  const auto vdd_dpi = build_monitor_dpi_scale_info(0, 2, 7);
  CHECK(vdd_dpi.min_percent == 100);
  CHECK(vdd_dpi.recommended_percent == 100);
  CHECK(vdd_dpi.current_percent == 150);
  CHECK(vdd_dpi.max_percent == 300);
  CHECK(vdd_dpi.available_percents.size() == 8U);
  CHECK(compute_dpi_relative_for_percent(0, 0, 7) == 0);
  CHECK(compute_dpi_relative_for_percent(150, 0, 7) == 2);
  CHECK(compute_dpi_relative_for_percent(200, 0, 7) == 4);
  CHECK(compute_dpi_relative_for_percent(300, 0, 7) == 7);
  CHECK(compute_dpi_relative_for_percent(400, 0, 7) == 7);

  // Monitor with recommended=150% (min_rel=-2, max_rel=3 -> 100%..225%).
  const auto hidpi_info = build_monitor_dpi_scale_info(-2, 0, 3);
  CHECK(hidpi_info.recommended_percent == 150);
  CHECK(hidpi_info.current_percent == 150);
  CHECK(hidpi_info.min_percent == 100);
  CHECK(hidpi_info.max_percent == 225);
  CHECK(compute_dpi_relative_for_percent(100, -2, 3) == -2);
  CHECK(compute_dpi_relative_for_percent(200, -2, 3) == 2);

  // 5. Cursor DPI scaling metrics (handles primary != virtual DPI without double-scaling).
  const auto cur_100 = compute_scaled_cursor_metrics(32, 32, 0, 0, 96, 96, 192);
  CHECK(cur_100.draw_width == 32 && cur_100.draw_height == 32);
  const auto cur_200 = compute_scaled_cursor_metrics(32, 32, 6, 10, 96, 192, 192);
  CHECK(cur_200.draw_width == 64 && cur_200.draw_height == 64);
  CHECK(cur_200.hotspot_x == 12 && cur_200.hotspot_y == 20);
  // Primary 150% (144) & virtual 150% (144) -> icon already 48px, must NOT double-scale.
  const auto cur_same_150 = compute_scaled_cursor_metrics(48, 48, 9, 9, 144, 144, 192);
  CHECK(cur_same_150.draw_width == 48 && cur_same_150.draw_height == 48);
  // Primary 150% (144) & virtual 200% (192) -> 48 * (192/144) = 64px.
  const auto cur_150_to_200 = compute_scaled_cursor_metrics(48, 48, 9, 12, 144, 192, 192);
  CHECK(cur_150_to_200.draw_width == 64 && cur_150_to_200.draw_height == 64);
  CHECK(cur_150_to_200.hotspot_x == 12 && cur_150_to_200.hotspot_y == 16);
  // Primary 150% (144) & virtual 100% (96) -> downscale 48 -> 32px.
  const auto cur_150_to_100 = compute_scaled_cursor_metrics(48, 48, 9, 9, 144, 96, 192);
  CHECK(cur_150_to_100.draw_width == 32 && cur_150_to_100.draw_height == 32);
  // Clamping within max_patch_size preserves aspect & hotspot bounds.
  const auto cur_clamped = compute_scaled_cursor_metrics(64, 64, 32, 32, 96, 384, 192);
  CHECK(cur_clamped.draw_width == 192 && cur_clamped.draw_height == 192);
  CHECK(cur_clamped.hotspot_x == 96 && cur_clamped.hotspot_y == 96);

  // 6. SettingsStore persists scale_preset, scale_percent, default_virtual_scale_percent, and mirror_source.
#ifdef _WIN32
  const std::string tmp =
      (std::filesystem::temp_directory_path() / "deskmate_pro_display.json")
          .string();
#else
  const std::string tmp = "/tmp/deskmate_pro_display.json";
#endif
  std::error_code ec;
  std::filesystem::remove(tmp, ec);
  {
    SettingsStore store(tmp);
    store.prefs().default_virtual_scale_percent = 175;
    store.record_seen_device("usb:SN999", "MatePad Pro", "HUAWEI", "SN999");
    store.set_scale_preset("usb:SN999", DisplayScalePreset::LargerText);
    store.set_scale_percent("usb:SN999", 200);
    store.set_mirror_source("usb:SN999", "\\\\.\\DISPLAY2");
    CHECK(store.save());
  }
  {
    SettingsStore reloaded(tmp);
    CHECK(reloaded.prefs().default_virtual_scale_percent == 175);
    CHECK(reloaded.scale_preset_for("usb:SN999") ==
          DisplayScalePreset::LargerText);
    CHECK(reloaded.scale_percent_for("usb:SN999") == 200);
    CHECK(reloaded.mirror_source_for("usb:SN999") == "\\\\.\\DISPLAY2");
  }
  std::filesystem::remove(tmp, ec);
}

void test_windows_pen_input_injection_bypasses_touch_modes() {
  using namespace deskmate::protocol;
  using namespace deskmate::windows;
  MockTouchSink sink;
  sink.pen_available = true;
  InputInjector inj({100, 200, 1000, 800}, &sink,
                    TouchInputMode::VirtualTrackpad);
  CHECK(inj.inject(make_mt(InputKind::TouchDown, 0, 0.5F, 0.5F, true), 1.0));
  inj.tick(1.40);
  CHECK(inj.primary_down());

  PenInputEvent down{};
  down.phase = PenPhase::Down;
  down.flags = kPenFlagInRange | kPenFlagTipDown | kPenFlagBarrelPrimary;
  down.x = 0.25F;
  down.y = 0.50F;
  down.pressure = 0.5F;
  down.tilt_x = -15.0F;
  down.tilt_y = 20.0F;
  down.twist = 45.0F;
  CHECK(inj.inject_pen(down));
  CHECK(!inj.primary_down());
  CHECK(sink.pen_samples.size() == 1U);
  CHECK(sink.pen_samples[0].screen_x == 350);
  CHECK(sink.pen_samples[0].screen_y == 600);
  CHECK(sink.pen_samples[0].pressure == 512U);
  CHECK(sink.pen_samples[0].tilt_x == -15);
  CHECK(sink.pen_samples[0].tilt_y == 20);
  CHECK(sink.pen_samples[0].rotation == 45U);
  CHECK(sink.pen_samples[0].barrel);
  CHECK(sink.pen_samples[0].in_contact);

  inj.reset();
  CHECK(sink.pen_reset_called);
}

void test_windows_pen_state_machine_fallback_and_mirror_cache() {
  using namespace deskmate::protocol;
  using namespace deskmate::windows;

  // 1. PT_PEN contact -> HoverExit must synthesize Up before HoverExit.
  {
    MockTouchSink sink;
    sink.pen_available = true;
    InputInjector inj({0, 0, 1000, 1000}, &sink,
                      TouchInputMode::CompatibleGestures);
    PenInputEvent down{};
    down.phase = PenPhase::Down;
    down.flags = kPenFlagInRange | kPenFlagTipDown;
    down.x = 0.5F;
    down.y = 0.5F;
    down.pressure = 0.6F;
    CHECK(inj.inject_pen(down));

    PenInputEvent exit_ev{};
    exit_ev.phase = PenPhase::HoverExit;
    exit_ev.x = 0.5F;
    exit_ev.y = 0.5F;
    CHECK(inj.inject_pen(exit_ev));
    CHECK(sink.pen_samples.size() == 3U);
    CHECK(sink.pen_samples[1].phase == PenPhase::Up);
    CHECK(sink.pen_samples[1].in_range);
    CHECK(!sink.pen_samples[1].in_contact);
    CHECK(sink.pen_samples[1].pressure == 0U);
    CHECK(sink.pen_samples[2].phase == PenPhase::HoverExit);
    CHECK(!sink.pen_samples[2].in_range);
    CHECK(!sink.pen_samples[2].in_contact);

    // After clean HoverExit, reset() must not double-reset.
    sink.pen_reset_called = false;
    inj.reset();
    CHECK(!sink.pen_reset_called);
  }

  // 2. PT_PEN failed HoverExit/Cancel immediately forces reset_pen_input() and zeroes state.
  {
    MockTouchSink sink;
    sink.pen_available = true;
    InputInjector inj({0, 0, 1000, 1000}, &sink,
                      TouchInputMode::CompatibleGestures);
    PenInputEvent down{};
    down.phase = PenPhase::Down;
    down.flags = kPenFlagInRange | kPenFlagTipDown;
    down.x = 0.4F;
    down.y = 0.4F;
    down.pressure = 0.8F;
    CHECK(inj.inject_pen(down));

    sink.pen_send_ok = false;
    sink.pen_reset_called = false;
    PenInputEvent exit_ev{};
    exit_ev.phase = PenPhase::HoverExit;
    exit_ev.x = 0.4F;
    exit_ev.y = 0.4F;
    CHECK(!inj.inject_pen(exit_ev));
    CHECK(inj.dropped_events() == 1U);
    CHECK(sink.pen_reset_called);

    sink.pen_send_ok = true;
    sink.pen_reset_called = false;
    inj.reset();
    CHECK(!sink.pen_reset_called);
  }

  // 3. Mouse fallback (no PT_PEN): HoverExit, Cancel, and reset() emit LeftUp,
  //    and failed LeftUp keeps contact marked so reset() still releases it.
  {
    MockTouchSink sink;
    sink.pen_available = false;
    InputInjector inj({0, 0, 1000, 1000}, &sink,
                      TouchInputMode::CompatibleGestures);

    PenInputEvent down{};
    down.phase = PenPhase::Down;
    down.flags = kPenFlagInRange | kPenFlagTipDown;
    down.x = 0.3F;
    down.y = 0.3F;
    CHECK(inj.inject_pen(down));
    CHECK(sink.mouse_events.size() == 1U &&
          sink.mouse_events[0].first == MouseActionKind::LeftDown);

    PenInputEvent exit_ev{};
    exit_ev.phase = PenPhase::HoverExit;
    exit_ev.x = 0.3F;
    exit_ev.y = 0.3F;
    CHECK(inj.inject_pen(exit_ev));
    CHECK(sink.mouse_events.size() == 2U &&
          sink.mouse_events[1].first == MouseActionKind::LeftUp);

    sink.mouse_events.clear();
    CHECK(inj.inject_pen(down));
    PenInputEvent cancel_ev{};
    cancel_ev.phase = PenPhase::Cancel;
    cancel_ev.x = 0.3F;
    cancel_ev.y = 0.3F;
    CHECK(inj.inject_pen(cancel_ev));
    CHECK(sink.mouse_events.size() == 2U &&
          sink.mouse_events[1].first == MouseActionKind::LeftUp);

    sink.mouse_events.clear();
    CHECK(inj.inject_pen(down));
    sink.mouse_post_ok = false;
    CHECK(!inj.inject_pen(exit_ev));
    sink.mouse_post_ok = true;
    // After failed HoverExit, state is already zeroed so reset() does not emit a stale LeftUp.
    inj.reset();
    CHECK(sink.mouse_events.size() == 1U);
  }

  // 4. Mirror / DrawingTablet physical monitor cache clear allows switching
  //    away from a previously resolved monitor whose target_id was cached.
  {
    MonitorInfo disp1{};
    disp1.handle = 0x1001;
    disp1.name = "\\\\.\\DISPLAY1";
    disp1.adapter_low = 0xAAAA;
    disp1.target_id = 101;
    disp1.width = 2560;
    disp1.height = 1440;
    disp1.primary = true;
    disp1.is_virtual = false;

    MonitorInfo disp2{};
    disp2.handle = 0x2002;
    disp2.name = "\\\\.\\DISPLAY2";
    disp2.adapter_low = 0xAAAA;
    disp2.target_id = 202;
    disp2.width = 3840;
    disp2.height = 2160;
    disp2.primary = false;
    disp2.is_virtual = false;

    const std::vector<MonitorInfo> monitors{disp1, disp2};
    std::uintptr_t cached_handle = disp1.handle;
    std::uint32_t cached_adapter_low = disp1.adapter_low;
    std::int32_t cached_adapter_high = disp1.adapter_high;
    std::uint32_t cached_target_id = disp1.target_id;

    // Without clearing, target_id=101 wins over name="\\\\.\\DISPLAY2".
    const MonitorInfo* sticky = select_physical_mirror_monitor(
        monitors, "\\\\.\\DISPLAY2", cached_adapter_low, cached_adapter_high,
        cached_target_id, cached_handle);
    CHECK(sticky != nullptr && sticky->name == "\\\\.\\DISPLAY1");

    clear_mirror_source_identity_cache(cached_handle, cached_adapter_low,
                                       cached_adapter_high, cached_target_id);
    const MonitorInfo* switched = select_physical_mirror_monitor(
        monitors, "\\\\.\\DISPLAY2", cached_adapter_low, cached_adapter_high,
        cached_target_id, cached_handle);
    CHECK(switched != nullptr && switched->name == "\\\\.\\DISPLAY2" &&
          switched->width == 3840);
  }

  // 5. SessionLink capability advertisement respects stylus_pen_available=false.
  {
    deskmate::platform::AoaIdentity id{};
    id.serial = "test-no-pen";
    class InertTransport final : public deskmate::windows::LinkTransport {
     public:
      [[nodiscard]] bool alive() const override { return false; }
      deskmate::protocol::IoResult read(std::span<std::uint8_t>) override {
        return {deskmate::protocol::IoStatus::Closed, 0};
      }
      deskmate::protocol::IoResult write(
          std::span<const std::uint8_t>) override {
        return {deskmate::protocol::IoStatus::Closed, 0};
      }
      void cancel() override {}
    };
    deskmate::windows::SessionLink link(
        std::make_unique<InertTransport>(), id, 99U, 10U, 1U, 1920, 1200, 60,
        true, true, false);
    CHECK(link.state() == deskmate::protocol::SessionState::AwaitingClientHello);
  }
}

void test_windows_drawing_tablet_trackpad_and_pen_isolation() {
  using namespace deskmate::protocol;
  using namespace deskmate::windows;
  MockTouchSink sink;
  sink.pen_available = true;
  InputInjector inj({0, 0, 1920, 1080}, &sink,
                    TouchInputMode::CompatibleGestures);
  inj.set_drawing_tablet_mode(true);

  // 1. Hold Space (ExpressKey) then 2-finger TrackpadSurface pan + pinch:
  InputEvent space_down{};
  space_down.kind = InputKind::Key;
  space_down.flags = kKeyFlagDown;
  space_down.keycode = 0x2C;  // Space
  CHECK(inj.inject(space_down, 1.0));
  CHECK(sink.scancode_events.size() == 1U && sink.scancode_events[0].down);

  auto make_tp = [](InputKind kind, std::uint8_t id, float x, float y,
                    bool commit, std::uint8_t count, std::uint64_t ts_us) {
    InputEvent ev{};
    ev.kind = kind;
    ev.pointer_id = id;
    ev.flags = static_cast<std::uint16_t>(
        kInputFlagTrackpadSurface | kInputFlagMultiTouchFrame |
        (commit ? kInputFlagFrameCommit : 0U) |
        ((count & 0x0FU) << kInputFlagContactCountShift));
    ev.x = x;
    ev.y = y;
    ev.dx = 1.6F;
    ev.timestamp_us = ts_us;
    return ev;
  };

  CHECK(inj.inject(make_tp(InputKind::TouchDown, 0, 0.4F, 0.5F, false, 2, 1'010'000), 1.01));
  CHECK(inj.inject(make_tp(InputKind::TouchDown, 1, 0.45F, 0.5F, true, 2, 1'010'000), 1.01));
  CHECK(inj.inject(make_tp(InputKind::TouchMove, 0, 0.4F, 0.4F, false, 2, 1'025'000), 1.025));
  CHECK(inj.inject(make_tp(InputKind::TouchMove, 1, 0.45F, 0.4F, true, 2, 1'025'000), 1.025));
  CHECK(!sink.wheel_deltas.empty());

  // 2. Pen HoverMove does NOT break active 2-finger scroll or release Space,
  //    whereas Pen Down cleanly ends TrackpadSurface gesture while preserving Space.
  const std::size_t sc_before = sink.scancode_events.size();
  PenInputEvent hover{};
  hover.phase = PenPhase::HoverMove;
  hover.flags = kPenFlagInRange | kPenFlagDrawingTabletSurface;
  hover.x = 0.5F;
  hover.y = 0.5F;
  CHECK(inj.inject_pen(hover));

  PenInputEvent down{};
  down.phase = PenPhase::Down;
  down.flags = kPenFlagInRange | kPenFlagTipDown | kPenFlagDrawingTabletSurface;
  down.x = 0.5F;
  down.y = 0.5F;
  down.pressure = 0.7F;
  CHECK(inj.inject_pen(down));
  CHECK(sink.scancode_events.size() == sc_before);

  // 3. Arriving TrackpadSurface touch lifts stale pen_contact_down_ safely.
  CHECK(inj.inject(make_tp(InputKind::TouchDown, 2, 0.5F, 0.5F, true, 1, 1'060'000), 1.06));
  CHECK(sink.pen_samples.back().phase == PenPhase::Up);
  CHECK(!sink.pen_samples.back().in_contact);
  CHECK(inj.inject(make_tp(InputKind::TouchUp, 2, 0.5F, 0.5F, true, 0, 1'080'000), 1.08));

  // 4. Short 2-finger tap on TrackpadSurface in DrawingTablet mode does NOT emit Right click.
  sink.button_events.clear();
  CHECK(inj.inject(make_tp(InputKind::TouchDown, 3, 0.5F, 0.5F, false, 2, 2'000'000), 2.0));
  CHECK(inj.inject(make_tp(InputKind::TouchDown, 4, 0.52F, 0.5F, true, 2, 2'000'000), 2.0));
  CHECK(inj.inject(make_tp(InputKind::TouchUp, 3, 0.5F, 0.5F, false, 1, 2'050'000), 2.05));
  CHECK(inj.inject(make_tp(InputKind::TouchUp, 4, 0.52F, 0.5F, true, 0, 2'050'000), 2.05));
  for (const auto& btn : sink.button_events) {
    CHECK(btn.first != MouseButtonKind::Right);
  }

  // 5. Held Ctrl ExpressKey + 2-finger pinch + lift / Pen Down MUST NOT release Ctrl.
  sink.scancode_events.clear();
  sink.wheel_deltas.clear();
  InputEvent ctrl_down{};
  ctrl_down.kind = InputKind::Key;
  ctrl_down.flags = kKeyFlagDown | kKeyModCtrl;
  ctrl_down.keycode = 0xE0;  // HID Left Control -> scancode 0x1D
  CHECK(inj.inject(ctrl_down));
  CHECK(sink.scancode_events.size() == 1U);
  CHECK(sink.scancode_events[0].scancode == 0x1DU && sink.scancode_events[0].down);

  sink.scancode_events.clear();
  // Diverging 2-finger pinch on TrackpadSurface
  CHECK(inj.inject(make_tp(InputKind::TouchDown, 20, 0.45F, 0.50F, false, 2, 3'000'000), 3.00));
  CHECK(inj.inject(make_tp(InputKind::TouchDown, 21, 0.55F, 0.50F, true, 2, 3'000'000), 3.00));
  CHECK(inj.inject(make_tp(InputKind::TouchMove, 20, 0.35F, 0.50F, false, 2, 3'020'000), 3.02));
  CHECK(inj.inject(make_tp(InputKind::TouchMove, 21, 0.65F, 0.50F, true, 2, 3'020'000), 3.02));
  CHECK(!sink.wheel_deltas.empty());
  // Lift pinch fingers -> Ctrl stays held (no 0x1D up or duplicate down)
  CHECK(inj.inject(make_tp(InputKind::TouchUp, 20, 0.35F, 0.50F, false, 1, 3'040'000), 3.04));
  CHECK(inj.inject(make_tp(InputKind::TouchUp, 21, 0.65F, 0.50F, true, 0, 3'040'000), 3.04));
  CHECK(sink.scancode_events.empty());

  // Pinch again, then Pen Down (reset_touch_only) -> Ctrl still NOT released
  CHECK(inj.inject(make_tp(InputKind::TouchDown, 22, 0.45F, 0.50F, false, 2, 3'100'000), 3.10));
  CHECK(inj.inject(make_tp(InputKind::TouchDown, 23, 0.55F, 0.50F, true, 2, 3'100'000), 3.10));
  CHECK(inj.inject(make_tp(InputKind::TouchMove, 22, 0.36F, 0.50F, false, 2, 3'120'000), 3.12));
  CHECK(inj.inject(make_tp(InputKind::TouchMove, 23, 0.64F, 0.50F, true, 2, 3'120'000), 3.12));
  CHECK(inj.inject_pen(down));
  CHECK(sink.scancode_events.empty());

  // ExpressKey release finally emits Left Ctrl up.
  InputEvent ctrl_up{};
  ctrl_up.kind = InputKind::Key;
  ctrl_up.flags = 0;
  ctrl_up.keycode = 0xE0;
  CHECK(inj.inject(ctrl_up));
  CHECK(!sink.scancode_events.empty());
  for (const auto& ev : sink.scancode_events) {
    CHECK(ev.scancode == 0x1DU && !ev.down);
  }

  // 6. ExtendedDisplay CompatibleGestures & NativeScreenTouch: pen HoverMove
  //    preserves active multi-finger scroll/contacts; only tip contact clears them.
  MockTouchSink disp_sink;
  disp_sink.pen_available = true;
  InputInjector disp_inj({0, 0, 1000, 1000}, &disp_sink,
                         TouchInputMode::CompatibleGestures);
  disp_inj.set_drawing_tablet_mode(false);
  CHECK(disp_inj.inject(make_mt(InputKind::TouchDown, 1, 0.4F, 0.6F, false), 4.0));
  CHECK(disp_inj.inject(make_mt(InputKind::TouchDown, 2, 0.45F, 0.6F, true), 4.0));
  CHECK(disp_inj.inject(make_mt(InputKind::TouchMove, 1, 0.4F, 0.45F, false), 4.02));
  CHECK(disp_inj.inject(make_mt(InputKind::TouchMove, 2, 0.45F, 0.45F, true), 4.02));
  CHECK(!disp_sink.scrolls.empty());

  PenInputEvent disp_hover{};
  disp_hover.phase = PenPhase::HoverMove;
  disp_hover.flags = kPenFlagInRange;
  disp_hover.x = 0.6F;
  disp_hover.y = 0.6F;
  CHECK(disp_inj.inject_pen(disp_hover));
  const std::size_t scrolls_after_hover = disp_sink.scrolls.size();
  CHECK(disp_inj.inject(make_mt(InputKind::TouchMove, 1, 0.4F, 0.30F, false), 4.04));
  CHECK(disp_inj.inject(make_mt(InputKind::TouchMove, 2, 0.45F, 0.30F, true), 4.04));
  CHECK(disp_sink.scrolls.size() > scrolls_after_hover);
  CHECK(disp_inj.inject_pen(down));

  MockTouchSink native_sink;
  native_sink.pen_available = true;
  native_sink.native_available = true;
  InputInjector native_inj({0, 0, 1000, 1000}, &native_sink,
                           TouchInputMode::NativeTouch);
  native_inj.set_drawing_tablet_mode(false);
  CHECK(native_inj.inject(make_mt(InputKind::TouchDown, 1, 0.3F, 0.3F, false), 5.0));
  CHECK(native_inj.inject(make_mt(InputKind::TouchDown, 2, 0.5F, 0.3F, true), 5.0));
  CHECK(!native_sink.native_frames.empty() && native_sink.native_frames.back().size() == 2U);
  CHECK(native_inj.inject_pen(disp_hover));
  CHECK(!native_sink.native_reset_called);
  CHECK(native_inj.inject(make_mt(InputKind::TouchMove, 1, 0.32F, 0.32F, false), 5.02));
  CHECK(native_inj.inject(make_mt(InputKind::TouchMove, 2, 0.52F, 0.32F, true), 5.02));
  CHECK(native_sink.native_frames.back().size() == 2U);
  CHECK(native_inj.inject_pen(down));
  CHECK(native_sink.native_reset_called);
}

void test_windows_pen_hover_exit_and_cancel_preserve_cursor() {
  using namespace deskmate::protocol;
  using namespace deskmate::windows;

  // 1. PT_PEN mode: HoverExit & Cancel with bogus (0, 0) reuse last_cursor_x_/y_.
  {
    MockTouchSink sink;
    sink.pen_available = true;
    InputInjector inj({100, 200, 1000, 800}, &sink,
                      TouchInputMode::CompatibleGestures);

    PenInputEvent hover{};
    hover.phase = PenPhase::HoverMove;
    hover.flags = kPenFlagInRange;
    hover.x = 0.6F;
    hover.y = 0.4F;
    CHECK(inj.inject_pen(hover));
    CHECK(sink.pen_samples.size() == 1U);
    CHECK(sink.pen_samples[0].screen_x == 700);
    CHECK(sink.pen_samples[0].screen_y == 520);

    PenInputEvent exit_ev{};
    exit_ev.phase = PenPhase::HoverExit;
    exit_ev.x = 0.0F;
    exit_ev.y = 0.0F;
    CHECK(inj.inject_pen(exit_ev));
    CHECK(sink.pen_samples.size() == 2U);
    CHECK(sink.pen_samples[1].phase == PenPhase::HoverExit);
    CHECK(sink.pen_samples[1].screen_x == 700);
    CHECK(sink.pen_samples[1].screen_y == 520);

    PenInputEvent down{};
    down.phase = PenPhase::Down;
    down.flags = kPenFlagInRange | kPenFlagTipDown;
    down.x = 0.6F;
    down.y = 0.4F;
    down.pressure = 0.7F;
    CHECK(inj.inject_pen(down));
    CHECK(inj.inject_pen(exit_ev));
    CHECK(sink.pen_samples.size() == 5U);
    CHECK(sink.pen_samples[3].phase == PenPhase::Up);
    CHECK(sink.pen_samples[3].screen_x == 700);
    CHECK(sink.pen_samples[3].screen_y == 520);
    CHECK(sink.pen_samples[4].phase == PenPhase::HoverExit);
    CHECK(sink.pen_samples[4].screen_x == 700);
    CHECK(sink.pen_samples[4].screen_y == 520);

    CHECK(inj.inject_pen(down));
    PenInputEvent cancel_ev{};
    cancel_ev.phase = PenPhase::Cancel;
    cancel_ev.x = 0.0F;
    cancel_ev.y = 0.0F;
    CHECK(inj.inject_pen(cancel_ev));
    CHECK(sink.pen_samples.back().phase == PenPhase::Cancel);
    CHECK(sink.pen_samples.back().screen_x == 700);
    CHECK(sink.pen_samples.back().screen_y == 520);
  }

  // 2. Fallback mouse mode: HoverExit with (0, 0) releases LeftUp at (700, 520).
  {
    MockTouchSink sink;
    sink.pen_available = false;
    InputInjector inj({100, 200, 1000, 800}, &sink,
                      TouchInputMode::CompatibleGestures);
    PenInputEvent down{};
    down.phase = PenPhase::Down;
    down.flags = kPenFlagInRange | kPenFlagTipDown;
    down.x = 0.6F;
    down.y = 0.4F;
    CHECK(inj.inject_pen(down));

    PenInputEvent exit_ev{};
    exit_ev.phase = PenPhase::HoverExit;
    exit_ev.x = 0.0F;
    exit_ev.y = 0.0F;
    CHECK(inj.inject_pen(exit_ev));
    CHECK(sink.mouse_events.size() == 2U);
    CHECK(sink.mouse_events[1].first == MouseActionKind::LeftUp);
    CHECK(sink.mouse_events[1].second.first == 700);
    CHECK(sink.mouse_events[1].second.second == 520);
  }
}

void test_capture_sync_worker_nonblocking_and_coalescing() {
  deskmate::windows::CaptureSyncWorker worker;
  std::mutex gate_mu;
  std::condition_variable gate_cv;
  bool block_first = true;
  bool first_entered = false;
  int run_count = 0;

  worker.start([&] {
    std::unique_lock lock(gate_mu);
    ++run_count;
    if (run_count == 1) {
      first_entered = true;
      gate_cv.notify_all();
      gate_cv.wait(lock, [&] { return !block_first; });
    }
  });

  const auto start_t = std::chrono::steady_clock::now();
  worker.request_sync(true);
  const auto req_elapsed = std::chrono::steady_clock::now() - start_t;
  CHECK(req_elapsed < std::chrono::milliseconds(50));

  {
    std::unique_lock lock(gate_mu);
    CHECK(gate_cv.wait_for(lock, std::chrono::seconds(2),
                           [&] { return first_entered; }));
  }
  CHECK(worker.in_flight());

  // Steady-state polling while in_flight() must not queue extra passes.
  for (int i = 0; i < 20; ++i) {
    worker.request_sync(false);
  }
  // Multiple forced config changes while in_flight() coalesce into one pass.
  worker.request_sync(true);
  worker.request_sync(true);
  worker.request_sync(true);

  {
    std::lock_guard lock(gate_mu);
    block_first = false;
  }
  gate_cv.notify_all();

  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(2);
  while (std::chrono::steady_clock::now() < deadline) {
    {
      std::lock_guard lock(gate_mu);
      if (run_count >= 2 && !worker.in_flight()) {
        break;
      }
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  {
    std::lock_guard lock(gate_mu);
    CHECK(run_count == 2);
  }
  CHECK(!worker.in_flight());
  worker.stop_and_join();
}

void test_capture_sync_worker_suspend_and_stop_barrier() {
  deskmate::windows::CaptureSyncWorker worker;
  std::mutex gate_mu;
  std::condition_variable gate_cv;
  bool block_sync = true;
  bool entered = false;
  int run_count = 0;
  std::atomic<bool> overlap_detected{false};
  std::atomic<bool> teardown_done{false};

  worker.start([&] {
    std::unique_lock lock(gate_mu);
    ++run_count;
    if (run_count == 1) {
      entered = true;
      gate_cv.notify_all();
      gate_cv.wait(lock, [&] { return !block_sync; });
      if (teardown_done.load(std::memory_order_acquire)) {
        overlap_detected.store(true, std::memory_order_release);
      }
    }
  });

  worker.request_sync(true);
  {
    std::unique_lock lock(gate_mu);
    CHECK(gate_cv.wait_for(lock, std::chrono::seconds(2),
                           [&] { return entered; }));
  }

  std::atomic<bool> suspend_finished{false};
  std::thread teardown_thread([&] {
    worker.suspend_and_wait();
    // Simulate destroy_display() after barrier: worker must already have exited
    // the in-flight sync pass.
    teardown_done.store(true, std::memory_order_release);
    suspend_finished.store(true, std::memory_order_release);
  });

  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  CHECK(!suspend_finished.load(std::memory_order_acquire));

  {
    std::lock_guard lock(gate_mu);
    block_sync = false;
  }
  gate_cv.notify_all();
  teardown_thread.join();

  CHECK(suspend_finished.load(std::memory_order_acquire));
  CHECK(!overlap_detected.load(std::memory_order_acquire));

  // Requests while suspended must be ignored until resume().
  worker.request_sync(true);
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  {
    std::lock_guard lock(gate_mu);
    CHECK(run_count == 1);
  }

  worker.resume(true);
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(2);
  while (std::chrono::steady_clock::now() < deadline) {
    {
      std::lock_guard lock(gate_mu);
      if (run_count >= 2 && !worker.in_flight()) {
        break;
      }
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  {
    std::lock_guard lock(gate_mu);
    CHECK(run_count == 2);
  }
  worker.stop_and_join();
}

void test_capture_sync_worker_keeps_session_link_pumping_during_slow_setup() {
  struct SharedPipe {
    std::mutex mu;
    std::vector<std::uint8_t> bytes;
    std::size_t read_offset{0};
    void push(std::span<const std::uint8_t> src) {
      std::lock_guard lock(mu);
      bytes.insert(bytes.end(), src.begin(), src.end());
    }
    deskmate::protocol::IoResult pop(std::span<std::uint8_t> dst) {
      std::lock_guard lock(mu);
      if (read_offset >= bytes.size()) {
        return {deskmate::protocol::IoStatus::WouldBlock, 0};
      }
      const std::size_t avail = bytes.size() - read_offset;
      const std::size_t n = std::min(dst.size(), avail);
      std::copy_n(bytes.begin() + static_cast<std::ptrdiff_t>(read_offset), n,
                  dst.begin());
      read_offset += n;
      if (read_offset == bytes.size()) {
        bytes.clear();
        read_offset = 0;
      }
      return {deskmate::protocol::IoStatus::Ok, n};
    }
  };

  class PipeTransport final : public deskmate::windows::LinkTransport {
   public:
    PipeTransport(SharedPipe& in, SharedPipe& out) : in_(in), out_(out) {}
    deskmate::protocol::IoResult read(std::span<std::uint8_t> dst) override {
      return in_.pop(dst);
    }
    deskmate::protocol::IoResult write(
        std::span<const std::uint8_t> src) override {
      out_.push(src);
      return {deskmate::protocol::IoStatus::Ok, src.size()};
    }
    [[nodiscard]] bool alive() const override { return true; }

   private:
    SharedPipe& in_;
    SharedPipe& out_;
  };

  class PipeIo final : public deskmate::protocol::ByteIo {
   public:
    PipeIo(SharedPipe& in, SharedPipe& out) : in_(in), out_(out) {}
    deskmate::protocol::IoResult read(std::span<std::uint8_t> dst) override {
      return in_.pop(dst);
    }
    deskmate::protocol::IoResult write(
        std::span<const std::uint8_t> src) override {
      out_.push(src);
      return {deskmate::protocol::IoStatus::Ok, src.size()};
    }

   private:
    SharedPipe& in_;
    SharedPipe& out_;
  };

  SharedPipe h2d;
  SharedPipe d2h;
  deskmate::platform::AoaIdentity id;
  id.product = "MatePad";
  id.port_path = "1:2";
  deskmate::windows::SessionLink link(std::make_unique<PipeTransport>(d2h, h2d),
                                      id, 1U, 100U, 1U, 1920, 1200, 60, false);
  PipeIo dev_io(h2d, d2h);
  deskmate::protocol::SteadyClock dev_clock;
  deskmate::protocol::DeviceSession device(
      dev_io, dev_clock,
      deskmate::platform::make_device_session_config(0xA1B2C3D4U, 1920, 1200,
                                                     60, false),
      nullptr);
  device.start();

  for (int i = 0; i < 16; ++i) {
    device.pump();
    link.pump();
    if (link.state() == deskmate::protocol::SessionState::Streaming) {
      break;
    }
  }
  CHECK(link.state() == deskmate::protocol::SessionState::Streaming);
  CHECK(link.capture_requested());
  link.submit_video(std::vector<std::uint8_t>{0x65}, 1U, true);
  link.pump();
  device.pump();
  CHECK(device.state() == deskmate::protocol::SessionState::Streaming);

  std::mutex setup_mu;
  std::condition_variable setup_cv;
  std::atomic<bool> setup_started{false};
  bool allow_setup_finish = false;
  std::atomic<bool> worker_unblocked_by_signal{false};
  std::atomic<bool> slow_setup_done{false};
  deskmate::windows::CaptureSyncWorker worker;

  struct ReleaseWorkerGuard {
    std::mutex& mu;
    std::condition_variable& cv;
    bool& allow_finish;
    deskmate::windows::CaptureSyncWorker& w;
    ~ReleaseWorkerGuard() {
      {
        std::lock_guard lock(mu);
        allow_finish = true;
      }
      cv.notify_all();
      w.stop_and_join();
    }
  } release_guard{setup_mu, setup_cv, allow_setup_finish, worker};

  worker.start([&] {
    bool waited_ok = false;
    {
      std::unique_lock lock(setup_mu);
      setup_started.store(true, std::memory_order_release);
      setup_cv.notify_all();
      waited_ok = setup_cv.wait_for(lock, std::chrono::seconds(2),
                                    [&] { return allow_setup_finish; });
    }
    worker_unblocked_by_signal.store(waited_ok, std::memory_order_release);
    slow_setup_done.store(true, std::memory_order_release);
  });

  worker.request_sync(true);
  {
    std::unique_lock lock(setup_mu);
    CHECK(setup_cv.wait_for(
        lock, std::chrono::seconds(2),
        [&] { return setup_started.load(std::memory_order_acquire); }));
  }

  bool release_signaled = false;
  int pump_iterations = 0;
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(2);
  while (std::chrono::steady_clock::now() < deadline) {
    link.pump();
    device.pump();
    worker.request_sync(false);
    ++pump_iterations;
    if (!release_signaled && pump_iterations >= 10) {
      CHECK(!slow_setup_done.load(std::memory_order_acquire));
      {
        std::lock_guard lock(setup_mu);
        allow_setup_finish = true;
      }
      setup_cv.notify_all();
      release_signaled = true;
    }
    if (release_signaled &&
        slow_setup_done.load(std::memory_order_acquire)) {
      break;
    }
    std::this_thread::yield();
  }

  CHECK(setup_started.load(std::memory_order_acquire));
  CHECK(worker_unblocked_by_signal.load(std::memory_order_acquire));
  CHECK(slow_setup_done.load(std::memory_order_acquire));
  CHECK(pump_iterations >= 10);
  CHECK(link.state() == deskmate::protocol::SessionState::Streaming);
  CHECK(device.state() == deskmate::protocol::SessionState::Streaming);

  worker.stop_and_join();
  link.stop();
}

void test_windows_pen_multimonitor_virtual_screen_offset_and_clamping() {
  using namespace deskmate::protocol;
  using namespace deskmate::windows;

  // 1. Secondary extended screen on the right (virtual origin 0,0) + edge clamp.
  {
    MockTouchSink sink;
    sink.pen_available = true;
    InputInjector inj({2560, 0, 2800, 1840}, &sink,
                      TouchInputMode::CompatibleGestures);

    PenInputEvent center{};
    center.phase = PenPhase::Down;
    center.flags = kPenFlagInRange | kPenFlagTipDown;
    center.x = 0.5F;
    center.y = 0.5F;
    center.pressure = 0.5F;
    CHECK(inj.inject_pen(center));
    CHECK(sink.pen_samples.back().screen_x == 3960);
    CHECK(sink.pen_samples.back().screen_y == 920);
    const auto pt_right = to_synthetic_pointer_pixel(
        sink.pen_samples.back().screen_x, sink.pen_samples.back().screen_y,
        {0, 0, 5360, 1840});
    CHECK(pt_right.x == 3960 && pt_right.y == 920);

    // Edge nx=1.0, ny=1.0 must clamp inside [left, left + width - 1].
    PenInputEvent edge = center;
    edge.phase = PenPhase::Move;
    edge.x = 1.0F;
    edge.y = 1.0F;
    CHECK(inj.inject_pen(edge));
    CHECK(sink.pen_samples.back().screen_x == 5359);
    CHECK(sink.pen_samples.back().screen_y == 1839);
  }

  // 2. Secondary screen placed to the left (negative x in primary coords).
  {
    MockTouchSink sink;
    sink.pen_available = true;
    InputInjector inj({-2560, 0, 2560, 1440}, &sink,
                      TouchInputMode::CompatibleGestures);

    PenInputEvent down{};
    down.phase = PenPhase::Down;
    down.flags = kPenFlagInRange | kPenFlagTipDown;
    down.x = 0.25F;
    down.y = 0.5F;
    down.pressure = 0.6F;
    CHECK(inj.inject_pen(down));
    CHECK(sink.pen_samples.back().screen_x == -1920);
    CHECK(sink.pen_samples.back().screen_y == 720);

    const DesktopRect vbounds{-2560, 0, 4480, 1440};
    const auto pt_left = to_synthetic_pointer_pixel(
        sink.pen_samples.back().screen_x, sink.pen_samples.back().screen_y,
        vbounds);
    CHECK(pt_left.x == 640 && pt_left.y == 720);
  }

  // 3. Secondary screen placed above primary (negative y) + taller middle display.
  {
    MockTouchSink sink;
    sink.pen_available = true;
    InputInjector inj({0, -1200, 1920, 1200}, &sink,
                      TouchInputMode::CompatibleGestures);

    PenInputEvent hover{};
    hover.phase = PenPhase::HoverMove;
    hover.flags = kPenFlagInRange;
    hover.x = 0.5F;
    hover.y = 0.5F;
    CHECK(inj.inject_pen(hover));
    CHECK(sink.pen_samples.back().screen_x == 960);
    CHECK(sink.pen_samples.back().screen_y == -600);

    const auto pt_top = to_synthetic_pointer_pixel(
        sink.pen_samples.back().screen_x, sink.pen_samples.back().screen_y,
        {0, -1200, 2560, 2640});
    CHECK(pt_top.x == 960 && pt_top.y == 600);

    // Asymmetric 3-monitor layout where another screen makes SM_XVIRTUALSCREEN
    // and SM_YVIRTUALSCREEN negative even though secondary sits at (3840, 0).
    const auto pt_mixed = to_synthetic_pointer_pixel(
        5120, 800, {-1920, -360, 8320, 2160});
    CHECK(pt_mixed.x == 7040 && pt_mixed.y == 1160);
  }
}

void test_windows_pen_topology_change_target_update_and_state_preservation() {
  using namespace deskmate::protocol;
  using namespace deskmate::windows;

  MockTouchSink sink;
  sink.pen_available = true;
  InputInjector inj({0, 0, 1920, 1080}, &sink,
                    TouchInputMode::CompatibleGestures);

  PenInputEvent down{};
  down.phase = PenPhase::Down;
  down.flags = kPenFlagInRange | kPenFlagTipDown;
  down.x = 0.5F;
  down.y = 0.5F;
  down.pressure = 0.5F;
  CHECK(inj.inject_pen(down));
  CHECK(sink.pen_samples.back().screen_x == 960);
  CHECK(sink.pen_samples.back().screen_y == 540);

  // Calling set_target with identical bounds must not interrupt an active stroke.
  inj.set_target({0, 0, 1920, 1080});
  CHECK(!sink.pen_reset_called);
  CHECK(sink.topology_notify_count == 0);

  // Changing target (e.g., VDD extended display attached or moved left) must
  // reset stale stroke, clear cached coordinates, and notify sink for rebuild.
  inj.set_target({-2800, 0, 2800, 1840});
  CHECK(sink.pen_reset_called);
  CHECK(sink.topology_notify_count == 1);

  PenInputEvent next_down = down;
  next_down.x = 0.5F;
  next_down.y = 0.25F;
  CHECK(inj.inject_pen(next_down));
  CHECK(sink.pen_samples.back().screen_x == -1400);
  CHECK(sink.pen_samples.back().screen_y == 460);

  inj.notify_display_topology_changed();
  CHECK(sink.topology_notify_count == 2);

  const DesktopRect base{0, 0, 1920, 1080};
  CHECK(!virtual_bounds_changed(base, {0, 0, 1920, 1080}));
  CHECK(virtual_bounds_changed(base, {-2800, 0, 4720, 1840}));
  CHECK(virtual_bounds_changed(base, {0, -400, 1920, 1480}));
  CHECK(virtual_bounds_changed(base, {0, 0, 4480, 1440}));
}

void test_windows_synthetic_pen_win32_flag_state_machine() {
  using namespace deskmate::protocol;
  using namespace deskmate::windows;

  constexpr std::uint32_t kNew = 0x00000001U;
  constexpr std::uint32_t kInRange = 0x00000002U;
  constexpr std::uint32_t kInContact = 0x00000004U;
  constexpr std::uint32_t kFirstButton = 0x00000010U;
  constexpr std::uint32_t kPrimary = 0x00002000U;
  constexpr std::uint32_t kCanceled = 0x00008000U;
  constexpr std::uint32_t kDown = 0x00010000U;
  constexpr std::uint32_t kUpdate = 0x00020000U;
  constexpr std::uint32_t kUp = 0x00040000U;

  // 1. Direct Down without prior HoverEnter injects proximity INRANGE before DOWN.
  PenContactSample down{};
  down.phase = PenPhase::Down;
  down.in_range = true;
  down.in_contact = true;
  down.pressure = 640U;
  down.tilt_x = 12;
  down.tilt_y = -8;
  const auto down_steps = plan_synthetic_pen_frames(false, false, down);
  CHECK(down_steps.size() == 2U);
  CHECK(down_steps[0].pointer_flags == (kInRange | kNew | kUpdate | kPrimary));
  CHECK(down_steps[0].button_change_type == 0);
  CHECK(down_steps[0].pressure == 0U);
  CHECK(down_steps[0].next_in_range && !down_steps[0].next_in_contact);

  CHECK(down_steps[1].pointer_flags ==
        (kInRange | kInContact | kDown | kFirstButton | kPrimary));
  CHECK(down_steps[1].button_change_type == 1);
  CHECK(down_steps[1].pressure == 640U);
  CHECK(down_steps[1].next_in_range && down_steps[1].next_in_contact);

  // 2. Move with active contact emits UPDATE; Move without prior Down heals with DOWN.
  PenContactSample move = down;
  move.phase = PenPhase::Move;
  move.pressure = 800U;
  const auto move_active = plan_synthetic_pen_frames(true, true, move);
  CHECK(move_active.size() == 1U);
  CHECK(move_active[0].pointer_flags ==
        (kInRange | kInContact | kUpdate | kFirstButton | kPrimary));
  CHECK(move_active[0].button_change_type == 0);

  const auto move_healed = plan_synthetic_pen_frames(true, false, move);
  CHECK(move_healed.size() == 1U);
  CHECK((move_healed[0].pointer_flags & kDown) != 0U);
  CHECK(move_healed[0].button_change_type == 1);
  CHECK(move_healed[0].next_in_contact);

  // 3. HoverExit from active contact synthesizes UP then range-exit UPDATE.
  PenContactSample exit_ev{};
  exit_ev.phase = PenPhase::HoverExit;
  const auto exit_steps = plan_synthetic_pen_frames(true, true, exit_ev);
  CHECK(exit_steps.size() == 2U);
  CHECK(exit_steps[0].pointer_flags == (kInRange | kUp | kPrimary));
  CHECK(exit_steps[0].button_change_type == 2);
  CHECK(exit_steps[0].next_in_range && !exit_steps[0].next_in_contact);
  CHECK(exit_steps[1].pointer_flags == (kUpdate | kPrimary));
  CHECK(exit_steps[1].button_change_type == 0);
  CHECK(!exit_steps[1].next_in_range && !exit_steps[1].next_in_contact);

  // Duplicate HoverExit while already out-of-range emits nothing.
  CHECK(plan_synthetic_pen_frames(false, false, exit_ev).empty());

  // 4. Cancel clears both in_range and in_contact.
  PenContactSample cancel_ev{};
  cancel_ev.phase = PenPhase::Cancel;
  const auto cancel_steps = plan_synthetic_pen_frames(true, true, cancel_ev);
  CHECK(cancel_steps.size() == 1U);
  CHECK((cancel_steps[0].pointer_flags & (kCanceled | kUp | kPrimary)) ==
        (kCanceled | kUp | kPrimary));
  CHECK(cancel_steps[0].button_change_type == 2);
  CHECK(!cancel_steps[0].next_in_range && !cancel_steps[0].next_in_contact);
}

void test_windows_fault_diagnostics_and_vdd_resume_contract() {
  using namespace deskmate::platform;
  using namespace deskmate::windows;

  // Aligned mobile vendor VID coverage on Windows.
  CHECK(is_known_mobile_vendor(0x1004));
  CHECK(is_known_mobile_vendor(0x0BB4));
  CHECK(is_known_mobile_vendor(0x1949));
  CHECK(is_known_mobile_vendor(0x2AE5));
  CHECK(is_known_mobile_vendor(0x29A9));

  // Windows missing WinUSB takes priority 1 with BindWinUsb action.
  ConnectionDiagnosticSignals winusb_missing;
  winusb_missing.platform = DiagnosticHostPlatform::Windows;
  winusb_missing.service_running = true;
  winusb_missing.windows_missing_winusb = true;
  winusb_missing.has_pnp_aoa_node = true;
  winusb_missing.occupying_processes = {"adb"};
  const auto r1 = classify_connection_fault(winusb_missing);
  CHECK(r1.kind == ConnectionFaultKind::WindowsMissingWinUsb);
  CHECK(r1.action == ConnectionFaultAction::BindWinUsb);

  // Running adb/HiSuite without real port_busy_error must NOT falsely trigger
  // PortOccupied on Windows (Issue #41 coexistence contract).
  ConnectionDiagnosticSignals occupied;
  occupied.platform = DiagnosticHostPlatform::Windows;
  occupied.service_running = true;
  occupied.has_enumerated_mobile_or_accessory = true;
  occupied.port_busy_error = false;
  occupied.occupying_processes = {"adb", "HiSuite"};
  CHECK(classify_connection_fault(occupied).kind == ConnectionFaultKind::None);

  // Background adb must not hijack DeviceAuthPending or SuspectedNonAoa.
  {
    ConnectionDiagnosticSignals auth = occupied;
    auth.in_awaiting_client_hello = true;
    auth.awaiting_client_hello_ms = 9000;
    CHECK(classify_connection_fault(auth).kind ==
          ConnectionFaultKind::DeviceAuthPending);

    ConnectionDiagnosticSignals non_aoa = occupied;
    non_aoa.consecutive_aoa_protocol_failures = 2;
    CHECK(classify_connection_fault(non_aoa).kind ==
          ConnectionFaultKind::SuspectedNonAoa);
  }

  // Real port_busy_error on Windows maps to PortOccupied + KillOccupiedProcess.
  occupied.port_busy_error = true;
  const auto r2 = classify_connection_fault(occupied);
  CHECK(r2.kind == ConnectionFaultKind::PortOccupied);
  CHECK(r2.action == ConnectionFaultAction::KillOccupiedProcess);
  CHECK(r2.title == "USB 接口访问受阻");
  CHECK(r2.message.find("adb") != std::string::npos);

  // Real port_busy_error with no detected occupying processes falls back to RetryReconnect.
  occupied.occupying_processes.clear();
  const auto r2_empty = classify_connection_fault(occupied);
  CHECK(r2_empty.kind == ConnectionFaultKind::PortOccupied);
  CHECK(r2_empty.action == ConnectionFaultAction::RetryReconnect);

  // PnP AOA node present blocks false-positive ChargingOnlyCable hint.
  ConnectionDiagnosticSignals pnp_waiting;
  pnp_waiting.platform = DiagnosticHostPlatform::Windows;
  pnp_waiting.service_running = true;
  pnp_waiting.has_pnp_aoa_node = true;
  pnp_waiting.waiting_elapsed_ms = 12000;
  CHECK(classify_connection_fault(pnp_waiting).kind ==
        ConnectionFaultKind::None);

  // VDD resume verification helper compiles & runs cleanly with empty monitors.
  VirtualDisplayManager vdd;
  std::string vdd_log;
  const auto dropped = vdd.verify_and_recover_after_resume({}, vdd_log);
  CHECK(dropped.empty());
}

void test_installer_path_matching_registry_keys_and_apply_update_cli() {
  using namespace deskmate::windows;

  // 1. InstallLocation path normalization & matching.
  CHECK(normalize_install_path_for_match("C:\\Program Files\\DeskMate\\") ==
        "c:\\program files\\deskmate");
  CHECK(normalize_install_path_for_match(" \"c:/Program Files//DeskMate/\" ") ==
        "c:\\program files\\deskmate");
  CHECK(normalize_install_path_for_match("C:/") == "c:\\");
  CHECK(normalize_install_path_for_match("\\\\Server\\Share\\DeskMate\\") ==
        "\\\\server\\share\\deskmate");
  CHECK(install_locations_match("C:\\Program Files\\DeskMate\\",
                                "c:/program files/deskmate"));
  CHECK(!install_locations_match("", "C:\\Program Files\\DeskMate"));
  CHECK(!install_locations_match("C:\\Program Files\\DeskMate",
                                 "D:\\Portable\\DeskMate"));

  // 2. Inno Setup Uninstall registry subkeys.
  const auto subkeys = build_inno_uninstall_registry_subkeys();
  CHECK(subkeys.size() == 2U);
  CHECK(subkeys[0] ==
        "Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\"
        "{9C7A3E4F-5E1B-4D88-9F42-8B2E6E2B1190}_is1");
  CHECK(subkeys[1] ==
        "Software\\WOW6432Node\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\"
        "{9C7A3E4F-5E1B-4D88-9F42-8B2E6E2B1190}_is1");
  const auto already_suffixed =
      build_inno_uninstall_registry_subkeys("{ABC}_is1");
  CHECK(already_suffixed.size() == 2U);
  CHECK(already_suffixed[0] ==
        "Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\{ABC}_is1");
  CHECK(build_inno_uninstall_registry_subkeys("   ").empty());

  // 3. Version validation & --apply-update CLI parsing.
  CHECK(is_valid_update_version_string("1.19.0"));
  CHECK(is_valid_update_version_string("1.19.0-rc1+build.2"));
  CHECK(!is_valid_update_version_string(""));
  CHECK(!is_valid_update_version_string(".1.19.0"));
  CHECK(!is_valid_update_version_string("1.19..0"));
  CHECK(!is_valid_update_version_string("1.19.0/evil"));

  {
    const std::string fake_sha(64, 'a');
    const std::string fake_sig(128, 'b');
    const char* argv[] = {"DeskMate.exe",
                          "--apply-update",
                          "--zip",
                          "C:\\Temp\\update.zip",
                          "--dst",
                          "C:\\Program Files\\DeskMate",
                          "--version",
                          "1.19.0",
                          "--sha256",
                          fake_sha.c_str(),
                          "--signature",
                          fake_sig.c_str(),
                          "--wait-pid",
                          "4242"};
    ApplyUpdateArgs parsed;
    std::string err;
    CHECK(parse_apply_update_args(
        static_cast<int>(sizeof(argv) / sizeof(argv[0])), argv, parsed, err));
    CHECK(err.empty());
    CHECK(parsed.zip_path == std::filesystem::path("C:\\Temp\\update.zip"));
    CHECK(parsed.dst_dir ==
          std::filesystem::path("C:\\Program Files\\DeskMate"));
    CHECK(parsed.version == "1.19.0");
    CHECK(parsed.sha256 == fake_sha);
    CHECK(parsed.signature == fake_sig);
    CHECK(parsed.wait_pid == 4242U);
  }

  {
    const std::string fake_sha(64, 'a');
    const std::string fake_sig(128, 'b');
    const char* same_dir_argv[] = {
        "DeskMate.exe", "--apply-update", "--zip", "C:\\DeskMate\\",
        "--dst",        "c:/deskmate",    "--version", "1.19.0",
        "--sha256",     fake_sha.c_str(), "--signature", fake_sig.c_str()};
    ApplyUpdateArgs parsed;
    std::string err;
    CHECK(!parse_apply_update_args(
        static_cast<int>(sizeof(same_dir_argv) / sizeof(same_dir_argv[0])),
        same_dir_argv, parsed, err));
    CHECK(!err.empty());
  }

  {
    const std::string fake_sha(64, 'a');
    const std::string fake_sig(128, 'b');
    const char* bad_pid_argv[] = {
        "DeskMate.exe", "--apply-update", "--zip", "C:\\Temp\\a.zip", "--dst",
        "C:\\Temp\\b",  "--version",      "1.19.0",
        "--sha256",     fake_sha.c_str(), "--signature", fake_sig.c_str(),
        "--wait-pid",   "not-a-pid"};
    ApplyUpdateArgs parsed;
    std::string err;
    CHECK(!parse_apply_update_args(
        static_cast<int>(sizeof(bad_pid_argv) / sizeof(bad_pid_argv[0])),
        bad_pid_argv, parsed, err));
    CHECK(!err.empty());
  }

  {
    const std::string fake_sha(64, 'a');
    const std::string fake_sig(128, 'b');
    const char* legacy_src_argv[] = {
        "DeskMate.exe", "--apply-update", "--src", "C:\\Temp\\a",
        "--dst",        "C:\\Temp\\b",    "--version", "1.19.0",
        "--sha256",     fake_sha.c_str(), "--signature", fake_sig.c_str()};
    ApplyUpdateArgs parsed;
    std::string err;
    CHECK(!parse_apply_update_args(
        static_cast<int>(sizeof(legacy_src_argv) / sizeof(legacy_src_argv[0])),
        legacy_src_argv, parsed, err));
    CHECK(!err.empty());
  }

  {
    const std::string fake_sha(64, 'a');
    const std::string fake_sig(128, 'b');
    const char* error_file_argv[] = {
        "DeskMate.exe", "--apply-update", "--zip", "C:\\Temp\\a.zip",
        "--dst",        "C:\\Temp\\b",    "--version", "1.19.0",
        "--sha256",     fake_sha.c_str(), "--signature", fake_sig.c_str(),
        "--error-file", "C:\\Temp\\err.txt"};
    ApplyUpdateArgs parsed;
    std::string err;
    CHECK(!parse_apply_update_args(
        static_cast<int>(sizeof(error_file_argv) / sizeof(error_file_argv[0])),
        error_file_argv, parsed, err));
    CHECK(!err.empty());
  }

  {
    const char* missing_sig_argv[] = {
        "DeskMate.exe", "--apply-update", "--zip", "C:\\Temp\\a.zip",
        "--dst",        "C:\\Temp\\b",    "--version", "1.19.0",
        "--sha256",     "0000"};
    ApplyUpdateArgs parsed;
    std::string err;
    CHECK(!parse_apply_update_args(
        static_cast<int>(sizeof(missing_sig_argv) / sizeof(missing_sig_argv[0])),
        missing_sig_argv, parsed, err));
    CHECK(!err.empty());
  }

  {
    const std::string fake_sha(64, 'a');
    const std::string fake_sig(128, 'b');
    const char* unknown_argv[] = {
        "DeskMate.exe", "--apply-update", "--zip", "C:\\Temp\\a.zip",
        "--dst",        "C:\\Temp\\b",    "--version", "1.19.0",
        "--sha256",     fake_sha.c_str(), "--signature", fake_sig.c_str(),
        "--evil-flag"};
    ApplyUpdateArgs parsed;
    std::string err;
    CHECK(!parse_apply_update_args(
        static_cast<int>(sizeof(unknown_argv) / sizeof(unknown_argv[0])),
        unknown_argv, parsed, err));
    CHECK(!err.empty());
  }

  // 4. Extended-length path prefix normalization (\\?\ and \\?\UNC\).
  CHECK(normalize_install_path_for_match("\\\\?\\C:\\Program Files\\DeskMate\\") ==
        "c:\\program files\\deskmate");
  CHECK(normalize_install_path_for_match("//?/c:/Program Files/DeskMate/") ==
        "c:\\program files\\deskmate");
  CHECK(normalize_install_path_for_match("\\\\?\\C:\\") == "c:\\");
  CHECK(normalize_install_path_for_match("\\\\?\\UNC\\Server\\Share\\DeskMate\\") ==
        "\\\\server\\share\\deskmate");
  CHECK(install_locations_match("\\\\?\\D:\\DeskMate\\", "d:/deskmate"));
  CHECK(install_locations_match("\\\\?\\UNC\\Nas\\Apps\\DeskMate",
                                "\\\\nas\\apps\\deskmate\\"));

  // 5. Major/minor version parsing & restart-quit decision helper.
  {
    std::uint32_t major = 0;
    std::uint32_t minor = 0;
    CHECK(parse_major_minor_version("2.2.0", major, minor));
    CHECK(major == 2U && minor == 2U);
    CHECK(parse_major_minor_version("2.2.0-rc1", major, minor));
    CHECK(major == 2U && minor == 2U);
    CHECK(parse_major_minor_version("10.14.3+build.9", major, minor));
    CHECK(major == 10U && minor == 14U);
    CHECK(parse_major_minor_version("3.0", major, minor));
    CHECK(major == 3U && minor == 0U);
    CHECK(!parse_major_minor_version("", major, minor));
    CHECK(!parse_major_minor_version("2", major, minor));
    CHECK(!parse_major_minor_version("v2.2.0", major, minor));
    CHECK(!parse_major_minor_version("2.x.0", major, minor));
    CHECK(!parse_major_minor_version("999999999999.0.0", major, minor));
    CHECK(!parse_major_minor_version("2.2alpha", major, minor));
  }
  CHECK(!should_quit_for_restart(false, false, false));
  CHECK(should_quit_for_restart(true, false, false));
  CHECK(should_quit_for_restart(false, true, false));
  CHECK(should_quit_for_restart(true, true, false));
  CHECK(!should_quit_for_restart(true, false, true));
  CHECK(!should_quit_for_restart(false, true, true));

  // 6. --sync-installer-version CLI parsing.
  {
    const char* argv[] = {"DeskMate.exe",
                          "--sync-installer-version",
                          "--dst",
                          "D:\\DeskMate",
                          "--version",
                          "2.2.0",
                          "--error-file",
                          "C:\\Temp\\sync-err.txt"};
    SyncInstallerVersionArgs parsed;
    std::string err;
    CHECK(parse_sync_installer_version_args(
        static_cast<int>(sizeof(argv) / sizeof(argv[0])), argv, parsed, err));
    CHECK(err.empty());
    CHECK(parsed.dst_dir == std::filesystem::path("D:\\DeskMate"));
    CHECK(parsed.version == "2.2.0");
    CHECK(parsed.error_file == std::filesystem::path("C:\\Temp\\sync-err.txt"));
  }
  {
    const char* missing_mode[] = {"DeskMate.exe", "--dst", "D:\\DeskMate",
                                  "--version", "2.2.0"};
    SyncInstallerVersionArgs parsed;
    std::string err;
    CHECK(!parse_sync_installer_version_args(
        static_cast<int>(sizeof(missing_mode) / sizeof(missing_mode[0])),
        missing_mode, parsed, err));
    CHECK(!err.empty());
  }
  {
    const char* missing_dst[] = {"DeskMate.exe", "--sync-installer-version",
                                 "--version", "2.2.0"};
    SyncInstallerVersionArgs parsed;
    std::string err;
    CHECK(!parse_sync_installer_version_args(
        static_cast<int>(sizeof(missing_dst) / sizeof(missing_dst[0])),
        missing_dst, parsed, err));
    CHECK(!err.empty());
  }
  {
    const char* bad_ver[] = {"DeskMate.exe", "--sync-installer-version",
                             "--dst",        "D:\\DeskMate",
                             "--version",    "bad/ver"};
    SyncInstallerVersionArgs parsed;
    std::string err;
    CHECK(!parse_sync_installer_version_args(
        static_cast<int>(sizeof(bad_ver) / sizeof(bad_ver[0])), bad_ver, parsed,
        err));
    CHECK(!err.empty());
  }
  {
    const char* unknown_flag[] = {"DeskMate.exe", "--sync-installer-version",
                                  "--dst",        "D:\\DeskMate",
                                  "--version",    "2.2.0",
                                  "--bogus"};
    SyncInstallerVersionArgs parsed;
    std::string err;
    CHECK(!parse_sync_installer_version_args(
        static_cast<int>(sizeof(unknown_flag) / sizeof(unknown_flag[0])),
        unknown_flag, parsed, err));
    CHECK(!err.empty());
  }

  // 7. Startup update / relaunch arg parsing (distinguishes updater vs UIPI).
  {
    const char* cold_argv[] = {"DeskMate.exe"};
    const auto parsed = parse_startup_update_args(1, cold_argv);
    CHECK(!parsed.launched_by_updater);
    CHECK(parsed.cleanup_old_path.empty());
    CHECK(parsed.cleanup_pid == 0U);
    CHECK(parsed.wait_for_pid == 0U);
  }
  {
    const char* uipi_argv[] = {"DeskMate.exe", "--wait-for-pid", "1234"};
    const auto parsed = parse_startup_update_args(
        static_cast<int>(sizeof(uipi_argv) / sizeof(uipi_argv[0])), uipi_argv);
    CHECK(!parsed.launched_by_updater);
    CHECK(parsed.wait_for_pid == 1234U);
    CHECK(parsed.cleanup_pid == 0U);
  }
  {
    const char* legacy_upd[] = {"DeskMate.exe", "--cleanup-old",
                                "D:\\DeskMate\\桌伴副屏.exe.old",
                                "--cleanup-pid", "5678"};
    const auto parsed = parse_startup_update_args(
        static_cast<int>(sizeof(legacy_upd) / sizeof(legacy_upd[0])),
        legacy_upd);
    CHECK(parsed.launched_by_updater);
    CHECK(parsed.cleanup_old_path == "D:\\DeskMate\\桌伴副屏.exe.old");
    CHECK(parsed.cleanup_pid == 5678U);
    CHECK(parsed.wait_for_pid == 0U);
  }
  {
    const char* bad_pid[] = {"DeskMate.exe", "--cleanup-pid", "abc",
                             "--wait-for-pid", "999999999999"};
    const auto parsed = parse_startup_update_args(
        static_cast<int>(sizeof(bad_pid) / sizeof(bad_pid[0])), bad_pid);
    CHECK(parsed.launched_by_updater);
    CHECK(parsed.cleanup_pid == 0U);
    CHECK(parsed.wait_for_pid == 0U);
  }
  {
    const char* zero_pid[] = {"DeskMate.exe", "--cleanup-pid", "0",
                              "--wait-for-pid", "0"};
    const auto parsed = parse_startup_update_args(
        static_cast<int>(sizeof(zero_pid) / sizeof(zero_pid[0])), zero_pid);
    CHECK(parsed.launched_by_updater);
    CHECK(parsed.cleanup_pid == 0U);
    CHECK(parsed.wait_for_pid == 0U);
  }
#ifndef _WIN32
  CHECK(!installer_registry_requires_elevation("D:\\DeskMate", "2.2.0"));
#endif

  // 8. Directory writability probe (cleans up probe file & handles missing dir).
  const auto probe_root =
      std::filesystem::temp_directory_path() / "deskmate_writable_probe_test";
  std::error_code ec;
  std::filesystem::remove_all(probe_root, ec);
  CHECK(!is_directory_writable(probe_root));
  std::filesystem::create_directories(probe_root, ec);
  CHECK(is_directory_writable(probe_root));
  std::size_t leftover_files = 0;
  for (const auto& entry :
       std::filesystem::directory_iterator(probe_root, ec)) {
    (void)entry;
    ++leftover_files;
  }
  CHECK(leftover_files == 0U);
#ifndef _WIN32
  std::filesystem::permissions(
      probe_root,
      std::filesystem::perms::owner_read | std::filesystem::perms::owner_exec,
      std::filesystem::perm_options::replace, ec);
  // Skip assertion only when running as root (where POSIX ignores 0500 mode).
  {
    std::ofstream root_check(probe_root / "root_check.tmp");
    if (!root_check.is_open()) {
      CHECK(!is_directory_writable(probe_root));
    } else {
      root_check.close();
      std::filesystem::remove(probe_root / "root_check.tmp", ec);
    }
  }
  std::filesystem::permissions(probe_root, std::filesystem::perms::owner_all,
                               std::filesystem::perm_options::replace, ec);
#endif
  std::filesystem::remove_all(probe_root, ec);
}

void test_windows_clipboard_sync_session_and_loop_guard() {
  using namespace deskmate::platform;
  using namespace deskmate::windows;

  struct Pipe {
    std::mutex mu;
    std::vector<std::uint8_t> bytes;
    std::size_t offset{0};
    deskmate::protocol::IoResult read(std::span<std::uint8_t> dst) {
      std::lock_guard lock(mu);
      if (offset == bytes.size()) {
        return {deskmate::protocol::IoStatus::WouldBlock, 0};
      }
      const std::size_t n = std::min(dst.size(), bytes.size() - offset);
      std::copy_n(bytes.begin() + static_cast<std::ptrdiff_t>(offset), n,
                  dst.begin());
      offset += n;
      return {deskmate::protocol::IoStatus::Ok, n};
    }
    deskmate::protocol::IoResult write(std::span<const std::uint8_t> src) {
      std::lock_guard lock(mu);
      bytes.insert(bytes.end(), src.begin(), src.end());
      return {deskmate::protocol::IoStatus::Ok, src.size()};
    }
  };
  class PipeTransport final : public LinkTransport {
   public:
    PipeTransport(std::shared_ptr<Pipe> rx, std::shared_ptr<Pipe> tx)
        : rx_(std::move(rx)), tx_(std::move(tx)) {}
    deskmate::protocol::IoResult read(std::span<std::uint8_t> dst) override {
      return rx_->read(dst);
    }
    deskmate::protocol::IoResult write(
        std::span<const std::uint8_t> src) override {
      return tx_->write(src);
    }
    [[nodiscard]] bool alive() const override { return true; }
    void set_lan_silenced(bool silenced) override {
      silenced_.store(silenced, std::memory_order_release);
    }
    [[nodiscard]] bool is_lan_silenced() const override {
      return silenced_.load(std::memory_order_acquire);
    }

   private:
    std::shared_ptr<Pipe> rx_;
    std::shared_ptr<Pipe> tx_;
    std::atomic<bool> silenced_{false};
  };

  auto h2d = std::make_shared<Pipe>();
  auto d2h = std::make_shared<Pipe>();
  AoaIdentity id;
  id.product = "MatePad";
  id.port_path = "2.1";
  SessionLink link(std::make_unique<PipeTransport>(d2h, h2d), id, 42U,
                   0x11223344U, 1U, 1920, 1200, 60, false, true);
  deskmate::protocol::SteadyClock clock;
  PipeTransport dev_io(h2d, d2h);
  deskmate::protocol::DeviceSession device(
      dev_io, clock,
      make_device_session_config(0x55667788U, 1920, 1200, 60, false),
      nullptr);
  device.start();
  for (int i = 0; i < 16; ++i) {
    device.pump();
    link.pump();
    if (link.state() == deskmate::protocol::SessionState::Streaming) {
      break;
    }
  }
  CHECK(link.state() == deskmate::protocol::SessionState::Streaming);
  link.submit_video(std::vector<std::uint8_t>{0x00, 0x00, 0x00, 0x01, 0x65}, 1U,
                    true);
  link.pump();
  device.pump();
  CHECK(device.state() == deskmate::protocol::SessionState::Streaming);
  CHECK((device.host_capabilities().input_capabilities &
         deskmate::protocol::kInputCapClipboardSync) != 0U);
  CHECK((device.host_capabilities().input_capabilities &
         deskmate::protocol::kInputCapCanvasNativeTouch) != 0U);
  CHECK(link.clipboard_sync_negotiated());

  // Host -> Device
  const std::string host_text =
      "Windows Host \xE6\xA1\x8C\xE4\xBC\xB4 \xF0\x9F\x9A\x80";
  CHECK(link.send_clipboard_text(host_text) ==
        deskmate::protocol::ClipboardSendStatus::Sent);
  for (int i = 0; i < 4; ++i) {
    link.pump();
    device.pump();
  }
  const auto dev_rx = device.take_clipboard_texts();
  CHECK(dev_rx.size() == 1U);
  CHECK(dev_rx[0].text == host_text);

  // Device -> Host + loop guard suppression
  const std::string dev_text =
      "Tablet Reply \xE5\x89\xAA\xE8\xB4\xB4\xE6\x9D\xBF \xF0\x9F\x93\x8B";
  CHECK(device.send_clipboard_text(dev_text) ==
        deskmate::protocol::ClipboardSendStatus::Sent);
  for (int i = 0; i < 4; ++i) {
    device.pump();
    link.pump();
  }
  const auto host_rx = link.take_clipboard_texts();
  CHECK(host_rx.size() == 1U);
  CHECK(host_rx[0].text == dev_text);

  ClipboardLoopGuard guard;
  guard.record_remote_write(host_rx[0].text, 10'000);
  CHECK(guard.evaluate_local_change(host_rx[0].text, 11'499).decision ==
        ClipboardOutgoingDecision::SuppressLoop);
  CHECK(guard.evaluate_local_change(host_rx[0].text, 11'500).decision ==
        ClipboardOutgoingDecision::Send);
  CHECK(guard.evaluate_local_change("different text", 10'200).decision ==
        ClipboardOutgoingDecision::Send);
  const std::string oversized(deskmate::protocol::kClipboardMaxUtf8Bytes + 1U,
                              'x');
  CHECK(guard.evaluate_local_change(oversized, 10'200).decision ==
        ClipboardOutgoingDecision::TooLarge);

  link.stop();
  device.stop();
}

void test_hdr_wcg_color_pipeline_and_tone_mapping() {
  using namespace deskmate::windows;

  // SDR white-level decoding: 1000 = 80 nits, 3000 = 240 nits, invalid/zero
  // clamps safely into [80, 1000].
  CHECK(std::abs(sdr_white_level_nits_from_raw(0U) - 80.0F) < 1e-4F);
  CHECK(std::abs(sdr_white_level_nits_from_raw(500U) - 80.0F) < 1e-4F);
  CHECK(std::abs(sdr_white_level_nits_from_raw(1000U) - 80.0F) < 1e-4F);
  CHECK(std::abs(sdr_white_level_nits_from_raw(2500U) - 200.0F) < 1e-4F);
  CHECK(std::abs(sdr_white_level_nits_from_raw(3000U) - 240.0F) < 1e-4F);
  CHECK(std::abs(sdr_white_level_nits_from_raw(20000U) - 1000.0F) < 1e-4F);

  // Format + DXGI_COLOR_SPACE_TYPE classification.
  constexpr std::uint32_t kFmtFp16 = 10U;
  constexpr std::uint32_t kFmtR10G10B10A2 = 24U;
  constexpr std::uint32_t kFmtBgra8 = 87U;
  constexpr std::uint32_t kCsG22P709 = 0U;
  constexpr std::uint32_t kCsG10P709 = 1U;
  constexpr std::uint32_t kCsG2084P2020 = 12U;
  constexpr std::uint32_t kCsG22P2020 = 17U;

  CHECK(classify_capture_transfer_mode(kFmtFp16, kCsG2084P2020) ==
        CaptureTransferMode::ScRgbLinear);
  CHECK(classify_capture_transfer_mode(kFmtFp16, kCsG22P709) ==
        CaptureTransferMode::ScRgbLinear);
  CHECK(classify_capture_transfer_mode(kFmtR10G10B10A2, kCsG2084P2020) ==
        CaptureTransferMode::Pq2020);
  CHECK(classify_capture_transfer_mode(kFmtR10G10B10A2, kCsG22P2020) ==
        CaptureTransferMode::Sdr2020);
  CHECK(classify_capture_transfer_mode(kFmtR10G10B10A2, kCsG22P709) ==
        CaptureTransferMode::SdrSrgb);
  CHECK(classify_capture_transfer_mode(kFmtBgra8, kCsG22P709) ==
        CaptureTransferMode::SdrSrgb);
  CHECK(classify_capture_transfer_mode(kFmtBgra8, kCsG2084P2020) ==
        CaptureTransferMode::Pq2020);
  CHECK(classify_capture_transfer_mode(kFmtBgra8, kCsG10P709) ==
        CaptureTransferMode::ScRgbLinear);

  // Distinguish HDR (G2084_P2020 or >85 nits SDR white) from ACM SDR (80 nits).
  CHECK(should_apply_hdr_tonemap(CaptureTransferMode::ScRgbLinear, kCsG2084P2020,
                                 true, 80.0F));
  CHECK(should_apply_hdr_tonemap(CaptureTransferMode::ScRgbLinear, kCsG10P709,
                                 true, 240.0F));
  CHECK(!should_apply_hdr_tonemap(CaptureTransferMode::ScRgbLinear, kCsG22P709,
                                  true, 80.0F));
  CHECK(should_apply_hdr_tonemap(CaptureTransferMode::Pq2020, kCsG2084P2020,
                                 true, 80.0F));
  CHECK(!should_apply_hdr_tonemap(CaptureTransferMode::SdrSrgb, kCsG22P709,
                                  false, 80.0F));

  // sRGB <-> linear round trip.
  for (int i = 0; i <= 20; ++i) {
    const float srgb = static_cast<float>(i) / 20.0F;
    const float rt = linear_to_srgb_channel(srgb_to_linear_channel(srgb));
    CHECK(std::abs(rt - srgb) < 1e-4F);
  }

  // ST.2084 PQ EOTF reference points.
  CHECK(std::abs(pq_to_linear_nits(0.0F)) < 1e-6F);
  CHECK(std::abs(pq_to_linear_nits(0.5080784F) - 100.0F) < 0.5F);
  CHECK(std::abs(pq_to_linear_nits(0.5806889F) - 203.0F) < 0.5F);
  CHECK(std::abs(pq_to_linear_nits(0.7518271F) - 1000.0F) < 1.0F);
  CHECK(std::abs(pq_to_linear_nits(1.0F) - 10000.0F) < 1.0F);

  // BT.2020 -> BT.709 D65 white preservation.
  const auto w709 = bt2020_to_bt709_linear(1.0F, 1.0F, 1.0F);
  CHECK(std::abs(w709[0] - 1.0F) < 1e-4F);
  CHECK(std::abs(w709[1] - 1.0F) < 1e-4F);
  CHECK(std::abs(w709[2] - 1.0F) < 1e-4F);

  // Shoulder tone-mapper: exact identity up to 0.85, hue-preserving roll-off
  // above 0.85, safe clamping on negative/NaN inputs.
  const auto mid = tonemap_hdr_linear_rgb(0.5F, 0.25F, 0.1F, true);
  CHECK(std::abs(mid[0] - 0.5F) < 1e-6F);
  CHECK(std::abs(mid[1] - 0.25F) < 1e-6F);
  CHECK(std::abs(mid[2] - 0.1F) < 1e-6F);

  const auto sdr_w = tonemap_hdr_linear_rgb(1.0F, 1.0F, 1.0F, true);
  const auto hdr_w = tonemap_hdr_linear_rgb(4.0F, 4.0F, 4.0F, true);
  CHECK(sdr_w[0] > 0.90F && sdr_w[0] < 0.96F);
  CHECK(hdr_w[0] > sdr_w[0] && hdr_w[0] <= 1.0F);

  const auto colored_hdr = tonemap_hdr_linear_rgb(2.0F, 1.0F, 0.5F, true);
  CHECK(std::abs(colored_hdr[0] / colored_hdr[1] - 2.0F) < 1e-4F);
  CHECK(std::abs(colored_hdr[1] / colored_hdr[2] - 2.0F) < 1e-4F);

  const auto nan_clamped =
      tonemap_hdr_linear_rgb(-0.5F, std::numeric_limits<float>::quiet_NaN(),
                             2.0F, false);
  CHECK(nan_clamped[0] == 0.0F && nan_clamped[1] == 0.0F &&
        nan_clamped[2] == 1.0F);

  // FP16 decoding.
  CHECK(fp16_to_float(0x0000U) == 0.0F);
  CHECK(std::abs(fp16_to_float(0x3800U) - 0.5F) < 1e-6F);
  CHECK(std::abs(fp16_to_float(0x3C00U) - 1.0F) < 1e-6F);
  CHECK(std::abs(fp16_to_float(0x4200U) - 3.0F) < 1e-6F);
  CHECK(std::abs(fp16_to_float(0xBC00U) + 1.0F) < 1e-6F);
  CHECK(fp16_to_float(0x7C00U) == 0.0F);  // +Inf -> 0
  CHECK(fp16_to_float(0x7E00U) == 0.0F);  // NaN -> 0

  // scRGB FP16 -> NV12 BT.709 limited at 240 nits SDR white:
  // Pixel value 3.0f (= 240 nits) represents SDR white, NOT 3x clipped blow-out,
  // and pixel value 0.0f stays limited black Y=16, UV=128.
  auto make_fp16_row = [](std::uint16_t r, std::uint16_t g, std::uint16_t b) {
    std::vector<std::uint8_t> buf(2 * 2 * 8, 0U);
    for (int i = 0; i < 4; ++i) {
      const std::uint16_t px[4] = {r, g, b, 0x3C00U};
      std::memcpy(buf.data() + static_cast<std::size_t>(i) * 8U, px,
                  sizeof(px));
    }
    return buf;
  };
  std::vector<std::uint8_t> nv12;
  const auto fp16_black = make_fp16_row(0x0000U, 0x0000U, 0x0000U);
  convert_scrgb_fp16_to_nv12_bt709_limited(fp16_black.data(), 16, 2, 2, 2, 2,
                                           240.0F, true, nv12);
  CHECK(nv12.size() == 6U);
  CHECK(nv12[0] == 16U && nv12[4] == 128U && nv12[5] == 128U);

  // Mid-gray at 240 nits: linear 0.214 * 3.0 = 0.642 -> FP16 ~0.642 (0x3922).
  // After dividing by 3.0, linear 0.214 -> sRGB ~127 -> BT.709 Y ~ 125 (not
  // washed out toward 200+!).
  const auto fp16_midgray = make_fp16_row(0x3922U, 0x3922U, 0x3922U);
  convert_scrgb_fp16_to_nv12_bt709_limited(fp16_midgray.data(), 16, 2, 2, 2, 2,
                                           240.0F, true, nv12);
  CHECK(nv12[0] >= 120U && nv12[0] <= 132U);
  CHECK(nv12[4] == 128U && nv12[5] == 128U);

  // SDR white (3.0f = 0x4200 at 240 nits) stays bright white without overflow.
  const auto fp16_sdr_white = make_fp16_row(0x4200U, 0x4200U, 0x4200U);
  convert_scrgb_fp16_to_nv12_bt709_limited(fp16_sdr_white.data(), 16, 2, 2, 2,
                                           2, 240.0F, true, nv12);
  CHECK(nv12[0] >= 225U && nv12[0] <= 235U);
  CHECK(nv12[4] == 128U && nv12[5] == 128U);

  // R10G10B10A2 PQ2020 -> NV12 BT.709 limited stays in studio range.
  auto pack_r10g10b10a2 = [](std::uint32_t r, std::uint32_t g, std::uint32_t b) {
    return (3U << 30U) | ((b & 0x3FFU) << 20U) | ((g & 0x3FFU) << 10U) |
           (r & 0x3FFU);
  };
  const std::uint32_t pq_mid_q =
      static_cast<std::uint32_t>(std::lround(0.5806889F * 1023.0F));  // ~203 nits
  const std::uint32_t pq_px = pack_r10g10b10a2(pq_mid_q, pq_mid_q, pq_mid_q);
  std::uint32_t pq_buf[4]{pq_px, pq_px, pq_px, pq_px};
  convert_r10g10b10a2_to_nv12_bt709_limited(
      reinterpret_cast<const std::uint8_t*>(pq_buf), 8, 2, 2, 2, 2,
      CaptureTransferMode::Pq2020, 200.0F, true, nv12);
  CHECK(nv12[0] >= 220U && nv12[0] <= 235U);
  CHECK(nv12[4] == 128U && nv12[5] == 128U);

  // Bilinear downscale in BGRA->NV12 keeps BT.709 limited bounds.
  std::vector<std::uint8_t> src4x4(4 * 4 * 4, 0U);
  for (int i = 0; i < 16; ++i) {
    src4x4[i * 4 + 0] = 200U;
    src4x4[i * 4 + 1] = 150U;
    src4x4[i * 4 + 2] = 100U;
    src4x4[i * 4 + 3] = 255U;
  }
  convert_bgra_to_nv12_bt709_limited(src4x4.data(), 16, 4, 4, 2, 2, nv12);
  CHECK(nv12.size() == 6U);
  for (int i = 0; i < 4; ++i) {
    CHECK(nv12[i] >= 16U && nv12[i] <= 235U);
  }
  CHECK(nv12[4] >= 16U && nv12[4] <= 240U);
  CHECK(nv12[5] >= 16U && nv12[5] <= 240U);
}

void test_windows_canvas_touch_passthrough_fallback_and_palm_guard() {
  using namespace deskmate::protocol;
  using namespace deskmate::windows;

  auto make_canvas_mt = [](InputKind kind, std::uint8_t id, float x, float y,
                           bool commit, std::uint8_t count) {
    InputEvent ev{};
    ev.kind = kind;
    ev.pointer_id = id;
    ev.x = x;
    ev.y = y;
    ev.flags = static_cast<std::uint16_t>(
        kInputFlagMultiTouchFrame | kInputFlagCanvasTouch |
        (commit ? kInputFlagFrameCommit : 0U) |
        ((count & 0x0FU) << kInputFlagContactCountShift));
    return ev;
  };
  auto make_single_mt = [](InputKind kind, std::uint8_t id, float x, float y,
                           bool commit) {
    InputEvent ev{};
    ev.kind = kind;
    ev.pointer_id = id;
    ev.x = x;
    ev.y = y;
    ev.flags = static_cast<std::uint16_t>(
        kInputFlagMultiTouchFrame | kInputFlagPrimaryButton |
        (commit ? kInputFlagFrameCommit : 0U) |
        (1U << kInputFlagContactCountShift));
    return ev;
  };
  auto make_tp_2f = [](InputKind kind, std::uint8_t id, float x, float y,
                       bool commit) {
    InputEvent ev{};
    ev.kind = kind;
    ev.pointer_id = id;
    ev.x = x;
    ev.y = y;
    ev.dx = 1.6F;
    ev.flags = static_cast<std::uint16_t>(
        kInputFlagTrackpadSurface | kInputFlagMultiTouchFrame |
        (commit ? kInputFlagFrameCommit : 0U) |
        (2U << kInputFlagContactCountShift));
    return ev;
  };

  // 1. CompatibleGestures mode routes kInputFlagCanvasTouch directly to PT_TOUCH
  //    with multi-monitor bounds aligned identically to PT_PEN.
  {
    MockTouchSink sink;
    sink.native_available = true;
    sink.pen_available = true;
    InputInjector inj({-2560, 0, 2560, 1440}, &sink,
                      TouchInputMode::CompatibleGestures);

    CHECK(inj.inject(make_canvas_mt(InputKind::TouchDown, 0, 0.25F, 0.50F, false, 2), 1.00));
    CHECK(inj.inject(make_canvas_mt(InputKind::TouchDown, 1, 0.75F, 0.50F, true, 2), 1.00));
    CHECK(sink.native_frames.size() == 1U);
    CHECK(sink.native_frames[0].size() == 2U);
    CHECK(sink.native_frames[0][0].screen_x == -1920);
    CHECK(sink.native_frames[0][0].screen_y == 720);
    CHECK(sink.native_frames[0][1].screen_x == -640);
    CHECK(sink.native_frames[0][1].screen_y == 720);
    CHECK(sink.shortcuts.empty());

    // Pen tip down clears active PT_TOUCH contacts cleanly without leaving dangling contacts.
    PenInputEvent pen_down{};
    pen_down.phase = PenPhase::Down;
    pen_down.flags = kPenFlagInRange | kPenFlagTipDown;
    pen_down.x = 0.25F;
    pen_down.y = 0.50F;
    pen_down.pressure = 0.6F;
    CHECK(inj.inject_pen(pen_down, 1.02));
    CHECK(sink.native_reset_called);
    CHECK(sink.pen_samples.back().screen_x == -1920);
    CHECK(sink.pen_samples.back().screen_y == 720);

    // TouchCancel also drains active PT_TOUCH contacts to empty frame.
    sink.native_frames.clear();
    CHECK(inj.inject_pen(PenInputEvent{PenPhase::Up, kPenFlagInRange, 0.25F, 0.50F}, 1.04));
    CHECK(inj.inject(make_canvas_mt(InputKind::TouchDown, 2, 0.4F, 0.5F, false, 2), 1.10));
    CHECK(inj.inject(make_canvas_mt(InputKind::TouchDown, 3, 0.6F, 0.5F, true, 2), 1.10));
    CHECK(sink.native_frames.size() == 1U && sink.native_frames.back().size() == 2U);
    CHECK(inj.inject(make_canvas_mt(InputKind::TouchCancel, 2, 0.4F, 0.5F, true, 0), 1.12));
    CHECK(sink.native_frames.back().empty());
  }

  // 2. Smooth Ctrl+Wheel & pan fallback when native_touch_available() == false
  //    or when send_native_touch() fails mid-gesture (e.g. UIPI). Never Ctrl+'+'/'-'.
  {
    MockTouchSink sink;
    sink.native_available = false;
    InputInjector inj({1000, 0, 1000, 1000}, &sink,
                      TouchInputMode::CompatibleGestures);

    // Pinch out anchored at midpoint (1500, 500) -> Ctrl held + positive wheel_deltas.
    CHECK(inj.inject(make_canvas_mt(InputKind::TouchDown, 0, 0.45F, 0.50F, false, 2), 2.00));
    CHECK(inj.inject(make_canvas_mt(InputKind::TouchDown, 1, 0.55F, 0.50F, true, 2), 2.00));
    CHECK(sink.cursor_x == 1500 && sink.cursor_y == 500);
    CHECK(inj.inject(make_canvas_mt(InputKind::TouchMove, 0, 0.35F, 0.50F, false, 2), 2.02));
    CHECK(inj.inject(make_canvas_mt(InputKind::TouchMove, 1, 0.65F, 0.50F, true, 2), 2.02));
    CHECK(sink.shortcuts.empty());
    CHECK(!sink.wheel_deltas.empty());
    CHECK(sink.wheel_deltas.back().second > 0);
    CHECK(!sink.scancode_events.empty() &&
          sink.scancode_events[0].scancode == 0x1DU &&
          sink.scancode_events[0].down);

    // Lifting fingers releases Ctrl cleanly.
    CHECK(inj.inject(make_canvas_mt(InputKind::TouchUp, 0, 0.35F, 0.50F, false, 1), 2.04));
    CHECK(inj.inject(make_canvas_mt(InputKind::TouchUp, 1, 0.65F, 0.50F, true, 0), 2.04));
    CHECK(sink.scancode_events.back().scancode == 0x1DU &&
          !sink.scancode_events.back().down);
    CHECK(sink.shortcuts.empty());

    // Two-finger pan -> continuous scroll deltas without ZoomIn/ZoomOut shortcuts.
    sink.wheel_deltas.clear();
    sink.scrolls.clear();
    CHECK(inj.inject(make_canvas_mt(InputKind::TouchDown, 4, 0.45F, 0.50F, false, 2), 3.00));
    CHECK(inj.inject(make_canvas_mt(InputKind::TouchDown, 5, 0.55F, 0.50F, true, 2), 3.00));
    CHECK(inj.inject(make_canvas_mt(InputKind::TouchMove, 4, 0.45F, 0.40F, false, 2), 3.02));
    CHECK(inj.inject(make_canvas_mt(InputKind::TouchMove, 5, 0.55F, 0.40F, true, 2), 3.02));
    CHECK(!sink.scrolls.empty());
    CHECK(sink.shortcuts.empty());
    CHECK(inj.inject(make_canvas_mt(InputKind::TouchUp, 4, 0.45F, 0.40F, false, 1), 3.04));
    CHECK(inj.inject(make_canvas_mt(InputKind::TouchUp, 5, 0.55F, 0.40F, true, 0), 3.04));

    // Runtime send_native_touch failure (UIPI) falls back cleanly and releases native contacts.
    MockTouchSink uipi_sink;
    uipi_sink.native_available = true;
    uipi_sink.send_native_touch_ok = true;
    InputInjector uipi_inj({0, 0, 1000, 1000}, &uipi_sink,
                           TouchInputMode::CompatibleGestures);
    CHECK(uipi_inj.inject(make_canvas_mt(InputKind::TouchDown, 0, 0.45F, 0.50F, false, 2), 4.00));
    CHECK(uipi_inj.inject(make_canvas_mt(InputKind::TouchDown, 1, 0.55F, 0.50F, true, 2), 4.00));
    uipi_sink.send_native_touch_ok = false;
    CHECK(uipi_inj.inject(make_canvas_mt(InputKind::TouchMove, 0, 0.40F, 0.50F, false, 2), 4.02));
    CHECK(uipi_inj.inject(make_canvas_mt(InputKind::TouchMove, 1, 0.60F, 0.50F, true, 2), 4.02));
    CHECK(uipi_sink.native_reset_called);
    CHECK(uipi_inj.inject(make_canvas_mt(InputKind::TouchMove, 0, 0.30F, 0.50F, false, 2), 4.04));
    CHECK(uipi_inj.inject(make_canvas_mt(InputKind::TouchMove, 1, 0.70F, 0.50F, true, 2), 4.04));
    CHECK(!uipi_sink.wheel_deltas.empty());
    CHECK(uipi_sink.shortcuts.empty());
    uipi_inj.reset();
    CHECK(!uipi_sink.scancode_events.back().down);
  }

  // 3. Pen active + 450 ms palm-exclusion guard:
  //    - Releases residual single-finger press on pen hover enter
  //    - Blocks single-finger touch while pen is active and at 449 ms after pen Up/HoverExit
  //    - Allows single-finger touch at exactly 450 ms
  //    - Allows kInputFlagCanvasTouch, kInputFlagTrackpadSurface, and Key during guard window
  {
    MockTouchSink sink;
    sink.pen_available = true;
    sink.native_available = true;
    InputInjector inj({0, 0, 1000, 1000}, &sink,
                      TouchInputMode::CompatibleGestures);

    // Pre-existing single-finger drag is safely released when pen hovers in.
    CHECK(inj.inject(make_single_mt(InputKind::TouchDown, 1, 0.2F, 0.2F, true), 1.00));
    CHECK(inj.inject(make_single_mt(InputKind::TouchMove, 1, 0.25F, 0.25F, true), 1.06));
    CHECK(inj.primary_down());

    PenInputEvent hover{};
    hover.phase = PenPhase::HoverEnter;
    hover.flags = kPenFlagInRange;
    hover.x = 0.5F;
    hover.y = 0.5F;
    CHECK(inj.inject_pen(hover, 1.10));
    CHECK(!inj.primary_down());
    CHECK(sink.mouse_events.back().first == MouseActionKind::LeftUp);

    // Single-finger touch blocked while hovering (pen_active_ == true).
    sink.mouse_events.clear();
    CHECK(!inj.inject(make_single_mt(InputKind::TouchDown, 2, 0.3F, 0.3F, true), 1.12));
    CHECK(sink.mouse_events.empty());

    // Pen Down -> Up at t=2.000 starts 450 ms protection window.
    CHECK(inj.inject_pen(PenInputEvent{PenPhase::Down, kPenFlagInRange | kPenFlagTipDown, 0.5F, 0.5F, 0.5F}, 1.90));
    CHECK(inj.inject_pen(PenInputEvent{PenPhase::Up, kPenFlagInRange, 0.5F, 0.5F, 0.0F}, 2.000));

    // At 449 ms (t = 2.449): single-finger touch MUST be blocked, while canvas touch,
    // TrackpadSurface 2-finger, and Key events MUST pass through.
    CHECK(!inj.inject(make_single_mt(InputKind::TouchDown, 3, 0.3F, 0.3F, true), 2.449));
    CHECK(sink.mouse_events.empty());

    CHECK(inj.inject(make_canvas_mt(InputKind::TouchDown, 10, 0.4F, 0.5F, false, 2), 2.449));
    CHECK(inj.inject(make_canvas_mt(InputKind::TouchDown, 11, 0.6F, 0.5F, true, 2), 2.449));
    CHECK(sink.native_frames.size() == 1U && sink.native_frames[0].size() == 2U);
    CHECK(inj.inject(make_canvas_mt(InputKind::TouchUp, 10, 0.4F, 0.5F, false, 1), 2.449));
    CHECK(inj.inject(make_canvas_mt(InputKind::TouchUp, 11, 0.6F, 0.5F, true, 0), 2.449));

    CHECK(inj.inject(make_tp_2f(InputKind::TouchDown, 12, 0.4F, 0.5F, false), 2.449));
    CHECK(inj.inject(make_tp_2f(InputKind::TouchDown, 13, 0.45F, 0.5F, true), 2.449));
    CHECK(inj.inject(make_tp_2f(InputKind::TouchUp, 12, 0.4F, 0.5F, false), 2.449));
    CHECK(inj.inject(make_tp_2f(InputKind::TouchUp, 13, 0.45F, 0.5F, true), 2.449));

    InputEvent key_ev{};
    key_ev.kind = InputKind::Key;
    key_ev.flags = kKeyFlagDown;
    key_ev.keycode = 0x2C;
    CHECK(inj.inject(key_ev, 2.449));
    CHECK(!sink.scancode_events.empty());

    // At exactly 450 ms (t = 2.450): single-finger touch is allowed again.
    CHECK(inj.inject(make_single_mt(InputKind::TouchDown, 4, 0.3F, 0.3F, true), 2.450));
    CHECK(inj.inject(make_single_mt(InputKind::TouchUp, 4, 0.3F, 0.3F, true), 2.460));
    CHECK(sink.mouse_events.size() >= 2U);
    CHECK(sink.mouse_events.back().first == MouseActionKind::LeftUp);

    // HoverExit / Cancel also enforce 450 ms guard and reset() cleans up active PT_TOUCH.
    CHECK(inj.inject_pen(PenInputEvent{PenPhase::HoverEnter, kPenFlagInRange, 0.5F, 0.5F}, 3.000));
    CHECK(inj.inject_pen(PenInputEvent{PenPhase::HoverExit, 0, 0.5F, 0.5F}, 3.100));
    CHECK(!inj.inject(make_single_mt(InputKind::TouchDown, 5, 0.3F, 0.3F, true), 3.549));
    CHECK(inj.inject(make_single_mt(InputKind::TouchDown, 6, 0.3F, 0.3F, true), 3.550));
    CHECK(inj.inject(make_single_mt(InputKind::TouchUp, 6, 0.3F, 0.3F, true), 3.560));

    sink.native_reset_called = false;
    CHECK(inj.inject(make_canvas_mt(InputKind::TouchDown, 14, 0.4F, 0.5F, false, 2), 4.0));
    CHECK(inj.inject(make_canvas_mt(InputKind::TouchDown, 15, 0.6F, 0.5F, true, 2), 4.0));
    inj.set_mode(TouchInputMode::SingleTouchOnly);
    CHECK(sink.native_reset_called);
  }
}

void test_windows_display_placement_persistence_and_resolution() {
  using namespace deskmate::windows;

  // 1. Capture exact relative offset against primary display and restore identically.
  TopologyDisplayItem primary;
  primary.id = 1;
  primary.handle = 0x1001;
  primary.device_name = "\\\\.\\DISPLAY1";
  primary.anchor_key = "primary";
  primary.x = 0.0;
  primary.y = 0.0;
  primary.width = 2560.0;
  primary.height = 1440.0;
  primary.is_primary = true;

  TopologyDisplayItem tablet;
  tablet.id = 2;
  tablet.handle = 0x2001;
  tablet.device_name = "\\\\.\\DISPLAY2";
  tablet.x = -1400.0;
  tablet.y = 320.0;
  tablet.width = 1400.0;
  tablet.height = 920.0;
  tablet.is_virtual = true;
  tablet.is_deskmate_virtual = true;

  const auto captured = capture_display_placement({primary, tablet}, 2);
  CHECK(captured.has_value());
  CHECK(captured->anchor_key == "primary");
  CHECK(std::abs(captured->offset_x - (-1400.0)) < 1e-6);
  CHECK(std::abs(captured->offset_y - 320.0) < 1e-6);
  CHECK(captured->cardinal_fallback == 1);  // Left

  VirtualPlacementRequest req1;
  req1.display_id = 2;
  req1.handle = 0x2001;
  req1.device_name = "\\\\.\\DISPLAY2";
  req1.width = 1400.0;
  req1.height = 920.0;
  req1.cardinal_position = 0;  // Right ignored when saved_placement exists
  req1.saved_placement = captured;

  const auto exact_res = resolve_virtual_placements({primary}, {req1});
  CHECK(exact_res.size() == 1U);
  CHECK(std::abs(exact_res[0].x - (-1400.0)) < 1e-6);
  CHECK(std::abs(exact_res[0].y - 320.0) < 1e-6);

  // 2. When virtual display resizes (e.g. rotated or different resolution), left edge re-snaps flush without gap/overlap.
  req1.width = 1600.0;
  req1.height = 1000.0;
  const auto resized_res = resolve_virtual_placements({primary}, {req1});
  CHECK(resized_res.size() == 1U);
  CHECK(std::abs(resized_res[0].x - (-1600.0)) < 1e-6);
  CHECK(std::abs(resized_res[0].y - 320.0) < 1e-6);

  // 3. Anchored to a secondary physical monitor (by CCD key), and fallback when that monitor is unplugged.
  TopologyDisplayItem secondary;
  secondary.id = 3;
  secondary.handle = 0x3001;
  secondary.device_name = "\\\\.\\DISPLAY3";
  secondary.anchor_key = make_monitor_anchor_key(false, 0xAAAA, 0, 202, secondary.device_name);
  secondary.x = 2560.0;
  secondary.y = 0.0;
  secondary.width = 1920.0;
  secondary.height = 1080.0;
  CHECK(secondary.anchor_key == "ccd:43690:0:202");

  TopologyDisplayItem right_tablet = tablet;
  right_tablet.x = 4480.0;
  right_tablet.y = 120.0;
  const auto sec_captured =
      capture_display_placement({primary, secondary, right_tablet}, 2);
  CHECK(sec_captured.has_value());
  CHECK(sec_captured->anchor_key == secondary.anchor_key);
  CHECK(std::abs(sec_captured->offset_x - 1920.0) < 1e-6);
  CHECK(std::abs(sec_captured->offset_y - 120.0) < 1e-6);

  VirtualPlacementRequest sec_req;
  sec_req.display_id = 2;
  sec_req.handle = 0x2001;
  sec_req.device_name = "\\\\.\\DISPLAY2";
  sec_req.width = 1400.0;
  sec_req.height = 920.0;
  sec_req.cardinal_position = 1;
  sec_req.saved_placement = sec_captured;

  const auto with_sec = resolve_virtual_placements({primary, secondary}, {sec_req});
  CHECK(with_sec.size() == 1U);
  CHECK(std::abs(with_sec[0].x - 4480.0) < 1e-6);
  CHECK(std::abs(with_sec[0].y - 120.0) < 1e-6);

  // Secondary unplugged -> falls back to primary's Right edge without overlap.
  const auto without_sec = resolve_virtual_placements({primary}, {sec_req});
  CHECK(without_sec.size() == 1U);
  CHECK(std::abs(without_sec[0].x - 2560.0) < 1e-6);

  // 4. Two virtual displays requesting the same saved spot must never overlap.
  VirtualPlacementRequest dup_a = req1;
  dup_a.display_id = 10;
  dup_a.handle = 0xA001;
  dup_a.width = 1400.0;
  dup_a.height = 920.0;
  VirtualPlacementRequest dup_b = dup_a;
  dup_b.display_id = 11;
  dup_b.handle = 0xA002;
  const auto dual = resolve_virtual_placements({primary}, {dup_a, dup_b});
  CHECK(dual.size() == 2U);
  const double ix = std::min(dual[0].x + dual[0].width, dual[1].x + dual[1].width) -
                    std::max(dual[0].x, dual[1].x);
  const double iy = std::min(dual[0].y + dual[0].height, dual[1].y + dual[1].height) -
                    std::max(dual[0].y, dual[1].y);
  CHECK(!(ix > 0.5 && iy > 0.5));

  // 5. SettingsStore JSON round-trip, serial/canonical lookup, and load() deduplication.
#ifdef _WIN32
  const std::string tmp =
      (std::filesystem::temp_directory_path() / "deskmate_placement_test.json")
          .string();
#else
  const std::string tmp = "/tmp/deskmate_placement_test.json";
#endif
  std::error_code ec;
  std::filesystem::remove(tmp, ec);

  {
    SettingsStore store(tmp);
    store.record_seen_device("usb:port:1.2", "MatePad Pro", "HUAWEI", "SN-ABC123");
    store.set_preferred_placement("usb:port:1.2", captured, "sn-abc123");
    store.set_preferred_position("usb:port:1.2", DisplayPosition::Left, "SN-ABC123");
    CHECK(store.save());
  }
  {
    SettingsStore reloaded(tmp);
    CHECK(reloaded.prefs().paired_devices.size() == 1U);
    CHECK(reloaded.prefs().paired_devices[0].id == "usb:SN-ABC123");
    // Transient port ID lookup with case-insensitive serial still finds saved placement.
    const auto found_pl =
        reloaded.preferred_placement_for("usb:18d1:2d00", "sn-abc123");
    CHECK(found_pl.has_value());
    CHECK(found_pl->anchor_key == "primary");
    CHECK(std::abs(found_pl->offset_x - (-1400.0)) < 1e-6);
    CHECK(std::abs(found_pl->offset_y - 320.0) < 1e-6);
    CHECK(reloaded.preferred_position_for("usb:port:9.9", "SN-ABC123") ==
          DisplayPosition::Left);
  }

  // Legacy JSON with duplicate transient + canonical entries deduplicates on load().
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    out << R"({
      "paired_devices": [
        {"id": "usb:port:1.1", "default_name": "MatePad", "serial": "SN-DUP", "preferred_position": "top", "last_connected_epoch_s": 100},
        {"id": "usb:SN-DUP", "default_name": "MatePad", "serial": "SN-DUP", "last_connected_epoch_s": 200}
      ]
    })";
  }
  {
    SettingsStore deduped(tmp);
    CHECK(deduped.prefs().paired_devices.size() == 1U);
    CHECK(deduped.prefs().paired_devices[0].id == "usb:SN-DUP");
    CHECK(deduped.preferred_position_for("usb:SN-DUP") == DisplayPosition::Top);
    CHECK(!deduped.preferred_placement_for("usb:SN-DUP").has_value());
  }
  std::filesystem::remove(tmp, ec);
}

void test_windows_auto_connect_policy_and_settings_persistence() {
  using namespace deskmate::windows;

  // 1. Auto-connect policy decision truth table.
  CHECK(!should_hold_device_pending(true, false, false));
  CHECK(should_hold_device_pending(false, false, false));
  CHECK(should_hold_device_pending(true, true, false));
  CHECK(should_hold_device_pending(false, true, false));
  // Explicit user click ("连接") grant always overrides hold policy.
  CHECK(!should_hold_device_pending(false, false, true));
  CHECK(!should_hold_device_pending(false, true, true));
  CHECK(!should_hold_device_pending(true, true, true));

  // 2. SettingsStore persists auto_connect_on_plug and per-device manual_connect_only.
#ifdef _WIN32
  const std::string tmp =
      (std::filesystem::temp_directory_path() / "deskmate_autoconnect_test.json")
          .string();
#else
  const std::string tmp = "/tmp/deskmate_autoconnect_test.json";
#endif
  std::error_code ec;
  std::filesystem::remove(tmp, ec);

  {
    SettingsStore store(tmp);
    CHECK(store.prefs().auto_connect_on_plug);
    store.prefs().auto_connect_on_plug = false;
    store.record_seen_device("usb:SN-MANUAL1", "MatePad", "HUAWEI", "SN-MANUAL1");
    CHECK(!store.is_manual_connect_only("usb:SN-MANUAL1"));
    store.set_manual_connect_only("usb:SN-MANUAL1", true);
    CHECK(store.is_manual_connect_only("usb:SN-MANUAL1"));
    CHECK(store.save());
  }

  {
    SettingsStore reloaded(tmp);
    CHECK(!reloaded.prefs().auto_connect_on_plug);
    CHECK(reloaded.is_manual_connect_only("usb:SN-MANUAL1"));
    CHECK(reloaded.is_manual_connect_only("usb:port:3.2", "sn-manual1"));
    reloaded.set_manual_connect_only("usb:SN-MANUAL1", false);
    CHECK(!reloaded.is_manual_connect_only("usb:SN-MANUAL1"));
    CHECK(reloaded.save());
  }

  // Duplicate merge preserves manual_connect_only = true when either record set it.
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    out << R"({
      "auto_connect_on_plug": false,
      "paired_devices": [
        {"id": "usb:port:1.2", "default_name": "MatePad", "serial": "SN-M2", "manual_connect_only": true, "last_connected_epoch_s": 100},
        {"id": "usb:SN-M2", "default_name": "MatePad", "serial": "SN-M2", "manual_connect_only": false, "last_connected_epoch_s": 200}
      ]
    })";
  }
  {
    SettingsStore deduped(tmp);
    CHECK(!deduped.prefs().auto_connect_on_plug);
    CHECK(deduped.prefs().paired_devices.size() == 1U);
    CHECK(deduped.is_manual_connect_only("usb:SN-M2"));
  }
  std::filesystem::remove(tmp, ec);
}

void test_windows_virtual_mic_vbcable_match_and_ring_buffer() {
  using namespace deskmate::windows;

  CHECK(is_vbcable_input_name("CABLE Input (VB-Audio Virtual Cable)"));
  CHECK(is_vbcable_input_name("cable input"));
  CHECK(is_vbcable_input_name("VB-Audio Virtual Cable"));
  CHECK(!is_vbcable_input_name("CABLE Output (VB-Audio Virtual Cable)"));
  CHECK(!is_vbcable_input_name("Speakers (Realtek Audio)"));
  CHECK(!is_vbcable_input_name(""));

  VirtualMicRingBuffer ring;
  CHECK(ring.available_frames() == 0U);

  // Push 480 mono S16LE frames (~10 ms at 48 kHz) at half scale (~0.5).
  std::vector<std::int16_t> mono(480, 16384);
  const float rms = ring.push_pcm_s16(
      reinterpret_cast<const std::uint8_t*>(mono.data()),
      mono.size() * sizeof(std::int16_t), 1, false);
  CHECK(rms > 0.45F && rms < 0.55F);
  CHECK(ring.available_frames() == 480U);

  // Pop 500 frames into stereo output: first 480 are ~0.5 on both L/R, last 20 are silence.
  std::vector<float> stereo(500 * 2, -1.0F);
  const std::size_t popped = ring.pop_frames(stereo.data(), 500, 2);
  CHECK(popped == 480U);
  CHECK(ring.available_frames() == 0U);
  CHECK(std::abs(stereo[0] - 0.5F) < 0.01F);
  CHECK(std::abs(stereo[1] - 0.5F) < 0.01F);
  CHECK(stereo[480 * 2] == 0.0F);
  CHECK(stereo[499 * 2 + 1] == 0.0F);

  // Muted push produces 0.0 RMS and silent samples.
  const float muted_rms = ring.push_pcm_s16(
      reinterpret_cast<const std::uint8_t*>(mono.data()),
      mono.size() * sizeof(std::int16_t), 1, true);
  CHECK(muted_rms == 0.0F);
  std::vector<float> out_muted(480, 1.0F);
  CHECK(ring.pop_frames(out_muted.data(), 480, 1) == 480U);
  CHECK(out_muted[0] == 0.0F && out_muted[479] == 0.0F);

  // Overflow is bounded at kMaxBufferedFrames to keep latency capped.
  std::vector<std::int16_t> burst(4096, 8192);
  for (int i = 0; i < 4; ++i) {
    (void)ring.push_pcm_s16(reinterpret_cast<const std::uint8_t*>(burst.data()),
                            burst.size() * sizeof(std::int16_t), 1, false);
  }
  CHECK(ring.available_frames() == VirtualMicRingBuffer::kMaxBufferedFrames);
  ring.clear();
  CHECK(ring.available_frames() == 0U);
}

void test_windows_default_input_auto_switch_guard() {
  using deskmate::windows::DefaultInputAutoSwitchGuard;
  using Role = DefaultInputAutoSwitchGuard::Role;
  const std::string realtek = "realtek";
  const std::string headset = "headset";
  const std::string cable = "cable";
  const std::string usb_mic = "usb-mic";
  std::string console_id = realtek;
  std::string communications_id = headset;
  bool fail_console = false;
  bool fail_communications = false;
  bool query_communications_available = true;
  unsigned int console_writes = 0;
  unsigned int communications_writes = 0;

  DefaultInputAutoSwitchGuard guard;
  const auto query = [&](Role role) -> std::string {
    if (role == Role::Console) {
      return console_id;
    }
    return query_communications_available ? communications_id : "";
  };
  const auto set = [&](Role role, const std::string& endpoint) {
    if (role == Role::Console) {
      ++console_writes;
      if (fail_console) {
        return false;
      }
      console_id = endpoint;
    } else {
      ++communications_writes;
      if (fail_communications) {
        return false;
      }
      communications_id = endpoint;
    }
    return true;
  };

  CHECK(!guard.sync(false, cable, query, set));
  CHECK(!guard.sync(true, "", query, set));
  CHECK(!guard.has_saved_default());
  CHECK(console_writes == 0 && communications_writes == 0);
  CHECK(guard.sync(true, cable, query, set));
  CHECK(console_id == cable && communications_id == cable);
  CHECK(guard.has_saved_default());
  CHECK(!guard.sync(true, cable, query, set));
  CHECK(console_writes == 1 && communications_writes == 1);

  // Distinct defaults are restored even when VB-Cable is no longer found.
  CHECK(guard.sync(false, "", query, set));
  CHECK(console_id == realtek && communications_id == headset);
  CHECK(!guard.has_saved_default());

  // A manual choice stays in place through repeated active syncs and stop.
  CHECK(guard.sync(true, cable, query, set));
  console_id = usb_mic;
  CHECK(!guard.sync(true, cable, query, set));
  CHECK(!guard.sync(true, cable, query, set));
  CHECK(guard.sync(false, "", query, set));
  CHECK(console_id == usb_mic && communications_id == headset);
  CHECK(!guard.has_saved_default());

  // Only the successfully switched role is restored after partial failure.
  fail_communications = true;
  CHECK(guard.sync(true, cable, query, set));
  CHECK(console_id == cable && communications_id == headset);
  const auto communications_writes_before_restore = communications_writes;
  CHECK(guard.sync(false, "", query, set));
  CHECK(console_id == usb_mic && communications_id == headset);
  CHECK(communications_writes == communications_writes_before_restore);
  CHECK(!guard.has_saved_default());

  // A failed restoration retains only the affected role's recovery record.
  fail_communications = false;
  CHECK(guard.sync(true, cable, query, set));
  fail_console = true;
  CHECK(guard.sync(false, "", query, set));
  CHECK(console_id == cable && communications_id == headset);
  CHECK(guard.has_saved_default());
  const auto communications_writes_before_retry = communications_writes;
  fail_console = false;
  CHECK(guard.sync(false, "", query, set));
  CHECK(console_id == usb_mic && communications_id == headset);
  CHECK(communications_writes == communications_writes_before_retry);
  CHECK(!guard.has_saved_default());

  // An unavailable query preserves the recovery record, but a later manual
  // choice is respected when the query becomes available again.
  console_id = cable;
  CHECK(guard.sync(true, cable, query, set));
  query_communications_available = false;
  CHECK(!guard.sync(false, "", query, set));
  CHECK(guard.has_saved_default());
  query_communications_available = true;
  communications_id = usb_mic;
  CHECK(!guard.sync(false, "", query, set));
  CHECK(console_id == cable && communications_id == usb_mic);
  CHECK(!guard.has_saved_default());
}

void test_windows_vibe_coding_f13_f20_and_mic_settings() {
  using namespace deskmate::windows;

  // 1. F13-F20 (HID Page 0x07 0x68..0x6F) -> Windows Set-1 0x64..0x6B (non-extended).
  for (std::uint32_t i = 0; i < 8; ++i) {
    const auto sc = hid_usage_to_windows_scancode(0x68U + i);
    CHECK(sc.scancode == static_cast<std::uint16_t>(0x64U + i));
    CHECK(!sc.extended);
  }
  // Right Ctrl (0xE4), Right Alt (0xE6), Right Win (0xE7) -> extended Set-1 scan codes.
  {
    const auto rctrl = hid_usage_to_windows_scancode(0xE4U);
    CHECK(rctrl.scancode == 0x1DU && rctrl.extended);
    const auto ralt = hid_usage_to_windows_scancode(0xE6U);
    CHECK(ralt.scancode == 0x38U && ralt.extended);
    const auto rwin = hid_usage_to_windows_scancode(0xE7U);
    CHECK(rwin.scancode == 0x5CU && rwin.extended);
  }

  // 2. VB-Cable Output capture endpoint friendly-name matcher.
  CHECK(is_vbcable_output_name("CABLE Output (VB-Audio Virtual Cable)"));
  CHECK(is_vbcable_output_name("cable output"));
  CHECK(is_vbcable_output_name("VB-Audio Virtual Cable Output"));
  CHECK(is_vbcable_output_name("VB-Audio Virtual Cable (Output)"));
  CHECK(!is_vbcable_output_name("CABLE Input (VB-Audio Virtual Cable)"));
  CHECK(!is_vbcable_output_name("VB-Audio Virtual Cable"));
  CHECK(!is_vbcable_output_name("Microphone (Realtek Audio)"));
  CHECK(!is_vbcable_output_name("Speakers (Realtek Audio)"));
  CHECK(!is_vbcable_output_name(""));

  // 3. Settings persistence round-trip & legacy default `true`.
#ifdef _WIN32
  const std::string tmp =
      (std::filesystem::temp_directory_path() / "deskmate_autoswitch_mic_test.json")
          .string();
#else
  const std::string tmp = "/tmp/deskmate_autoswitch_mic_test.json";
#endif
  std::error_code ec;
  std::filesystem::remove(tmp, ec);

  // Legacy config omitting the key defaults to true.
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    out << R"({"audio_mute_host": false})";
  }
  {
    SettingsStore legacy(tmp);
    CHECK(legacy.prefs().auto_switch_default_input_for_virtual_mic);
    legacy.prefs().auto_switch_default_input_for_virtual_mic = false;
    CHECK(legacy.save());
  }
  {
    SettingsStore reloaded(tmp);
    CHECK(!reloaded.prefs().auto_switch_default_input_for_virtual_mic);
    reloaded.prefs().auto_switch_default_input_for_virtual_mic = true;
    CHECK(reloaded.save());
  }
  {
    SettingsStore reloaded2(tmp);
    CHECK(reloaded2.prefs().auto_switch_default_input_for_virtual_mic);
  }
  std::filesystem::remove(tmp, ec);
}

std::uint16_t float_to_fp16_bits_for_test(float value) {
  std::uint32_t bits = 0;
  std::memcpy(&bits, &value, sizeof(bits));
  const std::uint32_t sign = (bits >> 16U) & 0x8000U;
  const int exp = static_cast<int>((bits >> 23U) & 0xFFU) - 127;
  const std::uint32_t mant = bits & 0x7FFFFFU;
  if (exp == 128) {
    return static_cast<std::uint16_t>(sign | 0x7C00U |
                                      (mant != 0U ? 0x0200U : 0U));
  }
  if (exp > 15) {
    return static_cast<std::uint16_t>(sign | 0x7C00U);
  }
  if (exp < -14) {
    if (exp < -24) {
      return static_cast<std::uint16_t>(sign);
    }
    const std::uint32_t sub = (0x800000U | mant) >> static_cast<unsigned>(-14 - exp + 13);
    return static_cast<std::uint16_t>(sign | sub);
  }
  return static_cast<std::uint16_t>(
      sign | (static_cast<std::uint32_t>(exp + 15) << 10U) | (mant >> 13U));
}

void test_pq_oetf_eotf_roundtrip_and_clamping() {
  using namespace deskmate::windows;
  CHECK(linear_nits_to_pq(0.0F) == 0.0F);
  CHECK(linear_nits_to_pq(-50.0F) == 0.0F);
  CHECK(linear_nits_to_pq(std::numeric_limits<float>::quiet_NaN()) == 0.0F);
  CHECK(linear_nits_to_pq(-std::numeric_limits<float>::infinity()) == 0.0F);
  CHECK(std::abs(linear_nits_to_pq(10000.0F) - 1.0F) < 1e-4F);
  CHECK(std::abs(linear_nits_to_pq(25000.0F) - 1.0F) < 1e-4F);

  const float test_nits[] = {0.0F, 80.0F, 100.0F, 203.0F, 1000.0F, 4000.0F, 10000.0F};
  for (float nits : test_nits) {
    const float pq = linear_nits_to_pq(nits);
    const float roundtrip = pq_to_linear_nits(pq);
    const float tol = std::max(0.5F, nits * 0.005F);
    CHECK(std::abs(roundtrip - nits) <= tol);
  }
  // 100 nits PQ is ~0.5081, 1000 nits PQ is ~0.7518.
  CHECK(std::abs(linear_nits_to_pq(100.0F) - 0.5081F) < 0.005F);
  CHECK(std::abs(linear_nits_to_pq(1000.0F) - 0.7518F) < 0.005F);

  // D65 white (1, 1, 1) must be preserved by BT.709 -> BT.2020 matrix.
  const auto w2020 = bt709_to_bt2020_linear(1.0F, 1.0F, 1.0F);
  CHECK(std::abs(w2020[0] - 1.0F) < 1e-4F);
  CHECK(std::abs(w2020[1] - 1.0F) < 1e-4F);
  CHECK(std::abs(w2020[2] - 1.0F) < 1e-4F);

  // P010 MSB-aligned packing: low 6 bits always zero.
  CHECK(pack_p010_sample(-5) == 0U);
  CHECK(pack_p010_sample(64) == (64U << 6U));
  CHECK(pack_p010_sample(512) == (512U << 6U));
  CHECK(pack_p010_sample(940) == (940U << 6U));
  CHECK(pack_p010_sample(1500) == (1023U << 6U));
  CHECK((pack_p010_sample(333) & 0x3FU) == 0U);
}

void test_scrgb_fp16_to_p010_bt2020_pq_accuracy() {
  using namespace deskmate::windows;
  constexpr int kW = 4;
  constexpr int kH = 4;
  auto make_solid_fp16 = [&](float r, float g, float b) {
    std::vector<std::uint16_t> buf(static_cast<std::size_t>(kW * kH * 4));
    const std::uint16_t hr = float_to_fp16_bits_for_test(r);
    const std::uint16_t hg = float_to_fp16_bits_for_test(g);
    const std::uint16_t hb = float_to_fp16_bits_for_test(b);
    const std::uint16_t ha = float_to_fp16_bits_for_test(1.0F);
    for (int i = 0; i < kW * kH; ++i) {
      buf[static_cast<std::size_t>(i * 4 + 0)] = hr;
      buf[static_cast<std::size_t>(i * 4 + 1)] = hg;
      buf[static_cast<std::size_t>(i * 4 + 2)] = hb;
      buf[static_cast<std::size_t>(i * 4 + 3)] = ha;
    }
    return buf;
  };
  auto read_u16 = [](const std::vector<std::uint8_t>& v, std::size_t idx) {
    std::uint16_t val = 0;
    std::memcpy(&val, v.data() + idx * 2U, sizeof(val));
    return val;
  };

  std::vector<std::uint8_t> out;
  // 1.0 scRGB = 80 nits white.
  const auto white80 = make_solid_fp16(1.0F, 1.0F, 1.0F);
  convert_scrgb_fp16_to_p010_bt2020_pq(
      reinterpret_cast<const std::uint8_t*>(white80.data()), kW * 8, kW, kH,
      kW, kH, out);
  CHECK(out.size() == static_cast<std::size_t>(kW * kH * 3));
  const float pq80 = linear_nits_to_pq(80.0F);
  const int expected_y80 = static_cast<int>(std::lround(64.0F + 876.0F * pq80));
  for (std::size_t i = 0; i < static_cast<std::size_t>(kW * kH); ++i) {
    const std::uint16_t raw = read_u16(out, i);
    CHECK((raw & 0x3FU) == 0U);
    CHECK(std::abs(static_cast<int>(raw >> 6U) - expected_y80) <= 2);
  }
  for (std::size_t i = static_cast<std::size_t>(kW * kH);
       i < static_cast<std::size_t>(kW * kH * 3 / 2); ++i) {
    const std::uint16_t raw = read_u16(out, i);
    CHECK((raw & 0x3FU) == 0U);
    CHECK(std::abs(static_cast<int>(raw >> 6U) - 512) <= 2);
  }

  // 12.5 scRGB = 1000 nits HDR peak white.
  const auto white1000 = make_solid_fp16(12.5F, 12.5F, 12.5F);
  convert_scrgb_fp16_to_p010_bt2020_pq(
      reinterpret_cast<const std::uint8_t*>(white1000.data()), kW * 8, kW, kH,
      kW, kH, out);
  const float pq1000 = linear_nits_to_pq(1000.0F);
  const int expected_y1000 =
      static_cast<int>(std::lround(64.0F + 876.0F * pq1000));
  CHECK(std::abs(static_cast<int>(read_u16(out, 0) >> 6U) - expected_y1000) <= 2);

  // Negative & NaN inputs must clamp safely to limited black (Y=64, UV=512).
  const auto neg_nan =
      make_solid_fp16(-2.0F, std::numeric_limits<float>::quiet_NaN(), -0.5F);
  convert_scrgb_fp16_to_p010_bt2020_pq(
      reinterpret_cast<const std::uint8_t*>(neg_nan.data()), kW * 8, kW, kH,
      kW, kH, out);
  CHECK((read_u16(out, 0) >> 6U) == 64U);
  CHECK((read_u16(out, static_cast<std::size_t>(kW * kH)) >> 6U) == 512U);
}

void test_r10g10b10a2_and_sdr10_to_p010_accuracy() {
  using namespace deskmate::windows;
  constexpr int kW = 4;
  constexpr int kH = 4;
  auto pack_1010102 = [](std::uint32_t r, std::uint32_t g, std::uint32_t b) {
    return (r & 0x3FFU) | ((g & 0x3FFU) << 10U) | ((b & 0x3FFU) << 20U) |
           (3U << 30U);
  };
  auto read_u16 = [](const std::vector<std::uint8_t>& v, std::size_t idx) {
    std::uint16_t val = 0;
    std::memcpy(&val, v.data() + idx * 2U, sizeof(val));
    return val;
  };

  // R10G10B10A2 PQ full white (1023, 1023, 1023) -> Y=940, UV=512.
  std::vector<std::uint32_t> pq_white(static_cast<std::size_t>(kW * kH),
                                      pack_1010102(1023U, 1023U, 1023U));
  std::vector<std::uint8_t> out;
  convert_r10g10b10a2_pq_to_p010_bt2020_pq(
      reinterpret_cast<const std::uint8_t*>(pq_white.data()), kW * 4, kW, kH,
      kW, kH, out);
  CHECK(out.size() == static_cast<std::size_t>(kW * kH * 3));
  CHECK((read_u16(out, 0) & 0x3FU) == 0U);
  CHECK((read_u16(out, 0) >> 6U) == 940U);
  CHECK((read_u16(out, static_cast<std::size_t>(kW * kH)) >> 6U) == 512U);

  // scRGB FP16 -> SDR10 white (1.0 at 80 nits SDR white) -> Y=940, UV=512.
  std::vector<std::uint16_t> fp16_white(static_cast<std::size_t>(kW * kH * 4),
                                        float_to_fp16_bits_for_test(1.0F));
  convert_scrgb_fp16_to_p010_sdr10(
      reinterpret_cast<const std::uint8_t*>(fp16_white.data()), kW * 8, kW, kH,
      kW, kH, 80.0F, false, false, out);
  CHECK((read_u16(out, 0) >> 6U) == 940U);
  CHECK((read_u16(out, static_cast<std::size_t>(kW * kH)) >> 6U) == 512U);

  // BGRA8 -> P010 BT.709 limited white -> Y=940, UV=512.
  std::vector<std::uint8_t> bgra_white(static_cast<std::size_t>(kW * kH * 4),
                                       255U);
  convert_bgra_to_p010_bt709_limited(bgra_white.data(), kW * 4, kW, kH, kW, kH,
                                     out);
  CHECK(out.size() == static_cast<std::size_t>(kW * kH * 3));
  CHECK((read_u16(out, 0) & 0x3FU) == 0U);
  CHECK((read_u16(out, 0) >> 6U) == 940U);
  CHECK((read_u16(out, static_cast<std::size_t>(kW * kH)) >> 6U) == 512U);
}

void test_resolve_windows_color_config_matrix() {
  using namespace deskmate::windows;
  using deskmate::protocol::ColorProfileMode;
  using deskmate::protocol::DynamicRangeMode;
  using deskmate::protocol::PixelFormat;

  // 1. Physical HDR display + Hdr10Pq + P010 -> true HDR10 BT.2020 PQ.
  const auto hdr_phys = resolve_windows_color_config(
      ColorProfileMode::Auto, static_cast<std::uint8_t>(DynamicRangeMode::Hdr10Pq),
      true, true, PixelFormat::P010, true, true, true, false,
      VirtualDisplayBackend::None, false);
  CHECK(hdr_phys.effective_color_space == EffectiveColorSpace::Bt2020Pq);
  CHECK(hdr_phys.effective_dynamic_range == DynamicRangeMode::Hdr10Pq);
  CHECK(!hdr_phys.fallback_8bit);
  CHECK(!hdr_phys.parsec_vdd_hdr_limited);
  CHECK(format_windows_color_diagnostic_label(
            hdr_phys.effective_color_space, hdr_phys.effective_dynamic_range,
            PixelFormat::P010, hdr_phys.fallback_8bit,
            hdr_phys.parsec_vdd_hdr_limited) == "10-bit HDR10 (BT.2020 PQ)");

  // 2. Parsec VDD + Hdr10Pq + P010 -> Sdr10Bit with parsec_vdd_hdr_limited.
  const auto parsec_vdd = resolve_windows_color_config(
      ColorProfileMode::Auto, static_cast<std::uint8_t>(DynamicRangeMode::Hdr10Pq),
      true, true, PixelFormat::P010, true, true, true, true,
      VirtualDisplayBackend::ParsecVdd, false);
  CHECK(parsec_vdd.effective_dynamic_range == DynamicRangeMode::Sdr10Bit);
  CHECK(parsec_vdd.parsec_vdd_hdr_limited);
  CHECK(!parsec_vdd.fallback_8bit);
  const auto parsec_label = format_windows_color_diagnostic_label(
      parsec_vdd.effective_color_space, parsec_vdd.effective_dynamic_range,
      PixelFormat::P010, parsec_vdd.fallback_8bit,
      parsec_vdd.parsec_vdd_hdr_limited);
  CHECK(parsec_label.find("Parsec VDD") != std::string::npos);

  // 3. MttVDD + HDR on + Hdr10Pq + P010 -> true HDR10 BT.2020 PQ.
  const auto mtt_vdd = resolve_windows_color_config(
      ColorProfileMode::Auto, static_cast<std::uint8_t>(DynamicRangeMode::Hdr10Pq),
      true, true, PixelFormat::P010, true, true, true, true,
      VirtualDisplayBackend::MttVdd, false);
  CHECK(mtt_vdd.effective_color_space == EffectiveColorSpace::Bt2020Pq);
  CHECK(mtt_vdd.effective_dynamic_range == DynamicRangeMode::Hdr10Pq);
  CHECK(!mtt_vdd.parsec_vdd_hdr_limited);

  // 4. Physical SDR (HDR off) + Hdr10Pq + P010 -> Sdr10Bit (no fake HDR10).
  const auto sdr_phys = resolve_windows_color_config(
      ColorProfileMode::Auto, static_cast<std::uint8_t>(DynamicRangeMode::Hdr10Pq),
      true, true, PixelFormat::P010, true, false, false, false,
      VirtualDisplayBackend::None, false);
  CHECK(sdr_phys.effective_dynamic_range == DynamicRangeMode::Sdr10Bit);
  CHECK(sdr_phys.effective_color_space == EffectiveColorSpace::Bt709);

  // 5. Unknown dynamic_range_raw (99) -> Sdr8Bit + fallback_8bit.
  const auto unknown_dr = resolve_windows_color_config(
      ColorProfileMode::Auto, 99U, true, true, PixelFormat::Nv12, true, true,
      true, false, VirtualDisplayBackend::None, false);
  CHECK(unknown_dr.effective_dynamic_range == DynamicRangeMode::Sdr8Bit);
  CHECK(unknown_dr.fallback_8bit);

  // 6. Force fallback 8-bit -> Sdr8Bit + fallback_8bit + label contains 8-bit 回退.
  const auto forced_fb = resolve_windows_color_config(
      ColorProfileMode::StandardSrgb,
      static_cast<std::uint8_t>(DynamicRangeMode::Hdr10Pq), true, true,
      PixelFormat::Nv12, false, true, true, false, VirtualDisplayBackend::None,
      true);
  CHECK(forced_fb.effective_dynamic_range == DynamicRangeMode::Sdr8Bit);
  CHECK(forced_fb.fallback_8bit);
  const auto fb_label = format_windows_color_diagnostic_label(
      forced_fb.effective_color_space, forced_fb.effective_dynamic_range,
      PixelFormat::Nv12, forced_fb.fallback_8bit,
      forced_fb.parsec_vdd_hdr_limited);
  CHECK(fb_label.find("8-bit") != std::string::npos);
}

void test_pixel_format_state_machine_planner_scenarios() {
  using namespace deskmate::windows;
  using deskmate::protocol::DynamicRangeMode;
  using deskmate::protocol::PixelFormat;

  // Scenario A1: Before SetColorProfile arrives (!color_profile_received),
  // respect CLIENT_HELLO negotiated P010 when HW Main10 is available -> zero reconfigure.
  {
    PixelFormatSyncInput in{};
    in.requested_dynamic_range = DynamicRangeMode::Sdr8Bit;
    in.color_profile_received = false;
    in.peer_supports_hdr10 = true;
    in.hevc_active = true;
    in.hardware_main10_available = true;
    in.negotiated_pixel_format = PixelFormat::P010;
    const auto act = plan_pixel_format_sync(in);
    CHECK(act.kind == PixelFormatSyncKind::RestartCapture);
    CHECK(act.target_pixel_format == PixelFormat::P010);
    CHECK(!act.fallback_8bit);
  }

  // Scenario A2: Before SetColorProfile arrives, if HW Main10 is unavailable,
  // still downgrade P010 -> Nv12 cleanly.
  {
    PixelFormatSyncInput in{};
    in.requested_dynamic_range = DynamicRangeMode::Sdr8Bit;
    in.color_profile_received = false;
    in.peer_supports_hdr10 = true;
    in.hevc_active = true;
    in.hardware_main10_available = false;
    in.negotiated_pixel_format = PixelFormat::P010;
    const auto act = plan_pixel_format_sync(in);
    CHECK(act.kind == PixelFormatSyncKind::ReconfigureAndWait);
    CHECK(act.target_pixel_format == PixelFormat::Nv12);
    CHECK(act.fallback_8bit);
  }

  // Scenario A3: Once client explicitly sends SetColorProfile(Sdr8Bit),
  // downgrade negotiated P010 -> ReconfigureAndWait(Nv12).
  {
    PixelFormatSyncInput in{};
    in.requested_dynamic_range = DynamicRangeMode::Sdr8Bit;
    in.color_profile_received = true;
    in.peer_supports_hdr10 = true;
    in.hevc_active = true;
    in.hardware_main10_available = true;
    in.negotiated_pixel_format = PixelFormat::P010;
    const auto act = plan_pixel_format_sync(in);
    CHECK(act.kind == PixelFormatSyncKind::ReconfigureAndWait);
    CHECK(act.target_pixel_format == PixelFormat::Nv12);
    CHECK(!act.fallback_8bit);
  }

  // Scenario B: In-flight reconfigure receives SetColorProfile(Hdr10Pq) -> Ignore.
  {
    PixelFormatUpdateInput in{};
    in.requested_dynamic_range = DynamicRangeMode::Hdr10Pq;
    in.peer_supports_hdr10 = true;
    in.hevc_active = true;
    in.hardware_main10_available = true;
    in.negotiated_pixel_format = PixelFormat::P010;
    in.is_reconfiguring = true;
    const auto act = plan_pixel_format_update(in);
    CHECK(act.kind == PixelFormatUpdateKind::Ignore);
  }

  // Scenario C: Stable Nv12 receives Hdr10Pq with full Main10 support -> Reconfigure(P010).
  {
    PixelFormatUpdateInput in{};
    in.requested_dynamic_range = DynamicRangeMode::Hdr10Pq;
    in.peer_supports_hdr10 = true;
    in.hevc_active = true;
    in.hardware_main10_available = true;
    in.negotiated_pixel_format = PixelFormat::Nv12;
    const auto act = plan_pixel_format_update(in);
    CHECK(act.kind == PixelFormatUpdateKind::Reconfigure);
    CHECK(act.target_pixel_format == PixelFormat::P010);
    CHECK(!act.fallback_8bit);
  }

  // Scenario D: Runtime Main10 fallback latched -> Hdr10Pq stays on Nv12;
  // switching to Sdr8Bit clears the latch.
  {
    PixelFormatUpdateInput in{};
    in.requested_dynamic_range = DynamicRangeMode::Hdr10Pq;
    in.peer_supports_hdr10 = true;
    in.hevc_active = true;
    in.hardware_main10_available = true;
    in.runtime_main10_fallback_latched = true;
    in.negotiated_pixel_format = PixelFormat::Nv12;
    const auto act1 = plan_pixel_format_update(in);
    CHECK(act1.kind == PixelFormatUpdateKind::ApplyImmediately);
    CHECK(act1.target_pixel_format == PixelFormat::Nv12);
    CHECK(act1.fallback_8bit);
    CHECK(!act1.clear_runtime_fallback_latch);

    in.requested_dynamic_range = DynamicRangeMode::Sdr8Bit;
    const auto act2 = plan_pixel_format_update(in);
    CHECK(act2.kind == PixelFormatUpdateKind::ApplyImmediately);
    CHECK(act2.clear_runtime_fallback_latch);
  }

  // Scenario E: Unknown dynamic range -> forces Nv12 with fallback_8bit.
  {
    PixelFormatUpdateInput in{};
    in.requested_dynamic_range = DynamicRangeMode::Sdr8Bit;
    in.unknown_dynamic_range = true;
    in.peer_supports_hdr10 = true;
    in.hevc_active = true;
    in.hardware_main10_available = true;
    in.negotiated_pixel_format = PixelFormat::P010;
    const auto act = plan_pixel_format_update(in);
    CHECK(act.kind == PixelFormatUpdateKind::Reconfigure);
    CHECK(act.target_pixel_format == PixelFormat::Nv12);
    CHECK(act.fallback_8bit);
  }

  // Scenario F: No HW Main10 -> stays Nv12 with fallback_8bit when 10-bit requested.
  {
    PixelFormatUpdateInput in{};
    in.requested_dynamic_range = DynamicRangeMode::Sdr10Bit;
    in.peer_supports_hdr10 = true;
    in.hevc_active = true;
    in.hardware_main10_available = false;
    in.negotiated_pixel_format = PixelFormat::Nv12;
    const auto act = plan_pixel_format_update(in);
    CHECK(act.kind == PixelFormatUpdateKind::ApplyImmediately);
    CHECK(act.target_pixel_format == PixelFormat::Nv12);
    CHECK(act.fallback_8bit);
  }

  // Scenario G: Stable P010 + Hdr10Pq -> KeepCurrent when running P010,
  // RestartCapture(P010) when not running.
  {
    PixelFormatSyncInput in{};
    in.requested_dynamic_range = DynamicRangeMode::Hdr10Pq;
    in.peer_supports_hdr10 = true;
    in.hevc_active = true;
    in.hardware_main10_available = true;
    in.negotiated_pixel_format = PixelFormat::P010;
    in.active_capture_pixel_format = PixelFormat::P010;
    in.capture_running = true;
    const auto act1 = plan_pixel_format_sync(in);
    CHECK(act1.kind == PixelFormatSyncKind::KeepCurrent);

    in.capture_running = false;
    const auto act2 = plan_pixel_format_sync(in);
    CHECK(act2.kind == PixelFormatSyncKind::RestartCapture);
    CHECK(act2.target_pixel_format == PixelFormat::P010);
  }

  // Scenario H: Reconfiguring phases — AwaitingReady/AwaitingCommitted stay
  // KeepCurrent, while AwaitingFirstIdr starts/restarts capture immediately
  // on negotiated_pixel_format without initiating another reconfigure.
  {
    PixelFormatSyncInput in{};
    in.requested_dynamic_range = DynamicRangeMode::Sdr8Bit;
    in.peer_supports_hdr10 = true;
    in.hevc_active = true;
    in.hardware_main10_available = true;
    in.negotiated_pixel_format = PixelFormat::Nv12;
    in.active_capture_pixel_format = PixelFormat::P010;
    in.capture_running = false;
    in.is_reconfiguring = true;
    in.awaiting_first_idr = false;
    const auto waiting = plan_pixel_format_sync(in);
    CHECK(waiting.kind == PixelFormatSyncKind::KeepCurrent);
    CHECK(waiting.target_pixel_format == PixelFormat::P010);

    in.awaiting_first_idr = true;
    const auto start_nv12 = plan_pixel_format_sync(in);
    CHECK(start_nv12.kind == PixelFormatSyncKind::RestartCapture);
    CHECK(start_nv12.target_pixel_format == PixelFormat::Nv12);

    in.capture_running = true;
    in.active_capture_pixel_format = PixelFormat::Nv12;
    in.negotiated_pixel_format = PixelFormat::P010;
    const auto switch_p010 = plan_pixel_format_sync(in);
    CHECK(switch_p010.kind == PixelFormatSyncKind::RestartCapture);
    CHECK(switch_p010.target_pixel_format == PixelFormat::P010);

    in.active_capture_pixel_format = PixelFormat::Nv12;
    in.negotiated_pixel_format = PixelFormat::Nv12;
    const auto already_nv12 = plan_pixel_format_sync(in);
    CHECK(already_nv12.kind == PixelFormatSyncKind::KeepCurrent);
    CHECK(already_nv12.target_pixel_format == PixelFormat::Nv12);
  }
}

void test_session_link_hdr10_negotiation_reconfigure_and_ack() {
  using namespace deskmate::protocol;
  using namespace deskmate::windows;

  struct DuplexPipe {
    std::mutex mutex;
    std::vector<std::uint8_t> host_to_client;
    std::vector<std::uint8_t> client_to_host;
  };
  auto pipe = std::make_shared<DuplexPipe>();

  class HostPipeTransport final : public LinkTransport {
   public:
    explicit HostPipeTransport(std::shared_ptr<DuplexPipe> p)
        : pipe_(std::move(p)) {}
    IoResult read(std::span<std::uint8_t> dst) override {
      std::lock_guard lock(pipe_->mutex);
      if (pipe_->client_to_host.empty()) {
        return {IoStatus::WouldBlock, 0};
      }
      const std::size_t n = std::min(dst.size(), pipe_->client_to_host.size());
      std::memcpy(dst.data(), pipe_->client_to_host.data(), n);
      pipe_->client_to_host.erase(pipe_->client_to_host.begin(),
                                  pipe_->client_to_host.begin() +
                                      static_cast<std::ptrdiff_t>(n));
      return {IoStatus::Ok, n};
    }
    IoResult write(std::span<const std::uint8_t> src) override {
      std::lock_guard lock(pipe_->mutex);
      pipe_->host_to_client.insert(pipe_->host_to_client.end(), src.begin(),
                                   src.end());
      return {IoStatus::Ok, src.size()};
    }
    [[nodiscard]] bool alive() const override { return true; }

   private:
    std::shared_ptr<DuplexPipe> pipe_;
  };

  class ClientPipeTransport final : public ByteIo {
   public:
    explicit ClientPipeTransport(std::shared_ptr<DuplexPipe> p)
        : pipe_(std::move(p)) {}
    IoResult read(std::span<std::uint8_t> dst) override {
      std::lock_guard lock(pipe_->mutex);
      if (pipe_->host_to_client.empty()) {
        return {IoStatus::WouldBlock, 0};
      }
      const std::size_t n = std::min(dst.size(), pipe_->host_to_client.size());
      std::memcpy(dst.data(), pipe_->host_to_client.data(), n);
      pipe_->host_to_client.erase(pipe_->host_to_client.begin(),
                                  pipe_->host_to_client.begin() +
                                      static_cast<std::ptrdiff_t>(n));
      return {IoStatus::Ok, n};
    }
    IoResult write(std::span<const std::uint8_t> src) override {
      std::lock_guard lock(pipe_->mutex);
      pipe_->client_to_host.insert(pipe_->client_to_host.end(), src.begin(),
                                   src.end());
      return {IoStatus::Ok, src.size()};
    }

   private:
    std::shared_ptr<DuplexPipe> pipe_;
  };

  deskmate::platform::AoaIdentity id;
  id.product = "HDRTablet";
  id.port_path = "1:9";
  SessionLink host_link(std::make_unique<HostPipeTransport>(pipe), id, 1U, 777U,
                        1U, 1920, 1200, 60, true, true, false, true);

  DeviceSessionConfig dev_cfg{};
  dev_cfg.session_nonce = 888U;
  dev_cfg.client_platform = ClientPlatform::Android;
  dev_cfg.capabilities.resolutions = {{1920, 1200, 60}};
  dev_cfg.capabilities.encoders = {VideoEncoder::Hevc, VideoEncoder::H264};
  dev_cfg.capabilities.pixel_formats = {PixelFormat::P010, PixelFormat::Nv12};

  ClientPipeTransport client_transport(pipe);
  ManualClock clock;
  DeviceSession client_session(client_transport, clock, dev_cfg, nullptr);
  client_session.start();

  std::uint64_t frame_ts = 1000U;
  auto pump_both = [&](int rounds) {
    for (int i = 0; i < rounds; ++i) {
      host_link.pump();
      if (host_link.take_keyframe_request() != 0U) {
        host_link.submit_video(
            std::vector<std::uint8_t>{0x00, 0x00, 0x00, 0x01, 0x26, 0x01, 0xAF},
            ++frame_ts, true);
        host_link.pump();
      }
      client_session.pump();
      clock.advance_ns(5'000'000ULL);
    }
  };

  pump_both(30);
  CHECK(host_link.state() == SessionState::Streaming);
  host_link.submit_video(
      std::vector<std::uint8_t>{0x00, 0x00, 0x00, 0x01, 0x26, 0x01, 0xAF},
      ++frame_ts, true);
  pump_both(10);
  CHECK(client_session.state() == SessionState::Streaming);
  CHECK(host_link.peer_supports_hdr10());
  CHECK(host_link.negotiated_profile().has_value());
  CHECK(host_link.negotiated_profile()->encoder == VideoEncoder::Hevc);
  CHECK(host_link.negotiated_profile()->pixel_format == PixelFormat::P010);
  CHECK(!host_link.is_reconfiguring());

  // Reconfigure P010 -> Nv12: verify AwaitingFirstIdr edge before IDR commit.
  CHECK(!host_link.is_awaiting_first_idr());
  CHECK(host_link.request_pixel_format_reconfigure(PixelFormat::Nv12));
  CHECK(host_link.is_reconfiguring());
  bool saw_awaiting_first_idr = false;
  for (int i = 0; i < 30; ++i) {
    host_link.pump();
    client_session.pump();
    clock.advance_ns(5'000'000ULL);
    if (host_link.is_awaiting_first_idr()) {
      saw_awaiting_first_idr = true;
      CHECK(host_link.is_reconfiguring());
      CHECK(host_link.negotiated_profile().has_value());
      CHECK(host_link.negotiated_profile()->pixel_format == PixelFormat::Nv12);
      break;
    }
  }
  CHECK(saw_awaiting_first_idr);
  host_link.submit_video(
      std::vector<std::uint8_t>{0x00, 0x00, 0x00, 0x01, 0x26, 0x01, 0xAF},
      ++frame_ts, true);
  pump_both(10);
  CHECK(!host_link.is_reconfiguring());
  CHECK(!host_link.is_awaiting_first_idr());
  CHECK(host_link.state() == SessionState::Streaming);
  CHECK(host_link.negotiated_profile()->pixel_format == PixelFormat::Nv12);

  // Reconfigure Nv12 -> P010.
  CHECK(host_link.request_pixel_format_reconfigure(PixelFormat::P010));
  CHECK(host_link.is_reconfiguring());
  pump_both(30);
  CHECK(!host_link.is_reconfiguring());
  CHECK(host_link.negotiated_profile()->pixel_format == PixelFormat::P010);

  // Client requests Hdr10Pq -> Host sees revision increment & sends ACK.
  const auto rev_before = host_link.color_profile_revision();
  ColorProfileMessage req{};
  req.color_mode = ColorProfileMode::Auto;
  req.dynamic_range_mode = DynamicRangeMode::Hdr10Pq;
  CHECK(client_session.send_color_profile(req) == SessionCommandStatus::Ok);
  pump_both(20);
  CHECK(host_link.color_profile_revision() > rev_before);
  CHECK(host_link.color_profile().dynamic_range_mode ==
        DynamicRangeMode::Hdr10Pq);

  host_link.send_color_profile_ack(ColorProfileMode::Auto,
                                   DynamicRangeMode::Hdr10Pq, false);
  pump_both(20);
  const auto acks1 = client_session.take_color_profile_messages();
  CHECK(!acks1.empty());
  CHECK(acks1.back().dynamic_range_mode == DynamicRangeMode::Hdr10Pq);
  CHECK((acks1.back().flags & kColorProfileFlagFallback8Bit) == 0U);

  host_link.send_color_profile_ack(ColorProfileMode::StandardSrgb,
                                   DynamicRangeMode::Sdr8Bit, true);
  pump_both(20);
  const auto acks2 = client_session.take_color_profile_messages();
  CHECK(!acks2.empty());
  CHECK(acks2.back().dynamic_range_mode == DynamicRangeMode::Sdr8Bit);
  CHECK((acks2.back().flags & kColorProfileFlagFallback8Bit) != 0U);

  host_link.stop();
  client_session.stop();
}

void test_windows_ghost_contact_reconciliation_prevents_lockup() {
  using namespace deskmate::protocol;
  using namespace deskmate::windows;
  auto make_mt_count = [](InputKind kind, std::uint8_t id, float x, float y,
                          bool commit, std::uint8_t count) {
    InputEvent ev;
    ev.kind = kind;
    ev.pointer_id = id;
    ev.x = x;
    ev.y = y;
    ev.flags = static_cast<std::uint16_t>(
        kInputFlagMultiTouchFrame | (commit ? kInputFlagFrameCommit : 0U) |
        kInputFlagPrimaryButton |
        ((static_cast<std::uint16_t>(count) << kInputFlagContactCountShift) &
         kInputFlagContactCountMask));
    return ev;
  };

  // A. Lost TouchUp healed by reported_contact_count == 0 on TouchUp commit.
  {
    MockTouchSink sink;
    InputInjector inj({0, 0, 1000, 1000}, &sink,
                      TouchInputMode::CompatibleGestures);
    // Finger 0 down, finger 1 down, finger 0 TouchUp is lost, finger 1 lifts
    // with reported_contact_count == 0.
    CHECK(inj.inject(make_mt_count(InputKind::TouchDown, 0, 0.3F, 0.3F, true, 1),
                     1.00));
    CHECK(inj.inject(make_mt_count(InputKind::TouchDown, 1, 0.6F, 0.6F, true, 2),
                     1.01));
    CHECK(inj.inject(make_mt_count(InputKind::TouchUp, 1, 0.6F, 0.6F, true, 0),
                     1.05));
    // Subsequent single tap must NOT be permanently swallowed by cooldown.
    sink.mouse_events.clear();
    CHECK(inj.inject(make_mt_count(InputKind::TouchDown, 2, 0.5F, 0.5F, true, 1),
                     1.20));
    CHECK(inj.inject(make_mt_count(InputKind::TouchUp, 2, 0.5F, 0.5F, true, 0),
                     1.23));
    bool saw_down = false;
    bool saw_up = false;
    for (const auto& ev : sink.mouse_events) {
      if (ev.first == MouseActionKind::LeftDown) saw_down = true;
      if (ev.first == MouseActionKind::LeftUp) saw_up = true;
    }
    CHECK(saw_down && saw_up);
  }

  // B. Non-canvas TouchCancel clears all contacts and releases held LeftDown.
  {
    MockTouchSink sink;
    InputInjector inj({0, 0, 1000, 1000}, &sink,
                      TouchInputMode::CompatibleGestures);
    CHECK(inj.inject(make_mt_count(InputKind::TouchDown, 0, 0.4F, 0.4F, true, 1),
                     2.00));
    inj.tick(2.06);
    CHECK(inj.primary_down());
    CHECK(inj.inject(
        make_mt_count(InputKind::TouchCancel, 99, 0.0F, 0.0F, true, 0), 2.08));
    CHECK(!inj.primary_down());
    sink.mouse_events.clear();
    CHECK(inj.inject(make_mt_count(InputKind::TouchDown, 1, 0.2F, 0.2F, true, 1),
                     2.20));
    CHECK(inj.inject(make_mt_count(InputKind::TouchUp, 1, 0.2F, 0.2F, true, 0),
                     2.23));
    bool saw_down = false;
    bool saw_up = false;
    for (const auto& ev : sink.mouse_events) {
      if (ev.first == MouseActionKind::LeftDown) saw_down = true;
      if (ev.first == MouseActionKind::LeftUp) saw_up = true;
    }
    CHECK(saw_down && saw_up);
  }

  // C. Overflow pruning when reported_contact_count == 1 with a stale ghost.
  {
    MockTouchSink sink;
    InputInjector inj({0, 0, 1000, 1000}, &sink,
                      TouchInputMode::CompatibleGestures);
    // Ghost contact id=0 left behind at t=3.00 (no TouchUp).
    CHECK(inj.inject(make_mt_count(InputKind::TouchDown, 0, 0.1F, 0.1F, true, 1),
                     3.00));
    // New single finger id=1 arrives at t=4.00 with reported_contact_count == 1.
    sink.mouse_events.clear();
    CHECK(inj.inject(make_mt_count(InputKind::TouchDown, 1, 0.7F, 0.8F, true, 1),
                     4.00));
    CHECK(inj.inject(make_mt_count(InputKind::TouchUp, 1, 0.7F, 0.8F, true, 0),
                     4.02));
    bool saw_click_at_new = false;
    for (const auto& ev : sink.mouse_events) {
      if (ev.first == MouseActionKind::LeftDown && ev.second.first == 700 &&
          ev.second.second == 800) {
        saw_click_at_new = true;
      }
    }
    CHECK(saw_click_at_new);
  }

  // D. NativeTouch falls back to CompatibleGestures when send_native_touch fails.
  {
    MockTouchSink sink;
    sink.native_available = true;
    sink.send_native_touch_ok = false;
    InputInjector inj({0, 0, 1000, 1000}, &sink, TouchInputMode::NativeTouch);
    CHECK(inj.inject(make_mt_count(InputKind::TouchDown, 0, 0.5F, 0.5F, true, 1),
                     5.00));
    CHECK(sink.native_reset_called);
    CHECK(inj.inject(make_mt_count(InputKind::TouchUp, 0, 0.5F, 0.5F, true, 0),
                     5.02));
    bool saw_down = false;
    bool saw_up = false;
    for (const auto& ev : sink.mouse_events) {
      if (ev.first == MouseActionKind::LeftDown) saw_down = true;
      if (ev.first == MouseActionKind::LeftUp) saw_up = true;
    }
    CHECK(saw_down && saw_up);
  }
}

void test_windows_game_touch_mode_full_lifecycle() {
  using namespace deskmate::protocol;
  using namespace deskmate::windows;

  // 1. Metadata & persistence round-trip.
  CHECK(std::string(touch_mode_id(TouchInputMode::GameTouch)) == "game_touch");
  CHECK(touch_mode_from_id("game_touch") == TouchInputMode::GameTouch);
  CHECK(touch_mode_short_label(TouchInputMode::GameTouch) == "触屏游戏");
  CHECK(!touch_mode_display_name(TouchInputMode::GameTouch).empty());
  CHECK(!touch_mode_summary_text(TouchInputMode::GameTouch).empty());
  CHECK(touch_mode_gesture_rows(TouchInputMode::GameTouch).size() == 4U);
  const auto cap = describe_touch_capability(TouchInputMode::GameTouch, false);
  CHECK(!cap.fallback_active);

  // 2. Single-finger drag past drag_break_px immediately triggers LeftDown +
  //    LeftDrag, and stationary hold for 24 ms triggers LeftDown via tick()
  //    (with has_pending_release() == true during the 24 ms grace window).
  MockTouchSink sink;
  InputInjector inj({-240, -1840, 2800, 1840}, &sink,
                    TouchInputMode::GameTouch);
  // 2a. Immediate drag break (> drag_break_px = 14.72 px on 2800x1840).
  CHECK(inj.inject(make_mt(InputKind::TouchDown, 0, 0.5F, 0.5F, true), 1.000));
  CHECK(!inj.primary_down());
  CHECK(inj.has_pending_release());
  CHECK(sink.mouse_events.size() == 1U);
  CHECK(sink.mouse_events[0].first == MouseActionKind::Move);
  CHECK(sink.mouse_events[0].second.first == 1160);
  CHECK(sink.mouse_events[0].second.second == -920);

  CHECK(inj.inject(make_mt(InputKind::TouchMove, 0, 0.6F, 0.5F, true), 1.005));
  CHECK(inj.primary_down());
  CHECK(!inj.has_pending_release());
  CHECK(sink.mouse_events.size() == 4U);
  CHECK(sink.mouse_events[2].first == MouseActionKind::LeftDown);
  CHECK(sink.mouse_events[2].second.first == 1160);
  CHECK(sink.mouse_events[3].first == MouseActionKind::LeftDrag);

  CHECK(inj.inject(make_mt(InputKind::TouchUp, 0, 0.6F, 0.5F, true), 1.050));
  CHECK(sink.mouse_events.back().first == MouseActionKind::LeftUp);
  CHECK(!inj.primary_down());
  CHECK(!inj.has_pending_release());

  // 2b. Stationary hold commits LeftDown via tick() at >= 24 ms.
  sink.mouse_events.clear();
  CHECK(inj.inject(make_mt(InputKind::TouchDown, 1, 0.4F, 0.4F, true), 1.500));
  CHECK(!inj.primary_down());
  CHECK(inj.has_pending_release());
  inj.tick(1.515);
  CHECK(!inj.primary_down());
  CHECK(inj.has_pending_release());
  inj.tick(1.524);
  CHECK(inj.primary_down());
  CHECK(!inj.has_pending_release());
  CHECK(sink.mouse_events.back().first == MouseActionKind::LeftDown);
  CHECK(inj.inject(make_mt(InputKind::TouchUp, 1, 0.4F, 0.4F, true), 1.560));
  CHECK(!inj.primary_down());
  CHECK(sink.mouse_events.back().first == MouseActionKind::LeftUp);

  // 3. Ultra-fast single tap (10 ms < 24 ms): lift emits LeftDown and holds
  //    28 ms until tick() emits LeftUp; rapid consecutive tap auto-flushes
  //    previous LeftUp before next Move/LeftDown.
  sink.mouse_events.clear();
  CHECK(inj.inject(make_mt(InputKind::TouchDown, 2, 0.25F, 0.25F, true), 2.000));
  CHECK(!inj.primary_down());
  CHECK(inj.has_pending_release());
  CHECK(inj.inject(make_mt(InputKind::TouchUp, 2, 0.25F, 0.25F, true), 2.010));
  CHECK(inj.has_pending_release());
  CHECK(inj.primary_down());
  CHECK(sink.mouse_events.back().first == MouseActionKind::LeftDown);

  inj.tick(2.030);
  CHECK(inj.has_pending_release());
  CHECK(inj.primary_down());

  inj.tick(2.038);
  CHECK(!inj.has_pending_release());
  CHECK(!inj.primary_down());
  CHECK(sink.mouse_events.back().first == MouseActionKind::LeftUp);

  // Rapid second tap within 28 ms auto-flushes first LeftUp before second Move.
  sink.mouse_events.clear();
  CHECK(inj.inject(make_mt(InputKind::TouchDown, 3, 0.2F, 0.2F, true), 3.000));
  CHECK(inj.inject(make_mt(InputKind::TouchUp, 3, 0.2F, 0.2F, true), 3.008));
  CHECK(inj.has_pending_release());
  CHECK(inj.primary_down());
  CHECK(inj.inject(make_mt(InputKind::TouchDown, 4, 0.8F, 0.8F, true), 3.015));
  CHECK(inj.has_pending_release());
  CHECK(!inj.primary_down());
  // Sequence so far: Move1(down), Move1(up-commit), LeftDown1, LeftUp1, Move2.
  CHECK(sink.mouse_events.size() == 5U);
  CHECK(sink.mouse_events[2].first == MouseActionKind::LeftDown);
  CHECK(sink.mouse_events[3].first == MouseActionKind::LeftUp);
  CHECK(sink.mouse_events[4].first == MouseActionKind::Move);
  CHECK(inj.inject(make_mt(InputKind::TouchUp, 4, 0.8F, 0.8F, true), 3.020));
  CHECK(inj.primary_down());
  CHECK(sink.mouse_events.back().first == MouseActionKind::LeftDown);
  inj.tick(3.050);
  CHECK(!inj.primary_down());
  CHECK(!inj.has_pending_release());
  CHECK(sink.mouse_events.back().first == MouseActionKind::LeftUp);

  // 4. Staggered two-finger right-click cancel:
  //    Finger 1 lands at t=4.000 (commit=true), Finger 2 lands at t=4.015,
  //    midpoint jitters 22 px on 2800x1840 (< 33.12 px deadzone), fingers lift
  //    staggered at t=4.300 / t=4.320 (305 ms): ZERO LeftDown/LeftUp/scroll;
  //    lift emits RightDown with 32 ms hold until tick(4.355) emits RightUp.
  auto make_mt_count = [](InputKind kind, std::uint8_t id, float x, float y,
                          bool commit, std::uint8_t count) {
    InputEvent ev = make_mt(kind, id, x, y, commit);
    ev.flags = static_cast<std::uint16_t>(
        (ev.flags & ~kInputFlagContactCountMask) |
        ((static_cast<std::uint16_t>(count) << kInputFlagContactCountShift) &
         kInputFlagContactCountMask));
    return ev;
  };
  sink.mouse_events.clear();
  sink.scrolls.clear();
  CHECK(inj.inject(make_mt_count(InputKind::TouchDown, 5, 0.40F, 0.50F, true, 1), 4.000));
  CHECK(inj.inject(make_mt_count(InputKind::TouchDown, 6, 0.60F, 0.50F, true, 2), 4.015));
  // Jitter midpoint by ~22 px vertically (22 / 1840 ~= 0.01195).
  CHECK(inj.inject(make_mt_count(InputKind::TouchMove, 5, 0.40F, 0.51195F, false, 2), 4.120));
  CHECK(inj.inject(make_mt_count(InputKind::TouchMove, 6, 0.60F, 0.51195F, true, 2), 4.120));
  CHECK(inj.inject(make_mt_count(InputKind::TouchUp, 5, 0.40F, 0.51195F, true, 1), 4.300));
  CHECK(inj.inject(make_mt_count(InputKind::TouchUp, 6, 0.60F, 0.51195F, true, 0), 4.320));
  CHECK(sink.scrolls.empty());
  bool saw_ldown = false;
  bool saw_lup = false;
  int rdown_count = 0;
  int rup_count = 0;
  for (const auto& ev : sink.mouse_events) {
    if (ev.first == MouseActionKind::LeftDown) saw_ldown = true;
    if (ev.first == MouseActionKind::LeftUp) saw_lup = true;
    if (ev.first == MouseActionKind::RightDown) ++rdown_count;
    if (ev.first == MouseActionKind::RightUp) ++rup_count;
  }
  CHECK(!saw_ldown);
  CHECK(!saw_lup);
  CHECK(rdown_count == 1);
  CHECK(rup_count == 0);
  CHECK(inj.has_pending_release());

  inj.tick(4.340);
  CHECK(inj.has_pending_release());
  CHECK(sink.mouse_events.back().first == MouseActionKind::RightDown);

  inj.tick(4.355);
  CHECK(!inj.has_pending_release());
  CHECK(sink.mouse_events.back().first == MouseActionKind::RightUp);

  // 5. Mid-drag 2nd-finger cancel: single-finger drag starts, 2nd finger lands
  //    -> RightDown strictly precedes LeftUp, tick() 32 ms later emits RightUp,
  //    and lifting both fingers does NOT emit a second RightDown.
  sink.mouse_events.clear();
  CHECK(inj.inject(make_mt_count(InputKind::TouchDown, 7, 0.30F, 0.50F, true, 1), 5.000));
  CHECK(inj.inject(make_mt_count(InputKind::TouchMove, 7, 0.35F, 0.50F, true, 1), 5.005));
  CHECK(inj.primary_down());
  const std::size_t idx_before_cancel = sink.mouse_events.size();
  CHECK(inj.inject(make_mt_count(InputKind::TouchDown, 8, 0.60F, 0.50F, true, 2), 5.020));
  CHECK(!inj.primary_down());
  CHECK(inj.has_pending_release());
  int first_rdown_idx = -1;
  int first_lup_idx = -1;
  for (std::size_t i = idx_before_cancel; i < sink.mouse_events.size(); ++i) {
    if (sink.mouse_events[i].first == MouseActionKind::RightDown &&
        first_rdown_idx < 0) {
      first_rdown_idx = static_cast<int>(i);
    }
    if (sink.mouse_events[i].first == MouseActionKind::LeftUp &&
        first_lup_idx < 0) {
      first_lup_idx = static_cast<int>(i);
    }
  }
  CHECK(first_rdown_idx >= 0 && first_lup_idx > first_rdown_idx);

  // Moving while both fingers remain down must not re-arm two-finger right-click.
  CHECK(inj.inject(make_mt_count(InputKind::TouchMove, 7, 0.36F, 0.50F, false, 2), 5.030));
  CHECK(inj.inject(make_mt_count(InputKind::TouchMove, 8, 0.61F, 0.50F, true, 2), 5.030));
  inj.tick(5.055);
  CHECK(!inj.has_pending_release());
  CHECK(sink.mouse_events.back().first == MouseActionKind::RightUp);

  const std::size_t count_before_lift = sink.mouse_events.size();
  CHECK(inj.inject(make_mt_count(InputKind::TouchUp, 7, 0.36F, 0.50F, true, 1), 5.065));
  CHECK(inj.inject(make_mt_count(InputKind::TouchUp, 8, 0.61F, 0.50F, true, 0), 5.075));
  for (std::size_t i = count_before_lift; i < sink.mouse_events.size(); ++i) {
    CHECK(sink.mouse_events[i].first != MouseActionKind::RightDown);
  }

  // 6. TouchCancel and reset() during pending right-click hold immediately
  //    flush RightUp so the right mouse button never sticks.
  sink.mouse_events.clear();
  CHECK(inj.inject(make_mt(InputKind::TouchDown, 9, 0.40F, 0.50F, false), 6.000));
  CHECK(inj.inject(make_mt(InputKind::TouchDown, 10, 0.60F, 0.50F, true), 6.000));
  CHECK(inj.inject(make_mt(InputKind::TouchUp, 9, 0.40F, 0.50F, false), 6.040));
  CHECK(inj.inject(make_mt(InputKind::TouchUp, 10, 0.60F, 0.50F, true), 6.040));
  CHECK(inj.has_pending_release());
  CHECK(sink.mouse_events.back().first == MouseActionKind::RightDown);
  CHECK(inj.inject(make_mt(InputKind::TouchCancel, 9, 0.40F, 0.50F, true), 6.045));
  CHECK(!inj.has_pending_release());
  CHECK(sink.mouse_events.back().first == MouseActionKind::RightUp);

  sink.mouse_events.clear();
  CHECK(inj.inject(make_mt(InputKind::TouchDown, 11, 0.40F, 0.50F, false), 6.200));
  CHECK(inj.inject(make_mt(InputKind::TouchDown, 12, 0.60F, 0.50F, true), 6.200));
  CHECK(inj.inject(make_mt(InputKind::TouchUp, 11, 0.40F, 0.50F, false), 6.240));
  CHECK(inj.inject(make_mt(InputKind::TouchUp, 12, 0.60F, 0.50F, true), 6.240));
  CHECK(inj.has_pending_release());
  CHECK(sink.mouse_events.back().first == MouseActionKind::RightDown);
  inj.reset();
  CHECK(!inj.has_pending_release());
  CHECK(sink.mouse_events.back().first == MouseActionKind::RightUp);

  // 7. Large two-finger swipe (> 40 px) scrolls normally without right-click;
  //    three-finger swipe emits zero OS shortcuts and leaks no left button.
  sink.scrolls.clear();
  sink.shortcuts.clear();
  sink.mouse_events.clear();
  CHECK(inj.inject(make_mt(InputKind::TouchDown, 13, 0.4F, 0.5F, false), 7.000));
  CHECK(inj.inject(make_mt(InputKind::TouchDown, 14, 0.6F, 0.5F, true), 7.000));
  CHECK(inj.inject(make_mt(InputKind::TouchMove, 13, 0.4F, 0.6F, false), 7.020));
  CHECK(inj.inject(make_mt(InputKind::TouchMove, 14, 0.6F, 0.6F, true), 7.020));
  CHECK(inj.inject(make_mt(InputKind::TouchUp, 13, 0.4F, 0.6F, false), 7.040));
  CHECK(inj.inject(make_mt(InputKind::TouchUp, 14, 0.6F, 0.6F, true), 7.040));
  CHECK(!sink.scrolls.empty());
  CHECK(sink.shortcuts.empty());
  for (const auto& ev : sink.mouse_events) {
    CHECK(ev.first != MouseActionKind::RightDown);
  }

  sink.shortcuts.clear();
  sink.mouse_events.clear();
  CHECK(inj.inject(make_mt(InputKind::TouchDown, 15, 0.3F, 0.5F, true), 8.000));
  CHECK(inj.inject(make_mt(InputKind::TouchMove, 15, 0.35F, 0.5F, true), 8.005));
  CHECK(inj.primary_down());
  CHECK(inj.inject(make_mt(InputKind::TouchDown, 16, 0.5F, 0.5F, false), 8.010));
  CHECK(inj.inject(make_mt(InputKind::TouchDown, 17, 0.7F, 0.5F, true), 8.010));
  CHECK(!inj.primary_down());
  CHECK(inj.inject(make_mt(InputKind::TouchMove, 15, 0.35F, 0.2F, false), 8.030));
  CHECK(inj.inject(make_mt(InputKind::TouchMove, 16, 0.5F, 0.2F, false), 8.030));
  CHECK(inj.inject(make_mt(InputKind::TouchMove, 17, 0.7F, 0.2F, true), 8.030));
  CHECK(inj.inject(make_mt(InputKind::TouchUp, 15, 0.35F, 0.2F, false), 8.050));
  CHECK(inj.inject(make_mt(InputKind::TouchUp, 16, 0.5F, 0.2F, false), 8.050));
  CHECK(inj.inject(make_mt(InputKind::TouchUp, 17, 0.7F, 0.2F, true), 8.050));
  CHECK(sink.shortcuts.empty());
  CHECK(!inj.primary_down());
}

void test_windows_virtual_trackpad_offscreen_cursor_recenter() {
  using namespace deskmate::protocol;
  using namespace deskmate::windows;

  MockTouchSink sink;
  sink.cursor_x = 500;
  sink.cursor_y = 500;
  InputInjector inj({-240, -1840, 2800, 1840}, &sink,
                    TouchInputMode::VirtualTrackpad);

  // Cursor is outside secondary display -> TouchDown warps to target center.
  CHECK(inj.inject(make_mt(InputKind::TouchDown, 0, 0.5F, 0.5F, true), 1.00));
  CHECK(sink.cursor_x == 1160);
  CHECK(sink.cursor_y == -920);
  CHECK(inj.inject(make_mt(InputKind::TouchUp, 0, 0.5F, 0.5F, true), 1.05));

  // Cursor already inside secondary display -> TouchDown keeps it in place.
  sink.cursor_x = 100;
  sink.cursor_y = -500;
  CHECK(inj.inject(make_mt(InputKind::TouchDown, 1, 0.5F, 0.5F, true), 2.00));
  CHECK(sink.cursor_x == 100);
  CHECK(sink.cursor_y == -500);
  CHECK(inj.inject(make_mt(InputKind::TouchUp, 1, 0.5F, 0.5F, true), 2.05));
}

void test_windows_plan_synthetic_touch_frame_negative_coords_and_primary() {
  using namespace deskmate::windows;
  constexpr std::uint32_t kNew = 0x00000001U;
  constexpr std::uint32_t kInRange = 0x00000002U;
  constexpr std::uint32_t kInContact = 0x00000004U;
  constexpr std::uint32_t kFirstBtn = 0x00000010U;
  constexpr std::uint32_t kPrimary = 0x00002000U;
  constexpr std::uint32_t kCanceled = 0x00008000U;
  constexpr std::uint32_t kDown = 0x00010000U;
  constexpr std::uint32_t kUpdate = 0x00020000U;
  constexpr std::uint32_t kUp = 0x00040000U;

  const DesktopRect vbounds{-240, -1840, 5360, 3280};
  std::map<int, TouchContactSample> prev;
  int primary_id = -1;

  // Frame 1: contact 1 down at virtual desktop origin (-240, -1840) -> (0, 0).
  const std::vector<TouchContactSample> f1 = {{1, -240, -1840}};
  const auto items1 =
      plan_synthetic_touch_frame(prev, f1, primary_id, vbounds);
  CHECK(items1.size() == 1U);
  CHECK(items1[0].pointer_id == 1U);
  CHECK(items1[0].x == 0 && items1[0].y == 0);
  CHECK(items1[0].contact_left == -2 && items1[0].contact_top == -2 &&
        items1[0].contact_right == 2 && items1[0].contact_bottom == 2);
  CHECK(items1[0].pointer_flags ==
        (kNew | kInRange | kInContact | kDown | kFirstBtn | kPrimary));
  CHECK(items1[0].button_change_type == 1);
  CHECK(primary_id == 1);
  prev[1] = f1[0];

  // Frame 2: contact 1 updates, contact 2 downs. Only contact 1 has PRIMARY.
  const std::vector<TouchContactSample> f2 = {{1, -200, -1800}, {2, 0, 0}};
  const auto items2 =
      plan_synthetic_touch_frame(prev, f2, primary_id, vbounds);
  CHECK(items2.size() == 2U);
  CHECK(items2[0].pointer_id == 1U);
  CHECK(items2[0].x == 40 && items2[0].y == 40);
  CHECK(items2[0].pointer_flags ==
        (kInRange | kInContact | kUpdate | kFirstBtn | kPrimary));
  CHECK(items2[0].button_change_type == 0);
  CHECK(items2[1].pointer_id == 2U);
  CHECK(items2[1].x == 240 && items2[1].y == 1840);
  CHECK(items2[1].contact_left == 238 && items2[1].contact_top == 1838 &&
        items2[1].contact_right == 242 && items2[1].contact_bottom == 1842);
  CHECK(items2[1].pointer_flags ==
        (kNew | kInRange | kInContact | kDown | kFirstBtn));
  CHECK(items2[1].button_change_type == 1);
  CHECK(primary_id == 1);
  prev[1] = f2[0];
  prev[2] = f2[1];

  // Frame 3: contact 1 lifts (carries UP | PRIMARY), primary transfers to 2.
  const std::vector<TouchContactSample> f3 = {{2, 10, 20}};
  const auto items3 =
      plan_synthetic_touch_frame(prev, f3, primary_id, vbounds);
  CHECK(items3.size() == 2U);
  CHECK(items3[0].pointer_id == 2U);
  CHECK((items3[0].pointer_flags & kPrimary) == 0U);
  CHECK(items3[1].pointer_id == 1U);
  CHECK(items3[1].x == 40 && items3[1].y == 40);
  CHECK(items3[1].pointer_flags == (kUp | kPrimary));
  CHECK(items3[1].button_change_type == 2);
  CHECK(primary_id == 2);
  prev.erase(1);
  prev[2] = f3[0];

  // Frame 4: cancel remaining contact 2 -> UP | CANCELED | PRIMARY, primary -1.
  const auto items4 =
      plan_synthetic_touch_frame(prev, {}, primary_id, vbounds, true);
  CHECK(items4.size() == 1U);
  CHECK(items4[0].pointer_id == 2U);
  CHECK(items4[0].x == 250 && items4[0].y == 1860);
  CHECK(items4[0].pointer_flags == (kUp | kCanceled | kPrimary));
  CHECK(items4[0].button_change_type == 2);
  CHECK(primary_id == -1);
}

void test_windows_uipi_prompt_state_and_shell_class_filter() {
  using namespace deskmate::windows;

  // 1. Elevated process never probes or activates prompt.
  {
    UipiPromptState guard;
    guard.set_self_elevated(true);
    CHECK(guard.self_elevated());
    CHECK(!guard.should_probe_target(1000));
    CHECK(!guard.report_blocked("Photoshop.exe", 1000));
    CHECK(!guard.active());
    const auto v = guard.view();
    CHECK(!v.visible);
  }

  // 2. Named target vs empty target title/detail text.
  {
    UipiPromptState guard;
    CHECK(!guard.self_elevated());
    CHECK(guard.report_blocked("Photoshop.exe", 1000));
    CHECK(guard.active());
    auto v = guard.view();
    CHECK(v.visible);
    CHECK(v.target_name == "Photoshop.exe");
    CHECK(v.title.find("Photoshop.exe") != std::string::npos);
    CHECK(v.detail.find("UIPI") != std::string::npos);

    guard.reset_session();
    CHECK(!guard.active());
    CHECK(guard.report_blocked("", 2000));
    v = guard.view();
    CHECK(v.visible);
    CHECK(v.target_name.empty());
    CHECK(v.title == "检测到管理员权限窗口拦截触控 / 键鼠输入");
  }

  // 3. dismiss() suppresses same target (case-insensitive) until a different
  //    elevated target appears or reset_session() is called.
  {
    UipiPromptState guard;
    CHECK(guard.report_blocked("Photoshop.exe", 1000));
    guard.dismiss();
    CHECK(!guard.active());
    CHECK(!guard.view().visible);

    // Same process (different casing) stays suppressed.
    CHECK(!guard.report_blocked("photoshop.EXE", 2000));
    CHECK(!guard.active());

    // Switching to another elevated process re-activates prompt.
    CHECK(guard.report_blocked("Taskmgr.exe", 3000));
    CHECK(guard.active());
    CHECK(guard.view().target_name == "Taskmgr.exe");

    // reset_session() clears dismissed set so Photoshop.exe can prompt again.
    guard.reset_session();
    CHECK(guard.report_blocked("Photoshop.exe", 4000));
    CHECK(guard.active());
  }

  // 4. Auto-expiration (> 15000 ms) and report_normal_input() dwell grace period (4000 ms).
  {
    UipiPromptState guard;
    CHECK(guard.report_blocked("Krita.exe", 10'000));
    guard.tick(24'999);
    CHECK(guard.active());
    guard.tick(25'000);
    CHECK(!guard.active());
    CHECK(!guard.view().visible);

    CHECK(guard.report_blocked("Krita.exe", 30'000));
    CHECK(guard.active());
    // Within 4000 ms grace period: normal input must NOT hide the banner.
    CHECK(!guard.report_normal_input(30'500));
    CHECK(guard.active());
    CHECK(!guard.report_normal_input(33'999));
    CHECK(guard.active());
    // Re-blocking refreshes last_blocked_ms_ and extends the grace window.
    CHECK(guard.report_blocked("Krita.exe", 33'500));
    CHECK(!guard.report_normal_input(37'499));
    CHECK(guard.active());
    // Once >= 4000 ms after last_blocked_ms_, normal input hides the banner.
    CHECK(guard.report_normal_input(37'500));
    CHECK(!guard.active());
    CHECK(!guard.view().visible);
    // Subsequent normal input when inactive is a no-op.
    CHECK(!guard.report_normal_input(38'000));

    // Custom grace period (e.g. 1000 ms) is respected.
    UipiPromptState short_grace(false, 500, 15'000, 1'000);
    CHECK(short_grace.report_blocked("Taskmgr.exe", 50'000));
    CHECK(!short_grace.report_normal_input(50'999));
    CHECK(short_grace.active());
    CHECK(short_grace.report_normal_input(51'000));
    CHECK(!short_grace.active());
  }

  // 5. Probe throttling (< 500 ms skipped, >= 500 ms allowed).
  {
    UipiPromptState guard;
    CHECK(guard.should_probe_target(1000));
    CHECK(!guard.should_probe_target(1000));
    CHECK(!guard.should_probe_target(1499));
    CHECK(guard.should_probe_target(1500));
    CHECK(!guard.should_probe_target(1999));
    CHECK(guard.should_probe_target(2000));
  }

  // 6. Harmless shell window class filter (case-insensitive).
  CHECK(is_harmless_shell_window_class("Progman"));
  CHECK(is_harmless_shell_window_class("progman"));
  CHECK(is_harmless_shell_window_class("WorkerW"));
  CHECK(is_harmless_shell_window_class("Shell_TrayWnd"));
  CHECK(is_harmless_shell_window_class("SHELL_SECONDARYTRAYWND"));
  CHECK(is_harmless_shell_window_class("NotifyIconOverflowWindow"));
  CHECK(!is_harmless_shell_window_class("Photoshop"));
  CHECK(!is_harmless_shell_window_class("TaskManagerWindow"));
  CHECK(!is_harmless_shell_window_class(""));
}


void test_windows_shared_json_parser_boundaries() {
  using namespace deskmate::windows;
  using json_dom::JsonParser;
  using json_dom::JsonValue;

  CHECK(json_dom::json_escape("\b\f\n\r\t\x01\x1f\"\\") ==
        "\\u0008\\u000c\\n\\r\\t\\u0001\\u001f\\\"\\\\");
  CHECK(json_dom::json_escape("中文") == "中文");

  auto nested_arrays = [](int count, bool empty_inner) {
    std::string text;
    for (int i = 0; i < count; ++i) {
      text.push_back('[');
    }
    if (!empty_inner) {
      text.push_back('0');
    }
    for (int i = 0; i < count; ++i) {
      text.push_back(']');
    }
    return text;
  };

  {
    JsonValue root;
    CHECK(JsonParser(nested_arrays(63, false), 64).parse(root));
    CHECK(!JsonParser(nested_arrays(64, false), 64).parse(root));
    CHECK(JsonParser(nested_arrays(64, true), 64).parse(root));
    CHECK(!JsonParser(nested_arrays(65, true), 64).parse(root));
  }
  {
    JsonValue root;
    CHECK(JsonParser(nested_arrays(100, false)).parse(root));
  }

  {
    JsonValue root;
    CHECK(JsonParser("{\"s\":\"a\nb\",\"u\":\"\\uD83D\\uDE00\",\"z\":\"\\u0000\",\"dup\":1,\"dup\":2}")
              .parse(root));
    CHECK(root.get_string("s") == "a\nb");
    const std::string cesu8("\xED\xA0\xBD\xED\xB8\x80", 6);
    CHECK(root.get_string("u") == cesu8);
    CHECK(root.get_string("z").size() == 1);
    CHECK(root.get_string("z")[0] == '\0');
    CHECK(root.get_i64("dup", -1) == 1);
  }
  {
    JsonValue root;
    CHECK(!JsonParser("\"\\u+123\"").parse(root));
    CHECK(!JsonParser("\"\\u12\"").parse(root));
    CHECK(!JsonParser("+1").parse(root));
    CHECK(!JsonParser("-").parse(root));
    CHECK(JsonParser("01").parse(root));
    CHECK(root.num_val == 1.0);
    CHECK(JsonParser("1.").parse(root));
    CHECK(root.type == JsonValue::Type::Number && root.num_val == 1.0);
    CHECK(JsonParser("1e999").parse(root));
    CHECK(std::isinf(root.num_val));
  }
  {
    JsonValue root;
    CHECK(JsonParser("{\"a\":\"123abc\",\"b\":-1,\"c\":\"\",\"d\":\"abc\"}")
              .parse(root));
    CHECK(root.get_u64("a", 7) == 123);
    CHECK(root.get_u64("b", 7) == 7);
    CHECK(root.get_u64("c", 7) == 7);
    CHECK(root.get_u64("d", 7) == 7);
  }

  std::error_code ec;
  const auto tmp_dir = std::filesystem::temp_directory_path(ec);
  const auto settings_path =
      (tmp_dir / ("deskmate_json_boundary_" +
                  std::to_string(random_nonzero_u32()) + ".json")).string();
  auto write_file = [](const std::string& path, const std::string& text) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << text;
  };

  write_file(settings_path, "{\"window_snapback_enabled\":false}");
  SettingsStore store(settings_path);
  CHECK(!store.prefs().window_snapback_enabled);

  write_file(settings_path, nested_arrays(65, true));
  CHECK(!store.load());
  CHECK(!store.prefs().window_snapback_enabled);

  write_file(settings_path, "{\"window_snapback_enabled\":true,\"pad\":" +
                               nested_arrays(63, false) + "}");
  SettingsStore deep_store(settings_path);
  CHECK(!deep_store.load());
  CHECK(deep_store.prefs().window_snapback_enabled);

  const auto snap_path =
      (tmp_dir / ("deskmate_snap_json_boundary_" +
                  std::to_string(random_nonzero_u32()) + ".json")).string();
  write_file(snap_path,
             "{\"devices\":[{\"device_id\":\"dev-json\",\"windows\":[{"
             "\"app_id\":\"Notepad.EXE\",\"window_handle\":\"123\",\"rel_w\":0.25}]}],"
             "\"pad\":" +
                 nested_arrays(100, false) + "}");
  WindowSnapbackStore snap_store(snap_path);
  const auto snap = snap_store.snapshot_for("dev-json");
  CHECK(snap.has_value());
  CHECK(snap->windows.size() == 1);
  CHECK(snap->windows.front().app_id == "notepad.exe");
  CHECK(snap->windows.front().window_handle == 123);
  CHECK(snap->windows.front().rel_w == 0.25);

  write_file(snap_path, "[1,2,3]");
  CHECK(!snap_store.load());
  CHECK(snap_store.snapshot_for("dev-json").has_value());

  std::filesystem::remove(settings_path, ec);
  std::filesystem::remove(snap_path, ec);
}

void test_windows_window_snapback_planner() {
  using namespace deskmate::windows;
  auto make_saved = [](const std::string& app_id, const std::string& title,
                       std::uint64_t handle, const SnapbackRect& rect,
                       const SnapbackRect& work, bool maximized) {
    LiveWindowCandidate cand;
    cand.window_handle = handle;
    cand.app_id = app_id;
    cand.title = title;
    cand.normal_rect = rect;
    cand.current_rect = rect;
    cand.is_maximized = maximized;
    cand.is_on_target_display = true;
    return normalize_window_to_work_area(cand, work);
  };

  // 1. Negative multi-monitor work-area normalization & restore clamping.
  const SnapbackRect left_work{-1920, -200, 1920, 1040};
  const SnapbackRect win_rect{-1720, -100, 960, 520};
  const auto saved = make_saved("Chrome.EXE", "Docs - Chrome", 0x1001, win_rect,
                                left_work, false);
  CHECK(saved.app_id == "chrome.exe");
  CHECK(std::abs(saved.rel_x - (200.0 / 1920.0)) < 1e-6);
  CHECK(std::abs(saved.rel_y - (100.0 / 1040.0)) < 1e-6);
  CHECK(std::abs(saved.rel_w - 0.5) < 1e-6);
  CHECK(std::abs(saved.rel_h - 0.5) < 1e-6);
  CHECK(!saved.was_maximized);

  // Restore onto another negative-origin monitor with different resolution.
  const SnapbackRect new_work{-1280, 0, 1280, 760};
  const auto restored = restore_rect_in_work_area(
      saved.rel_x, saved.rel_y, saved.rel_w, saved.rel_h, new_work);
  CHECK(restored.left >= new_work.left);
  CHECK(restored.top >= new_work.top);
  CHECK(restored.right() <= new_work.right());
  CHECK(restored.bottom() <= new_work.bottom());
  CHECK(restored.width == 640);
  CHECK(restored.height == 380);

  // Clamp extreme / off-screen / tiny saved rects strictly inside work area.
  SavedDisplayWindow out_of_bounds;
  out_of_bounds.app_id = "code.exe";
  out_of_bounds.rel_x = 1.5;
  out_of_bounds.rel_y = -0.5;
  out_of_bounds.rel_w = 0.01;
  out_of_bounds.rel_h = 0.01;
  const auto clamped_tiny = restore_rect_in_work_area(
      out_of_bounds.rel_x, out_of_bounds.rel_y, out_of_bounds.rel_w,
      out_of_bounds.rel_h, new_work);
  CHECK(clamped_tiny.width == 200);
  CHECK(clamped_tiny.height == 150);
  CHECK(clamped_tiny.left == new_work.right() - 200);
  CHECK(clamped_tiny.top == new_work.top);

  // Tiny work area smaller than 200x150 clamps to workW x workH.
  const SnapbackRect micro_work{-300, -200, 160, 100};
  const auto clamped_micro = restore_rect_in_work_area(
      out_of_bounds.rel_x, out_of_bounds.rel_y, out_of_bounds.rel_w,
      out_of_bounds.rel_h, micro_work);
  CHECK(clamped_micro.left == -300);
  CHECK(clamped_micro.top == -200);
  CHECK(clamped_micro.width == 160);
  CHECK(clamped_micro.height == 100);

  // 2. Shell class exclusion & app ID normalization.
  CHECK(normalize_snapback_app_id("C:\\Program Files\\WeChat\\WeChat.EXE") ==
        "wechat.exe");
  CHECK(is_snapback_excluded_window_class("Progman"));
  CHECK(is_snapback_excluded_window_class("WorkerW"));
  CHECK(is_snapback_excluded_window_class("Shell_TrayWnd"));
  CHECK(is_snapback_excluded_window_class("SHELL_SECONDARYTRAYWND"));
  CHECK(!is_snapback_excluded_window_class("Chrome_WidgetWin_1"));

  // 3. 4-tier one-to-one matching, dedup, maximized flag, skip on-target/closed.
  WindowSnapbackSnapshot snap;
  snap.device_id = "dev-win-1";
  snap.updated_epoch_s = 1000;
  // Tier 1: exact handle + app_id (maximized)
  snap.windows.push_back(make_saved("chrome.exe", "Tab A", 0x101,
                                    SnapbackRect{0, 0, 800, 600},
                                    SnapbackRect{0, 0, 1920, 1080}, true));
  // Tier 2: exact title + app_id (different handle)
  snap.windows.push_back(make_saved("code.exe",
                                    "desk-mate - Visual Studio Code", 0x999,
                                    SnapbackRect{100, 50, 1000, 700},
                                    SnapbackRect{0, 0, 1920, 1080}, false));
  // Tier 3: prefix/substring title match
  snap.windows.push_back(make_saved("chrome.exe", "GitHub - desk-mate/pull/4",
                                    0x888, SnapbackRect{200, 100, 900, 600},
                                    SnapbackRect{0, 0, 1920, 1080}, false));
  // Tier 4: sole remaining unmatched window for app_id
  snap.windows.push_back(make_saved("wechat.exe", "Old Chat", 0x777,
                                    SnapbackRect{300, 120, 700, 500},
                                    SnapbackRect{0, 0, 1920, 1080}, false));
  // Already on target display -> should be skipped
  snap.windows.push_back(make_saved("notepad.exe", "Notes", 0x666,
                                    SnapbackRect{50, 50, 500, 400},
                                    SnapbackRect{0, 0, 1920, 1080}, false));
  // Closed window (absent from live candidates) -> skipped
  snap.windows.push_back(make_saved("pdf.exe", "Closed.pdf", 0x555,
                                    SnapbackRect{10, 10, 400, 400},
                                    SnapbackRect{0, 0, 1920, 1080}, false));

  std::vector<LiveWindowCandidate> live{
      LiveWindowCandidate{0x101, "Chrome.exe", "Changed Tab", {}, {}, false,
                          false},
      LiveWindowCandidate{0x202, "code.exe", "desk-mate - Visual Studio Code",
                          {}, {}, false, false},
      LiveWindowCandidate{0x303, "chrome.exe",
                          "GitHub - desk-mate/pull/4 - Google Chrome", {}, {},
                          false, false},
      LiveWindowCandidate{0x404, "WeChat.exe", "New Chat Window", {}, {}, false,
                          false},
      LiveWindowCandidate{0x666, "notepad.exe", "Notes", {}, {}, false, true},
  };

  const auto moves = plan_window_snapback_moves(snap, live, new_work);
  CHECK(moves.size() == 4U);
  bool saw_t1 = false;
  bool saw_t2 = false;
  bool saw_t3 = false;
  bool saw_t4 = false;
  for (const auto& mv : moves) {
    CHECK(mv.window_handle != 0x666);
    CHECK(mv.target_rect.left >= new_work.left);
    CHECK(mv.target_rect.top >= new_work.top);
    CHECK(mv.target_rect.right() <= new_work.right());
    CHECK(mv.target_rect.bottom() <= new_work.bottom());
    if (mv.window_handle == 0x101) {
      saw_t1 = true;
      CHECK(mv.match_tier == 1);
      CHECK(mv.should_maximize);
    } else if (mv.window_handle == 0x202) {
      saw_t2 = true;
      CHECK(mv.match_tier == 2);
      CHECK(!mv.should_maximize);
    } else if (mv.window_handle == 0x303) {
      saw_t3 = true;
      CHECK(mv.match_tier == 3);
    } else if (mv.window_handle == 0x404) {
      saw_t4 = true;
      CHECK(mv.match_tier == 4);
    }
  }
  CHECK(saw_t1 && saw_t2 && saw_t3 && saw_t4);

  // 4. Empty-overwrite protection, 32-window cap, and JSON persistence.
  const auto tmp_dir = std::filesystem::temp_directory_path();
  const auto snap_path =
      (tmp_dir / "deskmate_window_snapback_test.json").string();
  std::error_code ec;
  std::filesystem::remove(snap_path, ec);

  WindowSnapbackStore store(snap_path);
  std::vector<SavedDisplayWindow> many;
  for (int i = 0; i < 40; ++i) {
    many.push_back(make_saved("app.exe", "Win " + std::to_string(i),
                              static_cast<std::uint64_t>(0x1000 + i),
                              SnapbackRect{10, 10, 400, 300},
                              SnapbackRect{0, 0, 1920, 1080}, false));
  }
  // Empty device_id must be ignored.
  CHECK(!store.record_sample("", many, true, 100));

  // Online sample stores capped at kMaxSnapbackWindowsPerDevice (32).
  CHECK(store.record_sample("dev-a", many, true, 101));
  const auto snap_a = store.snapshot_for("dev-a");
  CHECK(snap_a.has_value());
  CHECK(snap_a->windows.size() == kMaxSnapbackWindowsPerDevice);

  // Teardown / offline empty sample must NOT wipe snapshot.
  CHECK(!store.record_sample("dev-a", {}, false, 102));
  CHECK(store.snapshot_for("dev-a").has_value());

  // First online empty sample must NOT wipe snapshot (anti-glitch guard).
  CHECK(!store.record_sample("dev-a", {}, true, 103));
  CHECK(store.snapshot_for("dev-a").has_value());

  // Reload from disk verifies JSON persistence.
  WindowSnapbackStore reloaded(snap_path);
  const auto snap_reloaded = reloaded.snapshot_for("dev-a");
  CHECK(snap_reloaded.has_value());
  CHECK(snap_reloaded->windows.size() == kMaxSnapbackWindowsPerDevice);
  CHECK(snap_reloaded->windows.front().app_id == "app.exe");

  // Second consecutive online empty sample clears snapshot intentionally.
  CHECK(store.record_sample("dev-a", {}, true, 104));
  CHECK(!store.snapshot_for("dev-a").has_value());
  std::filesystem::remove(snap_path, ec);

  // 5. SettingsStore persists window_snapback_enabled (default true).
  const auto prefs_path =
      (tmp_dir / "deskmate_snapback_prefs_test.json").string();
  std::filesystem::remove(prefs_path, ec);
  {
    SettingsStore ss(prefs_path);
    CHECK(ss.prefs().window_snapback_enabled);
    ss.prefs().window_snapback_enabled = false;
    ss.save();
  }
  {
    SettingsStore ss(prefs_path);
    CHECK(!ss.prefs().window_snapback_enabled);
  }
  std::filesystem::remove(prefs_path, ec);

  // 6. Win32 GetWindowPlacement().rcNormalPosition workspace -> screen offset
  //    conversion for top and left taskbars (no double taskbar subtraction).
  {
    // Top taskbar (48 px tall) on primary monitor.
    const SnapbackRect top_mon{0, 0, 1920, 1080};
    const SnapbackRect top_work{0, 48, 1920, 1032};
    const SnapbackRect ws_rect{100, 20, 960, 516};
    const SnapbackRect screen_rect =
        workspace_rect_to_screen_rect(ws_rect, top_mon, top_work);
    CHECK(screen_rect.left == 100);
    CHECK(screen_rect.top == 68);
    CHECK(screen_rect.width == 960);
    CHECK(screen_rect.height == 516);

    const SnapbackRect resolved_same = resolve_maximized_normal_rect_for_target(
        ws_rect, top_mon, top_work, top_mon, top_work);
    CHECK(resolved_same == screen_rect);
    const auto saved_top =
        make_saved("code.exe", "TopTaskbar", 0xA001, resolved_same, top_work,
                   true);
    CHECK(saved_top.was_maximized);
    CHECK(std::abs(saved_top.rel_x - (100.0 / 1920.0)) < 1e-6);
    CHECK(std::abs(saved_top.rel_y - (20.0 / 1032.0)) < 1e-6);
    CHECK(std::abs(saved_top.rel_w - 0.5) < 1e-6);
    CHECK(std::abs(saved_top.rel_h - 0.5) < 1e-6);

    // Left taskbar (64 px wide) on a negative-X secondary monitor.
    const SnapbackRect left_mon{-1920, 0, 1920, 1080};
    const SnapbackRect left_tb_work{-1856, 0, 1856, 1080};
    const SnapbackRect ws_left_rect{-1820, 108, 928, 540};
    const SnapbackRect screen_left =
        workspace_rect_to_screen_rect(ws_left_rect, left_mon, left_tb_work);
    CHECK(screen_left.left == -1756);
    CHECK(screen_left.top == 108);
    CHECK(screen_left.width == 928);
    CHECK(screen_left.height == 540);

    const SnapbackRect resolved_left = resolve_maximized_normal_rect_for_target(
        ws_left_rect, left_mon, left_tb_work, left_mon, left_tb_work);
    CHECK(resolved_left == screen_left);
    const auto saved_left =
        make_saved("chrome.exe", "LeftTaskbar", 0xA002, resolved_left,
                   left_tb_work, true);
    CHECK(saved_left.was_maximized);
    CHECK(std::abs(saved_left.rel_x - (100.0 / 1856.0)) < 1e-6);
    CHECK(std::abs(saved_left.rel_y - 0.1) < 1e-6);
    CHECK(std::abs(saved_left.rel_w - 0.5) < 1e-6);
    CHECK(std::abs(saved_left.rel_h - 0.5) < 1e-6);
  }

  // 7. Cross-monitor maximized window (normal rect on primary, maximized on
  //    secondary via Win+Shift+Arrow) falls back to centered 80%x80% in target
  //    work area while preserving was_maximized == true.
  {
    const SnapbackRect primary_mon{0, 0, 1920, 1080};
    const SnapbackRect primary_work{0, 0, 1920, 1040};
    const SnapbackRect primary_normal_ws{100, 100, 900, 600};

    const SnapbackRect target_mon{1920, 0, 2560, 1440};
    const SnapbackRect target_work{1920, 40, 2560, 1400};

    const SnapbackRect resolved = resolve_maximized_normal_rect_for_target(
        primary_normal_ws, primary_mon, primary_work, target_mon, target_work);
    CHECK(resolved.width == 2048);
    CHECK(resolved.height == 1120);
    CHECK(resolved.left == 1920 + 256);
    CHECK(resolved.top == 40 + 140);
    CHECK(target_work.contains_center_of(resolved));

    const auto saved_cross =
        make_saved("figma.exe", "CrossMonitorMax", 0xA003, resolved,
                   target_work, true);
    CHECK(saved_cross.was_maximized);
    CHECK(std::abs(saved_cross.rel_x - 0.1) < 1e-6);
    CHECK(std::abs(saved_cross.rel_y - 0.1) < 1e-6);
    CHECK(std::abs(saved_cross.rel_w - 0.8) < 1e-6);
    CHECK(std::abs(saved_cross.rel_h - 0.8) < 1e-6);

    // Small target work area clamps fallback cleanly to minimum size.
    const SnapbackRect tiny_work{2000, 100, 180, 120};
    const SnapbackRect tiny_fb = fallback_normal_rect_in_work_area(tiny_work);
    CHECK(tiny_fb.left == 2000);
    CHECK(tiny_fb.top == 100);
    CHECK(tiny_fb.width == 180);
    CHECK(tiny_fb.height == 120);
  }
}

void test_usb_speed_slot_policy_and_congestion_threshold() {
  using namespace deskmate::windows;

  // Congestion probe threshold raised from 384 KiB to 1 MiB (50% of 2 MiB budget).
  CHECK(kSchedulerCongestedPendingBytes == 1024U * 1024U);

  // USB speed labels.
  CHECK(std::string(usb_link_speed_label(UsbLinkSpeed::Unknown)) == "Unknown");
  CHECK(std::string(usb_link_speed_label(UsbLinkSpeed::Low)) == "Low");
  CHECK(std::string(usb_link_speed_label(UsbLinkSpeed::Full)) == "Full");
  CHECK(std::string(usb_link_speed_label(UsbLinkSpeed::High)) == "High");
  CHECK(std::string(usb_link_speed_label(UsbLinkSpeed::Super)) == "Super");
  CHECK(std::string(usb_link_speed_label(UsbLinkSpeed::SuperPlus)) == "Super+");
  CHECK(std::string(usb_link_speed_label(UsbLinkSpeed::SuperPlusX2)) ==
        "Super+x2");

  // Redline (v1.7.1): USB 2.0 / Full / Low / Unknown strictly capped at 8 slots.
  CHECK(select_bulk_out_slot_count(UsbLinkSpeed::Unknown, false) ==
        kSafeOutSlotCount);
  CHECK(select_bulk_out_slot_count(UsbLinkSpeed::Low, false) ==
        kSafeOutSlotCount);
  CHECK(select_bulk_out_slot_count(UsbLinkSpeed::Full, false) ==
        kSafeOutSlotCount);
  CHECK(select_bulk_out_slot_count(UsbLinkSpeed::High, false) ==
        kSafeOutSlotCount);

  // Verified SuperSpeed+ may use 12 slots, but immediately falls back to 8 on latch.
  CHECK(select_bulk_out_slot_count(UsbLinkSpeed::Super, false) ==
        kMaxOutSlotCount);
  CHECK(select_bulk_out_slot_count(UsbLinkSpeed::SuperPlus, false) ==
        kMaxOutSlotCount);
  CHECK(select_bulk_out_slot_count(UsbLinkSpeed::SuperPlusX2, false) ==
        kMaxOutSlotCount);
  CHECK(select_bulk_out_slot_count(UsbLinkSpeed::Super, true) ==
        kSafeOutSlotCount);
  CHECK(select_bulk_out_slot_count(UsbLinkSpeed::SuperPlus, true) ==
        kSafeOutSlotCount);
  CHECK(select_bulk_out_slot_count(UsbLinkSpeed::SuperPlusX2, true) ==
        kSafeOutSlotCount);
}

void test_usb_effective_speed_joint_endpoint_detection() {
  using namespace deskmate::windows;

  // Reported SuperSpeed+ is preserved directly.
  CHECK(resolve_effective_usb_link_speed(UsbLinkSpeed::Super, 0x0320, 512) ==
        UsbLinkSpeed::Super);
  CHECK(resolve_effective_usb_link_speed(UsbLinkSpeed::SuperPlus, 0x0320,
                                         1024) == UsbLinkSpeed::SuperPlus);
  CHECK(resolve_effective_usb_link_speed(UsbLinkSpeed::SuperPlusX2, 0x0320,
                                         1024) == UsbLinkSpeed::SuperPlusX2);

  // Win11 USB4 / Thunderbolt 4 misreporting High while endpoint maxPacket=1024.
  const UsbLinkSpeed upgraded =
      resolve_effective_usb_link_speed(UsbLinkSpeed::High, 0x0320, 1024);
  CHECK(upgraded == UsbLinkSpeed::Super);
  CHECK(select_bulk_out_slot_count(upgraded, false) == kMaxOutSlotCount);
  CHECK(select_bulk_out_slot_count(upgraded, true) == kSafeOutSlotCount);

  // Unknown speed with 1024-byte bulk endpoint also upgrades to Super.
  CHECK(resolve_effective_usb_link_speed(UsbLinkSpeed::Unknown, 0x0300, 1024) ==
        UsbLinkSpeed::Super);

  // True USB 2.0 (maxPacket=512) stays High and capped at 8 slots.
  CHECK(resolve_effective_usb_link_speed(UsbLinkSpeed::High, 0x0210, 512) ==
        UsbLinkSpeed::High);
  CHECK(resolve_effective_usb_link_speed(UsbLinkSpeed::Full, 0x0200, 64) ==
        UsbLinkSpeed::Full);
  CHECK(resolve_effective_usb_link_speed(UsbLinkSpeed::Unknown, 0x0200, 512) ==
        UsbLinkSpeed::Unknown);
}

void test_usb2_auto_bitrate_and_vbv_cap() {
  using namespace deskmate::protocol;
  using namespace deskmate::windows;

  // High-resolution 60fps TextSharp with Auto cap (0):
  // - USB 3.x / non-capped allows up to 60 Mbps.
  // - USB 2.0 capped tightens auto ceiling to 36 Mbps.
  const std::uint32_t super_text = compute_target_bitrate_bps(
      3840, 2160, 60, true, StreamQualityPreset::TextSharp, 0, false);
  const std::uint32_t usb2_text = compute_target_bitrate_bps(
      3840, 2160, 60, true, StreamQualityPreset::TextSharp, 0, true);
  CHECK(super_text > 36'000'000U);
  CHECK(super_text <= 60'000'000U);
  CHECK(usb2_text == 36'000'000U);

  // Standard preset stays capped at 24 Mbps even when usb_high_speed_cap=true.
  const std::uint32_t usb2_std = compute_target_bitrate_bps(
      3840, 2160, 60, true, StreamQualityPreset::Standard, 0, true);
  CHECK(usb2_std <= 24'000'000U);

  // Manual max_bitrate_mbps > 0 must NOT be clamped to 36 Mbps by USB 2.0 cap.
  const std::uint32_t manual_50 = compute_target_bitrate_bps(
      3840, 2160, 60, true, StreamQualityPreset::TextSharp, 50, true);
  CHECK(manual_50 > 36'000'000U);
  CHECK(manual_50 <= 50'000'000U);

  // VBV buffer: 600 KB ceiling normally, 300 KB ceiling on USB 2.0; 128 KB floor.
  CHECK(compute_vbv_buffer_bytes(60'000'000U, false) == 600'000U);
  CHECK(compute_vbv_buffer_bytes(60'000'000U, true) == 300'000U);
  CHECK(compute_vbv_buffer_bytes(2'000'000U, true) == 128'000U);
}

void test_session_link_concurrent_close_and_color_ack_return() {
  using namespace deskmate::protocol;
  using namespace deskmate::windows;

  class ConfigurableTransport final : public LinkTransport {
   public:
    ConfigurableTransport(const char* speed_lbl, std::uint16_t bcd,
                          std::uint16_t max_pkt)
        : speed_lbl_(speed_lbl), bcd_(bcd), max_pkt_(max_pkt) {}
    IoResult read(std::span<std::uint8_t>) override {
      return {IoStatus::WouldBlock, 0};
    }
    IoResult write(std::span<const std::uint8_t> src) override {
      return {IoStatus::Ok, src.size()};
    }
    [[nodiscard]] bool alive() const override { return alive_.load(); }
    void cancel() override {
      alive_.store(false);
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    [[nodiscard]] std::string usb_speed_label() const override {
      return speed_lbl_;
    }
    [[nodiscard]] std::uint16_t usb_bcd() const override { return bcd_; }
    [[nodiscard]] std::uint16_t bulk_out_max_packet() const override {
      return max_pkt_;
    }
    [[nodiscard]] bool is_usb_high_speed_or_slower() const override {
      const std::string s(speed_lbl_);
      return s == "High" || s == "Full" || s == "Low";
    }

   private:
    const char* speed_lbl_;
    std::uint16_t bcd_;
    std::uint16_t max_pkt_;
    std::atomic<bool> alive_{true};
  };

  auto make_id = []() {
    deskmate::platform::AoaIdentity id;
    id.serial = "test-serial";
    return id;
  };

  // Verify USB high-speed classification and metadata accessors.
  {
    auto usb2 = std::make_unique<ConfigurableTransport>("High", 0x0210, 512);
    SessionLink link(std::move(usb2), make_id(), 1, 1, 1, 1920, 1080, 60, true);
    CHECK(link.usb_bcd() == 0x0210);
    CHECK(link.bulk_out_max_packet() == 512);
    CHECK(link.is_usb_high_speed_or_slower());
    // Before Streaming, send_color_profile_ack must return false so caller queues retry.
    CHECK(!link.send_color_profile_ack(ColorProfileMode::Auto,
                                       DynamicRangeMode::Sdr8Bit, false));
  }
  {
    auto usb3 = std::make_unique<ConfigurableTransport>("Super", 0x0320, 1024);
    SessionLink link(std::move(usb3), make_id(), 2, 1, 1, 1920, 1080, 60, true);
    CHECK(link.usb_bcd() == 0x0320);
    CHECK(link.bulk_out_max_packet() == 1024);
    CHECK(!link.is_usb_high_speed_or_slower());
  }
  {
    auto unknown =
        std::make_unique<ConfigurableTransport>("Unknown", 0x0000, 0);
    SessionLink link(std::move(unknown), make_id(), 3, 1, 1, 1920, 1080, 60,
                     true);
    CHECK(!link.is_usb_high_speed_or_slower());
  }

  // Stress concurrent close_transport() vs. stats/accessor reads (Fix 1 UAF guard).
  for (int iter = 0; iter < 16; ++iter) {
    auto tr = std::make_unique<ConfigurableTransport>("Super", 0x0320, 1024);
    SessionLink link(std::move(tr), make_id(), 10 + iter, 1, 1, 1920, 1080, 60,
                     true);
    std::atomic<bool> stop{false};
    std::thread reader([&]() {
      while (!stop.load(std::memory_order_acquire)) {
        (void)link.stats();
        (void)link.usb_speed_label();
        (void)link.active_out_slots();
        (void)link.usb_bcd();
        (void)link.bulk_out_max_packet();
        (void)link.is_usb_high_speed_or_slower();
        (void)link.transport_alive();
        (void)link.rx_bytes();
        (void)link.tx_bytes();
        (void)link.transport_last_error();
      }
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
    link.close_transport();
    stop.store(true, std::memory_order_release);
    reader.join();
    CHECK(!link.transport_alive());
    CHECK(link.usb_bcd() == 0);
    CHECK(link.bulk_out_max_packet() == 0);
  }
}

void test_windows_extended_native_reconfigure_and_capture_frame_gate() {
  using deskmate::protocol::PixelFormat;
  using deskmate::protocol::StreamProfile;
  using deskmate::protocol::WorkMode;

  // 1. Returning from mirror restores recorded extended native resolution.
  const auto restored = deskmate::windows::resolve_extended_native_reconfigure_target(
      2560, 1600, 120, 2800, 1840, 1920, 1080, 60, false);
  CHECK(restored.has_value());
  CHECK(restored->width == 2560);
  CHECK(restored->height == 1600);
  CHECK(restored->refresh_hz == 120);

  // 2a. First extended entry (extended_native == 0) must NOT override initial
  //     negotiated resolution with peer_max_resolution.
  const auto first_custom = deskmate::windows::resolve_extended_native_reconfigure_target(
      0, 0, 0, 2800, 1840, 2152, 1080, 60, false);
  CHECK(!first_custom.has_value());

  // 2b. First extended entry negotiated at 2800x1840 stays 2800x1840.
  const auto first_native = deskmate::windows::resolve_extended_native_reconfigure_target(
      0, 0, 0, 2800, 1840, 2800, 1840, 60, false);
  CHECK(!first_native.has_value());

  // 2c. Extended 2152x1080 -> Mirror 2560x1600 -> returning to Extended
  //     restores the recorded 2152x1080 baseline.
  const auto restored_custom = deskmate::windows::resolve_extended_native_reconfigure_target(
      2152, 1080, 60, 2800, 1840, 2560, 1600, 60, false);
  CHECK(restored_custom.has_value());
  CHECK(restored_custom->width == 2152);
  CHECK(restored_custom->height == 1080);
  CHECK(restored_custom->refresh_hz == 60);

  // 3. No reconfigure when already at target or already reconfiguring.
  CHECK(!deskmate::windows::resolve_extended_native_reconfigure_target(
             2560, 1600, 120, 2800, 1840, 2560, 1600, 120, false)
             .has_value());
  CHECK(!deskmate::windows::resolve_extended_native_reconfigure_target(
             2560, 1600, 120, 2800, 1840, 1920, 1080, 60, true)
             .has_value());

  // 4. Capture callback frame gate rejects stale work mode and stale resolution.
  StreamProfile neg{};
  neg.pixel_format = PixelFormat::Nv12;
  neg.resolution.width = 2560;
  neg.resolution.height = 1600;
  neg.resolution.refresh_hz = 120;
  std::optional<StreamProfile> neg_opt = neg;

  CHECK(deskmate::windows::should_accept_capture_frame(
      WorkMode::ExtendedDisplay, WorkMode::ExtendedDisplay, false, false,
      neg_opt, PixelFormat::Nv12, 2560, 1600));
  // Stale mode frame dropped even outside reconfiguration.
  CHECK(!deskmate::windows::should_accept_capture_frame(
      WorkMode::ExtendedDisplay, WorkMode::MirrorDisplay, false, false,
      neg_opt, PixelFormat::Nv12, 1920, 1080));
  // Reconfiguring before AwaitingFirstIdr drops all frames.
  CHECK(!deskmate::windows::should_accept_capture_frame(
      WorkMode::ExtendedDisplay, WorkMode::ExtendedDisplay, true, false,
      neg_opt, PixelFormat::Nv12, 2560, 1600));
  // Reconfiguring + AwaitingFirstIdr accepts matching pf + resolution.
  CHECK(deskmate::windows::should_accept_capture_frame(
      WorkMode::ExtendedDisplay, WorkMode::ExtendedDisplay, true, true,
      neg_opt, PixelFormat::Nv12, 2560, 1600));
  // Reconfiguring + AwaitingFirstIdr rejects stale resolution.
  CHECK(!deskmate::windows::should_accept_capture_frame(
      WorkMode::ExtendedDisplay, WorkMode::ExtendedDisplay, true, true,
      neg_opt, PixelFormat::Nv12, 1920, 1080));
  // Reconfiguring + AwaitingFirstIdr rejects stale pixel format.
  CHECK(!deskmate::windows::should_accept_capture_frame(
      WorkMode::ExtendedDisplay, WorkMode::ExtendedDisplay, true, true,
      neg_opt, PixelFormat::P010, 2560, 1600));
}

void test_windows_resolution_reconfigure_guard_bounds_retries_and_resets() {
  using deskmate::protocol::WorkMode;
  using deskmate::windows::ResolutionReconfigureGuard;

  ResolutionReconfigureGuard guard;

  // 1. Mirror reconfigure aborted/rolled back to 2800x1840 hits retry cap and
  //    falls back to starting capture at the current negotiated resolution.
  guard.on_current_resolution(WorkMode::MirrorDisplay, 2800, 1840);
  CHECK(guard.can_attempt(WorkMode::MirrorDisplay, 2800, 1574));
  guard.record_attempt(WorkMode::MirrorDisplay, 2800, 1574);
  CHECK(guard.attempts == 1U);

  // Rollback to old resolution preserves attempt count.
  guard.on_current_resolution(WorkMode::MirrorDisplay, 2800, 1840);
  CHECK(guard.attempts == 1U);
  CHECK(guard.can_attempt(WorkMode::MirrorDisplay, 2800, 1574));
  guard.record_attempt(WorkMode::MirrorDisplay, 2800, 1574);
  CHECK(guard.attempts == ResolutionReconfigureGuard::kMaxAttempts);

  // After reaching kMaxAttempts without hitting target, stop re-requesting.
  guard.on_current_resolution(WorkMode::MirrorDisplay, 2800, 1840);
  CHECK(!guard.can_attempt(WorkMode::MirrorDisplay, 2800, 1574));

  // 2. Changing target resolution (e.g. switching mirror source) resets attempts.
  CHECK(guard.can_attempt(WorkMode::MirrorDisplay, 1920, 1080));
  guard.record_attempt(WorkMode::MirrorDisplay, 1920, 1080);
  CHECK(guard.attempts == 1U);
  CHECK(guard.target_width == 1920U && guard.target_height == 1080U);

  // 3. Switching mode resets guard so ExtendedDisplay restore works normally.
  guard.on_mode_changed(WorkMode::ExtendedDisplay);
  CHECK(guard.attempts == 0U);
  CHECK(guard.can_attempt(WorkMode::ExtendedDisplay, 2560, 1600));
  guard.record_attempt(WorkMode::ExtendedDisplay, 2560, 1600);
  CHECK(guard.attempts == 1U);

  // 4. Reaching the target resolution clears the guard cleanly.
  guard.on_current_resolution(WorkMode::ExtendedDisplay, 2560, 1600);
  CHECK(guard.attempts == 0U);

  // 5. Disconnect/reconnect reset() clears exhausted state; invalid target rejected.
  guard.record_attempt(WorkMode::ExtendedDisplay, 2800, 1840);
  guard.record_attempt(WorkMode::ExtendedDisplay, 2800, 1840);
  CHECK(!guard.can_attempt(WorkMode::ExtendedDisplay, 2800, 1840));
  guard.reset();
  CHECK(guard.attempts == 0U);
  CHECK(guard.can_attempt(WorkMode::ExtendedDisplay, 2800, 1840));
  CHECK(!guard.can_attempt(WorkMode::ExtendedDisplay, 0, 1840));
  CHECK(!guard.can_attempt(WorkMode::ExtendedDisplay, 2800, 1));
}

void test_windows_peer_max_resolution_selects_real_entry_by_area() {
  using namespace deskmate::protocol;
  using namespace deskmate::windows;

  // 1. Mixed non-monotonic resolutions: 2800x1840 (area 5,152,000) beats
  //    3840x1080 (area 4,147,200) and NEVER synthesizes illegal 3840x1840.
  const std::vector<DisplayResolution> mixed = {
      {3840, 1080, 60},
      {2800, 1840, 120},
  };
  const auto [w1, h1] = select_peer_max_resolution(mixed, 1920, 1080);
  CHECK(w1 == 2800U && h1 == 1840U);

  const std::vector<DisplayResolution> mixed_rev = {
      {2800, 1840, 120},
      {3840, 1080, 60},
  };
  const auto [w2, h2] = select_peer_max_resolution(mixed_rev, 1920, 1080);
  CHECK(w2 == 2800U && h2 == 1840U);

  // 2. Single entry.
  const std::vector<DisplayResolution> single = {{1920, 1200, 60}};
  const auto [ws, hs] = select_peer_max_resolution(single, 1280, 720);
  CHECK(ws == 1920U && hs == 1200U);

  // 3. Equal area keeps first-seen entry.
  const std::vector<DisplayResolution> tie = {
      {2000, 1000, 60},
      {1000, 2000, 60},
  };
  const auto [wt, ht] = select_peer_max_resolution(tie, 0, 0);
  CHECK(wt == 2000U && ht == 1000U);

  // 4. Empty or invalid-only list falls back to negotiated resolution.
  const auto [we, he] = select_peer_max_resolution({}, 1920, 1080);
  CHECK(we == 1920U && he == 1080U);
  const std::vector<DisplayResolution> invalid = {{0, 1840, 60}, {3840, 0, 60}};
  const auto [wi, hi] = select_peer_max_resolution(invalid, 1920, 1080);
  CHECK(wi == 1920U && hi == 1080U);

  // 5. End-to-end verification via SessionLink::peer_max_resolution().
  struct DuplexPipe {
    std::mutex mutex;
    std::vector<std::uint8_t> host_to_client;
    std::vector<std::uint8_t> client_to_host;
  };
  auto pipe = std::make_shared<DuplexPipe>();

  class HostPipeTransport final : public LinkTransport {
   public:
    explicit HostPipeTransport(std::shared_ptr<DuplexPipe> p)
        : pipe_(std::move(p)) {}
    IoResult read(std::span<std::uint8_t> dst) override {
      std::lock_guard lock(pipe_->mutex);
      if (pipe_->client_to_host.empty()) {
        return {IoStatus::WouldBlock, 0};
      }
      const std::size_t n = std::min(dst.size(), pipe_->client_to_host.size());
      std::memcpy(dst.data(), pipe_->client_to_host.data(), n);
      pipe_->client_to_host.erase(pipe_->client_to_host.begin(),
                                  pipe_->client_to_host.begin() +
                                      static_cast<std::ptrdiff_t>(n));
      return {IoStatus::Ok, n};
    }
    IoResult write(std::span<const std::uint8_t> src) override {
      std::lock_guard lock(pipe_->mutex);
      pipe_->host_to_client.insert(pipe_->host_to_client.end(), src.begin(),
                                   src.end());
      return {IoStatus::Ok, src.size()};
    }
    [[nodiscard]] bool alive() const override { return true; }

   private:
    std::shared_ptr<DuplexPipe> pipe_;
  };

  class ClientPipeTransport final : public ByteIo {
   public:
    explicit ClientPipeTransport(std::shared_ptr<DuplexPipe> p)
        : pipe_(std::move(p)) {}
    IoResult read(std::span<std::uint8_t> dst) override {
      std::lock_guard lock(pipe_->mutex);
      if (pipe_->host_to_client.empty()) {
        return {IoStatus::WouldBlock, 0};
      }
      const std::size_t n = std::min(dst.size(), pipe_->host_to_client.size());
      std::memcpy(dst.data(), pipe_->host_to_client.data(), n);
      pipe_->host_to_client.erase(pipe_->host_to_client.begin(),
                                  pipe_->host_to_client.begin() +
                                      static_cast<std::ptrdiff_t>(n));
      return {IoStatus::Ok, n};
    }
    IoResult write(std::span<const std::uint8_t> src) override {
      std::lock_guard lock(pipe_->mutex);
      pipe_->client_to_host.insert(pipe_->client_to_host.end(), src.begin(),
                                   src.end());
      return {IoStatus::Ok, src.size()};
    }

   private:
    std::shared_ptr<DuplexPipe> pipe_;
  };

  deskmate::platform::AoaIdentity id;
  id.product = "UltrawideMixedTablet";
  id.port_path = "2:5";
  SessionLink host_link(std::make_unique<HostPipeTransport>(pipe), id, 55U,
                        778U, 1U, 1920, 1200, 60, true, true);

  DeviceSessionConfig dev_cfg{};
  dev_cfg.session_nonce = 889U;
  dev_cfg.client_platform = ClientPlatform::Android;
  dev_cfg.capabilities.resolutions = {
      {3840, 1080, 60},
      {2800, 1840, 60},
  };
  dev_cfg.capabilities.encoders = {VideoEncoder::Hevc, VideoEncoder::H264};
  dev_cfg.capabilities.pixel_formats = {PixelFormat::Nv12};

  ClientPipeTransport client_transport(pipe);
  ManualClock clock;
  DeviceSession client_session(client_transport, clock, dev_cfg, nullptr);
  client_session.start();

  for (int i = 0; i < 30; ++i) {
    host_link.pump();
    client_session.pump();
    clock.advance_ns(5'000'000ULL);
    if (host_link.state() == SessionState::Streaming) {
      break;
    }
  }
  CHECK(host_link.state() == SessionState::Streaming);
  const auto [peer_w, peer_h] = host_link.peer_max_resolution();
  CHECK(peer_w == 2800U && peer_h == 1840U);

  host_link.stop();
  client_session.stop();
}

void test_windows_multifinger_gestures_all_modes_and_stabilization() {
  using namespace deskmate::protocol;
  using namespace deskmate::windows;

  auto make_mt_n = [](InputKind kind, std::uint8_t id, float x, float y,
                      bool commit, std::uint8_t count) {
    InputEvent ev{};
    ev.kind = kind;
    ev.pointer_id = id;
    ev.x = x;
    ev.y = y;
    ev.flags = static_cast<std::uint16_t>(
        kInputFlagMultiTouchFrame | kInputFlagPrimaryButton |
        (commit ? kInputFlagFrameCommit : 0U) |
        ((static_cast<std::uint16_t>(count) << kInputFlagContactCountShift) &
         kInputFlagContactCountMask));
    return ev;
  };

  // 1. NativeTouch: 3-finger & 4-finger swipe calls reset_native_touch()
  //    and triggers TaskView / PreviousDesktop with zero ghost touches on lift.
  {
    MockTouchSink sink;
    sink.native_available = true;
    InputInjector inj({0, 0, 1920, 1080}, &sink, TouchInputMode::NativeTouch);

    // 1 finger lands first (dispatched to native_frames), then 2nd & 3rd land
    // -> must call reset_native_touch() to clear active PT_TOUCH before TaskView.
    CHECK(inj.inject(make_mt_n(InputKind::TouchDown, 0, 0.3F, 0.6F, true, 1), 0.99));
    CHECK(sink.native_frames.size() == 1U);
    CHECK(inj.inject(make_mt_n(InputKind::TouchDown, 1, 0.5F, 0.6F, false, 3), 1.00));
    CHECK(inj.inject(make_mt_n(InputKind::TouchDown, 2, 0.7F, 0.6F, true, 3), 1.00));
    CHECK(sink.native_reset_called);
    CHECK(inj.inject(make_mt_n(InputKind::TouchMove, 0, 0.3F, 0.35F, false, 3), 1.06));
    CHECK(inj.inject(make_mt_n(InputKind::TouchMove, 1, 0.5F, 0.35F, false, 3), 1.06));
    CHECK(inj.inject(make_mt_n(InputKind::TouchMove, 2, 0.7F, 0.35F, true, 3), 1.06));
    CHECK(sink.shortcuts.size() == 1U);
    CHECK(sink.shortcuts[0] == ShortcutKey::TaskView);

    const std::size_t native_before_lift = sink.native_frames.size();
    CHECK(inj.inject(make_mt_n(InputKind::TouchUp, 0, 0.3F, 0.35F, true, 2), 1.08));
    CHECK(inj.inject(make_mt_n(InputKind::TouchUp, 1, 0.5F, 0.35F, true, 1), 1.10));
    CHECK(inj.inject(make_mt_n(InputKind::TouchUp, 2, 0.7F, 0.35F, true, 0), 1.12));
    CHECK(sink.native_frames.size() == native_before_lift);
    CHECK(sink.mouse_events.empty());

    sink.shortcuts.clear();
    CHECK(inj.inject(make_mt_n(InputKind::TouchDown, 0, 0.2F, 0.5F, false, 4), 2.00));
    CHECK(inj.inject(make_mt_n(InputKind::TouchDown, 1, 0.35F, 0.5F, false, 4), 2.00));
    CHECK(inj.inject(make_mt_n(InputKind::TouchDown, 2, 0.5F, 0.5F, false, 4), 2.00));
    CHECK(inj.inject(make_mt_n(InputKind::TouchDown, 3, 0.65F, 0.5F, true, 4), 2.00));
    CHECK(inj.inject(make_mt_n(InputKind::TouchMove, 0, 0.45F, 0.5F, false, 4), 2.05));
    CHECK(inj.inject(make_mt_n(InputKind::TouchMove, 1, 0.60F, 0.5F, false, 4), 2.05));
    CHECK(inj.inject(make_mt_n(InputKind::TouchMove, 2, 0.75F, 0.5F, false, 4), 2.05));
    CHECK(inj.inject(make_mt_n(InputKind::TouchMove, 3, 0.90F, 0.5F, true, 4), 2.05));
    CHECK(sink.shortcuts.size() == 1U);
    CHECK(sink.shortcuts[0] == ShortcutKey::PrevDesktop);
    CHECK(inj.inject(make_mt_n(InputKind::TouchCancel, 0, 0.0F, 0.0F, true, 0), 2.08));
  }

  // 2. SingleTouchOnly: active single-finger drag is cleanly released when 3
  //    fingers land, then swipe down triggers ShowDesktop.
  {
    MockTouchSink sink;
    InputInjector inj({0, 0, 1920, 1080}, &sink,
                      TouchInputMode::SingleTouchOnly);
    CHECK(inj.inject(make_mt_n(InputKind::TouchDown, 0, 0.3F, 0.3F, true, 1), 1.00));
    CHECK(inj.primary_down());
    CHECK(inj.inject(make_mt_n(InputKind::TouchDown, 1, 0.5F, 0.3F, false, 3), 1.02));
    CHECK(inj.inject(make_mt_n(InputKind::TouchDown, 2, 0.7F, 0.3F, true, 3), 1.02));
    CHECK(!inj.primary_down());
    CHECK(inj.inject(make_mt_n(InputKind::TouchMove, 0, 0.3F, 0.6F, false, 3), 1.08));
    CHECK(inj.inject(make_mt_n(InputKind::TouchMove, 1, 0.5F, 0.6F, false, 3), 1.08));
    CHECK(inj.inject(make_mt_n(InputKind::TouchMove, 2, 0.7F, 0.6F, true, 3), 1.08));
    CHECK(sink.shortcuts.size() == 1U);
    CHECK(sink.shortcuts[0] == ShortcutKey::ShowDesktop);
    CHECK(inj.inject(make_mt_n(InputKind::TouchCancel, 0, 0.0F, 0.0F, true, 0), 1.10));
  }

  // 3. VirtualTrackpad display mode: 4-finger mode triggers TaskView cleanly.
  {
    MockTouchSink sink;
    InputInjector inj({0, 0, 1920, 1080}, &sink,
                      TouchInputMode::VirtualTrackpad);
    inj.set_multi_finger_gesture_mode(MultiFingerGestureMode::FourFingers);
    CHECK(inj.inject(make_mt_n(InputKind::TouchDown, 0, 0.2F, 0.6F, false, 4), 1.00));
    CHECK(inj.inject(make_mt_n(InputKind::TouchDown, 1, 0.4F, 0.6F, false, 4), 1.00));
    CHECK(inj.inject(make_mt_n(InputKind::TouchDown, 2, 0.6F, 0.6F, false, 4), 1.00));
    CHECK(inj.inject(make_mt_n(InputKind::TouchDown, 3, 0.8F, 0.6F, true, 4), 1.00));
    CHECK(inj.inject(make_mt_n(InputKind::TouchMove, 0, 0.2F, 0.35F, false, 4), 1.06));
    CHECK(inj.inject(make_mt_n(InputKind::TouchMove, 1, 0.4F, 0.35F, false, 4), 1.06));
    CHECK(inj.inject(make_mt_n(InputKind::TouchMove, 2, 0.6F, 0.35F, false, 4), 1.06));
    CHECK(inj.inject(make_mt_n(InputKind::TouchMove, 3, 0.8F, 0.35F, true, 4), 1.06));
    CHECK(sink.shortcuts.size() == 1U);
    CHECK(sink.shortcuts[0] == ShortcutKey::TaskView);
    CHECK(inj.inject(make_mt_n(InputKind::TouchCancel, 0, 0.0F, 0.0F, true, 0), 1.10));
  }

  // 4. GameTouch: default-off blocks 3/4-finger OS shortcuts; opt-on enables them.
  {
    MockTouchSink sink;
    InputInjector inj({0, 0, 1920, 1080}, &sink, TouchInputMode::GameTouch);
    CHECK(!inj.game_touch_multi_finger_gestures());
    CHECK(inj.inject(make_mt_n(InputKind::TouchDown, 0, 0.3F, 0.6F, false, 3), 1.00));
    CHECK(inj.inject(make_mt_n(InputKind::TouchDown, 1, 0.5F, 0.6F, false, 3), 1.00));
    CHECK(inj.inject(make_mt_n(InputKind::TouchDown, 2, 0.7F, 0.6F, true, 3), 1.00));
    CHECK(inj.inject(make_mt_n(InputKind::TouchMove, 0, 0.3F, 0.3F, false, 3), 1.06));
    CHECK(inj.inject(make_mt_n(InputKind::TouchMove, 1, 0.5F, 0.3F, false, 3), 1.06));
    CHECK(inj.inject(make_mt_n(InputKind::TouchMove, 2, 0.7F, 0.3F, true, 3), 1.06));
    CHECK(sink.shortcuts.empty());
    CHECK(inj.inject(make_mt_n(InputKind::TouchCancel, 0, 0.0F, 0.0F, true, 0), 1.08));

    inj.set_game_touch_multi_finger_gestures(true);
    CHECK(inj.game_touch_multi_finger_gestures());
    CHECK(inj.inject(make_mt_n(InputKind::TouchDown, 0, 0.3F, 0.6F, false, 3), 2.00));
    CHECK(inj.inject(make_mt_n(InputKind::TouchDown, 1, 0.5F, 0.6F, false, 3), 2.00));
    CHECK(inj.inject(make_mt_n(InputKind::TouchDown, 2, 0.7F, 0.6F, true, 3), 2.00));
    CHECK(inj.inject(make_mt_n(InputKind::TouchMove, 0, 0.3F, 0.3F, false, 3), 2.06));
    CHECK(inj.inject(make_mt_n(InputKind::TouchMove, 1, 0.5F, 0.3F, false, 3), 2.06));
    CHECK(inj.inject(make_mt_n(InputKind::TouchMove, 2, 0.7F, 0.3F, true, 3), 2.06));
    CHECK(sink.shortcuts.size() == 1U);
    CHECK(sink.shortcuts[0] == ShortcutKey::TaskView);
    CHECK(inj.inject(make_mt_n(InputKind::TouchCancel, 0, 0.0F, 0.0F, true, 0), 2.08));

    // Pending GameTouch left-click release (< 28ms window) must flush LeftUp
    // immediately before entering 3-finger swipe / TaskView.
    sink.mouse_events.clear();
    sink.shortcuts.clear();
    CHECK(inj.inject(make_mt_n(InputKind::TouchDown, 0, 0.5F, 0.5F, true, 1), 3.000));
    CHECK(inj.inject(make_mt_n(InputKind::TouchUp, 0, 0.5F, 0.5F, true, 0), 3.008));
    CHECK(inj.primary_down());
    CHECK(inj.has_pending_release());
    CHECK(!sink.mouse_events.empty() &&
          sink.mouse_events.back().first == MouseActionKind::LeftDown);
    // 15ms later (< 28ms min-hold window, no tick() yet): land 3 fingers.
    CHECK(inj.inject(make_mt_n(InputKind::TouchDown, 0, 0.3F, 0.6F, false, 3), 3.023));
    CHECK(inj.inject(make_mt_n(InputKind::TouchDown, 1, 0.5F, 0.6F, false, 3), 3.023));
    CHECK(inj.inject(make_mt_n(InputKind::TouchDown, 2, 0.7F, 0.6F, true, 3), 3.023));
    CHECK(!inj.primary_down());
    CHECK(!inj.has_pending_release());
    CHECK(!sink.mouse_events.empty() &&
          sink.mouse_events.back().first == MouseActionKind::LeftUp);
    CHECK(sink.shortcuts.empty());
    CHECK(inj.inject(make_mt_n(InputKind::TouchMove, 0, 0.3F, 0.3F, false, 3), 3.080));
    CHECK(inj.inject(make_mt_n(InputKind::TouchMove, 1, 0.5F, 0.3F, false, 3), 3.080));
    CHECK(inj.inject(make_mt_n(InputKind::TouchMove, 2, 0.7F, 0.3F, true, 3), 3.080));
    CHECK(sink.shortcuts.size() == 1U);
    CHECK(sink.shortcuts[0] == ShortcutKey::TaskView);
    CHECK(inj.inject(make_mt_n(InputKind::TouchCancel, 0, 0.0F, 0.0F, true, 0), 3.100));

    // Pending GameTouch two-finger right-click release (< 32ms window) must flush
    // RightUp immediately before entering 3-finger swipe / TaskView.
    sink.mouse_events.clear();
    sink.shortcuts.clear();
    CHECK(inj.inject(make_mt_n(InputKind::TouchDown, 0, 0.4F, 0.5F, false, 2), 4.000));
    CHECK(inj.inject(make_mt_n(InputKind::TouchDown, 1, 0.6F, 0.5F, true, 2), 4.000));
    CHECK(inj.inject(make_mt_n(InputKind::TouchUp, 0, 0.4F, 0.5F, false, 1), 4.040));
    CHECK(inj.inject(make_mt_n(InputKind::TouchUp, 1, 0.6F, 0.5F, true, 0), 4.040));
    CHECK(inj.has_pending_release());
    CHECK(!sink.mouse_events.empty() &&
          sink.mouse_events.back().first == MouseActionKind::RightDown);
    // 15ms later (< 32ms right-click hold window, no tick() yet): land 3 fingers.
    CHECK(inj.inject(make_mt_n(InputKind::TouchDown, 0, 0.3F, 0.6F, false, 3), 4.055));
    CHECK(inj.inject(make_mt_n(InputKind::TouchDown, 1, 0.5F, 0.6F, false, 3), 4.055));
    CHECK(inj.inject(make_mt_n(InputKind::TouchDown, 2, 0.7F, 0.6F, true, 3), 4.055));
    CHECK(!inj.has_pending_release());
    CHECK(!sink.mouse_events.empty() &&
          sink.mouse_events.back().first == MouseActionKind::RightUp);
    CHECK(sink.shortcuts.empty());
    CHECK(inj.inject(make_mt_n(InputKind::TouchMove, 0, 0.3F, 0.3F, false, 3), 4.110));
    CHECK(inj.inject(make_mt_n(InputKind::TouchMove, 1, 0.5F, 0.3F, false, 3), 4.110));
    CHECK(inj.inject(make_mt_n(InputKind::TouchMove, 2, 0.7F, 0.3F, true, 3), 4.110));
    CHECK(sink.shortcuts.size() == 1U);
    CHECK(sink.shortcuts[0] == ShortcutKey::TaskView);
    CHECK(inj.inject(make_mt_n(InputKind::TouchCancel, 0, 0.0F, 0.0F, true, 0), 4.130));
  }

  // 5. TrackpadEngine 45ms stabilization window (3-finger drag + 4-finger TaskView):
  //    3 fingers land + move at 15ms -> ZERO LeftDown; 4th finger lands at 25ms
  //    + swipe up -> TaskView with zero drag. Then 3 fingers staying past 50ms
  //    starts smooth 3-finger drag and releases LeftUp on lift.
  {
    MockTouchSink sink;
    InputInjector inj({0, 0, 1920, 1080}, &sink);
    inj.set_multi_finger_gesture_mode(MultiFingerGestureMode::FourFingers);
    CHECK(inj.inject(make_tp(InputKind::TouchDown, 1, 0.3F, 0.6F, 1'000'000, false, 3), 1.000));
    CHECK(inj.inject(make_tp(InputKind::TouchDown, 2, 0.5F, 0.6F, 1'000'000, false, 3), 1.000));
    CHECK(inj.inject(make_tp(InputKind::TouchDown, 3, 0.7F, 0.6F, 1'000'000, true, 3), 1.000));
    CHECK(inj.inject(make_tp(InputKind::TouchMove, 1, 0.32F, 0.58F, 1'015'000, false, 3), 1.015));
    CHECK(inj.inject(make_tp(InputKind::TouchMove, 2, 0.52F, 0.58F, 1'015'000, false, 3), 1.015));
    CHECK(inj.inject(make_tp(InputKind::TouchMove, 3, 0.72F, 0.58F, 1'015'000, true, 3), 1.015));
    CHECK(sink.button_events.empty());
    CHECK(inj.inject(make_tp(InputKind::TouchDown, 4, 0.85F, 0.58F, 1'025'000, true, 4), 1.025));
    CHECK(inj.inject(make_tp(InputKind::TouchMove, 1, 0.32F, 0.28F, 1'055'000, false, 4), 1.055));
    CHECK(inj.inject(make_tp(InputKind::TouchMove, 2, 0.52F, 0.28F, 1'055'000, false, 4), 1.055));
    CHECK(inj.inject(make_tp(InputKind::TouchMove, 3, 0.72F, 0.28F, 1'055'000, false, 4), 1.055));
    CHECK(inj.inject(make_tp(InputKind::TouchMove, 4, 0.85F, 0.28F, 1'055'000, true, 4), 1.055));
    CHECK(sink.button_events.empty());
    CHECK(sink.shortcuts.size() == 1U);
    CHECK(sink.shortcuts[0] == ShortcutKey::TaskView);
    CHECK(inj.inject(make_tp(InputKind::TouchCancel, 1, 0.0F, 0.0F, 1'080'000, true, 0), 1.080));

    sink.button_events.clear();
    sink.relative_moves.clear();
    sink.shortcuts.clear();
    CHECK(inj.inject(make_tp(InputKind::TouchDown, 1, 0.3F, 0.5F, 2'000'000, false, 3), 2.000));
    CHECK(inj.inject(make_tp(InputKind::TouchDown, 2, 0.5F, 0.5F, 2'000'000, false, 3), 2.000));
    CHECK(inj.inject(make_tp(InputKind::TouchDown, 3, 0.7F, 0.5F, 2'000'000, true, 3), 2.000));
    CHECK(inj.inject(make_tp(InputKind::TouchMove, 1, 0.35F, 0.5F, 2'060'000, false, 3), 2.060));
    CHECK(inj.inject(make_tp(InputKind::TouchMove, 2, 0.55F, 0.5F, 2'060'000, false, 3), 2.060));
    CHECK(inj.inject(make_tp(InputKind::TouchMove, 3, 0.75F, 0.5F, 2'060'000, true, 3), 2.060));
    CHECK(sink.shortcuts.empty());
    CHECK(sink.button_events.size() == 1U);
    CHECK(sink.button_events[0].first == MouseButtonKind::Left &&
          sink.button_events[0].second == true);
    CHECK(!sink.relative_moves.empty());
    CHECK(inj.inject(make_tp(InputKind::TouchUp, 1, 0.35F, 0.5F, 2'080'000, false, 2), 2.080));
    CHECK(inj.inject(make_tp(InputKind::TouchUp, 2, 0.55F, 0.5F, 2'080'000, false, 1), 2.080));
    CHECK(inj.inject(make_tp(InputKind::TouchUp, 3, 0.75F, 0.5F, 2'080'000, true, 0), 2.080));
    CHECK(sink.button_events.size() == 2U);
    CHECK(sink.button_events[1].first == MouseButtonKind::Left &&
          sink.button_events[1].second == false);
  }

  // 6. DrawingTablet mode suppresses 3/4-finger OS shortcuts on TrackpadSurface.
  {
    MockTouchSink sink;
    InputInjector inj({0, 0, 1920, 1080}, &sink);
    inj.set_drawing_tablet_mode(true);
    CHECK(inj.inject(make_tp(InputKind::TouchDown, 1, 0.3F, 0.7F, 3'000'000, false, 3), 3.00));
    CHECK(inj.inject(make_tp(InputKind::TouchDown, 2, 0.5F, 0.7F, 3'000'000, false, 3), 3.00));
    CHECK(inj.inject(make_tp(InputKind::TouchDown, 3, 0.7F, 0.7F, 3'000'000, true, 3), 3.00));
    CHECK(inj.inject(make_tp(InputKind::TouchMove, 1, 0.3F, 0.3F, 3'050'000, false, 3), 3.05));
    CHECK(inj.inject(make_tp(InputKind::TouchMove, 2, 0.5F, 0.3F, 3'050'000, false, 3), 3.05));
    CHECK(inj.inject(make_tp(InputKind::TouchMove, 3, 0.7F, 0.3F, 3'050'000, true, 3), 3.05));
    CHECK(sink.shortcuts.empty());
    CHECK(inj.inject(make_tp(InputKind::TouchCancel, 1, 0.0F, 0.0F, 3'060'000, true, 0), 3.06));
  }

  // 6b. Three-finger tap (= middle click):
  //     - MultiFingerGestureRouter disabled by default, fires on simultaneous
  //       and staggered 3->2->1->0 lifts when enabled, respects in_cooldown()
  //       and 320ms duration limit.
  //     - TrackpadEngine emits Middle down+up on simultaneous and staggered
  //       3->2->1->0 lifts, and suppresses when suppress_taps is enabled.
  //     - InputInjector enables 3-finger tap in VirtualTrackpad mode only
  //       (NOT in CompatibleGestures / NativeTouch direct touch modes).
  {
    // Router disabled by default.
    MultiFingerGestureRouter disabled_router;
    CHECK(!disabled_router.config().enable_three_finger_tap);
    CHECK(disabled_router.update(3, 0.5F, 0.5F, 200.0, 120.0, 1.000).action ==
          MultiFingerActionKind::None);
    CHECK(disabled_router.update(0, 0.0F, 0.0F, 200.0, 120.0, 1.080).action ==
          MultiFingerActionKind::None);

    // Router enabled: simultaneous 3->0.
    MultiFingerGestureConfig tap_cfg{};
    tap_cfg.enable_three_finger_tap = true;
    MultiFingerGestureRouter router(tap_cfg);
    CHECK(router.update(3, 0.5F, 0.5F, 200.0, 120.0, 1.000).action ==
          MultiFingerActionKind::None);
    CHECK(router.active());
    CHECK(router.update(0, 0.0F, 0.0F, 200.0, 120.0, 1.080).action ==
          MultiFingerActionKind::ThreeFingerTap);
    CHECK(!router.active());
    CHECK(!router.in_cooldown());

    // Router enabled: staggered 3->2->1->0 within 320ms.
    CHECK(router.update(3, 0.5F, 0.5F, 200.0, 120.0, 2.000).action ==
          MultiFingerActionKind::None);
    const auto drop2 = router.end_or_drop(2);
    CHECK(drop2.action == MultiFingerActionKind::CooldownOnly);
    CHECK(drop2.entered_cooldown);
    CHECK(router.in_cooldown());
    CHECK(router.end_or_drop(1).action == MultiFingerActionKind::None);
    CHECK(router.in_cooldown());
    CHECK(router.update(0, 0.0F, 0.0F, 200.0, 120.0, 2.120).action ==
          MultiFingerActionKind::ThreeFingerTap);
    CHECK(!router.in_cooldown());

    // Router enabled: staggered lift exceeding 320ms must NOT fire tap.
    CHECK(router.update(3, 0.5F, 0.5F, 200.0, 120.0, 3.000).action ==
          MultiFingerActionKind::None);
    CHECK(router.end_or_drop(2).entered_cooldown);
    CHECK(router.in_cooldown());
    CHECK(router.update(0, 0.0F, 0.0F, 200.0, 120.0, 3.450).action ==
          MultiFingerActionKind::None);
    CHECK(!router.in_cooldown());
  }
  {
    MockTouchSink sink;
    TrackpadEngine engine(&sink);
    // Simultaneous 3->0 tap on TrackpadEngine -> Middle click.
    CHECK(engine.process_event(make_tp(InputKind::TouchDown, 1, 0.3F, 0.5F, 1'000'000, false, 3), 1.000));
    CHECK(engine.process_event(make_tp(InputKind::TouchDown, 2, 0.5F, 0.5F, 1'000'000, false, 3), 1.000));
    CHECK(engine.process_event(make_tp(InputKind::TouchDown, 3, 0.7F, 0.5F, 1'000'000, true, 3), 1.000));
    CHECK(engine.process_event(make_tp(InputKind::TouchUp, 1, 0.3F, 0.5F, 1'080'000, false, 0), 1.080));
    CHECK(engine.process_event(make_tp(InputKind::TouchUp, 2, 0.5F, 0.5F, 1'080'000, false, 0), 1.080));
    CHECK(engine.process_event(make_tp(InputKind::TouchUp, 3, 0.7F, 0.5F, 1'080'000, true, 0), 1.080));
    CHECK(sink.button_events.size() == 2U);
    CHECK(sink.button_events[0].first == MouseButtonKind::Middle &&
          sink.button_events[0].second == true);
    CHECK(sink.button_events[1].first == MouseButtonKind::Middle &&
          sink.button_events[1].second == false);
    CHECK(sink.shortcuts.empty());

    // Staggered 3->2->1->0 tap on TrackpadEngine -> Middle click.
    sink.button_events.clear();
    CHECK(engine.process_event(make_tp(InputKind::TouchDown, 1, 0.3F, 0.5F, 2'000'000, false, 3), 2.000));
    CHECK(engine.process_event(make_tp(InputKind::TouchDown, 2, 0.5F, 0.5F, 2'000'000, false, 3), 2.000));
    CHECK(engine.process_event(make_tp(InputKind::TouchDown, 3, 0.7F, 0.5F, 2'000'000, true, 3), 2.000));
    CHECK(engine.process_event(make_tp(InputKind::TouchUp, 1, 0.3F, 0.5F, 2'040'000, true, 2), 2.040));
    CHECK(sink.button_events.empty());
    CHECK(engine.process_event(make_tp(InputKind::TouchUp, 2, 0.5F, 0.5F, 2'070'000, true, 1), 2.070));
    CHECK(sink.button_events.empty());
    CHECK(engine.process_event(make_tp(InputKind::TouchUp, 3, 0.7F, 0.5F, 2'100'000, true, 0), 2.100));
    CHECK(sink.button_events.size() == 2U);
    CHECK(sink.button_events[0].first == MouseButtonKind::Middle &&
          sink.button_events[0].second == true);
    CHECK(sink.button_events[1].first == MouseButtonKind::Middle &&
          sink.button_events[1].second == false);
    CHECK(sink.shortcuts.empty());

    // Suppressed in drawing tablet mode -> NO middle click.
    sink.button_events.clear();
    engine.set_suppress_taps(true);
    CHECK(engine.process_event(make_tp(InputKind::TouchDown, 1, 0.3F, 0.5F, 3'000'000, false, 3), 3.000));
    CHECK(engine.process_event(make_tp(InputKind::TouchDown, 2, 0.5F, 0.5F, 3'000'000, false, 3), 3.000));
    CHECK(engine.process_event(make_tp(InputKind::TouchDown, 3, 0.7F, 0.5F, 3'000'000, true, 3), 3.000));
    CHECK(engine.process_event(make_tp(InputKind::TouchUp, 1, 0.3F, 0.5F, 3'060'000, false, 0), 3.060));
    CHECK(engine.process_event(make_tp(InputKind::TouchUp, 2, 0.5F, 0.5F, 3'060'000, false, 0), 3.060));
    CHECK(engine.process_event(make_tp(InputKind::TouchUp, 3, 0.7F, 0.5F, 3'060'000, true, 0), 3.060));
    CHECK(sink.button_events.empty());
  }
  {
    // VirtualTrackpad mode (display trackpad) emits Middle click on 3->2->1->0.
    MockTouchSink sink;
    InputInjector inj({0, 0, 1920, 1080}, &sink, TouchInputMode::VirtualTrackpad);
    CHECK(inj.inject(make_mt_n(InputKind::TouchDown, 1, 0.3F, 0.5F, false, 3), 1.000));
    CHECK(inj.inject(make_mt_n(InputKind::TouchDown, 2, 0.5F, 0.5F, false, 3), 1.000));
    CHECK(inj.inject(make_mt_n(InputKind::TouchDown, 3, 0.7F, 0.5F, true, 3), 1.000));
    CHECK(inj.inject(make_mt_n(InputKind::TouchUp, 1, 0.3F, 0.5F, true, 2), 1.040));
    CHECK(inj.inject(make_mt_n(InputKind::TouchUp, 2, 0.5F, 0.5F, true, 1), 1.070));
    CHECK(inj.inject(make_mt_n(InputKind::TouchUp, 3, 0.7F, 0.5F, true, 0), 1.100));
    CHECK(sink.button_events.size() == 2U);
    CHECK(sink.button_events[0].first == MouseButtonKind::Middle &&
          sink.button_events[0].second == true);
    CHECK(sink.button_events[1].first == MouseButtonKind::Middle &&
          sink.button_events[1].second == false);
  }
  {
    // Direct touchscreen modes (CompatibleGestures & NativeTouch) must NOT
    // emit middle click on 3-finger tap.
    for (const TouchInputMode mode :
         {TouchInputMode::CompatibleGestures, TouchInputMode::NativeTouch}) {
      MockTouchSink sink;
      sink.native_available = (mode == TouchInputMode::NativeTouch);
      InputInjector inj({0, 0, 1920, 1080}, &sink, mode);
      CHECK(inj.inject(make_mt_n(InputKind::TouchDown, 1, 0.3F, 0.5F, false, 3), 1.000));
      CHECK(inj.inject(make_mt_n(InputKind::TouchDown, 2, 0.5F, 0.5F, false, 3), 1.000));
      CHECK(inj.inject(make_mt_n(InputKind::TouchDown, 3, 0.7F, 0.5F, true, 3), 1.000));
      CHECK(inj.inject(make_mt_n(InputKind::TouchUp, 1, 0.3F, 0.5F, true, 2), 1.040));
      CHECK(inj.inject(make_mt_n(InputKind::TouchUp, 2, 0.5F, 0.5F, true, 1), 1.070));
      CHECK(inj.inject(make_mt_n(InputKind::TouchUp, 3, 0.7F, 0.5F, true, 0), 1.100));
      for (const auto& [btn, down] : sink.button_events) {
        (void)down;
        CHECK(btn != MouseButtonKind::Middle);
      }
      for (const auto& [act, pt] : sink.mouse_events) {
        (void)pt;
        CHECK(act != MouseActionKind::MiddleDown &&
              act != MouseActionKind::MiddleUp);
      }
    }
  }

  // 7. SettingsStore JSON round-trip for multi_finger_gesture_mode &
  //    game_touch_multi_finger_gestures.
  {
    const std::string tmp =
        (std::filesystem::temp_directory_path() /
         "deskmate_multifinger_prefs_test.json")
            .string();
    std::error_code ec;
    std::filesystem::remove(tmp, ec);
    {
      SettingsStore store(tmp);
      CHECK(store.prefs().multi_finger_gesture_mode ==
            MultiFingerGestureMode::ThreeOrFourFingers);
      CHECK(!store.prefs().game_touch_multi_finger_gestures);
      store.prefs().multi_finger_gesture_mode =
          MultiFingerGestureMode::FourFingers;
      store.prefs().game_touch_multi_finger_gestures = true;
      CHECK(store.save());
    }
    {
      SettingsStore reloaded(tmp);
      CHECK(reloaded.prefs().multi_finger_gesture_mode ==
            MultiFingerGestureMode::FourFingers);
      CHECK(reloaded.prefs().game_touch_multi_finger_gestures);
    }
    std::filesystem::remove(tmp, ec);
  }
}

void test_windows_lan_preferences_and_usb_first_arbiter() {
  using deskmate::windows::SettingsStore;
  const auto tmp_dir =
      std::filesystem::temp_directory_path() / "deskmate_win_lan_test";
  std::error_code ec;
  std::filesystem::create_directories(tmp_dir, ec);
  const auto settings_file = (tmp_dir / "settings.json").string();
  std::filesystem::remove(settings_file, ec);

  {
    SettingsStore store(settings_file);
    store.prefs().lan_service_enabled = false;
    store.prefs().lan_tcp_port = 19920;
    store.prefs().lan_transport_preference = "lan_only";
    CHECK(store.save());
  }
  {
    SettingsStore reloaded(settings_file);
    CHECK(reloaded.load());
    CHECK(!reloaded.prefs().lan_service_enabled);
    CHECK(reloaded.prefs().lan_tcp_port == 19920);
    CHECK(reloaded.prefs().lan_transport_preference == "lan_only");
  }
  std::filesystem::remove_all(tmp_dir, ec);

  // Verify Windows USB (AoaIdentity) and LAN (LanPeerIdentity) resolve to the
  // same normalized arbiter_key for the same physical device and trigger
  // SwitchLanToUsb / SwitchUsbToLan transitions.
  deskmate::platform::AoaIdentity aoa_id;
  aoa_id.manufacturer = "Samsung";
  aoa_id.product = "Galaxy Tab S9";
  aoa_id.serial = "SN-WIN-ARB-01";

  deskmate::lan::LanPeerIdentity lan_peer;
  lan_peer.device_name = "galaxy-tab_s9";
  lan_peer.fingerprint = "0123456789abcdef";

  const std::string usb_key = deskmate::windows::resolve_usb_arbiter_key(aoa_id);
  const std::string lan_key =
      deskmate::windows::resolve_lan_arbiter_key(lan_peer, "192.168.1.42");
  CHECK(!usb_key.empty());
  CHECK(usb_key == lan_key);

  deskmate::lan::DeviceTransportArbiter arbiter;
  CHECK(arbiter.on_lan_connected(lan_key) ==
        deskmate::lan::ArbiterAction::ActivateLan);
  CHECK(!arbiter.is_lan_silenced(lan_key));
  CHECK(arbiter.on_usb_connected(usb_key) ==
        deskmate::lan::ArbiterAction::SwitchLanToUsb);
  CHECK(arbiter.is_lan_silenced(lan_key));
  CHECK(arbiter.on_usb_disconnected(usb_key, true) ==
        deskmate::lan::ArbiterAction::SwitchUsbToLan);
  CHECK(!arbiter.is_lan_silenced(lan_key));
}

#ifndef _WIN32
void test_windows_same_model_usb_and_lan_devices_stay_independent() {
  using namespace deskmate::windows;
  using namespace deskmate::protocol;
  using Access = HostControllerDisplayTestAccess;

  class TabletSession final : public LinkSession {
   public:
    explicit TabletSession(std::uint64_t id) : id_(id) {}
    std::uint64_t id() const override { return id_; }
    const deskmate::platform::AoaIdentity& identity() const override {
      return identity_;
    }
    SessionState state() const override { return SessionState::Streaming; }
    std::string negotiated_summary() const override { return "HEVC 2560x1600@120"; }
    LinkStats stats() const override { return {}; }
    void submit_video(std::vector<std::uint8_t>, std::uint64_t, bool) override {}
    std::vector<InputEvent> take_input() override { return {}; }
    std::uint32_t take_keyframe_request() override { return 0; }
    bool capture_requested() const override { return true; }
    bool input_requested() const override { return true; }
    std::optional<StreamProfile> negotiated_profile() const override {
      StreamProfile profile{};
      profile.resolution = {2560, 1600, 120};
      profile.encoder = VideoEncoder::Hevc;
      return profile;
    }
    ClientPlatform peer_platform() const override { return ClientPlatform::Android; }
    void set_lan_silenced(bool silenced) override { silenced_ = silenced; }
    bool is_lan_silenced() const override { return silenced_; }
    void pump() override {}
    void stop() override {}

   private:
    std::uint64_t id_;
    deskmate::platform::AoaIdentity identity_;
    bool silenced_{false};
  };

  HostController controller;
  auto usb = std::make_shared<Access::Channel>();
  usb->link_id = 1;
  usb->device_id = "usb:tablet-a";
  usb->identity.serial = "tablet-a";
  usb->device_name = "USB Device";
  usb->arbiter_key = resolve_usb_arbiter_key(usb->identity, usb->device_name);
  usb->session = std::make_shared<TabletSession>(usb->link_id);
  usb->arbiter_peer_platform = usb->session->peer_platform();
  Access::add(controller, usb);

  auto lan = std::make_shared<Access::Channel>();
  lan->link_id = 2;
  lan->is_lan = true;
  lan->device_id = "lan:tablet-b";
  lan->lan_fingerprint = "tablet-b";
  lan->device_name = "Samsung Galaxy Tab S9";
  deskmate::lan::LanPeerIdentity peer{};
  peer.fingerprint = lan->lan_fingerprint;
  peer.device_name = lan->device_name;
  lan->arbiter_key = resolve_lan_arbiter_key(peer);
  lan->session = std::make_shared<TabletSession>(lan->link_id);
  lan->arbiter_peer_platform = lan->session->peer_platform();
  Access::add(controller, lan);

  // Distinct tablets on different transports must both stay active despite
  // matching negotiated display profiles and the generic USB descriptor.
  Access::sync_transports(controller);
  CHECK(usb->arbiter_key != lan->arbiter_key);
  CHECK(!usb->session->is_lan_silenced());
  CHECK(!lan->session->is_lan_silenced());

  // A specific matching alias still enables same-device arbitration.
  usb->device_name = "Samsung Galaxy Tab";
  Access::sync_transports(controller);
  CHECK(usb->arbiter_key == lan->arbiter_key);
  CHECK(!usb->session->is_lan_silenced());
  CHECK(lan->session->is_lan_silenced());
}
#endif

void test_windows_oink_palette_accents_and_ui_prefs_roundtrip() {
  using namespace deskmate::windows;

  // 1. Theme mode & accent preset normalization.
  CHECK(normalize_theme_mode("light") == "light");
  CHECK(normalize_theme_mode("DARK") == "dark");
  CHECK(normalize_theme_mode("system") == "system");
  CHECK(normalize_theme_mode("bogus") == "system");

  CHECK(normalize_accent_preset("amber") == "amber");
  CHECK(normalize_accent_preset("PINK") == "pink");
  CHECK(normalize_accent_preset("blue") == "blue");
  CHECK(normalize_accent_preset("teal") == "teal");
  CHECK(normalize_accent_preset("violet") == "violet");
  CHECK(normalize_accent_preset("orange") == "orange");
  CHECK(normalize_accent_preset("custom") == "custom");
  CHECK(normalize_accent_preset("unknown") == "amber");

  // 2. 6 Oink accent presets + custom #RRGGBB WCAG luminance.
  const auto& presets = oink_accent_presets();
  CHECK(presets.size() == 6U);
  CHECK(presets[0].id == "amber" && presets[0].hex == "#F5B82E");
  CHECK(presets[1].id == "pink" && presets[1].hex == "#FF6B8E");
  CHECK(presets[2].id == "blue" && presets[2].hex == "#2E7BFF");
  CHECK(presets[3].id == "teal" && presets[3].hex == "#0D9488");
  CHECK(presets[4].id == "violet" && presets[4].hex == "#8B5CF6");
  CHECK(presets[5].id == "orange" && presets[5].hex == "#FF7A2F");

  const auto amber = resolve_oink_accent("amber", "#123456");
  CHECK(amber.preset_id == "amber");
  CHECK(amber.hex == "#F5B82E");
  CHECK(amber.on_accent.r < 0.2f);  // dark text on bright amber

  const auto blue = resolve_oink_accent("blue", "#123456");
  CHECK(blue.preset_id == "blue");
  CHECK(blue.on_accent.r > 0.9f);   // white text on blue

  uint32_t parsed = 0;
  CHECK(parse_hex_rgb("#1a2B3c", &parsed) && parsed == 0x1A2B3CU);
  CHECK(parse_hex_rgb("ff00aa", &parsed) && parsed == 0xFF00AAU);
  CHECK(!parse_hex_rgb("#12345", &parsed));
  CHECK(!parse_hex_rgb("#GGGGGG", &parsed));
  CHECK(normalize_hex_color("  #a1b2c3 ") == "#A1B2C3");
  CHECK(normalize_hex_color("invalid", "#F5B82E") == "#F5B82E");

  const auto custom_light = resolve_oink_accent("custom", "#FFF2A6");
  CHECK(custom_light.preset_id == "custom");
  CHECK(custom_light.hex == "#FFF2A6");
  CHECK(custom_light.on_accent.r < 0.2f);
  CHECK(std::abs(custom_light.accent_soft.a - 0.18f) < 0.01f);

  const auto custom_dark = resolve_oink_accent("custom", "#162A5C");
  CHECK(custom_dark.on_accent.r > 0.9f);

  // 3. Light vs Dark Oink surfaces.
  const auto light = resolve_oink_theme("light", true, "amber", "#F5B82E");
  CHECK(!light.dark);
  CHECK(light.surface.r > 0.99f && light.surface.g > 0.99f && light.surface.b > 0.99f);
  CHECK(light.text.r < 0.15f);

  const auto dark = resolve_oink_theme("dark", false, "violet", "#F5B82E");
  CHECK(dark.dark);
  CHECK(dark.surface.r < 0.15f && dark.surface.b < 0.12f);  // warm charcoal #1B1A18
  CHECK(dark.text.r > 0.9f);
  CHECK(dark.accent.preset_id == "violet");

  const auto sys_dark = resolve_oink_theme("system", true, "teal", "#F5B82E");
  CHECK(sys_dark.dark);

  // 4. SettingsStore persistence for the 7 new Oink UI & perf fields.
  const auto tmp = (std::filesystem::temp_directory_path() /
                    "deskmate_oink_ui_prefs_test.json")
                       .string();
  std::error_code ec;
  std::filesystem::remove(tmp, ec);
  {
    SettingsStore store(tmp);
    CHECK(store.prefs().ui_theme_mode == "system");
    CHECK(store.prefs().ui_accent_preset == "amber");
    CHECK(store.prefs().ui_accent_custom_hex == "#F5B82E");
    CHECK(!store.prefs().ui_reduce_motion);
    CHECK(!store.prefs().ui_sidebar_collapsed);
    CHECK(store.prefs().perf_window_pinned);
    CHECK(!store.prefs().perf_window_compact);
    CHECK(!store.prefs().perf_window_details_expanded);
    CHECK(!store.prefs().perf_window_has_pos);

    store.prefs().ui_theme_mode = "dark";
    store.prefs().ui_accent_preset = "custom";
    store.prefs().ui_accent_custom_hex = "#3A86FF";
    store.prefs().ui_reduce_motion = true;
    store.prefs().ui_sidebar_collapsed = true;
    store.prefs().perf_window_pinned = false;
    store.prefs().perf_window_compact = true;
    store.prefs().perf_window_details_expanded = true;
    store.prefs().perf_window_has_pos = true;
    store.prefs().perf_window_x = 1200;
    store.prefs().perf_window_y = 64;
    CHECK(store.save());
  }
  {
    SettingsStore reloaded(tmp);
    CHECK(reloaded.prefs().ui_theme_mode == "dark");
    CHECK(reloaded.prefs().ui_accent_preset == "custom");
    CHECK(reloaded.prefs().ui_accent_custom_hex == "#3A86FF");
    CHECK(reloaded.prefs().ui_reduce_motion);
    CHECK(reloaded.prefs().ui_sidebar_collapsed);
    CHECK(!reloaded.prefs().perf_window_pinned);
    CHECK(reloaded.prefs().perf_window_compact);
    CHECK(reloaded.prefs().perf_window_details_expanded);
    CHECK(reloaded.prefs().perf_window_has_pos);
    CHECK(reloaded.prefs().perf_window_x == 1200);
    CHECK(reloaded.prefs().perf_window_y == 64);
  }
  // Legacy JSON without new keys still loads defaults safely.
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    out << "{\"allow_input\": true}";
  }
  {
    SettingsStore legacy(tmp);
    CHECK(legacy.prefs().ui_theme_mode == "system");
    CHECK(legacy.prefs().ui_accent_preset == "amber");
    CHECK(legacy.prefs().ui_accent_custom_hex == "#F5B82E");
    CHECK(legacy.prefs().perf_window_pinned);
    CHECK(!legacy.prefs().perf_window_details_expanded);
    CHECK(!legacy.prefs().perf_window_has_pos);
  }
  std::filesystem::remove(tmp, ec);
}

void test_windows_perf_ring_buffer_and_stability_grading() {
  using namespace deskmate::windows;

  PerfRingBuffer ring;
  CHECK(ring.empty());
  CHECK(ring.capacity() == 60U);
  for (int i = 1; i <= 75; ++i) {
    PerfSample s;
    s.connected = true;
    s.fps = static_cast<double>(i);
    s.rtt_ms = 4.0;
    s.mbps = 18.0;
    ring.push(s);
  }
  CHECK(ring.size() == 60U);
  const auto samples = ring.samples();
  CHECK(samples.size() == 60U);
  CHECK(std::abs(samples.front().fps - 16.0) < 1e-6);
  CHECK(std::abs(samples.back().fps - 75.0) < 1e-6);
  CHECK(std::abs(ring.latest().fps - 75.0) < 1e-6);
  CHECK(std::abs(ring.min_fps() - 16.0) < 1e-6);
  CHECK(std::abs(ring.max_fps() - 75.0) < 1e-6);
  CHECK(std::abs(ring.average_rtt_ms() - 4.0) < 1e-6);
  CHECK(std::abs(ring.average_mbps() - 18.0) < 1e-6);
  ring.clear();
  CHECK(ring.empty());

  const auto offline = evaluate_perf_stability(false, 0.0, 0.0, 60.0, 0);
  CHECK(offline.grade == PerfStabilityGrade::Offline);
  CHECK(offline.label_zh == "离线");
  CHECK(!offline.headline_zh.empty());

  const auto excellent = evaluate_perf_stability(true, 60.0, 4.0, 60.0, 0);
  CHECK(excellent.grade == PerfStabilityGrade::Excellent);
  CHECK(excellent.label_zh == "极佳");

  const auto good = evaluate_perf_stability(true, 50.0, 22.0, 60.0, 1);
  CHECK(good.grade == PerfStabilityGrade::Good);
  CHECK(good.label_zh == "良好");

  const auto fluct = evaluate_perf_stability(true, 28.0, 65.0, 60.0, 8);
  CHECK(fluct.grade == PerfStabilityGrade::Fluctuating);
  CHECK(fluct.label_zh == "波动");

  // Stream-key reset & disconnect isolation
  {
    PerfRingBuffer iso;
    PerfSample a;
    a.connected = true;
    a.streaming = true;
    a.stream_key = "1:1:1:0:lan";
    a.fps = 58.0;
    a.rtt_ms = 5.0;
    a.loss_pct = 4.2;
    iso.push(a);
    CHECK(iso.size() == 1U);
    CHECK(iso.stability().grade == PerfStabilityGrade::Fluctuating);

    PerfSample b = a;
    b.stream_key = "1:2:2:1:lan";
    b.fps = 60.0;
    b.rtt_ms = 3.0;
    b.loss_pct = 0.0;
    iso.push(b);
    CHECK(iso.size() == 1U);
    CHECK(iso.latest().stream_key == "1:2:2:1:lan");
    CHECK(iso.stability().grade == PerfStabilityGrade::Excellent);

    PerfSample off;
    off.connected = false;
    iso.push(off);
    CHECK(iso.size() == 1U);
    CHECK(iso.stability().grade == PerfStabilityGrade::Offline);

    PerfSample c;
    c.connected = true;
    c.streaming = true;
    c.stream_key = "2:1:1:0:usb";
    c.fps = 60.0;
    c.rtt_ms = 0.0;
    c.loss_pct = 0.0;
    iso.push(c);
    CHECK(iso.size() == 1U);
    CHECK(iso.stability().grade == PerfStabilityGrade::Excellent);
  }

  // Sample-vector stability: idle static vs stall vs MFT congestion / high loss / high RTT
  {
    PerfSample idle_ok;
    idle_ok.connected = true;
    idle_ok.streaming = true;
    idle_ok.fps = 0.0;
    idle_ok.rtt_ms = 0.0;
    idle_ok.is_idle_static = true;
    CHECK(evaluate_perf_stability({idle_ok}).grade == PerfStabilityGrade::Good);

    PerfSample stalled;
    stalled.connected = true;
    stalled.streaming = true;
    stalled.fps = 0.0;
    stalled.is_idle_static = false;
    CHECK(evaluate_perf_stability({stalled}).grade ==
          PerfStabilityGrade::Fluctuating);

    PerfSample mft;
    mft.connected = true;
    mft.streaming = true;
    mft.fps = 60.0;
    mft.rtt_ms = 3.0;
    mft.mft_congestion_win = 2;
    CHECK(evaluate_perf_stability({mft}).grade ==
          PerfStabilityGrade::Fluctuating);

    PerfSample idr;
    idr.connected = true;
    idr.streaming = true;
    idr.fps = 60.0;
    idr.idr_reject_win = 1;
    CHECK(evaluate_perf_stability({idr}).grade ==
          PerfStabilityGrade::Fluctuating);

    PerfSample high_loss;
    high_loss.connected = true;
    high_loss.streaming = true;
    high_loss.fps = 60.0;
    high_loss.loss_pct = 3.5;
    CHECK(evaluate_perf_stability({high_loss}).grade ==
          PerfStabilityGrade::Fluctuating);

    PerfSample high_rtt;
    high_rtt.connected = true;
    high_rtt.streaming = true;
    high_rtt.fps = 60.0;
    high_rtt.rtt_ms = 35.0;
    CHECK(evaluate_perf_stability({high_rtt}).grade ==
          PerfStabilityGrade::Fluctuating);
  }

  // Adaptive 60/120 Hz scale cap (including centi-Hz wire encodings 5994 / 11988)
  CHECK(std::abs(decode_perf_refresh_hz(60) - 60.0) < 1e-6);
  CHECK(std::abs(decode_perf_refresh_hz(5994) - 59.94) < 1e-6);
  CHECK(std::abs(decode_perf_refresh_hz(120) - 120.0) < 1e-6);
  CHECK(std::abs(decode_perf_refresh_hz(11988) - 119.88) < 1e-6);
  CHECK(std::abs(compute_perf_fps_scale_max(59.0, 60) - 60.0) < 1e-6);
  CHECK(std::abs(compute_perf_fps_scale_max(59.0, 5994) - 60.0) < 1e-6);
  CHECK(std::abs(compute_perf_fps_scale_max(65.0, 60) - 60.0) < 1e-6);
  CHECK(std::abs(compute_perf_fps_scale_max(66.0, 60) - 120.0) < 1e-6);
  CHECK(std::abs(compute_perf_fps_scale_max(30.0, 120) - 120.0) < 1e-6);
  CHECK(std::abs(compute_perf_fps_scale_max(30.0, 11988) - 120.0) < 1e-6);

  // Mixed-DPI pixel sizing & WM_DPICHANGED / detach clamping (100% <-> 150% <-> 200%)
  {
    const auto mini100 = perf_window_pixel_size_for_dpi(PerfWindowMode::Mini, 96.0F);
    const auto std100 = perf_window_pixel_size_for_dpi(PerfWindowMode::Standard, 96.0F);
    const auto det150 = perf_window_pixel_size_for_dpi(PerfWindowMode::Details, 144.0F);
    const auto std200 = perf_window_pixel_size_for_dpi(PerfWindowMode::Standard, 192.0F);
    CHECK(mini100.width == 248 && mini100.height == 40);
    CHECK(std100.width == 316 && std100.height == 236);
    CHECK(det150.width == 474 && det150.height == 474);
    CHECK(std200.width == 632 && std200.height == 472);
    // Logical DIP hit coordinates round-trip back to exact mode dimensions
    CHECK(std::abs(static_cast<double>(det150.width) / (144.0 / 96.0) - 316.0) < 1e-3);
    CHECK(std::abs(static_cast<double>(std200.height) / (192.0 / 96.0) - 236.0) < 1e-3);

    const std::vector<PerfRect> areas = {PerfRect{0, 0, 1920, 1040}};
    const auto r150 = resolve_perf_window_rect_on_dpi_change(
        PerfWindowMode::Standard, 144.0F, PerfRect{1700, 900, 2174, 1254}, areas);
    CHECK((r150.right - r150.left) == 474 && (r150.bottom - r150.top) == 354);
    CHECK(r150.right <= 1920 && r150.bottom <= 1040);

    // Detached secondary monitor clamped back into primary work area at 200%
    const auto r_detached = resolve_perf_window_rect_on_dpi_change(
        PerfWindowMode::Details, 192.0F, PerfRect{3200, 1200, 3832, 1832}, areas);
    CHECK((r_detached.right - r_detached.left) == 632 &&
          (r_detached.bottom - r_detached.top) == 632);
    CHECK(r_detached.left == 1920 - 632 && r_detached.top == 1040 - 632);

    // Bidirectional initial-create / restore DPI correction (never trust owner_hwnd DPI)
    const PerfRect mon100{0, 0, 1920, 1040};
    const PerfRect mon150{1920, 0, 4480, 1400};
    const PerfRect mon200{4480, 0, 8320, 2120};

    // 1) owner 100% (316x236 initial) -> placed on 200% (192 DPI)
    const auto c_std_200 = resolve_perf_window_created_rect(
        PerfWindowMode::Standard, PerfRect{4600, 100, 4916, 336}, mon200, 192U);
    CHECK((c_std_200.right - c_std_200.left) == 632 &&
          (c_std_200.bottom - c_std_200.top) == 472);
    CHECK(c_std_200.left >= mon200.left && c_std_200.right <= mon200.right &&
          c_std_200.top >= mon200.top && c_std_200.bottom <= mon200.bottom);
    const auto c_det_200 = resolve_perf_window_created_rect(
        PerfWindowMode::Details, PerfRect{4600, 100, 4916, 416}, mon200, 192U);
    CHECK((c_det_200.right - c_det_200.left) == 632 &&
          (c_det_200.bottom - c_det_200.top) == 632);
    const auto c_mini_200 = resolve_perf_window_created_rect(
        PerfWindowMode::Mini, PerfRect{4600, 100, 4848, 140}, mon200, 192U);
    CHECK((c_mini_200.right - c_mini_200.left) == 496 &&
          (c_mini_200.bottom - c_mini_200.top) == 80);

    // 2) Reverse: owner 200% (632x472 initial) -> placed on 100% (96 DPI)
    const auto c_std_100 = resolve_perf_window_created_rect(
        PerfWindowMode::Standard, PerfRect{100, 100, 732, 572}, mon100, 96U);
    CHECK((c_std_100.right - c_std_100.left) == 316 &&
          (c_std_100.bottom - c_std_100.top) == 236);
    const auto c_det_100 = resolve_perf_window_created_rect(
        PerfWindowMode::Details, PerfRect{100, 100, 732, 732}, mon100, 96U);
    CHECK((c_det_100.right - c_det_100.left) == 316 &&
          (c_det_100.bottom - c_det_100.top) == 316);
    const auto c_mini_100 = resolve_perf_window_created_rect(
        PerfWindowMode::Mini, PerfRect{100, 100, 596, 180}, mon100, 96U);
    CHECK((c_mini_100.right - c_mini_100.left) == 248 &&
          (c_mini_100.bottom - c_mini_100.top) == 40);

    // 3) 150% (144 DPI) combinations: 100% <-> 150% and 200% <-> 150%
    const auto c_std_100_to_150 = resolve_perf_window_created_rect(
        PerfWindowMode::Standard, PerfRect{2000, 80, 2316, 316}, mon150, 144U);
    CHECK((c_std_100_to_150.right - c_std_100_to_150.left) == 474 &&
          (c_std_100_to_150.bottom - c_std_100_to_150.top) == 354);
    const auto c_det_200_to_150 = resolve_perf_window_created_rect(
        PerfWindowMode::Details, PerfRect{2000, 80, 2632, 712}, mon150, 144U);
    CHECK((c_det_200_to_150.right - c_det_200_to_150.left) == 474 &&
          (c_det_200_to_150.bottom - c_det_200_to_150.top) == 474);
    const auto c_mini_150_to_100 = resolve_perf_window_created_rect(
        PerfWindowMode::Mini, PerfRect{200, 80, 572, 140}, mon100, 96U);
    CHECK((c_mini_150_to_100.right - c_mini_150_to_100.left) == 248 &&
          (c_mini_150_to_100.bottom - c_mini_150_to_100.top) == 40);
    const auto c_std_150_to_200 = resolve_perf_window_created_rect(
        PerfWindowMode::Standard, PerfRect{4600, 80, 5074, 434}, mon200, 192U);
    CHECK((c_std_150_to_200.right - c_std_150_to_200.left) == 632 &&
          (c_std_150_to_200.bottom - c_std_150_to_200.top) == 472);

    // 4) Near right/bottom edge expands at 200% and clamps inside mon200
    const auto c_edge_200 = resolve_perf_window_created_rect(
        PerfWindowMode::Details, PerfRect{7950, 1850, 8266, 2166}, mon200, 192U);
    CHECK((c_edge_200.right - c_edge_200.left) == 632 &&
          (c_edge_200.bottom - c_edge_200.top) == 632);
    CHECK(c_edge_200.left == mon200.right - 632 &&
          c_edge_200.top == mon200.bottom - 632);

    // 5) Zero actual_window_dpi safely falls back to 96 DPI
    const auto c_zero_dpi = resolve_perf_window_created_rect(
        PerfWindowMode::Standard, PerfRect{100, 100, 732, 572}, mon100, 0U);
    CHECK((c_zero_dpi.right - c_zero_dpi.left) == 316 &&
          (c_zero_dpi.bottom - c_zero_dpi.top) == 236);
  }

  // Honest RTT formatting (USB never shows fake 2.0 ms)
  CHECK(format_perf_rtt_tile(false, false, 0.0) == "--");
  CHECK(format_perf_rtt_tile(true, false, 0.0) == "USB");
  CHECK(format_perf_rtt_tile(true, true, 0.0) == "--");
  CHECK(format_perf_rtt_tile(true, true, 4.24) == "4.2 ms");

  // Anomaly formatting (including pure high RTT & pure high loss)
  CHECK(format_perf_anomaly_summary(0, 0, 0, 0, "none") == "链路无异常");
  CHECK(format_perf_anomaly_summary(0, 0, 0, 0, "none", 40.0, 0.0) ==
        "高延迟 40.0ms");
  CHECK(format_perf_anomaly_summary(0, 0, 0, 0, "none", 0.0, 3.0) ==
        "高丢包 3.0%");
  const auto anom_both =
      format_perf_anomaly_summary(0, 0, 0, 0, "none", 40.0, 3.0);
  CHECK(anom_both.find("高丢包 3.0%") != std::string::npos &&
        anom_both.find("高延迟 40.0ms") != std::string::npos &&
        anom_both != "链路无异常");
  const auto anom =
      format_perf_anomaly_summary(2, 1, 3, 4, "client_fallback_tcp_flag");
  CHECK(anom.find("MFT拥塞 2") != std::string::npos);
  CHECK(anom.find("IDR拒绝 1") != std::string::npos);
  CHECK(anom.find("积压/不可恢复 7") != std::string::npos);
  CHECK(anom.find("回退:client_fallback_tcp_flag") != std::string::npos);

  // Multi-screen work-area clamping (including negative coordinates & detached screen)
  {
    const std::vector<PerfRect> screens = {
        PerfRect{0, 0, 1920, 1040},
        PerfRect{-1440, 0, 0, 900},
    };
    const auto p_ok = clamp_perf_window_origin(1500, 40, 316, 236, screens);
    CHECK(p_ok.x == 1500 && p_ok.y == 40);

    const auto p_far_right =
        clamp_perf_window_origin(5000, -100, 316, 236, screens);
    CHECK(p_far_right.x == 1920 - 316 && p_far_right.y == 0);

    const auto p_neg = clamp_perf_window_origin(-1600, 800, 316, 236, screens);
    CHECK(p_neg.x == -1440 && p_neg.y == 900 - 236);

    const auto p_small =
        clamp_perf_window_origin(100, 100, 400, 300, {PerfRect{0, 0, 300, 200}});
    CHECK(p_small.x == 0 && p_small.y == 0);
  }

  // Multi-device cycling & fallback
  CHECK(cycle_perf_link_id({}, 1) == 0U);
  CHECK(cycle_perf_link_id({10, 20, 30}, 10) == 20U);
  CHECK(cycle_perf_link_id({10, 20, 30}, 30) == 10U);
  CHECK(cycle_perf_link_id({10, 20, 30}, 99) == 10U);
}

void test_windows_settings_10_groups_and_live_search() {
  using namespace deskmate::windows;

  const auto& secs = settings_sections();
  CHECK(secs.size() == 10U);
  const std::vector<std::string> expected_titles = {
      "通用", "外观", "连接", "布局", "显示",
      "触控", "剪贴板", "音频", "诊断", "系统"};
  for (std::size_t i = 0; i < expected_titles.size(); ++i) {
    CHECK(secs[i].title_zh == expected_titles[i]);
    // Each CJK char is 3 UTF-8 bytes -> 2-3 chars = 6..9 bytes.
    CHECK(secs[i].title_zh.size() >= 6U && secs[i].title_zh.size() <= 9U);
    CHECK(!secs[i].icon_name.empty());
  }

  CHECK(filter_settings_sections("").size() == 10U);
  const auto theme_hits = filter_settings_sections("主题");
  CHECK(!theme_hits.empty());
  CHECK(std::find(theme_hits.begin(), theme_hits.end(),
                  SettingsSectionId::Appearance) != theme_hits.end());

  const auto diag_hits = filter_settings_sections("性能");
  CHECK(std::find(diag_hits.begin(), diag_hits.end(),
                  SettingsSectionId::Diagnostics) != diag_hits.end());

  const auto clip_hits = filter_settings_sections("剪贴板");
  CHECK(std::find(clip_hits.begin(), clip_hits.end(),
                  SettingsSectionId::Clipboard) != clip_hits.end());

  CHECK(filter_settings_sections("zzzz_no_match_999").empty());
}

void test_windows_qr_encoder_lan_pair_uri() {
  using namespace deskmate::windows;

  QrCodeMatrix qr;
  CHECK(!encode_qr_code("", &qr));
  CHECK(!encode_qr_code("deskmate://pair?ip=1.2.3.4", nullptr));

  const std::string uri =
      "deskmate://pair?ip=192.168.1.100&port=48261&pin=123456&name=WorkPC";
  CHECK(encode_qr_code(uri, &qr));
  CHECK(qr.version >= 1 && qr.version <= 10);
  CHECK(qr.size == 21 + 4 * (qr.version - 1));
  CHECK(qr.modules.size() == static_cast<std::size_t>(qr.size * qr.size));

  // Verify all 3 7x7 finder patterns (top-left, top-right, bottom-left).
  auto check_finder = [&](int ox, int oy) {
    for (int dy = 0; dy < 7; ++dy) {
      for (int dx = 0; dx < 7; ++dx) {
        const bool on_outer = (dx == 0 || dx == 6 || dy == 0 || dy == 6);
        const bool in_center = (dx >= 2 && dx <= 4 && dy >= 2 && dy <= 4);
        const bool expected = on_outer || in_center;
        CHECK(qr.at(ox + dx, oy + dy) == expected);
      }
    }
  };
  check_finder(0, 0);
  check_finder(qr.size - 7, 0);
  check_finder(0, qr.size - 7);

  // Longer URI still encodes cleanly within Versions 1-10.
  QrCodeMatrix qr_long;
  const std::string long_uri =
      "deskmate://pair?ip=192.168.100.200&port=48261&pin=987654&"
      "name=StudioWorkstation-Windows11-Pro-Edition&ver=2.0.0&proto=udp_fec";
  CHECK(encode_qr_code(long_uri, &qr_long));
  CHECK(qr_long.size == 21 + 4 * (qr_long.version - 1));
}

void test_windows_installer_firewall_rules() {
  const std::filesystem::path iss_path =
      std::filesystem::path(__FILE__).parent_path().parent_path() /
      "installer" / "DeskMate.iss";
  std::ifstream iss_in(iss_path, std::ios::binary);
  CHECK(iss_in.is_open());
  const std::string iss_content((std::istreambuf_iterator<char>(iss_in)),
                                std::istreambuf_iterator<char>());
  const std::vector<std::string> expected_ports = {
      "localport=19820", "localport=19821", "localport=19822"};
  for (const auto& port_tok : expected_ports) {
    const std::size_t pos = iss_content.find(port_tok);
    CHECK(pos != std::string::npos);
    if (pos != std::string::npos) {
      const std::size_t line_start = iss_content.rfind('\n', pos);
      const std::size_t line_end = iss_content.find('\n', pos);
      const std::string line = iss_content.substr(
          line_start == std::string::npos ? 0 : line_start + 1,
          line_end == std::string::npos ? std::string::npos
                                        : line_end - (line_start == std::string::npos ? 0 : line_start + 1));
      CHECK(line.find("program=\"{app}\\{#MyAppExeName}\"") != std::string::npos);
      CHECK(line.find("profile=any") != std::string::npos);
    }
  }
}

}  // namespace

void test_windows_send_stats_usb_and_lan_semantics() {
  using namespace deskmate::protocol;
  using namespace deskmate::windows;

  struct DuplexPipe {
    std::mutex mutex;
    std::vector<std::uint8_t> host_to_client;
    std::vector<std::uint8_t> client_to_host;
    bool block_host_writes{false};
    bool partial_then_close{false};
    std::size_t partial_limit{0};
    bool alive{true};
    std::uint64_t tx_bytes{0};
    std::uint64_t rx_bytes{0};
  };

  class ControllableHostTransport final : public LinkTransport {
   public:
    ControllableHostTransport(
        std::shared_ptr<DuplexPipe> p, bool is_lan,
        std::unique_ptr<deskmate::platform::LanUdpVideoSender> udp = nullptr)
        : pipe_(std::move(p)), is_lan_(is_lan), udp_(std::move(udp)) {}

    IoResult read(std::span<std::uint8_t> dst) override {
      std::lock_guard lock(pipe_->mutex);
      if (pipe_->client_to_host.empty()) {
        return {IoStatus::WouldBlock, 0};
      }
      const std::size_t n = std::min(dst.size(), pipe_->client_to_host.size());
      std::memcpy(dst.data(), pipe_->client_to_host.data(), n);
      pipe_->client_to_host.erase(pipe_->client_to_host.begin(),
                                  pipe_->client_to_host.begin() +
                                      static_cast<std::ptrdiff_t>(n));
      pipe_->rx_bytes += n;
      return {IoStatus::Ok, n};
    }

    IoResult write(std::span<const std::uint8_t> src) override {
      std::lock_guard lock(pipe_->mutex);
      if (pipe_->partial_then_close) {
        const std::size_t n = std::min(src.size(), pipe_->partial_limit);
        if (n > 0) {
          pipe_->host_to_client.insert(pipe_->host_to_client.end(), src.begin(),
                                       src.begin() +
                                           static_cast<std::ptrdiff_t>(n));
          pipe_->tx_bytes += n;
        }
        pipe_->partial_limit = 0;
        pipe_->alive = false;
        return {IoStatus::Closed, n};
      }
      if (pipe_->block_host_writes) {
        return {IoStatus::WouldBlock, 0};
      }
      pipe_->host_to_client.insert(pipe_->host_to_client.end(), src.begin(),
                                   src.end());
      pipe_->tx_bytes += src.size();
      return {IoStatus::Ok, src.size()};
    }

    [[nodiscard]] bool alive() const override {
      std::lock_guard lock(pipe_->mutex);
      return pipe_->alive;
    }
    [[nodiscard]] std::uint64_t rx_bytes() const override {
      std::lock_guard lock(pipe_->mutex);
      return pipe_->rx_bytes;
    }
    [[nodiscard]] std::uint64_t tx_bytes() const override {
      std::lock_guard lock(pipe_->mutex);
      return pipe_->tx_bytes;
    }
    [[nodiscard]] bool is_lan_transport() const override { return is_lan_; }
    [[nodiscard]] deskmate::platform::LanUdpVideoSender* lan_udp_sender()
        override {
      return udp_.get();
    }
    [[nodiscard]] const deskmate::platform::LanUdpVideoSender* lan_udp_sender()
        const override {
      return udp_.get();
    }
    [[nodiscard]] deskmate::platform::LanLinkMetrics lan_metrics()
        const override {
      return udp_ != nullptr ? udp_->metrics()
                             : deskmate::platform::LanLinkMetrics{};
    }

   private:
    std::shared_ptr<DuplexPipe> pipe_;
    bool is_lan_{false};
    std::unique_ptr<deskmate::platform::LanUdpVideoSender> udp_;
  };

  class ClientPipeTransport final : public ByteIo {
   public:
    explicit ClientPipeTransport(std::shared_ptr<DuplexPipe> p)
        : pipe_(std::move(p)) {}
    IoResult read(std::span<std::uint8_t> dst) override {
      std::lock_guard lock(pipe_->mutex);
      if (pipe_->host_to_client.empty()) {
        return {IoStatus::WouldBlock, 0};
      }
      const std::size_t n = std::min(dst.size(), pipe_->host_to_client.size());
      std::memcpy(dst.data(), pipe_->host_to_client.data(), n);
      pipe_->host_to_client.erase(pipe_->host_to_client.begin(),
                                  pipe_->host_to_client.begin() +
                                      static_cast<std::ptrdiff_t>(n));
      return {IoStatus::Ok, n};
    }
    IoResult write(std::span<const std::uint8_t> src) override {
      std::lock_guard lock(pipe_->mutex);
      pipe_->client_to_host.insert(pipe_->client_to_host.end(), src.begin(),
                                   src.end());
      return {IoStatus::Ok, src.size()};
    }

   private:
    std::shared_ptr<DuplexPipe> pipe_;
  };

  auto handshake_to_streaming = [](SessionLink& host_link,
                                   DeviceSession& client_session) {
    for (int i = 0; i < 24 && host_link.state() != SessionState::Streaming;
         ++i) {
      host_link.pump();
      client_session.pump();
    }
    CHECK(host_link.state() == SessionState::Streaming);
  };

  // --- Scenario A: Windows USB SessionLink (submit-accepted != completed,
  //     WouldBlock & partial-write interrupt do not count as completed) ---
  {
    auto pipe = std::make_shared<DuplexPipe>();
    deskmate::platform::AoaIdentity id;
    id.product = "UsbTablet";
    id.port_path = "1:1";
    SessionLink usb_link(
        std::make_unique<ControllableHostTransport>(pipe, false), id, 101U,
        0x1001U, 1U, 1920, 1200, 60, false, false);

    DeviceSessionConfig dev_cfg{};
    dev_cfg.session_nonce = 201U;
    dev_cfg.client_platform = ClientPlatform::Android;
    dev_cfg.capabilities.resolutions = {{1920, 1200, 60}};
    dev_cfg.capabilities.encoders = {VideoEncoder::H264};
    dev_cfg.capabilities.pixel_formats = {PixelFormat::Nv12};
    ClientPipeTransport client_io(pipe);
    ManualClock clock;
    DeviceSession client(client_io, clock, dev_cfg, nullptr);
    client.start();
    handshake_to_streaming(usb_link, client);

    const std::vector<std::uint8_t> idr_frame = {0x00, 0x00, 0x00, 0x01, 0x65,
                                                 0x10, 0x20, 0x30, 0x40};
    {
      std::lock_guard lock(pipe->mutex);
      pipe->block_host_writes = true;
    }
    usb_link.submit_video(idr_frame, 1000U, true);
    usb_link.pump();
    auto st = usb_link.stats();
    CHECK(!st.is_lan);
    CHECK(!st.usb_completion_available);
    CHECK(st.frames_sent == 1U);  // compat accepted
    CHECK(st.scheduler_video_frames_enqueued == 1U);
    CHECK(st.scheduler_video_frames_completed == 0U);  // blocked, not written
    CHECK(st.usb_video_bytes_submit_accepted == 0U);
    CHECK(st.tcp_video_bytes_written == 0U);
    CHECK(st.scheduler_video_bytes_completed == 0U);

    // Unblock USB write -> submit-accepted increments, completion still unavailable.
    {
      std::lock_guard lock(pipe->mutex);
      pipe->block_host_writes = false;
    }
    usb_link.pump();
    st = usb_link.stats();
    CHECK(st.scheduler_video_frames_completed == 1U);
    CHECK(!st.usb_completion_available);
    CHECK(st.usb_video_bytes_submit_accepted > 0U);
    CHECK(st.tcp_video_bytes_written == 0U);
    CHECK(st.scheduler_video_bytes_completed == 0U);
    CHECK(st.udp_frames_sent == 0U);
    const std::uint64_t usb_accepted_bytes_after_first =
        st.usb_video_bytes_submit_accepted;

    // Partial write then disconnect -> failed increments, partial bytes recorded,
    // completed stays 1 and USB completed bytes remains 0.
    const std::vector<std::uint8_t> p_frame = {0x00, 0x00, 0x00, 0x01, 0x41,
                                               0x55, 0x66, 0x77, 0x88};
    {
      std::lock_guard lock(pipe->mutex);
      pipe->partial_then_close = true;
      pipe->partial_limit = 10U;
    }
    usb_link.submit_video(p_frame, 2000U, false);
    usb_link.pump();
    st = usb_link.stats();
    CHECK(st.scheduler_video_frames_completed == 1U);
    CHECK(st.usb_video_bytes_submit_accepted == usb_accepted_bytes_after_first);
    CHECK(st.scheduler_video_bytes_completed == 0U);
    CHECK(st.scheduler_video_frames_failed == 1U);
    CHECK(st.scheduler_video_bytes_partial == 10U);
    usb_link.stop();
  }

  // --- Scenario B: Windows LAN SessionLink (TCP fallback attempt/reject/queue
  //     and post-enqueue WouldBlock vs TCP written) ---
  {
    auto pipe = std::make_shared<DuplexPipe>();
    std::array<std::uint8_t, deskmate::lan::kAeadKeySize> udp_key{};
    udp_key.fill(0x3CU);
    auto udp = std::make_unique<deskmate::platform::LanUdpVideoSender>(
        udp_key, 0x22223333U);

    deskmate::platform::AoaIdentity id;
    id.product = "LanTablet";
    id.port_path = "lan:127.0.0.1";
    SessionLink lan_link(
        std::make_unique<ControllableHostTransport>(pipe, true, std::move(udp)),
        id, 102U, 0x2002U, 1U, 1920, 1200, 60, false, false);

    DeviceSessionConfig dev_cfg{};
    dev_cfg.session_nonce = 202U;
    dev_cfg.client_platform = ClientPlatform::Android;
    dev_cfg.capabilities.resolutions = {{1920, 1200, 60}};
    dev_cfg.capabilities.encoders = {VideoEncoder::H264};
    dev_cfg.capabilities.pixel_formats = {PixelFormat::Nv12};
    ClientPipeTransport client_io(pipe);
    ManualClock clock;
    DeviceSession client(client_io, clock, dev_cfg, nullptr);
    client.start();
    handshake_to_streaming(lan_link, client);

    // 1. P-frame before first IDR -> UDP falls back (no peer bind), TCP rejects
    //    with IdrRequired -> fallback_attempts == 1, rejected == 1, queued == 0.
    const std::vector<std::uint8_t> p_frame = {0x00, 0x00, 0x00, 0x01, 0x41,
                                               0x01, 0x02, 0x03};
    lan_link.submit_video(p_frame, 1000U, false);
    lan_link.pump();
    auto st = lan_link.stats();
    CHECK(st.is_lan);
    CHECK(st.udp_frames_sent == 0U);
    CHECK(st.fallback_attempts == 1U);
    CHECK(st.fallback_tcp_rejected_frames == 1U);
    CHECK(st.fallback_tcp_queued_frames == 0U);
    CHECK(st.fallback_resolved_attempts == 1U);
    CHECK(st.scheduler_video_frames_enqueued == 0U);

    // 2. IDR with TCP blocked -> fallback_tcp_queued_frames == 1,
    //    scheduler enqueued == 1, but tcpWritten (completed) == 0.
    const std::vector<std::uint8_t> idr_frame = {0x00, 0x00, 0x00, 0x01, 0x65,
                                                 0x0A, 0x0B, 0x0C};
    {
      std::lock_guard lock(pipe->mutex);
      pipe->block_host_writes = true;
    }
    lan_link.submit_video(idr_frame, 2000U, true);
    lan_link.pump();
    st = lan_link.stats();
    CHECK(st.fallback_attempts == 2U);
    CHECK(st.fallback_tcp_queued_frames == 1U);
    CHECK(st.fallback_tcp_rejected_frames == 1U);
    CHECK(st.fallback_resolved_attempts == 2U);
    CHECK(st.scheduler_video_frames_enqueued == 1U);
    CHECK(st.scheduler_video_frames_completed == 0U);
    CHECK(st.tcp_video_bytes_written == 0U);
    CHECK(st.scheduler_video_bytes_completed == 0U);
    CHECK(st.usb_video_bytes_submit_accepted == 0U);

    // Unblock TCP -> now tcpWritten (completed) == 1 with matching written bytes.
    {
      std::lock_guard lock(pipe->mutex);
      pipe->block_host_writes = false;
    }
    lan_link.pump();
    st = lan_link.stats();
    CHECK(st.scheduler_video_frames_completed == 1U);
    CHECK(st.tcp_video_bytes_written > 0U);
    CHECK(st.scheduler_video_bytes_completed == st.tcp_video_bytes_written);
    CHECK(st.usb_video_bytes_submit_accepted == 0U);
    CHECK(st.udp_frames_sent == 0U);
    lan_link.stop();
  }
}

void test_windows_idr_recovery_diagnostics_and_control_paths() {
  using namespace deskmate::protocol;
  using namespace deskmate::windows;

  struct DuplexPipe {
    std::mutex mutex;
    std::vector<std::uint8_t> h2d;
    std::vector<std::uint8_t> d2h;
  };
  struct HostTransport final : LinkTransport {
    std::shared_ptr<DuplexPipe> pipe;
    bool lan{false};
    HostTransport(std::shared_ptr<DuplexPipe> p, bool is_lan_mode)
        : pipe(std::move(p)), lan(is_lan_mode) {}
    IoResult read(std::span<std::uint8_t> dst) override {
      std::lock_guard lock(pipe->mutex);
      if (pipe->d2h.empty()) return {IoStatus::WouldBlock, 0};
      const std::size_t n = std::min(dst.size(), pipe->d2h.size());
      std::memcpy(dst.data(), pipe->d2h.data(), n);
      pipe->d2h.erase(pipe->d2h.begin(),
                      pipe->d2h.begin() + static_cast<std::ptrdiff_t>(n));
      return {IoStatus::Ok, n};
    }
    IoResult write(std::span<const std::uint8_t> src) override {
      std::lock_guard lock(pipe->mutex);
      pipe->h2d.insert(pipe->h2d.end(), src.begin(), src.end());
      return {IoStatus::Ok, src.size()};
    }
    [[nodiscard]] bool alive() const override { return true; }
    [[nodiscard]] bool is_lan_transport() const override { return lan; }
  };
  struct DevIo final : ByteIo {
    std::shared_ptr<DuplexPipe> pipe;
    explicit DevIo(std::shared_ptr<DuplexPipe> p) : pipe(std::move(p)) {}
    IoResult read(std::span<std::uint8_t> dst) override {
      std::lock_guard lock(pipe->mutex);
      if (pipe->h2d.empty()) return {IoStatus::WouldBlock, 0};
      const std::size_t n = std::min(dst.size(), pipe->h2d.size());
      std::memcpy(dst.data(), pipe->h2d.data(), n);
      pipe->h2d.erase(pipe->h2d.begin(),
                      pipe->h2d.begin() + static_cast<std::ptrdiff_t>(n));
      return {IoStatus::Ok, n};
    }
    IoResult write(std::span<const std::uint8_t> src) override {
      std::lock_guard lock(pipe->mutex);
      pipe->d2h.insert(pipe->d2h.end(), src.begin(), src.end());
      return {IoStatus::Ok, src.size()};
    }
  };

  auto pipe = std::make_shared<DuplexPipe>();
  deskmate::platform::AoaIdentity id;
  id.product = "DiagTablet";
  id.port_path = "1:7";
  SessionLink link(std::make_unique<HostTransport>(pipe, false), id, 77U,
                   0x12345678U, 1U, 1920, 1200, 60, false, true);
  link.set_mirror_available(true);

  DevIo dev_io(pipe);
  SteadyClock clock;
  auto dcfg = deskmate::platform::make_device_session_config(
      0xCAFE1234U, 1920, 1200, 60, false);
  dcfg.capabilities.resolutions = {{1920, 1200, 60}, {1920, 1080, 60}};
  DeviceSession dev(dev_io, clock, dcfg, nullptr);
  dev.start();
  for (int i = 0; i < 20; ++i) {
    dev.pump();
    link.pump();
    if (link.state() == SessionState::Streaming) break;
  }
  CHECK(link.state() == SessionState::Streaming);
  link.submit_video(std::vector<std::uint8_t>{0x00, 0x00, 0x00, 0x01, 0x65}, 1U,
                    true);
  link.pump();
  dev.pump();
  CHECK(dev.state() == SessionState::Streaming);

  // 1. AwaitingFirstIdr config first-frame must NOT impersonate congestion.
  CHECK(link.request_resolution_reconfigure(1920, 1080, 60));
  bool saw_awaiting = false;
  for (int i = 0; i < 30; ++i) {
    link.pump();
    dev.pump();
    if (link.is_awaiting_first_idr()) {
      saw_awaiting = true;
      break;
    }
  }
  CHECK(saw_awaiting);
  const std::uint32_t cfg_req_id = link.take_keyframe_request();
  CHECK(cfg_req_id != 0U);
  auto st = link.stats();
  CHECK(st.config_first_frame_requests == 1U);
  CHECK(st.idr_recovery_requests == 0U);
  CHECK(st.idr_recovery_congestion_requests == 0U);
  // Complete reconfiguration with first IDR.
  link.submit_video(std::vector<std::uint8_t>{0x00, 0x00, 0x00, 0x01, 0x65}, 2U,
                    true);
  for (int i = 0; i < 10; ++i) {
    link.pump();
    dev.pump();
  }
  CHECK(link.state() == SessionState::Streaming);

  // 2. LocalModeRecovery must NOT impersonate peer_request.
  CHECK(link.set_work_mode(WorkMode::MirrorDisplay) == SessionCommandStatus::Ok);
  st = link.stats();
  CHECK(st.idr_recovery_requests == 1U);
  CHECK(st.idr_recovery_local_mode_requests == 1U);
  CHECK(st.idr_recovery_peer_requests == 0U);
  CHECK(st.idr_recovery_last_request_source == "local_mode_recovery");
  CHECK(link.take_keyframe_request() != 0U);
  link.submit_video(std::vector<std::uint8_t>{0x00, 0x00, 0x00, 0x01, 0x65}, 3U,
                    true);
  link.pump();
  st = link.stats();
  CHECK(st.idr_recovery_first_writes == 1U);
  CHECK(st.idr_recovery_completed == 1U);
  CHECK(st.idr_recovery_has_last_wait);
  CHECK(st.idr_recovery_last_wait_source == "local_mode_recovery");
  CHECK(st.idr_recovery_last_completed_source == "local_mode_recovery");
  CHECK(st.idr_recovery_last_source == "local_mode_recovery");

  // 3. Peer request + local forced keyframe: local forced keyframe is counted
  //    separately and must NOT clear or corrupt the pending peer request.
  CHECK(dev.request_idr() == SessionCommandStatus::Ok);
  for (int i = 0; i < 10; ++i) {
    dev.pump();
    link.pump();
  }
  const std::uint32_t peer_id = link.take_keyframe_request();
  CHECK(peer_id != 0U);
  // Duplicate poll within 250ms returns 0; once the 250ms retry window expires
  // while still pending, returns the original ID while stats still count once.
  CHECK(link.take_keyframe_request() == 0U);
  std::this_thread::sleep_for(std::chrono::milliseconds(90));
  CHECK(link.take_keyframe_request() == 0U);
  std::this_thread::sleep_for(std::chrono::milliseconds(180));
  CHECK(link.take_keyframe_request() == peer_id);
  CHECK(link.take_keyframe_request() == 0U);
  st = link.stats();
  CHECK(st.idr_recovery_requests == 2U);
  CHECK(st.idr_recovery_peer_requests == 1U);
  // Trigger local forced keyframe via oversized frame drop.
  link.submit_video(std::vector<std::uint8_t>(3061U * 1024U, 0x65), 4U, true);
  link.pump();
  CHECK(link.consume_local_keyframe_request());
  st = link.stats();
  CHECK(st.local_forced_keyframe_requests == 1U);
  CHECK(st.idr_recovery_peer_requests == 1U);
  CHECK(st.idr_recovery_completed == 1U);  // peer request still pending

  // Fulfill with normal IDR -> peer request completes, stats stay invariant on re-read.
  link.submit_video(std::vector<std::uint8_t>{0x00, 0x00, 0x00, 0x01, 0x65}, 5U,
                    true);
  link.pump();
  const auto st1 = link.stats();
  const auto st2 = link.stats();
  CHECK(st1.idr_recovery_requests == 2U);
  CHECK(st1.idr_recovery_peer_requests == 1U);
  CHECK(st1.idr_recovery_local_mode_requests == 1U);
  CHECK(st1.idr_recovery_first_writes == 2U);
  CHECK(st1.idr_recovery_completed == 2U);
  CHECK(st1.idr_recovery_last_source == "peer_request");
  CHECK(st1.idr_recovery_last_wait_source == "peer_request");
  CHECK(st1.idr_recovery_last_completed_source == "peer_request");
  CHECK(st2.idr_recovery_requests == st1.idr_recovery_requests);
  CHECK(st2.idr_recovery_completed == st1.idr_recovery_completed);
  CHECK(st2.idr_recovery_last_wait_ns == st1.idr_recovery_last_wait_ns);

  link.stop();
  dev.stop();
}

void test_capture_pacing_min_interval_coordination_and_virtual_timeline() {
  using deskmate::windows::CapturePacingWaitDecision;
  using deskmate::windows::FramePacer;
  using deskmate::windows::compute_min_frame_interval_us;
  using deskmate::windows::is_capture_min_interval_satisfied;
  using deskmate::windows::resolve_capture_wait_deadline_us;

  // 1. Exact 120 Hz counterexample:
  //    Anchor submit at 1000000 us -> planned 1008333 -> wakes late at 1009333
  //    (submits) -> next planned 1016666 -> coordinated wait extends to 1016999
  //    (interval 7666 == min_interval) -> submits -> next planned stays 1024999
  //    (unshifted absolute grid).
  {
    FramePacer pacer(120.0);
    const std::int64_t period_us = pacer.period_us();
    const std::int64_t min_interval_us = compute_min_frame_interval_us(120.0);
    CHECK(period_us == 8333);
    CHECK(min_interval_us == 7666);

    std::int64_t next_tick_us = 0;
    std::int64_t last_submit_us = 0;

    // Step 0: initial steady-state anchor at 1000000 us.
    const auto w0 = resolve_capture_wait_deadline_us(
        next_tick_us, last_submit_us, min_interval_us, false);
    CHECK(w0.wait_deadline_us == 0);
    CHECK(!w0.extended_for_min_interval);
    next_tick_us = pacer.next_deadline_us(1'000'000);
    CHECK(next_tick_us == 1'008'333);
    CHECK(is_capture_min_interval_satisfied(1'000'000, last_submit_us,
                                            min_interval_us));
    last_submit_us = 1'000'000;

    // Step 1: planned 1008333, actual 1009333 (+1000 us late) -> submits.
    const auto w1 = resolve_capture_wait_deadline_us(
        next_tick_us, last_submit_us, min_interval_us, false);
    CHECK(w1.wait_deadline_us == 1'008'333);
    CHECK(!w1.extended_for_min_interval);
    const std::int64_t t1 = 1'009'333;
    next_tick_us = pacer.next_deadline_us(t1);
    CHECK(next_tick_us == 1'016'666);
    CHECK(is_capture_min_interval_satisfied(t1, last_submit_us,
                                            min_interval_us));
    last_submit_us = t1;

    // Step 2: planned 1016666, coordinated wait extends to 1016999 -> submits,
    // and next planned deadline stays unshifted at 1024999.
    const auto w2 = resolve_capture_wait_deadline_us(
        next_tick_us, last_submit_us, min_interval_us, false);
    CHECK(w2.wait_deadline_us == 1'016'999);
    CHECK(w2.extended_for_min_interval);
    const std::int64_t t2 = w2.wait_deadline_us;
    next_tick_us = pacer.next_deadline_us(t2);
    CHECK(next_tick_us == 1'024'999);
    CHECK((t2 - last_submit_us) == 7666);
    CHECK(is_capture_min_interval_satisfied(t2, last_submit_us,
                                            min_interval_us));
    last_submit_us = t2;

    // Step 3: returns cleanly to the unshifted grid 1024999.
    const auto w3 = resolve_capture_wait_deadline_us(
        next_tick_us, last_submit_us, min_interval_us, false);
    CHECK(w3.wait_deadline_us == 1'024'999);
    CHECK(!w3.extended_for_min_interval);
    CHECK((w3.wait_deadline_us - last_submit_us) == 8000);
    CHECK(is_capture_min_interval_satisfied(w3.wait_deadline_us, last_submit_us,
                                            min_interval_us));
  }

  // 2. Urgent paths (no prior submit, first frame, forced IDR) never attach
  //    min-interval blocking.
  {
    const std::int64_t min_interval_us = compute_min_frame_interval_us(120.0);
    // No prior submit (last_submit_us == 0).
    const auto no_prior = resolve_capture_wait_deadline_us(
        1'016'666, 0, min_interval_us, false);
    CHECK(no_prior.wait_deadline_us == 1'016'666);
    CHECK(!no_prior.extended_for_min_interval);
    CHECK(is_capture_min_interval_satisfied(1'000'000, 0, min_interval_us));

    // First frame / forced IDR (need_immediate == true) even when
    // last_submit_us + min_interval_us > next_tick_us.
    const auto urgent = resolve_capture_wait_deadline_us(
        1'016'666, 1'009'333, min_interval_us, true);
    CHECK(urgent.wait_deadline_us == 1'016'666);
    CHECK(!urgent.extended_for_min_interval);
  }

  // 3. Multi-refresh-rate matrix: 59.94, 60, 90, 119.88, 120, 144 Hz.
  //    Covers period/92% interval, on-time, ±1 us boundaries, single and
  //    repeated late wake-ups, >=1 full-period stall re-anchoring, backpressure
  //    and recovery, plus long-sequence before/after comparison.
  struct RateCase {
    double fps;
    std::int64_t expected_period_us;
    std::int64_t expected_min_interval_us;
  };
  constexpr RateCase kRates[] = {
      {59.94, 16683, 15348},
      {60.0, 16667, 15333},
      {90.0, 11111, 10222},
      {119.88, 8342, 7674},
      {120.0, 8333, 7666},
      {144.0, 6944, 6388},
  };

  struct LongSeqResult {
    int submitted{0};
    int skipped_min_interval{0};
    int skipped_backpressure{0};
    std::int64_t min_interval_us{std::numeric_limits<std::int64_t>::max()};
    std::int64_t max_interval_us{0};
    std::int64_t phase_drift_us{0};
  };

  auto run_virtual_timeline = [](double fps,
                                 const std::vector<std::int64_t>& wake_jitter_us,
                                 const std::vector<bool>& backpressure,
                                 bool use_coordinated_wait) -> LongSeqResult {
    FramePacer pacer(fps);
    const std::int64_t period_us = pacer.period_us();
    const std::int64_t min_interval_us = compute_min_frame_interval_us(fps);
    LongSeqResult res{};
    constexpr std::int64_t kAnchorUs = 1'000'000;
    std::int64_t next_tick_us = 0;
    std::int64_t last_submit_us = 0;

    for (std::size_t i = 0; i < wake_jitter_us.size(); ++i) {
      const bool need_immediate = (i == 0);
      std::int64_t wait_deadline_us = next_tick_us;
      if (use_coordinated_wait) {
        wait_deadline_us =
            resolve_capture_wait_deadline_us(next_tick_us, last_submit_us,
                                             min_interval_us, need_immediate)
                .wait_deadline_us;
      }
      const std::int64_t actual_us =
          (wait_deadline_us == 0) ? kAnchorUs
                                  : (wait_deadline_us + wake_jitter_us[i]);
      next_tick_us = pacer.next_deadline_us(actual_us);

      const bool spacing_ok = is_capture_min_interval_satisfied(
          actual_us, last_submit_us, min_interval_us);
      const bool congested = !need_immediate && backpressure[i];
      if (congested) {
        ++res.skipped_backpressure;
        continue;
      }
      if (!need_immediate && !spacing_ok) {
        ++res.skipped_min_interval;
        continue;
      }
      if (last_submit_us > 0) {
        const std::int64_t dt = actual_us - last_submit_us;
        res.min_interval_us = std::min(res.min_interval_us, dt);
        res.max_interval_us = std::max(res.max_interval_us, dt);
      }
      last_submit_us = actual_us;
      ++res.submitted;
    }
    const std::int64_t ideal_next =
        kAnchorUs + static_cast<std::int64_t>(wake_jitter_us.size()) * period_us;
    res.phase_drift_us = next_tick_us - ideal_next;
    return res;
  };

  for (const auto& tc : kRates) {
    FramePacer pacer(tc.fps);
    const std::int64_t period = pacer.period_us();
    const std::int64_t min_int = compute_min_frame_interval_us(tc.fps);
    CHECK(period == tc.expected_period_us);
    CHECK(min_int == tc.expected_min_interval_us);

    // Boundary checks ±1 us around min_int.
    constexpr std::int64_t kNextTick = 2'000'000;
    const std::int64_t exact_last = kNextTick - min_int;
    const auto b_minus1 = resolve_capture_wait_deadline_us(
        kNextTick, exact_last - 1, min_int, false);
    CHECK(b_minus1.wait_deadline_us == kNextTick);
    CHECK(!b_minus1.extended_for_min_interval);
    const auto b_exact =
        resolve_capture_wait_deadline_us(kNextTick, exact_last, min_int, false);
    CHECK(b_exact.wait_deadline_us == kNextTick);
    CHECK(!b_exact.extended_for_min_interval);
    const auto b_plus1 = resolve_capture_wait_deadline_us(
        kNextTick, exact_last + 1, min_int, false);
    CHECK(b_plus1.wait_deadline_us == kNextTick + 1);
    CHECK(b_plus1.extended_for_min_interval);

    CHECK(!is_capture_min_interval_satisfied(exact_last + min_int - 1,
                                             exact_last, min_int));
    CHECK(is_capture_min_interval_satisfied(exact_last + min_int, exact_last,
                                            min_int));
    CHECK(is_capture_min_interval_satisfied(exact_last + min_int + 1,
                                            exact_last, min_int));

    // Single mild late wake-up (15% of period, > 8% slack so old logic skips)
    // and repeated mild late wake-ups, followed by recovery to exact grid.
    const std::int64_t mild_late = (period * 15) / 100;
    CHECK(mild_late > (period - min_int));
    CHECK(mild_late < period);
    {
      FramePacer rep_pacer(tc.fps);
      std::int64_t next_tick = rep_pacer.next_deadline_us(1'000'000);
      std::int64_t last_submit = 1'000'000;
      // 3 repeated mild late wake-ups, then 3 on-time wake-ups.
      const std::int64_t jitters[] = {mild_late, mild_late, mild_late, 0, 0, 0};
      for (std::int64_t jitter : jitters) {
        const auto plan = resolve_capture_wait_deadline_us(
            next_tick, last_submit, min_int, false);
        const std::int64_t actual = plan.wait_deadline_us + jitter;
        next_tick = rep_pacer.next_deadline_us(actual);
        CHECK(is_capture_min_interval_satisfied(actual, last_submit, min_int));
        CHECK((actual - last_submit) >= min_int);
        last_submit = actual;
      }
      // Still anchored to exact unshifted grid (1'000'000 + 7 * period).
      CHECK(next_tick == 1'000'000 + 7 * period);
    }

    // Falling behind by >= 1 full period re-anchors without catch-up burst.
    {
      FramePacer stall_pacer(tc.fps);
      std::int64_t next_tick = stall_pacer.next_deadline_us(1'000'000);
      std::int64_t last_submit = 1'000'000;
      const std::int64_t stalled_now = next_tick + period + 500;
      next_tick = stall_pacer.next_deadline_us(stalled_now);
      CHECK(next_tick == stalled_now + period);
      CHECK(is_capture_min_interval_satisfied(stalled_now, last_submit,
                                              min_int));
      last_submit = stalled_now;
      const auto after_stall = resolve_capture_wait_deadline_us(
          next_tick, last_submit, min_int, false);
      CHECK(after_stall.wait_deadline_us == stalled_now + period);
      CHECK(!after_stall.extended_for_min_interval);
      CHECK((after_stall.wait_deadline_us - last_submit) == period);
    }

    // Backpressure & recovery: unsubmitted frame must not update last_submit_us.
    {
      FramePacer bp_pacer(tc.fps);
      std::int64_t next_tick = bp_pacer.next_deadline_us(1'000'000);
      std::int64_t last_submit = 1'000'000;
      // Cycle 1: wakes mildly late, skipped due to backpressure -> last_submit unchanged.
      const auto w1 = resolve_capture_wait_deadline_us(
          next_tick, last_submit, min_int, false);
      const std::int64_t t1 = w1.wait_deadline_us + mild_late;
      next_tick = bp_pacer.next_deadline_us(t1);
      // Backpressure clears on Cycle 2: no extension needed and immediate submit.
      const auto w2 = resolve_capture_wait_deadline_us(
          next_tick, last_submit, min_int, false);
      CHECK(w2.wait_deadline_us == next_tick);
      CHECK(!w2.extended_for_min_interval);
      CHECK(is_capture_min_interval_satisfied(w2.wait_deadline_us, last_submit,
                                              min_int));
    }

    // Long sequence (600 ticks): identical mild late wake-ups + backpressure.
    std::vector<std::int64_t> long_jitter(600, 0);
    std::vector<bool> long_bp(600, false);
    for (std::size_t i = 1; i < long_jitter.size(); i += 5) {
      long_jitter[i] = mild_late;
    }
    for (std::size_t i = 20; i < long_bp.size(); i += 60) {
      long_bp[i] = true;
    }
    const auto old_res = run_virtual_timeline(tc.fps, long_jitter, long_bp, false);
    const auto new_res = run_virtual_timeline(tc.fps, long_jitter, long_bp, true);

    CHECK(old_res.skipped_min_interval > 0);
    CHECK(new_res.skipped_min_interval == 0);
    CHECK(new_res.skipped_backpressure == old_res.skipped_backpressure);
    CHECK(new_res.submitted == old_res.submitted + old_res.skipped_min_interval);
    CHECK(new_res.min_interval_us >= min_int);
    CHECK(new_res.phase_drift_us == 0);

    // Long sequence with >= 1 full-period stalls proves no catch-up burst.
    std::vector<std::int64_t> stall_jitter(200, 0);
    std::vector<bool> no_bp(200, false);
    stall_jitter[25] = period + 250;
    stall_jitter[100] = period * 2 + 100;
    stall_jitter[150] = mild_late;
    const auto stall_res =
        run_virtual_timeline(tc.fps, stall_jitter, no_bp, true);
    CHECK(stall_res.skipped_min_interval == 0);
    CHECK(stall_res.submitted == 200);
    CHECK(stall_res.min_interval_us >= min_int);
  }
}

void test_capture_submit_result_failure_and_recovery_regression() {
  using deskmate::windows::FramePacer;
  using deskmate::windows::LatestFrameQueue;
  using deskmate::windows::compute_min_frame_interval_us;
  using deskmate::windows::is_capture_min_interval_satisfied;
  using deskmate::windows::record_capture_submit_result;
  using deskmate::windows::resolve_capture_wait_deadline_us;

  const std::int64_t min_interval_us = compute_min_frame_interval_us(120.0);
  CHECK(min_interval_us == 7666);

  // 1. Late-wake counterexample (1000000 -> 1009333): injected failure vs.
  //    success through the production shared `record_capture_submit_result`.
  {
    // 1a. Failure at 1009333 keeps baseline at 1000000 -> next wait stays 1016666.
    FramePacer pacer(120.0);
    std::int64_t last_submit_us = 0;
    std::int64_t next_tick_us = pacer.next_deadline_us(1'000'000);
    CHECK(next_tick_us == 1'008'333);
    CHECK(record_capture_submit_result(last_submit_us, 1'000'000, true));
    CHECK(last_submit_us == 1'000'000);

    const std::int64_t late_us = 1'009'333;
    next_tick_us = pacer.next_deadline_us(late_us);
    CHECK(next_tick_us == 1'016'666);
    CHECK(!record_capture_submit_result(last_submit_us, late_us, false));
    CHECK(last_submit_us == 1'000'000);

    const auto next_after_fail = resolve_capture_wait_deadline_us(
        next_tick_us, last_submit_us, min_interval_us, false);
    CHECK(next_after_fail.wait_deadline_us == 1'016'666);
    CHECK(!next_after_fail.extended_for_min_interval);
    CHECK(is_capture_min_interval_satisfied(
        next_after_fail.wait_deadline_us, last_submit_us, min_interval_us));
    CHECK(record_capture_submit_result(last_submit_us,
                                       next_after_fail.wait_deadline_us, true));
    CHECK(last_submit_us == 1'016'666);
  }
  {
    // 1b. Success at 1009333 advances baseline to 1009333 -> next wait 1016999.
    FramePacer pacer(120.0);
    std::int64_t last_submit_us = 0;
    std::int64_t next_tick_us = pacer.next_deadline_us(1'000'000);
    CHECK(next_tick_us == 1'008'333);
    CHECK(record_capture_submit_result(last_submit_us, 1'000'000, true));

    const std::int64_t late_us = 1'009'333;
    next_tick_us = pacer.next_deadline_us(late_us);
    CHECK(next_tick_us == 1'016'666);
    CHECK(record_capture_submit_result(last_submit_us, late_us, true));
    CHECK(last_submit_us == 1'009'333);

    const auto next_after_ok = resolve_capture_wait_deadline_us(
        next_tick_us, last_submit_us, min_interval_us, false);
    CHECK(next_after_ok.wait_deadline_us == 1'016'999);
    CHECK(next_after_ok.extended_for_min_interval);
  }

  // 2. First-frame failure keeps last_submit_us == 0 so retry is not throttled.
  {
    FramePacer pacer(120.0);
    std::int64_t last_submit_us = 0;
    std::int64_t next_tick_us = pacer.next_deadline_us(1'000'000);
    CHECK(!record_capture_submit_result(last_submit_us, 1'000'000, false));
    CHECK(last_submit_us == 0);
    CHECK(is_capture_min_interval_satisfied(1'001'000, last_submit_us,
                                            min_interval_us));
    const auto retry_wait = resolve_capture_wait_deadline_us(
        next_tick_us, last_submit_us, min_interval_us, false);
    CHECK(retry_wait.wait_deadline_us == 1'008'333);
    CHECK(!retry_wait.extended_for_min_interval);
    CHECK(record_capture_submit_result(last_submit_us,
                                       retry_wait.wait_deadline_us, true));
    CHECK(last_submit_us == 1'008'333);
  }

  // 3. Consecutive failures preserve baseline and retry flags until success,
  //    while keeping received_frames separate from successful enqueue.
  {
    FramePacer pacer(120.0);
    std::int64_t last_submit_us = 0;
    int received_frames = 0;
    bool vp_frame_unencoded = false;
    bool cursor_dirty = true;

    ++received_frames;
    std::int64_t next_tick_us = pacer.next_deadline_us(1'000'000);
    CHECK(record_capture_submit_result(last_submit_us, 1'000'000, true));
    cursor_dirty = false;

    const std::int64_t failed_attempts[] = {1'009'333, 1'016'666, 1'024'999};
    cursor_dirty = true;
    for (std::int64_t attempt_us : failed_attempts) {
      ++received_frames;
      next_tick_us = pacer.next_deadline_us(attempt_us);
      if (record_capture_submit_result(last_submit_us, attempt_us, false)) {
        vp_frame_unencoded = false;
        cursor_dirty = false;
      } else {
        vp_frame_unencoded = true;
      }
      CHECK(last_submit_us == 1'000'000);
      CHECK(vp_frame_unencoded);
      CHECK(cursor_dirty);
      const auto next_wait = resolve_capture_wait_deadline_us(
          next_tick_us, last_submit_us, min_interval_us, false);
      CHECK(next_wait.wait_deadline_us == next_tick_us);
      CHECK(!next_wait.extended_for_min_interval);
    }
    CHECK(received_frames == 4);

    // Recovery succeeds and clears retry state.
    const std::int64_t recover_us = next_tick_us;
    CHECK(recover_us == 1'033'332);
    if (record_capture_submit_result(last_submit_us, recover_us, true)) {
      vp_frame_unencoded = false;
      cursor_dirty = false;
    }
    CHECK(last_submit_us == 1'033'332);
    CHECK(!vp_frame_unencoded);
    CHECK(!cursor_dirty);
  }

  // 4. Queue rejection (stopped/null) vs. successful replacement in
  //    LatestFrameQueue<..., 1> (evicting an older unconsumed sample still
  //    counts as the new sample being enqueued).
  {
    LatestFrameQueue<std::uint64_t, 1> pending_frames;
    bool running = false;
    int dropped_frames = 0;
    std::int64_t last_submit_us = 0;

    auto try_queue_frame = [&](bool has_sample, std::uint64_t ts_us) -> bool {
      if (!has_sample || !running) {
        return false;
      }
      auto evicted = pending_frames.replace(ts_us);
      if (evicted.has_value()) {
        ++dropped_frames;
      }
      return true;
    };

    // Queue rejects when stopped or sample is null.
    CHECK(!record_capture_submit_result(last_submit_us, 1'000'000,
                                        try_queue_frame(true, 1'000'000)));
    CHECK(last_submit_us == 0);
    CHECK(pending_frames.empty());

    running = true;
    CHECK(!record_capture_submit_result(last_submit_us, 1'000'000,
                                        try_queue_frame(false, 1'000'000)));
    CHECK(last_submit_us == 0);
    CHECK(pending_frames.empty());

    // First accepted enqueue.
    CHECK(record_capture_submit_result(last_submit_us, 1'000'000,
                                       try_queue_frame(true, 1'000'000)));
    CHECK(last_submit_us == 1'000'000);
    CHECK(dropped_frames == 0);
    CHECK(pending_frames.peek().value_or(0) == 1'000'000);

    // Replacement while MFT has not drained yet counts as new sample enqueued.
    FramePacer pacer(120.0);
    (void)pacer.next_deadline_us(1'000'000);
    const std::int64_t next_after_replace = pacer.next_deadline_us(1'009'333);
    CHECK(next_after_replace == 1'016'666);
    CHECK(record_capture_submit_result(last_submit_us, 1'009'333,
                                       try_queue_frame(true, 1'009'333)));
    CHECK(last_submit_us == 1'009'333);
    CHECK(dropped_frames == 1);
    CHECK(pending_frames.peek().value_or(0) == 1'009'333);
    const auto wait_after_replace = resolve_capture_wait_deadline_us(
        next_after_replace, last_submit_us, min_interval_us, false);
    CHECK(wait_after_replace.wait_deadline_us == 1'016'999);
    CHECK(wait_after_replace.extended_for_min_interval);
  }

  // 5. Backpressure release followed by submit failure then recovery.
  {
    FramePacer pacer(120.0);
    std::int64_t last_submit_us = 0;
    std::int64_t next_tick_us = pacer.next_deadline_us(1'000'000);
    CHECK(record_capture_submit_result(last_submit_us, 1'000'000, true));

    // Backpressure active at late wake 1009333 -> skipped without submitting.
    next_tick_us = pacer.next_deadline_us(1'009'333);
    CHECK(next_tick_us == 1'016'666);
    CHECK(last_submit_us == 1'000'000);

    // Backpressure clears at 1016666, but submit fails -> baseline still 1000000.
    const auto w_clear = resolve_capture_wait_deadline_us(
        next_tick_us, last_submit_us, min_interval_us, false);
    CHECK(w_clear.wait_deadline_us == 1'016'666);
    CHECK(!w_clear.extended_for_min_interval);
    next_tick_us = pacer.next_deadline_us(w_clear.wait_deadline_us);
    CHECK(!record_capture_submit_result(last_submit_us,
                                        w_clear.wait_deadline_us, false));
    CHECK(last_submit_us == 1'000'000);

    // Next tick 1024999 succeeds.
    const auto w_recover = resolve_capture_wait_deadline_us(
        next_tick_us, last_submit_us, min_interval_us, false);
    CHECK(w_recover.wait_deadline_us == 1'024'999);
    CHECK(!w_recover.extended_for_min_interval);
    CHECK(record_capture_submit_result(last_submit_us,
                                       w_recover.wait_deadline_us, true));
    CHECK(last_submit_us == 1'024'999);
  }

  // 6. Urgent IDR bypasses min-interval wait; failure keeps prior baseline,
  //    and subsequent success advances baseline.
  {
    FramePacer pacer(120.0);
    std::int64_t last_submit_us = 0;
    (void)pacer.next_deadline_us(1'000'000);
    CHECK(record_capture_submit_result(last_submit_us, 1'000'000, true));
    const std::int64_t next_tick_us = pacer.next_deadline_us(1'009'333);
    CHECK(record_capture_submit_result(last_submit_us, 1'009'333, true));
    CHECK(last_submit_us == 1'009'333);

    const auto urgent_wait = resolve_capture_wait_deadline_us(
        next_tick_us, last_submit_us, min_interval_us, true);
    CHECK(urgent_wait.wait_deadline_us == 1'016'666);
    CHECK(!urgent_wait.extended_for_min_interval);

    // Urgent IDR submit fails -> baseline remains 1009333.
    CHECK(!record_capture_submit_result(last_submit_us,
                                        urgent_wait.wait_deadline_us, false));
    CHECK(last_submit_us == 1'009'333);

    // Urgent IDR retry succeeds -> baseline advances.
    CHECK(record_capture_submit_result(last_submit_us, 1'016'900, true));
    CHECK(last_submit_us == 1'016'900);
  }
}

void test_capture_color_request_and_lan_equiv_reuse_matrix() {
  using namespace deskmate::protocol;
  using namespace deskmate::windows;

  // 1. Single-source resolve_capture_color_request().
  {
    const auto r0_p010 = resolve_capture_color_request(
        0U, PixelFormat::P010, DynamicRangeMode::Sdr8Bit, 0U, false);
    CHECK(r0_p010.initial_p010_default_applied);
    CHECK(r0_p010.dynamic_range_mode == DynamicRangeMode::Sdr10Bit);
    CHECK(r0_p010.requested_dynamic_range_raw ==
          static_cast<std::uint8_t>(DynamicRangeMode::Sdr10Bit));
    CHECK(!r0_p010.unknown_dynamic_range);

    const auto r0_nv12 = resolve_capture_color_request(
        0U, PixelFormat::Nv12, DynamicRangeMode::Sdr8Bit, 0U, false);
    CHECK(!r0_nv12.initial_p010_default_applied);
    CHECK(r0_nv12.dynamic_range_mode == DynamicRangeMode::Sdr8Bit);

    const auto r1_explicit_sdr8 = resolve_capture_color_request(
        1U, PixelFormat::P010, DynamicRangeMode::Sdr8Bit, 0U, false);
    CHECK(!r1_explicit_sdr8.initial_p010_default_applied);
    CHECK(r1_explicit_sdr8.dynamic_range_mode == DynamicRangeMode::Sdr8Bit);

    const auto r1_unknown = resolve_capture_color_request(
        1U, PixelFormat::P010, DynamicRangeMode::Sdr8Bit, 99U, true);
    CHECK(!r1_unknown.initial_p010_default_applied);
    CHECK(r1_unknown.unknown_dynamic_range);
    CHECK(r1_unknown.requested_dynamic_range_raw == 99U);
  }

  StreamProfile p010_profile{};
  p010_profile.encoder = VideoEncoder::Hevc;
  p010_profile.pixel_format = PixelFormat::P010;
  p010_profile.resolution = {1920, 1200, 60};

  auto make_base_effective = [&](bool is_lan) {
    EffectiveCaptureConfig cfg{};
    cfg.valid = true;
    cfg.is_lan = is_lan;
    cfg.work_mode = WorkMode::ExtendedDisplay;
    cfg.profile = p010_profile;
    cfg.refresh_hz = 60.0;
    cfg.quality_preset = StreamQualityPreset::Standard;
    cfg.max_bitrate_mbps = 0;
    cfg.usb_high_speed_cap = false;
    cfg.monitor_handle = 0x1001;
    cfg.monitor_device_name = "\\\\.\\DISPLAY2";
    cfg.monitor_adapter_low = 11;
    cfg.monitor_adapter_high = 0;
    cfg.monitor_target_id = 22;
    cfg.is_virtual_display = true;
    cfg.vdd_backend = VirtualDisplayBackend::ParsecVdd;
    cfg.requested_color_mode = ColorProfileMode::Auto;
    cfg.effective_color_mode = ColorProfileMode::StandardSrgb;
    cfg.requested_dynamic_range_raw =
        static_cast<std::uint8_t>(DynamicRangeMode::Sdr10Bit);
    cfg.requested_dynamic_range = DynamicRangeMode::Sdr10Bit;
    cfg.effective_dynamic_range = DynamicRangeMode::Sdr10Bit;
    cfg.pixel_format = PixelFormat::P010;
    cfg.fallback_8bit = false;
    cfg.unknown_dynamic_range = false;
    cfg.peer_supports_hdr10 = true;
    cfg.hardware_main10_available = true;
    return cfg;
  };

  auto make_base_eval = [&](bool is_lan) {
    CaptureReuseEvalInput in{};
    in.is_lan = is_lan;
    in.capture_running = true;
    in.has_effective_config = true;
    in.prev_quality_revision = 0;
    in.cur_quality_revision = 0;
    in.prev_color_profile_revision = 0;
    in.cur_color_profile_revision = 1;
    in.has_prev_profile = true;
    in.prev_work_mode = WorkMode::ExtendedDisplay;
    in.prev_profile = p010_profile;
    in.prev_refresh_hz = 60.0;
    in.prev_active_pixel_format = PixelFormat::P010;
    in.active_config = make_base_effective(is_lan);
    in.desired_config = make_base_effective(is_lan);
    return in;
  };

  // 2. LAN P010 initial (color_rev=0) -> equivalent SetColorProfile (color_rev=1)
  //    -> duplicate notification (color_rev=2) -> reuse, starts stays 1, ACK kept.
  {
    CaptureLifecycleDiagnostics diag{};
    const std::uint64_t t0 = 1'000'000'000ULL;
    diag.reset(t0);

    // Initial start at +100ms, completes at +350ms (startDur=250ms), first frame at +420ms.
    diag.record_decision(t0 + 100'000'000ULL, CaptureRestartDecision::InitialStart,
                         CaptureRestartReason::InitialStart, 0U, 0U);
    diag.record_start_begin(t0 + 100'000'000ULL, CaptureRestartReason::InitialStart,
                            0U, false, 0U);
    diag.record_start_finish(t0 + 350'000'000ULL, true,
                             CaptureRestartReason::InitialStart, 0U);
    diag.record_first_frame_after_start(t0 + 420'000'000ULL);
    CHECK(diag.initial_starts == 1U);
    CHECK(diag.start_succeeded == 1U);
    CHECK(diag.restart_count == 0U);
    CHECK(diag.last_start_duration_ns == 250'000'000ULL);
    CHECK(!diag.has_last_frame_gap);  // Initial start has no prior frame gap.

    // Equivalent rev 0 -> 1 arrives at +4500ms.
    auto in1 = make_base_eval(true);
    const auto d1 = evaluate_capture_reuse(in1);
    CHECK(d1.decision == CaptureRestartDecision::ReuseEquivalentLanColorProfile);
    CHECK(d1.reason == CaptureRestartReason::EquivalentLanColorRev);
    CHECK(d1.send_color_profile_ack);
    CHECK(d1.update_color_profile_revision);
    diag.record_decision(t0 + 4'500'000'000ULL, d1.decision, d1.reason, 1U, 0U);

    // Duplicate equivalent rev 1 -> 2 arrives at +4600ms.
    auto in2 = make_base_eval(true);
    in2.prev_color_profile_revision = 1;
    in2.cur_color_profile_revision = 2;
    const auto d2 = evaluate_capture_reuse(in2);
    CHECK(d2.decision == CaptureRestartDecision::ReuseEquivalentLanColorProfile);
    CHECK(d2.send_color_profile_ack);
    CHECK(d2.update_color_profile_revision);
    diag.record_decision(t0 + 4'600'000'000ULL, d2.decision, d2.reason, 2U, 0U);

    // Same rev 2 -> 2 -> ReuseSameConfig (no extra ACK spam).
    auto in_same = make_base_eval(true);
    in_same.prev_color_profile_revision = 2;
    in_same.cur_color_profile_revision = 2;
    const auto d_same = evaluate_capture_reuse(in_same);
    CHECK(d_same.decision == CaptureRestartDecision::ReuseSameConfig);
    CHECK(d_same.reason == CaptureRestartReason::SameConfig);
    CHECK(!d_same.send_color_profile_ack);
    CHECK(!d_same.update_color_profile_revision);
    diag.record_decision(t0 + 4'700'000'000ULL, d_same.decision, d_same.reason,
                         2U, 0U);

    CHECK(diag.initial_starts == 1U);
    CHECK(diag.restart_count == 0U);
    CHECK(diag.reuse_equiv_color_count == 2U);
    CHECK(diag.reuse_same_config_count == 1U);

    const std::string text_after_reuse = format_capture_lifecycle_diagnostic(
        diag, true, t0 + 4'690'000'000ULL);
    CHECK(text_after_reuse.find(
              "captureDiag[starts=1 ok=1 fail=0 reuseSame=1 reuseEquiv=2 restarts=0") !=
          std::string::npos);
    CHECK(text_after_reuse.find("startDurMs=250.0") != std::string::npos);
    CHECK(text_after_reuse.find("frameGapMs=none") != std::string::npos);
    CHECK(text_after_reuse.find("equiv_lan_color_rev") != std::string::npos);

    std::printf(
        "[AFTER] P010 LAN rev 0->1->2: starts=%llu restarts=%llu reuseEquiv=%llu reason=%s colorRev=%llu\n",
        static_cast<unsigned long long>(diag.initial_starts),
        static_cast<unsigned long long>(diag.restart_count),
        static_cast<unsigned long long>(diag.reuse_equiv_color_count),
        capture_restart_reason_name(d2.reason),
        static_cast<unsigned long long>(diag.last_color_rev));

    // Real restart with prior frame at +4800ms, restart begins +4850ms,
    // finishes +5050ms (startDur=200ms), first frame after restart at +5180ms
    // (actual no-frame gap = 380ms, distinct from 200ms startDur).
    diag.record_start_begin(t0 + 4'850'000'000ULL,
                            CaptureRestartReason::ColorModeChanged, 3U, true,
                            t0 + 4'800'000'000ULL);
    diag.record_start_finish(t0 + 5'050'000'000ULL, true,
                             CaptureRestartReason::ColorModeChanged, 3U);
    diag.record_first_frame_after_start(t0 + 5'180'000'000ULL);
    CHECK(diag.restart_count == 1U);
    CHECK(diag.last_start_duration_ns == 200'000'000ULL);
    CHECK(diag.has_last_frame_gap);
    CHECK(diag.last_frame_gap_ns == 380'000'000ULL);
    CHECK(diag.max_frame_gap_ns == 380'000'000ULL);
    const std::string text_after_restart = format_capture_lifecycle_diagnostic(
        diag, true, t0 + 5'200'000'000ULL);
    CHECK(text_after_restart.find("startDurMs=200.0") != std::string::npos);
    CHECK(text_after_restart.find("frameGapMs=380.0") != std::string::npos);
    CHECK(text_after_restart.find("maxFrameGapMs=380.0") != std::string::npos);

    // Next restart begins (waiting): current-round done/dur/firstFrame/gap MUST
    // clear to none while historical maxFrameGapMs stays 380.0.
    diag.record_start_begin(t0 + 5'300'000'000ULL,
                            CaptureRestartReason::ForceRestart, 3U, true,
                            t0 + 5'200'000'000ULL);
    CHECK(!diag.has_last_start_done);
    CHECK(diag.last_start_duration_ns == 0U);
    CHECK(!diag.has_last_first_frame_after_start);
    CHECK(!diag.has_last_frame_gap);
    CHECK(diag.has_max_frame_gap);
    CHECK(diag.max_frame_gap_ns == 380'000'000ULL);
    const std::string text_waiting = format_capture_lifecycle_diagnostic(
        diag, true, t0 + 5'200'000'000ULL);
    std::printf("[R1-DIAG] capture-waiting: %s\n", text_waiting.c_str());
    CHECK(text_waiting.find("startDoneMs=none") != std::string::npos);
    CHECK(text_waiting.find("startDurMs=none") != std::string::npos);
    CHECK(text_waiting.find("firstFrameAfterMs=none") != std::string::npos);
    CHECK(text_waiting.find("frameGapMs=none") != std::string::npos);
    CHECK(text_waiting.find("maxFrameGapMs=380.0") != std::string::npos);

    // Failed restart records this round's done/dur and start_failed, clears
    // awaiting_first_frame_after_start, keeps frameGapMs=none and maxFrameGapMs=380.0.
    diag.record_start_finish(t0 + 5'420'000'000ULL, false,
                             CaptureRestartReason::ForceRestart, 3U);
    CHECK(diag.start_failed == 1U);
    CHECK(!diag.awaiting_first_frame_after_start);
    CHECK(diag.last_start_duration_ns == 120'000'000ULL);
    CHECK(!diag.has_last_frame_gap);
    CHECK(diag.has_max_frame_gap && diag.max_frame_gap_ns == 380'000'000ULL);
    const std::string text_failed = format_capture_lifecycle_diagnostic(
        diag, true, t0 + 5'200'000'000ULL);
    std::printf("[R1-DIAG] capture-failed: %s\n", text_failed.c_str());
    CHECK(text_failed.find("startDurMs=120.0") != std::string::npos);
    CHECK(text_failed.find("firstFrameAfterMs=none") != std::string::npos);
    CHECK(text_failed.find("frameGapMs=none") != std::string::npos);
    CHECK(text_failed.find("maxFrameGapMs=380.0") != std::string::npos);

    // Recovery restart succeeds with smaller gap (150ms): frameGapMs=150.0,
    // maxFrameGapMs stays 380.0.
    diag.record_start_begin(t0 + 5'500'000'000ULL,
                            CaptureRestartReason::CaptureNotRunning, 3U, true,
                            t0 + 5'450'000'000ULL);
    diag.record_start_finish(t0 + 5'560'000'000ULL, true,
                             CaptureRestartReason::CaptureNotRunning, 3U);
    diag.record_first_frame_after_start(t0 + 5'600'000'000ULL);
    CHECK(diag.has_last_frame_gap);
    CHECK(diag.last_frame_gap_ns == 150'000'000ULL);
    CHECK(diag.has_max_frame_gap && diag.max_frame_gap_ns == 380'000'000ULL);
    const std::string text_recovered = format_capture_lifecycle_diagnostic(
        diag, true, t0 + 5'610'000'000ULL);
    std::printf("[R1-DIAG] capture-recovered: %s\n", text_recovered.c_str());
    CHECK(text_recovered.find("startDurMs=60.0") != std::string::npos);
    CHECK(text_recovered.find("frameGapMs=150.0") != std::string::npos);
    CHECK(text_recovered.find("maxFrameGapMs=380.0") != std::string::npos);

    // Bounded ring buffer: push more than kMaxCaptureDiagEvents events.
    for (std::uint64_t i = 0; i < 20; ++i) {
      diag.record_decision(t0 + (6'000'000'000ULL + i * 100'000'000ULL),
                           CaptureRestartDecision::ReuseEquivalentLanColorProfile,
                           CaptureRestartReason::EquivalentLanColorRev, 4U + i,
                           0U);
    }
    CHECK(diag.event_count == kMaxCaptureDiagEvents);
  }

  // 3. Real changes must still restart with exact reason.
  {
    auto in = make_base_eval(true);
    in.desired_config.requested_color_mode = ColorProfileMode::DisplayP3;
    const auto d = evaluate_capture_reuse(in);
    CHECK(d.decision == CaptureRestartDecision::Restart);
    CHECK(d.reason == CaptureRestartReason::ColorModeChanged);
  }
  {
    auto in = make_base_eval(true);
    in.desired_config.requested_color_mode = ColorProfileMode::StandardSrgb;
    const auto d = evaluate_capture_reuse(in);
    CHECK(d.decision == CaptureRestartDecision::Restart);
    CHECK(d.reason == CaptureRestartReason::ColorModeChanged);
  }
  {
    auto in = make_base_eval(true);
    in.desired_config.effective_color_mode = ColorProfileMode::DisplayP3;
    const auto d = evaluate_capture_reuse(in);
    CHECK(d.decision == CaptureRestartDecision::Restart);
    CHECK(d.reason == CaptureRestartReason::ColorModeChanged);
  }
  {
    auto in = make_base_eval(true);
    in.desired_config.requested_dynamic_range = DynamicRangeMode::Hdr10Pq;
    in.desired_config.requested_dynamic_range_raw =
        static_cast<std::uint8_t>(DynamicRangeMode::Hdr10Pq);
    const auto d = evaluate_capture_reuse(in);
    CHECK(d.decision == CaptureRestartDecision::Restart);
    CHECK(d.reason == CaptureRestartReason::DynamicRangeChanged);
  }
  {
    auto in = make_base_eval(true);
    in.desired_config.effective_dynamic_range = DynamicRangeMode::Hdr10Pq;
    const auto d = evaluate_capture_reuse(in);
    CHECK(d.decision == CaptureRestartDecision::Restart);
    CHECK(d.reason == CaptureRestartReason::DynamicRangeChanged);
  }
  {
    auto in = make_base_eval(true);
    in.desired_config.fallback_8bit = true;
    const auto d = evaluate_capture_reuse(in);
    CHECK(d.decision == CaptureRestartDecision::Restart);
    CHECK(d.reason == CaptureRestartReason::FallbackStateChanged);
  }
  {
    auto in = make_base_eval(true);
    in.desired_config.pixel_format = PixelFormat::Nv12;
    const auto d = evaluate_capture_reuse(in);
    CHECK(d.decision == CaptureRestartDecision::Restart);
    CHECK(d.reason == CaptureRestartReason::PixelFormatChanged);
  }
  {
    auto in = make_base_eval(true);
    in.cur_quality_revision = 1;
    const auto d = evaluate_capture_reuse(in);
    CHECK(d.decision == CaptureRestartDecision::ReuseEquivalentLanColorProfile);
    CHECK(d.reason == CaptureRestartReason::EquivalentLanColorRev);
    CHECK(d.send_color_profile_ack);
    CHECK(d.update_color_profile_revision);
    CHECK(d.update_quality_revision);
  }
  {
    auto in = make_base_eval(true);
    in.desired_config.quality_preset = StreamQualityPreset::TextSharp;
    const auto d = evaluate_capture_reuse(in);
    CHECK(d.decision == CaptureRestartDecision::HotUpdateQuality);
    CHECK(d.reason == CaptureRestartReason::QualityChanged);
    CHECK(d.send_color_profile_ack);
    CHECK(d.update_color_profile_revision);
    CHECK(!d.update_quality_revision);
  }
  {
    auto in = make_base_eval(true);
    in.desired_config.max_bitrate_mbps = 40;
    const auto d = evaluate_capture_reuse(in);
    CHECK(d.decision == CaptureRestartDecision::HotUpdateQuality);
    CHECK(d.reason == CaptureRestartReason::QualityChanged);
    CHECK(d.send_color_profile_ack);
    CHECK(d.update_color_profile_revision);
    CHECK(!d.update_quality_revision);
  }
  {
    auto in = make_base_eval(true);
    in.desired_config.profile.resolution.width = 2560;
    const auto d = evaluate_capture_reuse(in);
    CHECK(d.decision == CaptureRestartDecision::Restart);
    CHECK(d.reason == CaptureRestartReason::ProfileChanged);
  }
  {
    auto in = make_base_eval(true);
    in.desired_config.refresh_hz = 120.0;
    const auto d = evaluate_capture_reuse(in);
    CHECK(d.decision == CaptureRestartDecision::Restart);
    CHECK(d.reason == CaptureRestartReason::RefreshRateChanged);
  }
  {
    auto in = make_base_eval(true);
    in.desired_config.monitor_device_name = "\\\\.\\DISPLAY3";
    const auto d = evaluate_capture_reuse(in);
    CHECK(d.decision == CaptureRestartDecision::Restart);
    CHECK(d.reason == CaptureRestartReason::MonitorSourceChanged);
  }
  {
    auto in = make_base_eval(true);
    in.desired_config.vdd_backend = VirtualDisplayBackend::MttVdd;
    const auto d = evaluate_capture_reuse(in);
    CHECK(d.decision == CaptureRestartDecision::Restart);
    CHECK(d.reason == CaptureRestartReason::VddBackendChanged);
  }
  {
    auto in = make_base_eval(true);
    in.desired_config.work_mode = WorkMode::MirrorDisplay;
    const auto d = evaluate_capture_reuse(in);
    CHECK(d.decision == CaptureRestartDecision::Restart);
    CHECK(d.reason == CaptureRestartReason::WorkModeChanged);
  }
  {
    auto in = make_base_eval(true);
    in.mirror_source_changed = true;
    const auto d = evaluate_capture_reuse(in);
    CHECK(d.decision == CaptureRestartDecision::Restart);
    CHECK(d.reason == CaptureRestartReason::MirrorSourceChanged);
  }
  {
    auto in = make_base_eval(true);
    in.force_restart = true;
    const auto d = evaluate_capture_reuse(in);
    CHECK(d.decision == CaptureRestartDecision::Restart);
    CHECK(d.reason == CaptureRestartReason::ForceRestart);
  }
  {
    auto in = make_base_eval(true);
    in.stopping_or_failed = true;
    const auto d = evaluate_capture_reuse(in);
    CHECK(d.decision == CaptureRestartDecision::Restart);
    CHECK(d.reason == CaptureRestartReason::CaptureStartFailed);
  }
  {
    auto in = make_base_eval(true);
    in.capture_running = false;
    in.has_prev_profile = false;
    const auto d = evaluate_capture_reuse(in);
    CHECK(d.decision == CaptureRestartDecision::InitialStart);
    CHECK(d.reason == CaptureRestartReason::InitialStart);
  }
  {
    auto in = make_base_eval(true);
    in.has_effective_config = false;
    const auto d = evaluate_capture_reuse(in);
    CHECK(d.decision == CaptureRestartDecision::Restart);
    CHECK(d.reason == CaptureRestartReason::ColorProfileRevChanged);
  }
  {
    auto in = make_base_eval(true);
    in.desired_config.hardware_main10_available = false;
    const auto d = evaluate_capture_reuse(in);
    CHECK(d.decision == CaptureRestartDecision::Restart);
    CHECK(d.reason == CaptureRestartReason::CapabilityChanged);
  }

  // 4. USB control: equivalent color_rev 0 -> 1 MUST keep legacy restart behavior.
  {
    auto in_usb = make_base_eval(false);
    const auto d_usb = evaluate_capture_reuse(in_usb);
    CHECK(d_usb.decision == CaptureRestartDecision::Restart);
    CHECK(d_usb.reason == CaptureRestartReason::ColorProfileRevChanged);
    CHECK(!d_usb.send_color_profile_ack);
    CHECK(!d_usb.update_color_profile_revision);
    std::printf(
        "[AFTER] P010 USB control rev 0->1: decision=%s reason=%s (unchanged)\n",
        capture_restart_decision_name(d_usb.decision),
        capture_restart_reason_name(d_usb.reason));
  }

  // 5. AwaitingFirstIdr keeps KeepCurrent behavior intact so IDR requests are
  //    never swallowed on equivalent reuse.
  {
    PixelFormatSyncInput sync_in{};
    sync_in.requested_dynamic_range = DynamicRangeMode::Sdr10Bit;
    sync_in.peer_supports_hdr10 = true;
    sync_in.hevc_active = true;
    sync_in.hardware_main10_available = true;
    sync_in.negotiated_pixel_format = PixelFormat::P010;
    sync_in.active_capture_pixel_format = PixelFormat::P010;
    sync_in.capture_running = true;
    sync_in.is_reconfiguring = true;
    sync_in.awaiting_first_idr = true;
    sync_in.color_profile_received = true;
    const auto sp = plan_pixel_format_sync(sync_in);
    CHECK(sp.kind == PixelFormatSyncKind::KeepCurrent);
    CHECK(sp.target_pixel_format == PixelFormat::P010);
  }
}

void test_quality_hot_update_and_startup_timing_diagnostics() {
  using namespace deskmate::protocol;
  using namespace deskmate::windows;

  auto make_nv12_eval = [](bool is_lan, double hz) {
    StreamProfile prof{};
    prof.encoder = VideoEncoder::Hevc;
    prof.pixel_format = PixelFormat::Nv12;
    prof.resolution = {2848, 1320, static_cast<std::uint16_t>(hz)};

    EffectiveCaptureConfig cfg{};
    cfg.valid = true;
    cfg.is_lan = is_lan;
    cfg.work_mode = WorkMode::ExtendedDisplay;
    cfg.profile = prof;
    cfg.refresh_hz = hz;
    cfg.quality_preset = StreamQualityPreset::Standard;
    cfg.max_bitrate_mbps = 0;
    cfg.usb_high_speed_cap = false;
    cfg.monitor_handle = 0x2001;
    cfg.monitor_device_name = "\\\\.\\DISPLAY2";
    cfg.monitor_adapter_low = 7;
    cfg.monitor_adapter_high = 0;
    cfg.monitor_target_id = 33;
    cfg.is_virtual_display = true;
    cfg.vdd_backend = VirtualDisplayBackend::ParsecVdd;
    cfg.requested_color_mode = ColorProfileMode::Auto;
    cfg.effective_color_mode = ColorProfileMode::StandardSrgb;
    cfg.requested_dynamic_range_raw =
        static_cast<std::uint8_t>(DynamicRangeMode::Sdr8Bit);
    cfg.requested_dynamic_range = DynamicRangeMode::Sdr8Bit;
    cfg.effective_dynamic_range = DynamicRangeMode::Sdr8Bit;
    cfg.pixel_format = PixelFormat::Nv12;
    cfg.fallback_8bit = false;
    cfg.unknown_dynamic_range = false;
    cfg.peer_supports_hdr10 = true;
    cfg.hardware_main10_available = false;

    CaptureReuseEvalInput in{};
    in.is_lan = is_lan;
    in.capture_running = true;
    in.has_effective_config = true;
    in.prev_quality_revision = 0;
    in.cur_quality_revision = 0;
    in.prev_color_profile_revision = 0;
    in.cur_color_profile_revision = 0;
    in.has_prev_profile = true;
    in.prev_work_mode = WorkMode::ExtendedDisplay;
    in.prev_profile = prof;
    in.prev_refresh_hz = hz;
    in.prev_active_pixel_format = PixelFormat::Nv12;
    in.active_config = cfg;
    in.desired_config = cfg;
    return in;
  };

  // 1. Live incident scenario: 120 Hz & 90 Hz HEVC NV12 running, client sends
  //    TextSharp + 30 Mbps (quality_rev 0 -> 1) -> HotUpdateQuality, no restart.
  for (double hz : {120.0, 90.0}) {
    auto in = make_nv12_eval(true, hz);
    in.cur_quality_revision = 1;
    in.desired_config.quality_preset = StreamQualityPreset::TextSharp;
    in.desired_config.max_bitrate_mbps = 30;
    const auto d = evaluate_capture_reuse(in);
    CHECK(d.decision == CaptureRestartDecision::HotUpdateQuality);
    CHECK(d.reason == CaptureRestartReason::QualityChanged);
    CHECK(d.update_quality_revision);
    CHECK(!d.update_color_profile_revision);
    CHECK(!d.send_color_profile_ack);
    CHECK(std::string(capture_restart_decision_name(d.decision)) ==
          "hot_update_quality");
  }

  // 2. quality_rev bumped but effective quality_preset & max_bitrate_mbps
  //    unchanged -> direct ReuseSameConfig with update_quality_revision=true.
  {
    auto in = make_nv12_eval(true, 120.0);
    in.cur_quality_revision = 2;
    const auto d = evaluate_capture_reuse(in);
    CHECK(d.decision == CaptureRestartDecision::ReuseSameConfig);
    CHECK(d.reason == CaptureRestartReason::SameConfig);
    CHECK(d.update_quality_revision);
    CHECK(!d.update_color_profile_revision);
    CHECK(!d.send_color_profile_ack);
  }

  // 3. quality_rev + equivalent LAN color_profile_rev bumped together.
  {
    // 3a. Preset/bitrate unchanged -> ReuseEquivalentLanColorProfile with ack.
    auto in_equiv = make_nv12_eval(true, 120.0);
    in_equiv.cur_quality_revision = 1;
    in_equiv.cur_color_profile_revision = 1;
    const auto d_equiv = evaluate_capture_reuse(in_equiv);
    CHECK(d_equiv.decision ==
          CaptureRestartDecision::ReuseEquivalentLanColorProfile);
    CHECK(d_equiv.reason == CaptureRestartReason::EquivalentLanColorRev);
    CHECK(d_equiv.send_color_profile_ack);
    CHECK(d_equiv.update_color_profile_revision);
    CHECK(d_equiv.update_quality_revision);

    // 3b. Preset/bitrate changed + equiv LAN color_rev -> HotUpdateQuality with ack.
    auto in_hot = make_nv12_eval(true, 120.0);
    in_hot.cur_quality_revision = 1;
    in_hot.cur_color_profile_revision = 1;
    in_hot.desired_config.quality_preset = StreamQualityPreset::TextSharp;
    in_hot.desired_config.max_bitrate_mbps = 30;
    const auto d_hot = evaluate_capture_reuse(in_hot);
    CHECK(d_hot.decision == CaptureRestartDecision::HotUpdateQuality);
    CHECK(d_hot.reason == CaptureRestartReason::QualityChanged);
    CHECK(d_hot.send_color_profile_ack);
    CHECK(d_hot.update_color_profile_revision);
    CHECK(d_hot.update_quality_revision);
  }

  // 4. Structural changes combined with quality_rev bump MUST still Restart.
  {
    auto in = make_nv12_eval(true, 120.0);
    in.cur_quality_revision = 1;
    in.desired_config.quality_preset = StreamQualityPreset::TextSharp;
    in.desired_config.profile.resolution.width = 1920;
    const auto d = evaluate_capture_reuse(in);
    CHECK(d.decision == CaptureRestartDecision::Restart);
    CHECK(d.reason == CaptureRestartReason::ProfileChanged);
  }
  {
    auto in = make_nv12_eval(true, 120.0);
    in.cur_quality_revision = 1;
    in.desired_config.quality_preset = StreamQualityPreset::TextSharp;
    in.desired_config.refresh_hz = 60.0;
    const auto d = evaluate_capture_reuse(in);
    CHECK(d.decision == CaptureRestartDecision::Restart);
    CHECK(d.reason == CaptureRestartReason::RefreshRateChanged);
  }
  {
    auto in = make_nv12_eval(true, 120.0);
    in.cur_quality_revision = 1;
    in.desired_config.quality_preset = StreamQualityPreset::TextSharp;
    in.desired_config.pixel_format = PixelFormat::P010;
    const auto d = evaluate_capture_reuse(in);
    CHECK(d.decision == CaptureRestartDecision::Restart);
    CHECK(d.reason == CaptureRestartReason::PixelFormatChanged);
  }
  {
    auto in = make_nv12_eval(true, 120.0);
    in.cur_quality_revision = 1;
    in.desired_config.quality_preset = StreamQualityPreset::TextSharp;
    in.desired_config.work_mode = WorkMode::MirrorDisplay;
    const auto d = evaluate_capture_reuse(in);
    CHECK(d.decision == CaptureRestartDecision::Restart);
    CHECK(d.reason == CaptureRestartReason::WorkModeChanged);
  }
  {
    auto in = make_nv12_eval(true, 120.0);
    in.cur_quality_revision = 1;
    in.desired_config.quality_preset = StreamQualityPreset::TextSharp;
    in.desired_config.monitor_device_name = "\\\\.\\DISPLAY3";
    const auto d = evaluate_capture_reuse(in);
    CHECK(d.decision == CaptureRestartDecision::Restart);
    CHECK(d.reason == CaptureRestartReason::MonitorSourceChanged);
  }
  {
    auto in = make_nv12_eval(true, 120.0);
    in.cur_quality_revision = 1;
    in.desired_config.quality_preset = StreamQualityPreset::TextSharp;
    in.force_restart = true;
    const auto d = evaluate_capture_reuse(in);
    CHECK(d.decision == CaptureRestartDecision::Restart);
    CHECK(d.reason == CaptureRestartReason::ForceRestart);
  }
  {
    auto in = make_nv12_eval(true, 120.0);
    in.cur_quality_revision = 1;
    in.has_effective_config = false;
    const auto d = evaluate_capture_reuse(in);
    CHECK(d.decision == CaptureRestartDecision::Restart);
    CHECK(d.reason == CaptureRestartReason::QualityChanged);
  }

  // 5. Hot-update failure fallback & diagnostics counters (plus default
  //    CaptureEncoder::apply_quality_live returning false for unsupported impl).
  {
    auto dummy_cap = make_capture_encoder();
    CHECK(!dummy_cap->apply_quality_live(StreamQualityPreset::TextSharp, 30));
    CHECK(!dummy_cap->startup_timings().valid);

    CaptureLifecycleDiagnostics diag{};
    const std::uint64_t t0 = 10'000'000'000ULL;
    diag.reset(t0);
    diag.record_decision(t0 + 100'000'000ULL,
                         CaptureRestartDecision::HotUpdateQuality,
                         CaptureRestartReason::QualityChanged, 1U, 1U);
    CHECK(diag.quality_hot_update_ok_count == 0U);
    CHECK(diag.quality_hot_update_fail_count == 0U);
    diag.record_quality_hot_update(t0 + 110'000'000ULL, true, 1U, 1U);
    CHECK(diag.quality_hot_update_ok_count == 1U);
    CHECK(diag.quality_hot_update_fail_count == 0U);
    CHECK(diag.last_decision == CaptureRestartDecision::HotUpdateQuality);
    CHECK(diag.last_reason == CaptureRestartReason::QualityChanged);

    diag.record_quality_hot_update(t0 + 210'000'000ULL, false, 1U, 2U);
    CHECK(diag.quality_hot_update_ok_count == 1U);
    CHECK(diag.quality_hot_update_fail_count == 1U);
    CHECK(diag.last_reason == CaptureRestartReason::QualityHotUpdateFallback);
    CHECK(std::string(capture_restart_reason_name(diag.last_reason)) ==
          "quality_hot_update_fallback");
    diag.record_start_begin(t0 + 215'000'000ULL,
                            CaptureRestartReason::QualityHotUpdateFallback, 1U,
                            true, t0 + 200'000'000ULL);
    diag.record_start_finish(t0 + 415'000'000ULL, true,
                             CaptureRestartReason::QualityHotUpdateFallback,
                             1U);
    const std::string text = format_capture_lifecycle_diagnostic(diag);
    CHECK(text.find("hotOk=1 hotFail=1") != std::string::npos);
    CHECK(text.find("quality_hot_update_fallback") != std::string::npos);
  }

  // 6. USB channel: quality hot-update & equiv reuse work, while color_rev bump
  //    and structural changes still Restart.
  {
    auto in_usb_hot = make_nv12_eval(false, 120.0);
    in_usb_hot.cur_quality_revision = 1;
    in_usb_hot.desired_config.quality_preset = StreamQualityPreset::TextSharp;
    in_usb_hot.desired_config.max_bitrate_mbps = 30;
    const auto d_usb_hot = evaluate_capture_reuse(in_usb_hot);
    CHECK(d_usb_hot.decision == CaptureRestartDecision::HotUpdateQuality);
    CHECK(d_usb_hot.reason == CaptureRestartReason::QualityChanged);
    CHECK(d_usb_hot.update_quality_revision);
    CHECK(!d_usb_hot.send_color_profile_ack);

    auto in_usb_same = make_nv12_eval(false, 120.0);
    in_usb_same.cur_quality_revision = 2;
    const auto d_usb_same = evaluate_capture_reuse(in_usb_same);
    CHECK(d_usb_same.decision == CaptureRestartDecision::ReuseSameConfig);
    CHECK(d_usb_same.update_quality_revision);

    auto in_usb_color = make_nv12_eval(false, 120.0);
    in_usb_color.cur_quality_revision = 1;
    in_usb_color.cur_color_profile_revision = 1;
    in_usb_color.desired_config.quality_preset = StreamQualityPreset::TextSharp;
    const auto d_usb_color = evaluate_capture_reuse(in_usb_color);
    CHECK(d_usb_color.decision == CaptureRestartDecision::Restart);
    CHECK(d_usb_color.reason == CaptureRestartReason::ColorProfileRevChanged);

    auto in_usb_struct = make_nv12_eval(false, 120.0);
    in_usb_struct.cur_quality_revision = 1;
    in_usb_struct.desired_config.quality_preset = StreamQualityPreset::TextSharp;
    in_usb_struct.desired_config.refresh_hz = 90.0;
    const auto d_usb_struct = evaluate_capture_reuse(in_usb_struct);
    CHECK(d_usb_struct.decision == CaptureRestartDecision::Restart);
    CHECK(d_usb_struct.reason == CaptureRestartReason::RefreshRateChanged);
  }

  // 7. Startup stage timings: first start preserved across restarts, cleared on
  //    reset, first capture/encoded frame delays recorded and formatted.
  {
    CaptureLifecycleDiagnostics diag{};
    const std::uint64_t t0 = 5'000'000'000ULL;
    diag.reset(t0);

    diag.record_start_begin(t0 + 100'000'000ULL,
                            CaptureRestartReason::InitialStart, 0U, false, 0U);
    diag.record_start_finish(t0 + 4'550'000'000ULL, true,
                             CaptureRestartReason::InitialStart, 0U);
    CaptureStartupTimings first_t{};
    first_t.valid = true;
    first_t.stop_prev_ns = 1'000'000ULL;
    first_t.vdd_topology_ns = 120'000'000ULL;
    first_t.vdd_create_ns = 2'100'000'000ULL;
    first_t.monitor_setup_ns = 850'000'000ULL;
    first_t.mf_startup_ns = 15'000'000ULL;
    first_t.d3d_duplication_ns = 620'000'000ULL;
    first_t.p010_probe_ns = 0ULL;
    first_t.encoder_create_ns = 740'000'000ULL;
    first_t.mft_enum_ns = 180'000'000ULL;
    first_t.mft_activate_ns = 400'000'000ULL;
    first_t.mft_type_config_ns = 160'000'000ULL;
    first_t.capture_start_total_ns = 1'375'000'000ULL;
    diag.record_startup_timings(first_t);
    diag.record_first_capture_frame_delay(45'000'000ULL);
    diag.record_first_frame_after_start(t0 + 4'680'000'000ULL);

    CHECK(diag.has_first_startup_timings);
    CHECK(diag.has_last_startup_timings);
    CHECK(diag.first_startup_timings.vdd_create_ns == 2'100'000'000ULL);
    CHECK(diag.first_startup_timings.has_first_capture_frame);
    CHECK(diag.first_startup_timings.first_capture_frame_ns == 45'000'000ULL);
    CHECK(diag.first_startup_timings.has_first_encoded_frame);
    CHECK(diag.first_startup_timings.first_encoded_frame_from_start_ns ==
          130'000'000ULL);
    CHECK(diag.first_startup_timings.first_encoded_frame_rel_ns ==
          4'680'000'000ULL);

    // Subsequent restart updates lastStartup but MUST keep firstStartup intact.
    diag.record_start_begin(t0 + 6'000'000'000ULL,
                            CaptureRestartReason::ForceRestart, 1U, true,
                            t0 + 5'990'000'000ULL);
    diag.record_start_finish(t0 + 6'300'000'000ULL, true,
                             CaptureRestartReason::ForceRestart, 1U);
    CaptureStartupTimings second_t{};
    second_t.valid = true;
    second_t.stop_prev_ns = 25'000'000ULL;
    second_t.encoder_create_ns = 150'000'000ULL;
    second_t.capture_start_total_ns = 275'000'000ULL;
    diag.record_startup_timings(second_t);
    diag.record_first_capture_frame_delay(20'000'000ULL);
    diag.record_first_frame_after_start(t0 + 6'360'000'000ULL);

    CHECK(diag.first_startup_timings.vdd_create_ns == 2'100'000'000ULL);
    CHECK(diag.first_startup_timings.first_capture_frame_ns == 45'000'000ULL);
    CHECK(diag.last_startup_timings.vdd_create_ns == 0ULL);
    CHECK(diag.last_startup_timings.stop_prev_ns == 25'000'000ULL);
    CHECK(diag.last_startup_timings.first_capture_frame_ns == 20'000'000ULL);
    CHECK(diag.last_startup_timings.first_encoded_frame_from_start_ns ==
          60'000'000ULL);

    const std::string text = format_capture_lifecycle_diagnostic(diag);
    CHECK(text.find("firstStartup={") != std::string::npos);
    CHECK(text.find("vddCreateMs=2100.0") != std::string::npos);
    CHECK(text.find("mftEnumMs=180.0") != std::string::npos);
    CHECK(text.find("mftActMs=400.0") != std::string::npos);
    CHECK(text.find("mftTypeMs=160.0") != std::string::npos);
    CHECK(text.find("firstCapMs=45.0") != std::string::npos);
    CHECK(text.find("firstEncMs=130.0") != std::string::npos);
    CHECK(text.find("firstEncRelMs=4680.0") != std::string::npos);
    CHECK(text.find("lastStartup={") != std::string::npos);
    CHECK(text.find("stopPrevMs=25.0") != std::string::npos);
    CHECK(text.find("firstEncMs=60.0") != std::string::npos);

    // Reset clears all hot-update counters and startup timings.
    diag.reset(t0 + 9'000'000'000ULL);
    CHECK(diag.quality_hot_update_ok_count == 0U);
    CHECK(diag.quality_hot_update_fail_count == 0U);
    CHECK(!diag.has_first_startup_timings);
    CHECK(!diag.has_last_startup_timings);
    CHECK(!diag.first_startup_timings.valid);
    CHECK(!diag.last_startup_timings.valid);
    CHECK(!diag.current_start_timings_recorded);
    CHECK(!diag.current_start_first_encoded_early);
  }

  // 8. Early first-frame race: on_frame fires BEFORE start_finish and
  //    record_startup_timings (both initial start and subsequent restart).
  {
    CaptureLifecycleDiagnostics diag{};
    const std::uint64_t t0 = 20'000'000'000ULL;
    diag.reset(t0);

    // 8a. Initial start: begin -> early first encoded frame -> finish -> timings.
    diag.record_start_begin(t0 + 100'000'000ULL,
                            CaptureRestartReason::InitialStart, 0U, false, 0U);
    diag.record_first_frame_after_start(t0 + 4'620'000'000ULL);
    CHECK(diag.current_start_first_encoded_early);
    CHECK(!diag.has_first_startup_timings);
    CHECK(!diag.has_last_startup_timings);

    diag.record_start_finish(t0 + 4'550'000'000ULL, true,
                             CaptureRestartReason::InitialStart, 0U);
    CaptureStartupTimings first_t{};
    first_t.valid = true;
    first_t.vdd_create_ns = 1'900'000'000ULL;
    first_t.capture_start_total_ns = 1'200'000'000ULL;
    first_t.has_first_capture_frame = true;
    first_t.first_capture_frame_ns = 32'000'000ULL;
    diag.record_startup_timings(first_t);

    CHECK(!diag.current_start_first_encoded_early);
    CHECK(diag.current_start_timings_recorded);
    CHECK(diag.has_first_startup_timings);
    CHECK(diag.has_last_startup_timings);
    CHECK(diag.first_startup_timings.has_first_capture_frame);
    CHECK(diag.first_startup_timings.first_capture_frame_ns == 32'000'000ULL);
    CHECK(diag.first_startup_timings.has_first_encoded_frame);
    CHECK(diag.first_startup_timings.first_encoded_frame_from_start_ns ==
          70'000'000ULL);
    CHECK(diag.first_startup_timings.first_encoded_frame_rel_ns ==
          4'620'000'000ULL);
    CHECK(diag.last_startup_timings.has_first_capture_frame);
    CHECK(diag.last_startup_timings.first_capture_frame_ns == 32'000'000ULL);
    CHECK(diag.last_startup_timings.has_first_encoded_frame);
    CHECK(diag.last_startup_timings.first_encoded_frame_from_start_ns ==
          70'000'000ULL);
    CHECK(diag.last_startup_timings.first_encoded_frame_rel_ns ==
          4'620'000'000ULL);

    // 8b. Restart: begin -> early first encoded frame (before finish & timings)
    //     MUST NOT overwrite firstStartup or stale lastStartup; finish -> timings
    //     backfills lastStartup while preserving firstStartup and new firstCapMs.
    diag.record_start_begin(t0 + 6'000'000'000ULL,
                            CaptureRestartReason::ForceRestart, 1U, true,
                            t0 + 5'950'000'000ULL);
    diag.record_first_frame_after_start(t0 + 6'290'000'000ULL);
    CHECK(diag.current_start_first_encoded_early);
    // Stale lastStartup MUST stay untouched until record_startup_timings runs.
    CHECK(diag.last_startup_timings.first_encoded_frame_rel_ns ==
          4'620'000'000ULL);
    CHECK(diag.first_startup_timings.first_encoded_frame_rel_ns ==
          4'620'000'000ULL);
    // Premature capture-frame delay update before timings commit is ignored.
    diag.record_first_capture_frame_delay(999'000'000ULL);
    CHECK(diag.last_startup_timings.first_capture_frame_ns == 32'000'000ULL);

    // Simulate frame arriving slightly before start_done_ns (clamped to 0ms).
    diag.record_start_finish(t0 + 6'300'000'000ULL, true,
                             CaptureRestartReason::ForceRestart, 1U);
    CaptureStartupTimings second_t{};
    second_t.valid = true;
    second_t.stop_prev_ns = 18'000'000ULL;
    second_t.capture_start_total_ns = 250'000'000ULL;
    second_t.has_first_capture_frame = true;
    second_t.first_capture_frame_ns = 14'000'000ULL;
    diag.record_startup_timings(second_t);

    CHECK(!diag.current_start_first_encoded_early);
    CHECK(diag.current_start_timings_recorded);
    CHECK(diag.first_startup_timings.vdd_create_ns == 1'900'000'000ULL);
    CHECK(diag.first_startup_timings.first_capture_frame_ns == 32'000'000ULL);
    CHECK(diag.first_startup_timings.first_encoded_frame_from_start_ns ==
          70'000'000ULL);
    CHECK(diag.first_startup_timings.first_encoded_frame_rel_ns ==
          4'620'000'000ULL);
    CHECK(diag.last_startup_timings.has_first_capture_frame);
    CHECK(diag.last_startup_timings.first_capture_frame_ns == 14'000'000ULL);
    CHECK(diag.last_startup_timings.has_first_encoded_frame);
    CHECK(diag.last_startup_timings.first_encoded_frame_from_start_ns == 0ULL);
    CHECK(diag.last_startup_timings.first_encoded_frame_rel_ns ==
          6'290'000'000ULL);
    CHECK(diag.last_frame_gap_ns == 340'000'000ULL);

    const std::string text = format_capture_lifecycle_diagnostic(diag);
    CHECK(text.find("firstCapMs=32.0 firstEncMs=70.0 firstEncRelMs=4620.0") !=
          std::string::npos);
    CHECK(text.find("firstCapMs=14.0 firstEncMs=0.0 firstEncRelMs=6290.0") !=
          std::string::npos);
  }
}

void test_windows_text_input_utf16_conversion() {
  using deskmate::windows::utf8_to_utf16_code_units;
  CHECK(deskmate::protocol::kInputCapTextInput == 0x2000U);
  CHECK(utf8_to_utf16_code_units("").empty());

  const auto ascii = utf8_to_utf16_code_units("Hello!");
  const std::vector<std::uint16_t> expected_ascii{'H', 'e', 'l', 'l', 'o', '!'};
  CHECK(ascii == expected_ascii);

  const auto zh = utf8_to_utf16_code_units("你好桌伴");
  const std::vector<std::uint16_t> expected_zh{0x4F60, 0x597D, 0x684C, 0x4F34};
  CHECK(zh == expected_zh);

  // 🚀 (U+1F680) -> surrogate pair (0xD83D, 0xDE80).
  const auto emoji = utf8_to_utf16_code_units("🚀");
  const std::vector<std::uint16_t> expected_emoji{0xD83D, 0xDE80};
  CHECK(emoji == expected_emoji);

  const auto mixed = utf8_to_utf16_code_units("A中🚀B");
  const std::vector<std::uint16_t> expected_mixed{0x0041, 0x4E2D, 0xD83D,
                                                  0xDE80, 0x0042};
  CHECK(mixed == expected_mixed);

  // Invalid UTF-8 sequences must return empty vector.
  CHECK(utf8_to_utf16_code_units(std::string_view("\x80", 1)).empty());
  CHECK(utf8_to_utf16_code_units(std::string_view("\xE4\xB8", 2)).empty());
  CHECK(utf8_to_utf16_code_units(std::string_view("\xED\xA0\x80", 3)).empty());
  CHECK(utf8_to_utf16_code_units(std::string_view("\xC0\xAF", 2)).empty());
  CHECK(utf8_to_utf16_code_units(std::string_view("\xF4\x90\x80\x80", 4))
            .empty());
}

void test_windows_text_input_lan_silence_and_ordered_fifo() {
  using namespace deskmate::platform;
  using namespace deskmate::windows;

  struct Pipe {
    std::mutex mu;
    std::vector<std::uint8_t> bytes;
    std::size_t offset{0};
    deskmate::protocol::IoResult read(std::span<std::uint8_t> dst) {
      std::lock_guard lock(mu);
      if (offset == bytes.size()) {
        return {deskmate::protocol::IoStatus::WouldBlock, 0};
      }
      const std::size_t n = std::min(dst.size(), bytes.size() - offset);
      std::copy_n(bytes.begin() + static_cast<std::ptrdiff_t>(offset), n,
                  dst.begin());
      offset += n;
      return {deskmate::protocol::IoStatus::Ok, n};
    }
    deskmate::protocol::IoResult write(std::span<const std::uint8_t> src) {
      std::lock_guard lock(mu);
      bytes.insert(bytes.end(), src.begin(), src.end());
      return {deskmate::protocol::IoStatus::Ok, src.size()};
    }
  };
  class PipeTransport final : public LinkTransport {
   public:
    PipeTransport(std::shared_ptr<Pipe> rx, std::shared_ptr<Pipe> tx)
        : rx_(std::move(rx)), tx_(std::move(tx)) {}
    deskmate::protocol::IoResult read(std::span<std::uint8_t> dst) override {
      return rx_->read(dst);
    }
    deskmate::protocol::IoResult write(
        std::span<const std::uint8_t> src) override {
      return tx_->write(src);
    }
    [[nodiscard]] bool alive() const override { return true; }
    void set_lan_silenced(bool silenced) override {
      silenced_.store(silenced, std::memory_order_release);
    }
    [[nodiscard]] bool is_lan_silenced() const override {
      return silenced_.load(std::memory_order_acquire);
    }

   private:
    std::shared_ptr<Pipe> rx_;
    std::shared_ptr<Pipe> tx_;
    std::atomic<bool> silenced_{false};
  };

  auto h2d = std::make_shared<Pipe>();
  auto d2h = std::make_shared<Pipe>();
  AoaIdentity id;
  id.product = "Pad-WinText";
  id.port_path = "lan:win-text";
  SessionLink link(std::make_unique<PipeTransport>(d2h, h2d), id, 77U,
                   0x22334455U, 1U, 1920, 1200, 60, false, true);
  deskmate::protocol::SteadyClock clock;
  PipeTransport dev_io(h2d, d2h);
  deskmate::protocol::DeviceSession device(
      dev_io, clock,
      make_device_session_config(0x66778899U, 1920, 1200, 60, false),
      nullptr);
  device.start();
  for (int i = 0; i < 16; ++i) {
    device.pump();
    link.pump();
    if (link.state() == deskmate::protocol::SessionState::Streaming) {
      break;
    }
  }
  link.submit_video(std::vector<std::uint8_t>{0x00, 0x00, 0x00, 0x01, 0x65}, 1U,
                    true);
  link.pump();
  device.pump();
  CHECK(device.state() == deskmate::protocol::SessionState::Streaming);
  CHECK(device.peer_supports_text_input());
  CHECK(link.input_requested());

  // 1. Non-silenced: ordered FIFO preserves "中" -> Backspace(0x2A) -> "文".
  CHECK(device.send_text_input("中").has_value());
  deskmate::protocol::InputEvent bs{};
  bs.kind = deskmate::protocol::InputKind::Key;
  bs.flags = deskmate::protocol::kKeyFlagDown;
  bs.keycode = 0x2AU;
  CHECK(device.send_input(bs) == deskmate::protocol::SessionCommandStatus::Ok);
  CHECK(device.send_text_input("文").has_value());
  for (int i = 0; i < 8; ++i) {
    device.pump();
    link.pump();
  }
  const auto items = link.take_ordered_input_and_text();
  CHECK(items.size() == 3U);
  CHECK(items[0].is_text && items[0].text.text == "中");
  CHECK(!items[1].is_text && items[1].input.keycode == 0x2AU);
  CHECK(items[2].is_text && items[2].text.text == "文");

  // 2. Silenced LAN link must deny input_requested and drop text/ordered batches
  // immediately inside pump() so nothing replays after un-silencing.
  link.set_lan_silenced(true);
  CHECK(!link.input_requested());
  CHECK(device.send_text_input("silenced-win").has_value());
  CHECK(device.send_input(bs) == deskmate::protocol::SessionCommandStatus::Ok);
  for (int i = 0; i < 8; ++i) {
    device.pump();
    link.pump();
  }
  // Un-silence BEFORE calling take_* — proves pump() itself discarded them!
  link.set_lan_silenced(false);
  CHECK(link.input_requested());
  CHECK(link.take_text_input_messages().empty());
  CHECK(link.take_ordered_input_and_text().empty());

  // 3. Mid-batch silence transition: injecting item 1 flips lan_silenced=true,
  // item 2 must be aborted immediately without being injected.
  std::vector<deskmate::protocol::OrderedHostInputItem> two_texts;
  {
    deskmate::protocol::OrderedHostInputItem t1{};
    t1.seq = 1;
    t1.is_text = true;
    t1.text.text = "first";
    two_texts.push_back(t1);
    deskmate::protocol::OrderedHostInputItem t2{};
    t2.seq = 2;
    t2.is_text = true;
    t2.text.text = "second";
    two_texts.push_back(t2);
  }
  std::vector<std::string> delivered;
  (void)dispatch_ordered_input_and_pen_batch(
      two_texts, {},
      [&]() { return !link.is_lan_silenced() && link.input_requested(); },
      [&](const deskmate::protocol::InputEvent&) {},
      [&](std::string_view text) {
        delivered.emplace_back(text);
        link.set_lan_silenced(true);
      },
      [&](const deskmate::protocol::PenInputEvent&) {});
  CHECK(delivered.size() == 1U && delivered[0] == "first");
  link.set_lan_silenced(false);

  // 4. Mid-batch true->false silence flap inside item 1 callback must still
  // reject item 2 via lan_silence_generation mismatch.
  delivered.clear();
  const std::uint64_t batch_gen = link.lan_silence_generation();
  (void)dispatch_ordered_input_and_pen_batch(
      two_texts, {},
      [&]() {
        return !link.is_lan_silenced() &&
               link.lan_silence_generation() == batch_gen &&
               link.input_requested();
      },
      [&](const deskmate::protocol::InputEvent&) {},
      [&](std::string_view text) {
        delivered.emplace_back(text);
        link.set_lan_silenced(true);
        link.set_lan_silenced(false);
      },
      [&](const deskmate::protocol::PenInputEvent&) {});
  CHECK(delivered.size() == 1U && delivered[0] == "first");
  CHECK(link.lan_silence_generation() == batch_gen + 2U);
}

void test_topology_pointer_up_commit_and_capture_changed() {
  using namespace deskmate::windows;

  TopologyDisplayItem primary;
  primary.id = 1;
  primary.handle = 0x101;
  primary.device_name = R"(\\.\DISPLAY1)";
  primary.name = "Primary";
  primary.x = 0.0;
  primary.y = 0.0;
  primary.width = 1920.0;
  primary.height = 1080.0;
  primary.is_primary = true;

  TopologyDisplayItem ext;
  ext.id = 2;
  ext.handle = 0x202;
  ext.device_name = R"(\\.\DISPLAY2)";
  ext.name = "Tablet";
  ext.x = 1920.0;
  ext.y = 0.0;
  ext.width = 1600.0;
  ext.height = 1000.0;
  ext.is_virtual = true;
  ext.is_deskmate_virtual = true;

  TopologyDisplayItem ghost;
  ghost.id = kGhostPreviewDisplayId;
  ghost.name = "Ghost";
  ghost.x = -1400.0;
  ghost.y = 40.0;
  ghost.width = 1400.0;
  ghost.height = 900.0;
  ghost.is_virtual = true;
  ghost.is_deskmate_virtual = true;
  ghost.is_ghost_preview = true;

  // 1. Normal drag pointer-up where ReleaseCapture() synchronously fires
  //    WM_CAPTURECHANGED: layout snapshot must still commit once AFTER release,
  //    ghost entries must be omitted, and state must be fully reset.
  {
    TopologyInteractionState state;
    state.dragging = true;
    state.drag_candidate_id = ext.id;
    state.drag_start = {primary, ext};
    TopologyDisplayItem moved_ext = ext;
    moved_ext.x = -1600.0;
    moved_ext.y = 80.0;
    state.preview = {primary, moved_ext, ghost};
    state.guides = {{true, 0.0, -1600.0, 1920.0}};

    bool capture_held = true;
    int release_calls = 0;
    int capture_changed_calls = 0;
    int commit_calls = 0;
    bool commit_saw_capture_released = false;
    TopologyDragCommitSnapshot committed;

    const auto snap = finish_topology_pointer_up(
        state,
        [&]() {
          ++release_calls;
          capture_held = false;
          // Simulate synchronous Win32 WM_CAPTURECHANGED callback.
          ++capture_changed_calls;
          cancel_topology_interaction(state);
        },
        [&](const TopologyDragCommitSnapshot& s) {
          ++commit_calls;
          commit_saw_capture_released = !capture_held;
          committed = s;
        });

    CHECK(release_calls == 1);
    CHECK(capture_changed_calls == 1);
    CHECK(commit_calls == 1);
    CHECK(commit_saw_capture_released);
    CHECK(snap.kind == TopologyCommitKind::ApplyLayout);
    CHECK(committed.kind == TopologyCommitKind::ApplyLayout);
    CHECK(committed.layout_items.size() == 2U);
    CHECK(committed.layout_items[0].device_name == R"(\\.\DISPLAY1)");
    CHECK(committed.layout_items[1].device_name == R"(\\.\DISPLAY2)");
    CHECK(std::abs(committed.layout_items[1].x - (-1600.0)) < 0.5);
    CHECK(std::abs(committed.layout_items[1].y - 80.0) < 0.5);
    CHECK(!state.dragging && !state.dragging_group && !state.swap_preview);
    CHECK(state.drag_candidate_id == 0U);
    CHECK(state.drag_group_ids.empty());
    CHECK(state.drag_start.empty());
    CHECK(state.preview.empty());
    CHECK(state.guides.empty());
  }

  // 1b. Group drag pointer-up with synchronous WM_CAPTURECHANGED commits all
  //     non-ghost screens in the preview.
  {
    TopologyInteractionState state;
    state.dragging = true;
    state.dragging_group = true;
    state.drag_candidate_id = 0;
    state.drag_group_ids = {primary.id, ext.id};
    TopologyDisplayItem shifted_ext = ext;
    shifted_ext.x = 0.0;
    shifted_ext.y = 1080.0;
    state.preview = {primary, shifted_ext};

    int commit_calls = 0;
    TopologyDragCommitSnapshot committed;
    finish_topology_pointer_up(
        state, [&]() { cancel_topology_interaction(state); },
        [&](const TopologyDragCommitSnapshot& s) {
          ++commit_calls;
          committed = s;
        });
    CHECK(commit_calls == 1);
    CHECK(committed.kind == TopologyCommitKind::ApplyLayout);
    CHECK(committed.layout_items.size() == 2U);
    CHECK(std::abs(committed.layout_items[1].y - 1080.0) < 0.5);
    CHECK(!state.dragging && !state.dragging_group && state.preview.empty());
  }

  // 2. Ghost preview drag pointer-up with synchronous WM_CAPTURECHANGED still
  //    commits default position (Left = 1).
  {
    TopologyInteractionState state;
    state.dragging = true;
    state.drag_candidate_id = kGhostPreviewDisplayId;
    state.drag_start = {primary, ghost};
    state.preview = {primary, ghost};

    bool capture_held = true;
    int commit_calls = 0;
    bool commit_after_release = false;
    TopologyDragCommitSnapshot committed;
    finish_topology_pointer_up(
        state,
        [&]() {
          capture_held = false;
          cancel_topology_interaction(state);
        },
        [&](const TopologyDragCommitSnapshot& s) {
          ++commit_calls;
          commit_after_release = !capture_held;
          committed = s;
        });

    CHECK(commit_calls == 1);
    CHECK(commit_after_release);
    CHECK(committed.kind == TopologyCommitKind::SetDefaultPosition);
    CHECK(committed.default_position_code == 1);  // Left
    CHECK(!state.dragging && state.drag_candidate_id == 0U &&
          state.preview.empty());
  }

  // 3. External WM_CAPTURECHANGED (e.g., Alt-Tab / popup stealing capture)
  //    cancels drag completely and never commits.
  {
    TopologyInteractionState state;
    state.dragging = true;
    state.dragging_group = false;
    state.swap_preview = true;
    state.drag_candidate_id = ext.id;
    state.drag_group_ids = {ext.id};
    state.drag_start = {primary, ext};
    state.preview = {primary, ext};
    state.guides = {{false, 0.0, 0.0, 1080.0}};

    cancel_topology_interaction(state);

    CHECK(!state.dragging);
    CHECK(!state.dragging_group);
    CHECK(!state.swap_preview);
    CHECK(state.drag_candidate_id == 0U);
    CHECK(state.drag_group_ids.empty());
    CHECK(state.drag_start.empty());
    CHECK(state.preview.empty());
    CHECK(state.guides.empty());

    int commit_calls = 0;
    const auto snap = finish_topology_pointer_up(
        state, [&]() {},
        [&](const TopologyDragCommitSnapshot&) { ++commit_calls; });
    CHECK(commit_calls == 0);
    CHECK(snap.kind == TopologyCommitKind::None);
  }

  // 4. Click without exceeding drag threshold releases capture and never commits.
  {
    TopologyInteractionState state;
    state.dragging = false;
    state.drag_candidate_id = ext.id;
    state.drag_start = {primary, ext};
    state.preview = {primary, ext};

    int release_calls = 0;
    int commit_calls = 0;
    const auto snap = finish_topology_pointer_up(
        state,
        [&]() {
          ++release_calls;
          cancel_topology_interaction(state);
        },
        [&](const TopologyDragCommitSnapshot&) { ++commit_calls; });
    CHECK(release_calls == 1);
    CHECK(commit_calls == 0);
    CHECK(snap.kind == TopologyCommitKind::None);
    CHECK(state.drag_candidate_id == 0U);
    CHECK(state.preview.empty());
  }
}

void test_monitor_layout_apply_result_semantics() {
  using namespace deskmate::windows;

  // Empty placements is a successful no-op.
  {
    MonitorLayoutApplyResult out;
    CHECK(apply_monitor_layout({}, &out));
    CHECK(out.ok);
    CHECK(out.unchanged_count == 0U);
    CHECK(out.staged_count == 0U);
    CHECK(out.failed_count == 0U);
    CHECK(!out.global_apply_attempted);
  }

#ifndef _WIN32
  // Non-empty placements on non-Windows host cannot resolve and must fail.
  {
    MonitorLayoutApplyResult out;
    MonitorPlacement mp{};
    mp.handle = 0x202;
    mp.device_name = R"(\\.\DISPLAY2)";
    mp.left = -1600;
    mp.top = 0;
    CHECK(!apply_monitor_layout({mp}, &out));
    CHECK(!out.ok);
    CHECK(out.failed_count == 1U);
    CHECK(out.summary.find(R"(\\.\DISPLAY2)") != std::string::npos);
    CHECK(out.summary.find("(-1600,0)") != std::string::npos);
  }
#endif

  // 1a. All resolve failures must return false (never misreport success).
  {
    const auto res = summarize_monitor_layout_apply(
        {
            {"", 0xBEEF, 1920, 0, MonitorPlacementStageStatus::ResolveFailed, 0},
        },
        false, 0);
    CHECK(!res.ok);
    CHECK(res.failed_count == 1U);
    CHECK(res.staged_count == 0U);
    CHECK(res.summary.find("handle=0xbeef") != std::string::npos);
    CHECK(res.summary.find("(1920,0)") != std::string::npos);
    CHECK(res.summary.find("resolve_failed") != std::string::npos);
  }

  // 1b. All EnumDisplaySettings failures must return false with error code.
  {
    const auto res = summarize_monitor_layout_apply(
        {
            {R"(\\.\DISPLAY2)", 0x202, -1200, 0,
             MonitorPlacementStageStatus::QuerySettingsFailed, 5},
        },
        false, 0);
    CHECK(!res.ok);
    CHECK(res.failed_count == 1U);
    CHECK(res.summary.find("enum_settings_failed code=5") != std::string::npos);
  }

  // 1c. All staging failures must return false with Win32 LONG code.
  {
    const auto res = summarize_monitor_layout_apply(
        {
            {R"(\\.\DISPLAY2)", 0x202, 1920, 120,
             MonitorPlacementStageStatus::StageFailed, -2},
        },
        false, 0);
    CHECK(!res.ok);
    CHECK(res.failed_count == 1U);
    CHECK(res.summary.find(R"(\\.\DISPLAY2)") != std::string::npos);
    CHECK(res.summary.find("(1920,120)") != std::string::npos);
    CHECK(res.summary.find("stage_failed code=-2") != std::string::npos);
  }

  // 2. Partial staged + partial failed must return false even if global apply
  //    reported DISP_CHANGE_SUCCESSFUL (0).
  {
    const auto res = summarize_monitor_layout_apply(
        {
            {R"(\\.\DISPLAY1)", 0x101, 0, 0,
             MonitorPlacementStageStatus::Staged, 0},
            {R"(\\.\DISPLAY2)", 0x202, -1600, 0,
             MonitorPlacementStageStatus::StageFailed, -1},
        },
        true, 0);
    CHECK(!res.ok);
    CHECK(res.staged_count == 1U);
    CHECK(res.failed_count == 1U);
    CHECK(res.summary.find("failed=1") != std::string::npos);
    CHECK(res.summary.find("stage_failed code=-1") != std::string::npos);
  }

  // 3. All unchanged (no-op with zero failures) returns true.
  {
    const auto res = summarize_monitor_layout_apply(
        {
            {R"(\\.\DISPLAY1)", 0x101, 0, 0,
             MonitorPlacementStageStatus::Unchanged, 0},
            {R"(\\.\DISPLAY2)", 0x202, 1920, 0,
             MonitorPlacementStageStatus::Unchanged, 0},
        },
        false, 0);
    CHECK(res.ok);
    CHECK(res.unchanged_count == 2U);
    CHECK(res.staged_count == 0U);
    CHECK(res.failed_count == 0U);
    CHECK(res.summary.empty());
  }

  // 4a. All staged (plus optional unchanged) and global apply == 0 succeeds.
  {
    const auto res = summarize_monitor_layout_apply(
        {
            {R"(\\.\DISPLAY1)", 0x101, 0, 0,
             MonitorPlacementStageStatus::Unchanged, 0},
            {R"(\\.\DISPLAY2)", 0x202, -1600, 0,
             MonitorPlacementStageStatus::Staged, 0},
        },
        true, 0);
    CHECK(res.ok);
    CHECK(res.unchanged_count == 1U);
    CHECK(res.staged_count == 1U);
    CHECK(res.failed_count == 0U);
    CHECK(res.summary.empty());
  }

  // 4b. Global apply failure must return false with Win32 code.
  {
    const auto res = summarize_monitor_layout_apply(
        {
            {R"(\\.\DISPLAY2)", 0x202, -1600, 0,
             MonitorPlacementStageStatus::Staged, 0},
        },
        true, -1);
    CHECK(!res.ok);
    CHECK(res.staged_count == 1U);
    CHECK(res.failed_count == 0U);
    CHECK(res.summary.find("global_apply_failed code=-1") != std::string::npos);
  }

  // 4c. Staged changes without global apply must return false.
  {
    const auto res = summarize_monitor_layout_apply(
        {
            {R"(\\.\DISPLAY2)", 0x202, -1600, 0,
             MonitorPlacementStageStatus::Staged, 0},
        },
        false, 0);
    CHECK(!res.ok);
    CHECK(res.summary.find("global_apply_skipped") != std::string::npos);
  }
}

void test_async_event_bridge_revoke_and_capture_metrics_concurrency() {
  using namespace deskmate::windows;

  // Capture metric snapshot under mutex must only ever observe either an
  //    inactive (null) slot or a single coherent CaptureEncoder instance across
  //    concurrent detach/publish churn.
  {
    struct FakeCapture final : public CaptureEncoder {
      std::uint64_t base{};
      explicit FakeCapture(std::uint64_t id) : base(id * 100U) {}
      bool start(const CaptureOptions&, FrameCallback, FailureCallback,
                 std::string&) override {
        return true;
      }
      void request_keyframe() override {}
      void stop() override {}
      [[nodiscard]] bool running() const override { return true; }
      [[nodiscard]] std::uint64_t received_frame_count() const override {
        return base + 1U;
      }
      [[nodiscard]] std::uint64_t encoded_frame_count() const override {
        return base + 2U;
      }
      [[nodiscard]] std::uint64_t keyframe_count() const override {
        return base + 3U;
      }
      [[nodiscard]] std::uint64_t mft_congestion_skips() const override {
        return base + 4U;
      }
      [[nodiscard]] std::uint64_t usb_congestion_skips() const override {
        return base + 5U;
      }
    };

    std::mutex mu;
    std::unique_ptr<CaptureEncoder> slot;
    std::atomic<bool> done{false};
    std::atomic<int> active_reads{0};
    std::atomic<int> inactive_reads{0};
    std::promise<void> reader_started;
    auto reader_started_future = reader_started.get_future();

    std::thread reader([&]() {
      reader_started.set_value();
      while (!done.load(std::memory_order_acquire)) {
        const CaptureMetricSnapshot snap =
            snapshot_capture_metrics_locked(slot, mu);
        if (!snap.active) {
          CHECK(snap.received_frames == 0U && snap.encoded_frames == 0U &&
                snap.keyframes == 0U && snap.mft_congestion_skips == 0U &&
                snap.usb_congestion_skips == 0U);
          inactive_reads.fetch_add(1, std::memory_order_relaxed);
        } else {
          const std::uint64_t base = snap.received_frames - 1U;
          CHECK(base >= 100U && (base % 100U) == 0U);
          CHECK(snap.encoded_frames == base + 2U);
          CHECK(snap.keyframes == base + 3U);
          CHECK(snap.mft_congestion_skips == base + 4U);
          CHECK(snap.usb_congestion_skips == base + 5U);
          active_reads.fetch_add(1, std::memory_order_relaxed);
        }
      }
    });

    reader_started_future.wait();
    for (std::uint64_t gen = 1; gen <= 2000; ++gen) {
      std::unique_ptr<CaptureEncoder> old_cap;
      {
        std::lock_guard lock(mu);
        old_cap = std::move(slot);
      }
      // Simulate out-of-lock stop/destroy before publishing replacement.
      old_cap.reset();
      auto next_cap = std::make_unique<FakeCapture>(gen);
      {
        std::lock_guard lock(mu);
        slot = std::move(next_cap);
      }
      if ((gen % 64U) == 0U && active_reads.load(std::memory_order_acquire) == 0) {
        std::this_thread::yield();
      }
    }
    const auto wait_deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (active_reads.load(std::memory_order_acquire) == 0 &&
           std::chrono::steady_clock::now() < wait_deadline) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    done.store(true, std::memory_order_release);
    reader.join();

    CHECK(active_reads.load(std::memory_order_acquire) > 0);
    CHECK(inactive_reads.load(std::memory_order_acquire) >= 0);
  }
}

const std::vector<std::string> kExpectedMftShutdown{
    "EndStreaming", "ReleaseSubInterfaces", "Shutdown", "ReleaseEncoder",
    "ReleaseCallback", "ReleaseEventState", "ShutdownObject",
    "ReleaseActivation",
};

struct MockMftShutdown {
  struct Reference {
    std::vector<std::string>& steps;
    const char* reset_step;

    explicit operator bool() const { return true; }
    Reference* operator->() { return this; }
    void Reset() { steps.emplace_back(reset_step); }
    void ShutdownObject() { steps.emplace_back("ShutdownObject"); }
  };

  void Shutdown() { steps.emplace_back("Shutdown"); }

  void run() {
    deskmate::windows::capture_detail::shutdown_mft_resources(
        encoder, callback, activation,
        [&] { steps.emplace_back("EndStreaming"); },
        [&] { steps.emplace_back("ReleaseSubInterfaces"); },
        [&] { return this; },
        [&] { steps.emplace_back("ReleaseEventState"); });
  }

  std::vector<std::string> steps;
  Reference encoder{steps, "ReleaseEncoder"};
  Reference callback{steps, "ReleaseCallback"};
  Reference activation{steps, "ReleaseActivation"};
};

void test_mft_events_wake_encoder_wait() {
  using namespace deskmate::windows;
  using namespace deskmate::windows::capture_detail;

#ifdef _WIN32
  const auto close_handle = [](void* handle) { (void)CloseHandle(handle); };
  const std::unique_ptr<void, decltype(close_handle)> work_handle(
      CreateEventW(nullptr, FALSE, FALSE, nullptr), close_handle);
  const std::unique_ptr<void, decltype(close_handle)> wake_handle(
      CreateEventW(nullptr, FALSE, FALSE, nullptr), close_handle);
  CHECK(work_handle && wake_handle);
  const auto work = work_handle.get();
  const auto wake = wake_handle.get();
  const auto wait_backend = wait_for_win32_encoder_events;
  const auto signal = [&] { signal_win32_encoder_event(wake); };
#else
  // Adapt only the OS primitives. The production helper selects the handles
  // and the production Invoke path sends the wake after handling the event.
  const int work = 1;
  const int wake = 2;
  std::mutex mutex;
  std::condition_variable cv;
  bool wake_signaled = false;
  const auto wait_backend = [&](std::span<const int> handles,
                                std::uint32_t timeout_ms) {
    std::unique_lock lock(mutex);
    if (!cv.wait_for(lock, std::chrono::milliseconds(timeout_ms), [&] {
          return wake_signaled &&
                 std::find(handles.begin(), handles.end(), wake) != handles.end();
        })) {
      return false;
    }
    wake_signaled = false;
    return true;
  };
  const auto signal = [&] {
    {
      std::lock_guard lock(mutex);
      wake_signaled = true;
    }
    cv.notify_one();
  };
#endif

  enum class Event { NeedInput, HaveOutput };
  const std::atomic<bool> running{true};
  for (const auto event : {Event::NeedInput, Event::HaveOutput}) {
    MftEventLifecycle life;
    std::optional<Event> handled_event;
    CHECK(life.begin([] { return true; }) ==
          MftEventLifecycle::BeginResult::Started);
    std::promise<void> waiter_started;
    auto waiter = std::async(std::launch::async, [&] {
      waiter_started.set_value();
      return wait_for_encoder_events(running, work, wake, 500, wait_backend);
    });
    waiter_started.get_future().wait();
    const bool invoked = invoke_mft_event_callback<Event>(
        life, [event] { return std::optional{event}; },
        [&](Event& kind) { handled_event = kind; return true; },
        [] { return true; }, signal);
    CHECK(waiter.get());
    CHECK(invoked);
    CHECK(handled_event == event);
    CHECK(!wait_for_encoder_events(running, work, wake, 0, wait_backend));
  }
}

void test_mft_shutdown_with_idle_subscription() {
  using namespace deskmate::windows;
  using namespace deskmate::windows::capture_detail;
  using namespace std::chrono_literals;

  MftEventLifecycle life;
  int begins = 0;
  const auto begin = [&] { ++begins; return true; };
  CHECK(life.begin(begin) == MftEventLifecycle::BeginResult::Started);
  CHECK(invoke_mft_event_callback<int>(
      life, [] { return std::optional{1}; },
      [](int&) { return true; }, begin));
  CHECK(begins == 2);
  CHECK(life.has_pending_request());

  MockMftShutdown resources;
  CHECK(finish_retired_mft_resources(&life, 2ms, [&] { resources.run(); }));
  CHECK(resources.steps == kExpectedMftShutdown);
  CHECK(life.drained());
  CHECK(life.has_pending_request());

  // Simulate the shutdown completion arriving after the owner's bridge refs
  // have been released. MF_E_SHUTDOWN still consumes the outstanding request.
  int ended = 0;
  int handled = 0;
  const auto late_end = [&]() -> std::optional<int> {
    ++ended;
    return std::nullopt;
  };
  const auto handle = [&](int&) { ++handled; return true; };
  CHECK(!invoke_mft_event_callback<int>(life, late_end, handle, begin));
  CHECK(!invoke_mft_event_callback<int>(life, late_end, handle, begin));
  CHECK(ended == 2);
  CHECK(handled == 0);
  CHECK(begins == 2);
  CHECK(!life.has_pending_request());
  CHECK(life.drained());
}

void test_mft_reaper_retries_late_callback() {
  using namespace deskmate::windows;
  using namespace deskmate::windows::capture_detail;
  using namespace std::chrono_literals;

  auto life = std::make_shared<MftEventLifecycle>();
  CHECK(life->begin([] { return true; }) ==
        MftEventLifecycle::BeginResult::Started);
  std::promise<void> callback_entered;
  std::promise<void> allow_callback_exit;
  auto callback = std::async(std::launch::async, [&] {
    return invoke_mft_event_callback<int>(
        *life, [&]() -> std::optional<int> {
          callback_entered.set_value();
          allow_callback_exit.get_future().wait();
          return std::nullopt;
        }, [](int&) { return true; }, [] { return true; });
  });
  callback_entered.get_future().wait();

  std::atomic<int> shutdown_calls{0};
  auto resources = std::make_shared<MockMftShutdown>();
  const std::weak_ptr<MockMftShutdown> retained = resources;
  const MftShutdownAction shutdown = [&] {
    ++shutdown_calls;
    resources->run();
  };
  std::vector<std::string> steps;
  MftReaper reaper(30ms, 2ms);
  const bool closed_in_foreground = finish_retired_mft_resources(
      life.get(), 2ms, shutdown);
  reaper.retire(life, [resources = std::move(resources), &steps,
                       &shutdown_calls] {
    ++shutdown_calls;
    resources->run();
    steps = resources->steps;
  });
  const bool retired_before_callback = reaper.wait_until_idle(75ms);
  const bool retained_during_timeout = !retained.expired();
  const bool shutdown_during_timeout = shutdown_calls.load() != 0;
  allow_callback_exit.set_value();
  CHECK(!callback.get());

  CHECK(!closed_in_foreground);
  CHECK(!retired_before_callback);
  CHECK(retained_during_timeout);
  CHECK(!shutdown_during_timeout);
  CHECK(reaper.wait_until_idle(1s));
  CHECK(retained.expired());
  CHECK(steps == kExpectedMftShutdown);
  CHECK(shutdown_calls.load() == 1);
}

void test_mft_reaper_interrupts_exit_drain() {
  using namespace deskmate::windows;
  using namespace deskmate::windows::capture_detail;
  using namespace std::chrono_literals;

  auto life = std::make_shared<MftEventLifecycle>();
  CHECK(life->begin([] { return true; }) ==
        MftEventLifecycle::BeginResult::Started);
  CHECK(life->enter_callback() == MftEventLifecycle::CallbackEntry::Claimed);
  std::atomic<bool> shutdown{false};
  auto reaper = std::make_unique<MftReaper>(5s, 250ms);
  reaper->retire(life, [&] { shutdown = true; });
  const auto deadline = std::chrono::steady_clock::now() + 1s;
  while (!life->closing() && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::yield();
  }
  CHECK(life->closing());
  const auto start = std::chrono::steady_clock::now();
  reaper.reset();
  CHECK(std::chrono::steady_clock::now() - start < 1s);
  CHECK(!shutdown.load());
  life->exit_callback();
}

void test_mft_shutdown_protocol_and_topology_primary_normalization() {
  using namespace deskmate::windows;

  // Exercise the production lifecycle state machine used by Invoke(). The
  // fake EndGetEvent records its thread and ordering just like the COM bridge.
  {
    MftEventLifecycle life;
    int begins = 0;
    CHECK(life.begin([&] { ++begins; return true; }) ==
          MftEventLifecycle::BeginResult::Started);
    std::vector<int> order;
    const auto callback_thread = std::this_thread::get_id();
    CHECK(invoke_mft_event_callback<int>(life,
        [&]() -> std::optional<int> {
          if (std::this_thread::get_id() != callback_thread) ++failures;
          order.push_back(1);
          return 7;
        },
        [&](int& value) { if (value != 7) ++failures; order.push_back(2); return true; },
        [&] { order.push_back(3); ++begins; return true; }));
    CHECK((order == std::vector<int>{1, 2, 3}));
    CHECK(begins == 2);
    CHECK(life.pending_count() == 1);
    CHECK(life.begin([&] { ++begins; return true; }) ==
          MftEventLifecycle::BeginResult::AlreadyPending);
    // The next notification consumes the re-armed subscription exactly once.
    CHECK(invoke_mft_event_callback<int>(life,
        [&]() -> std::optional<int> { order.push_back(4); return 8; },
        [&](int&) { order.push_back(5); return true; },
        [&] { order.push_back(6); ++begins; return true; }));
    CHECK(begins == 3);
    CHECK((order == std::vector<int>{1, 2, 3, 4, 5, 6}));
    CHECK(!invoke_mft_event_callback<int>(life,
        []() -> std::optional<int> { return std::nullopt; },
        [](int&) { return true; }, [&] { ++begins; return true; }));
    CHECK(begins == 3);
    CHECK(life.close_and_wait(std::chrono::milliseconds(20)));
  }

  // A callback that fires synchronously from BeginGetEvent is deferred by the
  // production lifecycle until the outer BeginGetEvent has returned. This
  // verifies the re-entry path and that the subscription is not duplicated.
  {
    MftEventLifecycle life;
    int begins = 0;
    int handled = 0;
    bool inside_begin = false;
    const auto result = life.begin([&] {
      ++begins;
      if (begins > 1) return true;
      inside_begin = true;
      if (!invoke_mft_event_callback<int>(
              life, [] { return std::optional<int>{1}; },
              [&](int&) { ++handled; return true; },
              [&] { ++begins; return true; })) {
        ++failures;
      }
      inside_begin = false;
      return true;
    });
    CHECK(result == MftEventLifecycle::BeginResult::Started);
    CHECK(!inside_begin);
    CHECK(handled == 1);
    CHECK(begins == 2);
    CHECK(life.pending_count() == 1);
    life.request_close();
    CHECK(!invoke_mft_event_callback<int>(life,
        [] { return std::optional<int>{}; }, [](int&) { return true; },
        [] { return true; }));
    CHECK(life.wait_drained(std::chrono::milliseconds(20)));
  }

  // If close races an in-flight BeginGetEvent, the successful begin must not
  // re-arm and the close barrier must finish once BeginGetEvent returns.
  {
    MftEventLifecycle life;
    std::mutex gate_mutex;
    std::condition_variable gate_cv;
    bool entered = false;
    bool proceed = false;
    MftEventLifecycle::BeginResult begin_result{};
    std::thread begin_thread([&] {
      begin_result = life.begin([&] {
        std::unique_lock lock(gate_mutex);
        entered = true;
        gate_cv.notify_all();
        gate_cv.wait(lock, [&] { return proceed; });
        return true;
      });
    });
    {
      std::unique_lock lock(gate_mutex);
      gate_cv.wait(lock, [&] { return entered; });
    }
    life.request_close();
    const bool drained_during_begin = life.wait_drained(std::chrono::milliseconds(1));
    {
      std::lock_guard lock(gate_mutex);
      proceed = true;
    }
    gate_cv.notify_all();
    begin_thread.join();
    CHECK(!drained_during_begin);
    CHECK(begin_result == MftEventLifecycle::BeginResult::Closed);
    CHECK(life.has_pending_request());
    CHECK(life.wait_drained(std::chrono::milliseconds(1)));
    CHECK(!invoke_mft_event_callback<int>(life,
        [] { return std::optional<int>{}; }, [](int&) { return true; },
        [] { return true; }));
    CHECK(life.wait_drained(std::chrono::milliseconds(20)));
    CHECK(life.drained());
  }

  {
    // Contract check against production source files: no runtime MFShutdown()
    // calls remain, and the full async MFT teardown symbols are present.
    const std::filesystem::path src_dir =
        std::filesystem::path(__FILE__).parent_path().parent_path() / "src";
    auto read_file_text = [&](const char* fname) -> std::string {
      std::ifstream in(src_dir / fname, std::ios::binary);
      if (!in.is_open()) {
        return {};
      }
      return std::string((std::istreambuf_iterator<char>(in)),
                         std::istreambuf_iterator<char>());
    };
    const std::string enc_src = read_file_text("capture_encoder.cpp");
    const std::string mft_src = read_file_text("capture_encoder_mft.cpp");
    CHECK(!enc_src.empty());
    CHECK(!mft_src.empty());
    CHECK(enc_src.find("MFShutdown(") == std::string::npos);
    CHECK(mft_src.find("MFShutdown(") == std::string::npos);
    CHECK(enc_src.find("ensure_media_foundation_started()") !=
          std::string::npos);
    CHECK(mft_src.find("ensure_media_foundation_started()") !=
          std::string::npos);
    CHECK(enc_src.find("MFT_MESSAGE_NOTIFY_END_STREAMING") !=
          std::string::npos);
    CHECK(enc_src.find("IMFShutdown") != std::string::npos);
    CHECK(enc_src.find("shutdown_mft_resources(") != std::string::npos);
  }

  // 2. Topology commit normalization ensures primary always lands at (0, 0).
  TopologyDisplayItem primary;
  primary.id = 1;
  primary.handle = 0x101;
  primary.device_name = R"(\\.\DISPLAY1)";
  primary.name = "Primary";
  primary.x = 0.0;
  primary.y = 0.0;
  primary.width = 2560.0;
  primary.height = 1440.0;
  primary.is_primary = true;

  TopologyDisplayItem ext_left;
  ext_left.id = 2;
  ext_left.handle = 0x202;
  ext_left.device_name = R"(\\.\DISPLAY2)";
  ext_left.name = "Pad";
  ext_left.x = -1920.0;
  ext_left.y = 260.0;
  ext_left.width = 1920.0;
  ext_left.height = 1080.0;
  ext_left.is_virtual = true;
  ext_left.is_deskmate_virtual = true;

  // 2a. Swap: drag left secondary (-1920, 260) across primary (0, 0) center.
  //     snap_dragged_display moves primary to (-1920, 0) and secondary to
  //     (+640, 260); extract_topology_drag_commit must re-origin primary to
  //     (0, 0) and secondary to (+2560, 260).
  {
    const std::vector<TopologyDisplayItem> start = {primary, ext_left};
    const auto snapped = snap_dragged_display(
        start, ext_left.id,
        primary.x + primary.width * 0.5 - ext_left.width * 0.5,
        primary.y + primary.height * 0.5 - ext_left.height * 0.5);
    CHECK(snapped.is_swap);
    CHECK(std::abs(snapped.items[0].x - (-1920.0)) < 0.5);

    TopologyInteractionState state;
    state.dragging = true;
    state.drag_candidate_id = ext_left.id;
    state.drag_start = start;
    state.preview = snapped.items;
    const auto snap = extract_topology_drag_commit(state);
    CHECK(snap.kind == TopologyCommitKind::ApplyLayout);
    CHECK(snap.layout_items.size() == 2U);
    CHECK(snap.layout_items[0].is_primary);
    CHECK(std::abs(snap.layout_items[0].x) < 0.5);
    CHECK(std::abs(snap.layout_items[0].y) < 0.5);
    CHECK(std::abs(snap.layout_items[1].x - 2560.0) < 0.5);
    const double raw_dy = snapped.items[1].y - snapped.items[0].y;
    CHECK(std::abs(snap.layout_items[1].y - raw_dy) < 0.5);
  }

  // 2b. Dragging primary itself to the right of secondary -> primary becomes
  //     (0, 0) and secondary moves cleanly to the left (-1920, y).
  {
    const std::vector<TopologyDisplayItem> start = {primary, ext_left};
    const auto snapped = snap_dragged_display(start, primary.id, 1000.0, 0.0);
    TopologyInteractionState state;
    state.dragging = true;
    state.drag_candidate_id = primary.id;
    state.drag_start = start;
    state.preview = snapped.items;
    const auto snap = extract_topology_drag_commit(state);
    CHECK(snap.kind == TopologyCommitKind::ApplyLayout);
    CHECK(snap.layout_items.size() == 2U);
    CHECK(std::abs(snap.layout_items[0].x) < 0.5);
    CHECK(std::abs(snap.layout_items[0].y) < 0.5);
    const double rel_dx = snap.layout_items[1].x - snap.layout_items[0].x;
    const double raw_dx = snapped.items[1].x - snapped.items[0].x;
    const double rel_dy = snap.layout_items[1].y - snap.layout_items[0].y;
    const double raw_dy = snapped.items[1].y - snapped.items[0].y;
    CHECK(std::abs(rel_dx - raw_dx) < 0.5);
    CHECK(std::abs(rel_dy - raw_dy) < 0.5);
  }

  // 2c. Dragging a multi-display group containing primary preserves relative
  //     offsets and normalizes primary back to (0, 0).
  {
    TopologyDisplayItem p_shifted = primary;
    p_shifted.x = -500.0;
    p_shifted.y = 300.0;
    TopologyDisplayItem s_shifted = ext_left;
    s_shifted.x = -2420.0;
    s_shifted.y = 560.0;
    TopologyInteractionState state;
    state.dragging = true;
    state.dragging_group = true;
    state.drag_group_ids = {primary.id, ext_left.id};
    state.preview = {p_shifted, s_shifted};
    const auto snap = extract_topology_drag_commit(state);
    CHECK(snap.kind == TopologyCommitKind::ApplyLayout);
    CHECK(std::abs(snap.layout_items[0].x) < 0.5);
    CHECK(std::abs(snap.layout_items[0].y) < 0.5);
    CHECK(std::abs(snap.layout_items[1].x - (-1920.0)) < 0.5);
    CHECK(std::abs(snap.layout_items[1].y - 260.0) < 0.5);
  }

  // 2d. Defensive backend normalization in monitor_layout.cpp.
  {
    MonitorPlacement p1{0x101, R"(\\.\DISPLAY1)", -1920, 40, true};
    MonitorPlacement p2{0x202, R"(\\.\DISPLAY2)", 640, 300, false};
    const auto norm = normalize_monitor_placements_primary_origin({p1, p2});
    CHECK(norm.size() == 2U);
    CHECK(norm[0].left == 0 && norm[0].top == 0);
    CHECK(norm[1].left == 2560 && norm[1].top == 260);

    MonitorPlacement np1{0x202, R"(\\.\DISPLAY2)", 300, 50, false};
    MonitorPlacement np2{0x303, R"(\\.\DISPLAY3)", -1200, 0, false};
    const auto unchanged =
        normalize_monitor_placements_primary_origin({np1, np2});
    CHECK(unchanged[0].left == 300 && unchanged[0].top == 50);
    CHECK(unchanged[1].left == -1200 && unchanged[1].top == 0);
  }
}

void test_virtual_display_snapshot_ambiguity_and_verify() {
  using namespace deskmate::windows;

  // 1. Invalid pre-ADD snapshot must abort BEFORE calling add_parsec().
  {
    int adds = 0;
    VirtualDisplayManager manager;
    VirtualDisplayManagerTestAccess::DriverHooks hooks;
    hooks.add_parsec = [&] {
      ++adds;
      return std::optional<int>{0};
    };
    hooks.remove_parsec = [](std::uint16_t, std::uint32_t&) { return true; };
    hooks.update_parsec = [](std::uint32_t&) { return true; };
    hooks.capture_snapshot = [] { return DisplayPathSnapshot{}; };  // invalid
    hooks.expose_monitor = [] { return MonitorInfo{}; };
    VirtualDisplayManagerTestAccess::use_driver(manager, hooks);

    std::string log;
    CHECK(manager.create_display(1, 1280, 720, 60, log) == 0);
    CHECK(adds == 0);
    CHECK(!manager.has_managed_display(1));
  }

  // 2. Ambiguous new virtual targets trigger rollback and never return success.
  {
    int removes = 0;
    VirtualDisplayManager manager;
    VirtualDisplayManagerTestAccess::DriverHooks hooks;
    hooks.add_parsec = [] { return std::optional<int>{2}; };
    hooks.remove_parsec = [&](std::uint16_t, std::uint32_t&) {
      ++removes;
      return true;
    };
    hooks.update_parsec = [](std::uint32_t&) { return true; };
    hooks.capture_snapshot = [] { return build_display_path_snapshot({}); };
    hooks.expose_monitor = [] {
      MonitorInfo m;
      m.handle = 101;
      m.is_virtual = true;
      m.name = R"(\\.\DISPLAY5)";
      return m;
    };
    hooks.ensure_topology = [](const DisplayPathSnapshot&, bool,
                               std::optional<DisplayPathAddress>&,
                               std::string& log, std::uint32_t&) {
      log = "ambiguous";
      return TopologyEnsureOutcome::AmbiguousTarget;
    };
    VirtualDisplayManagerTestAccess::use_driver(manager, hooks);

    std::string log;
    CHECK(manager.create_display(2, 1280, 720, 60, log) == 0);
    CHECK(removes == 1);
    CHECK(!manager.has_managed_display(2));
  }

  // 3. HMONITOR exposed first, then post-exposure validation fails -> rollback.
  {
    int removes = 0;
    VirtualDisplayManager manager;
    VirtualDisplayManagerTestAccess::DriverHooks hooks;
    hooks.add_parsec = [] { return std::optional<int>{3}; };
    hooks.remove_parsec = [&](std::uint16_t, std::uint32_t&) {
      ++removes;
      return true;
    };
    hooks.update_parsec = [](std::uint32_t&) { return true; };
    hooks.capture_snapshot = [] { return build_display_path_snapshot({}); };
    hooks.expose_monitor = [] {
      MonitorInfo m;
      m.handle = 202;
      m.is_virtual = true;
      m.name = R"(\\.\DISPLAY6)";
      return m;
    };
    hooks.ensure_topology = [](const DisplayPathSnapshot&, bool,
                               std::optional<DisplayPathAddress>&,
                               std::string& log, std::uint32_t& err) {
      log = "validate failed";
      err = 87;
      return TopologyEnsureOutcome::ValidateFailed;
    };
    VirtualDisplayManagerTestAccess::use_driver(manager, hooks);

    std::string log;
    CHECK(manager.create_display(3, 1280, 720, 60, log) == 0);
    CHECK(removes == 1);
    CHECK(!manager.has_managed_display(3));
  }

  // 4. Apply succeeds but final verify fails + rollback fails -> retain tracking.
  {
    int removes = 0;
    VirtualDisplayManager manager;
    VirtualDisplayManagerTestAccess::DriverHooks hooks;
    hooks.add_parsec = [] { return std::optional<int>{4}; };
    hooks.remove_parsec = [&](std::uint16_t, std::uint32_t& err) {
      ++removes;
      err = 5;
      return false;
    };
    hooks.update_parsec = [](std::uint32_t&) { return true; };
    hooks.capture_snapshot = [] { return build_display_path_snapshot({}); };
    hooks.expose_monitor = [] {
      MonitorInfo m;
      m.handle = 303;
      m.is_virtual = true;
      m.name = R"(\\.\DISPLAY7)";
      return m;
    };
    hooks.verify_topology = [](const DisplayPathSnapshot&,
                               std::optional<DisplayPathAddress>,
                               std::string& reason) {
      reason = "target_not_active";
      return false;
    };
    VirtualDisplayManagerTestAccess::use_driver(manager, hooks);

    std::string log;
    CHECK(manager.create_display(4, 1280, 720, 60, log) == 0);
    CHECK(removes == 1);
    CHECK(manager.has_managed_display(4));
  }

  // 5. find_newly_created_virtual_monitor refuses to guess between 2 ambiguous
  //    new virtual monitors when an expected target is specified.
  {
    MonitorInfo v1;
    v1.handle = 1;
    v1.is_virtual = true;
    v1.name = R"(\\.\DISPLAY8)";
    v1.adapter_low = 2;
    v1.target_id = 100;
    MonitorInfo v2;
    v2.handle = 2;
    v2.is_virtual = true;
    v2.name = R"(\\.\DISPLAY9)";
    v2.adapter_low = 2;
    v2.target_id = 101;
    CHECK(!find_newly_created_virtual_monitor(
               {v1, v2}, {}, DisplayPathAddress{2, 0, 999})
               .has_value());
    const auto matched = find_newly_created_virtual_monitor(
        {v1, v2}, {}, DisplayPathAddress{2, 0, 101});
    CHECK(matched.has_value() && matched->handle == 2);
  }
}

void test_round3_aoa_switch_cooldown_and_port_conflict() {
  using namespace deskmate::windows;

  // --- P1-3: Minimal counterexample: record_success must NOT erase the 8 s
  //     post-START switch protection, while manual clear() still resets it.
  {
    AoaCooldownTracker tracker;
    std::int64_t backoff_ms = 0;
    CHECK(tracker.record_protocol_failure("A", "Phone A", 0, backoff_ms) == 1U);
    CHECK(tracker.max_protocol_failure_info().first == 1U);
    tracker.record_switch_cooldown("A", 0, 8000);
    tracker.record_success("A");
    // Prior protocol failure hint is cleared, but 8 s switch protection stays.
    CHECK(tracker.max_protocol_failure_info().first == 0U);
    CHECK(tracker.is_in_cooldown("A", 400));
    CHECK(tracker.is_in_cooldown("A", 7999));
    CHECK(!tracker.is_in_cooldown("A", 8000));
    tracker.record_switch_cooldown("A", 10000, 8000);
    tracker.clear();
    CHECK(!tracker.is_in_cooldown("A", 10400));
  }

  // --- P1-3: Production execute_aoa_switch_flow() with WinUSB direct success,
  //     controllable clock, AOA accessory non-blocking, and manual retry.
  {
    AoaCooldownTracker tracker;
    AoaSwitchCandidateMeta cand;
    cand.vendor_id = 0x2717;
    cand.product_id = 0xFF40;
    cand.bus = 2;
    cand.address = 7;
    cand.serial = "SN-WINUSB";
    cand.port_path = "2:1.4";
    cand.display_label = "Phone (2717:ff40)";
    cand.allow_usbdk_takeover = true;

    // Seed a prior protocol failure to confirm success clears the old hint.
    std::int64_t backoff_ms = 0;
    const std::string pre_key = make_aoa_cooldown_key(
        cand.vendor_id, cand.product_id, cand.serial, cand.port_path, cand.bus,
        cand.address);
    (void)tracker.record_protocol_failure(pre_key, cand.display_label, -5000,
                                          backoff_ms);
    CHECK(tracker.max_protocol_failure_info().first == 1U);

    int start_calls = 0;
    auto winusb_ok = [&]() -> AoaSwitchBackendAttempt {
      ++start_calls;
      AoaSwitchBackendAttempt a;
      a.found = true;
      a.switched = true;
      return a;
    };

    const auto r0 = execute_aoa_switch_flow(cand, tracker, 0, true, winusb_ok);
    CHECK(r0.switched && !r0.used_usbdk);
    CHECK(start_calls == 1);
    CHECK(tracker.max_protocol_failure_info().first == 0U);

    // Old non-AOA node still visible at 400 ms and 7999 ms -> skipped!
    const auto r400 =
        execute_aoa_switch_flow(cand, tracker, 400, true, winusb_ok);
    CHECK(!r400.switched && r400.skipped_cooldown);
    CHECK(start_calls == 1);

    const auto r7999 =
        execute_aoa_switch_flow(cand, tracker, 7999, true, winusb_ok);
    CHECK(!r7999.switched && r7999.skipped_cooldown);
    CHECK(start_calls == 1);

    // Already-switched AOA accessory (18d1:2d01 / in_accessory_mode=true) is
    // NEVER blocked by the 8 s protection at 400 ms.
    const std::string aoa_key =
        make_aoa_cooldown_key(0x18D1, 0x2D01, cand.serial, cand.port_path, 2, 9);
    CHECK(!tracker.is_in_cooldown(aoa_key, 400));
    AoaSwitchCandidateMeta acc = cand;
    acc.vendor_id = 0x18D1;
    acc.product_id = 0x2D01;
    acc.in_accessory_mode = true;
    const auto r_acc =
        execute_aoa_switch_flow(acc, tracker, 400, true, winusb_ok);
    CHECK(!r_acc.skipped_cooldown);

    // At 8000 ms, old non-AOA node can retry START.
    const auto r8000 =
        execute_aoa_switch_flow(cand, tracker, 8000, true, winusb_ok);
    CHECK(r8000.switched);
    CHECK(start_calls == 2);
  }

  // --- P1-3: UsbDk fallback success + serial transitioning from missing to
  //     readable + same-port device swap.
  {
    AoaCooldownTracker tracker;
    AoaSwitchCandidateMeta cand;
    cand.vendor_id = 0x2717;
    cand.product_id = 0xFF40;
    cand.bus = 2;
    cand.address = 7;
    cand.serial = "";  // Serial missing before open!
    cand.port_path = "2:1.4";
    cand.display_label = "Phone (2717:ff40)";
    cand.allow_usbdk_takeover = true;

    std::int64_t backoff_ms = 0;
    const std::string pre_key = make_aoa_cooldown_key(
        cand.vendor_id, cand.product_id, "", cand.port_path, cand.bus,
        cand.address);
    (void)tracker.record_protocol_failure(pre_key, cand.display_label, -5000,
                                          backoff_ms);

    int usbdk_starts = 0;
    auto winusb_open_err = [&]() -> AoaSwitchBackendAttempt {
      AoaSwitchBackendAttempt a;
      a.found = true;
      a.driver_open_error = true;
      a.open_rc = -12;
      a.error = "LIBUSB_ERROR_NOT_SUPPORTED";
      return a;
    };
    auto usbdk_ok = [&]() -> AoaSwitchBackendAttempt {
      ++usbdk_starts;
      AoaSwitchBackendAttempt a;
      a.found = true;
      a.switched = true;
      a.enriched_serial = "SN-NOW-READABLE";
      return a;
    };

    const auto r0 = execute_aoa_switch_flow(cand, tracker, 0, true,
                                            winusb_open_err, usbdk_ok);
    CHECK(r0.switched && r0.used_usbdk);
    CHECK(usbdk_starts == 1);
    CHECK(tracker.max_protocol_failure_info().first == 0U);

    // Next scan still missing serial -> blocked at 400 ms and 7999 ms.
    const auto r_nosn = execute_aoa_switch_flow(cand, tracker, 400, true,
                                                winusb_open_err, usbdk_ok);
    CHECK(r_nosn.skipped_cooldown && usbdk_starts == 1);

    // Next scan now exposes the readable serial -> ALSO blocked until 8000 ms!
    AoaSwitchCandidateMeta cand_with_sn = cand;
    cand_with_sn.serial = "SN-NOW-READABLE";
    const auto r_sn400 = execute_aoa_switch_flow(
        cand_with_sn, tracker, 400, true, winusb_open_err, usbdk_ok);
    CHECK(r_sn400.skipped_cooldown && usbdk_starts == 1);
    const auto r_sn7999 = execute_aoa_switch_flow(
        cand_with_sn, tracker, 7999, true, winusb_open_err, usbdk_ok);
    CHECK(r_sn7999.skipped_cooldown && usbdk_starts == 1);

    // Same-port swap with a genuinely different device (different serial or
    // different VID:PID) must NOT inherit the 8 s protection!
    AoaSwitchCandidateMeta other_sn = cand;
    other_sn.serial = "SN-DIFFERENT-PHONE";
    int other_starts = 0;
    const auto r_other_sn = execute_aoa_switch_flow(
        other_sn, tracker, 400, true,
        [&]() {
          ++other_starts;
          AoaSwitchBackendAttempt a;
          a.found = true;
          a.switched = true;
          return a;
        });
    CHECK(r_other_sn.switched && other_starts == 1);

    AoaSwitchCandidateMeta other_vidpid = cand;
    other_vidpid.vendor_id = 0x12D1;
    other_vidpid.product_id = 0x107E;
    other_vidpid.serial = "";
    const auto r_other_vp = execute_aoa_switch_flow(
        other_vidpid, tracker, 400, true,
        [&]() {
          ++other_starts;
          AoaSwitchBackendAttempt a;
          a.found = true;
          a.switched = true;
          return a;
        });
    CHECK(r_other_vp.switched && other_starts == 2);

    // Original device allowed again at 8000 ms.
    const auto r8000 = execute_aoa_switch_flow(
        cand_with_sn, tracker, 8000, true, winusb_open_err, usbdk_ok);
    CHECK(r8000.switched && usbdk_starts == 2);
  }

  // --- P1-4: Sole remaining same-VID/PID candidate with conflicting port
  //     (different address AND different port) must NEVER match unique_vid_pid
  //     and simulated open count must be 0.
  {
    const AoaCandidateDescriptor mtp_desc{
        0x2717, 0xFF40, 0x00, 0x00, 0x00, true, false, {{0x06, 0x01, 0x01}}};
    const std::vector<AoaTargetMatchCandidate> sole_conflict{
        {0x2717, 0xFF40, 2, 8, "2:1.5"},
    };
    const auto sel = select_aoa_switch_target_index(
        sole_conflict, 0x2717, 0xFF40, 2, 7, "2:1.4",
        /*allow_vidpid_fallback=*/true);
    CHECK(!sel.index.has_value());
    CHECK(sel.reason == "port_conflict");

    int open_calls = 0;
    std::string reason;
    CHECK(!try_open_aoa_switch_target(
        sole_conflict, {mtp_desc}, 0x2717, 0xFF40, 2, 7, "2:1.4",
        /*candidate_allow_usbdk=*/true, /*is_usbdk_backend=*/true,
        /*allow_vidpid_fallback=*/true,
        [&](std::size_t) {
          ++open_calls;
          return true;
        },
        reason));
    CHECK(open_calls == 0);
    CHECK(reason == "port_conflict");

    // Cross-backend bus change with DIFFERENT suffix (1:1.4 vs 2:1.5) is also
    // a port conflict -> open_calls stays 0.
    const auto cross_conflict = select_aoa_switch_target_index(
        sole_conflict, 0x2717, 0xFF40, 1, 7, "1:1.4", true);
    CHECK(!cross_conflict.index.has_value() &&
          cross_conflict.reason == "port_conflict");
    CHECK(!try_open_aoa_switch_target(
        sole_conflict, {mtp_desc}, 0x2717, 0xFF40, 1, 7, "1:1.4", true, true,
        true,
        [&](std::size_t) {
          ++open_calls;
          return true;
        },
        reason));
    CHECK(open_calls == 0);

    // Non-colon incomparable port paths must NOT be downgraded to "no info".
    const auto non_colon_conflict = select_aoa_switch_target_index(
        {{0x2717, 0xFF40, 2, 8, "portB"}}, 0x2717, 0xFF40, 2, 7, "portA", true);
    CHECK(!non_colon_conflict.index.has_value() &&
          non_colon_conflict.reason == "port_conflict");

    // Explicit port conflict + missing-port candidate must NOT fall back.
    CHECK(!try_open_aoa_switch_target(
        {{0x2717, 0xFF40, 2, 8, "2:1.5"}, {0x2717, 0xFF40, 2, 9, ""}},
        {mtp_desc, mtp_desc}, 0x2717, 0xFF40, 2, 7, "2:1.4", true, true, true,
        [&](std::size_t) {
          ++open_calls;
          return true;
        },
        reason));
    CHECK(open_calls == 0);

    // Positive: cross-backend bus change with unique matching port suffix
    // (1:1.4 -> 2:1.4) still succeeds for MTP and ADB/HDC.
    CHECK(try_open_aoa_switch_target(
        {{0x2717, 0xFF40, 2, 8, "2:1.4"}}, {mtp_desc}, 0x2717, 0xFF40, 1, 7,
        "1:1.4", true, true, true,
        [&](std::size_t idx) {
          ++open_calls;
          return idx == 0U;
        },
        reason));
    CHECK(open_calls == 1);
  }
}

void test_round3_virtual_display_selection_and_topology_verification() {
  using namespace deskmate::windows;

  auto make_path = [](std::uint32_t adapter_low, std::uint32_t target_id,
                      std::uint32_t source_id, bool active,
                      DisplayPathKind kind, bool available = true) {
    DisplayPathState s;
    s.address.adapter_low = adapter_low;
    s.address.adapter_high = 0;
    s.address.target_id = target_id;
    s.source_adapter_low = adapter_low;
    s.source_adapter_high = 0;
    s.source_id = source_id;
    s.active = active;
    s.target_available = available;
    s.kind = kind;
    return s;
  };

  auto make_vmon = [](std::uintptr_t handle, const char* name,
                      std::uint32_t target_id) {
    MonitorInfo m;
    m.handle = handle;
    m.name = name;
    m.is_virtual = true;
    m.primary = false;
    m.adapter_low = 2;
    m.adapter_high = 0;
    m.target_id = target_id;
    return m;
  };

  // --- P1-1 Table: order-independent virtual monitor selection.
  {
    const MonitorInfo m100 = make_vmon(0x1000, R"(\\.\DISPLAY2)", 100);
    const MonitorInfo m101 = make_vmon(0x1001, R"(\\.\DISPLAY3)", 101);
    const std::unordered_set<std::string> before_empty;

    // Unknown target with [100, 101] or [101, 100]: refuse to guess.
    CHECK(!find_newly_created_virtual_monitor({m100, m101}, before_empty,
                                              std::nullopt)
               .has_value());
    CHECK(!find_newly_created_virtual_monitor({m101, m100}, before_empty,
                                              std::nullopt)
               .has_value());

    // Expected 101 when only [100] exists: MUST wait, never fall back to 100!
    CHECK(!find_newly_created_virtual_monitor(
               {m100}, before_empty, DisplayPathAddress{2, 0, 101})
               .has_value());

    // Expected 101 with [100, 101] or [101, 100]: always hits 101.
    const auto hit_fwd = find_newly_created_virtual_monitor(
        {m100, m101}, before_empty, DisplayPathAddress{2, 0, 101});
    const auto hit_rev = find_newly_created_virtual_monitor(
        {m101, m100}, before_empty, DisplayPathAddress{2, 0, 101});
    CHECK(hit_fwd.has_value() && hit_fwd->target_id == 101U);
    CHECK(hit_rev.has_value() && hit_rev->target_id == 101U);

    // Late arrival with reused/changed GDI name still matches by target ID.
    MonitorInfo m101_renamed = m101;
    m101_renamed.name = R"(\\.\DISPLAY2)";
    const auto hit_renamed = find_newly_created_virtual_monitor(
        {m101_renamed}, {R"(\\.\DISPLAY2)"}, DisplayPathAddress{2, 0, 101});
    CHECK(hit_renamed.has_value() && hit_renamed->handle == m101.handle);
  }

  // --- P1-1 Reuse clone split: [V3, V4] vs [V4, V3] on source 0, whitelist={V3}.
  //     Both orders must keep V4 on source 0 and move ONLY V3!
  {
    const DisplayPathState v3 =
        make_path(2, 300, 0, true, DisplayPathKind::Virtual);
    const DisplayPathState v4 =
        make_path(2, 400, 0, true, DisplayPathKind::Virtual);

    DisplayPathPlanOptions opts;
    opts.strict_target_whitelist = true;
    opts.target_whitelist = {DisplayPathAddress{2, 0, 300}};

    const auto plan_fwd = plan_display_path_activation({v3, v4}, opts);
    const auto plan_rev = plan_display_path_activation({v4, v3}, opts);
    CHECK(plan_fwd.changed);
    CHECK(plan_rev.changed);
    CHECK(plan_fwd.paths[1].address.target_id == 400U &&
          plan_fwd.paths[1].source_id == 0U);
    CHECK(plan_fwd.paths[0].address.target_id == 300U &&
          plan_fwd.paths[0].source_id != 0U);
    CHECK(plan_rev.paths[0].address.target_id == 400U &&
          plan_rev.paths[0].source_id == 0U);
    CHECK(plan_rev.paths[1].address.target_id == 300U &&
          plan_rev.paths[1].source_id != 0U);

    // Missing target identity with strict_target_whitelist must NOT modify any
    // virtual display.
    DisplayPathPlanOptions missing_opts;
    missing_opts.strict_target_whitelist = true;
    missing_opts.activate_inactive_virtuals = true;
    const auto plan_missing =
        plan_display_path_activation({v3, v4}, missing_opts);
    CHECK(!plan_missing.changed);
    CHECK(plan_missing.paths[0].source_id == 0U);
    CHECK(plan_missing.paths[1].source_id == 0U);

    // Checked reuse API refuses missing target identity instead of modifying all.
    VirtualDisplayManager mgr;
    std::string reuse_log;
    const auto reuse_missing =
        mgr.ensure_extended_topology_checked(reuse_log, false, std::nullopt);
    CHECK(reuse_missing == TopologyEnsureOutcome::AmbiguousTarget);
    CHECK(!is_topology_ensure_success(reuse_missing));
  }

  // --- P1-1 Production create_display polling: unresolved/ambiguous/mismatched
  //     targets must never call apply_mode or return a handle, and must roll
  //     back only the newly created instance; late arrival + name change works.
  {
    const DisplayPathState phys_a =
        make_path(1, 10, 0, true, DisplayPathKind::Physical);

    // Case A: Ambiguous two new virtual targets [100, 101], even if an HMONITOR
    // already appears on step 0 -> must abort, apply_mode_calls == 0!
    for (bool reversed : {false, true}) {
      int removes = 0;
      int mode_calls = 0;
      int query_calls = 0;
      VirtualDisplayManager mgr;
      VirtualDisplayManagerTestAccess::DriverHooks hooks;
      hooks.add_parsec = [] { return std::optional<int>{1}; };
      hooks.remove_parsec = [&](std::uint16_t, std::uint32_t&) {
        ++removes;
        return true;
      };
      hooks.update_parsec = [](std::uint32_t&) { return true; };
      hooks.query_paths = [&]() {
        if (query_calls++ == 0) {
          return std::vector<DisplayPathState>{phys_a};
        }
        const auto v100 = make_path(2, 100, 1, true, DisplayPathKind::Virtual);
        const auto v101 = make_path(2, 101, 2, true, DisplayPathKind::Virtual);
        return reversed ? std::vector<DisplayPathState>{phys_a, v101, v100}
                        : std::vector<DisplayPathState>{phys_a, v100, v101};
      };
      hooks.enumerate_monitors = [&]() {
        return std::vector<MonitorInfo>{
            make_vmon(0x1000, R"(\\.\DISPLAY2)", 100)};
      };
      hooks.apply_mode = [&](std::uintptr_t, int, int, int, std::string&) {
        ++mode_calls;
        return 60;
      };
      VirtualDisplayManagerTestAccess::use_driver(mgr, hooks);
      std::string log;
      CHECK(mgr.create_display(10, 1920, 1080, 60, log, "dev-amb") == 0);
      CHECK(mode_calls == 0);
      CHECK(removes == 1);
      CHECK(!mgr.has_managed_display(10));
    }

    // Case B: Resolved target is 101, but only monitor 100 is ever exposed ->
    // times out, apply_mode_calls == 0, rolls back ONLY this instance!
    {
      int removes = 0;
      int mode_calls = 0;
      int query_calls = 0;
      VirtualDisplayManager mgr;
      VirtualDisplayManagerTestAccess::DriverHooks hooks;
      hooks.add_parsec = [] { return std::optional<int>{2}; };
      hooks.remove_parsec = [&](std::uint16_t, std::uint32_t&) {
        ++removes;
        return true;
      };
      hooks.update_parsec = [](std::uint32_t&) { return true; };
      hooks.max_poll_steps = [] { return 4; };
      hooks.query_paths = [&]() {
        if (query_calls++ == 0) {
          return std::vector<DisplayPathState>{phys_a};
        }
        return std::vector<DisplayPathState>{
            phys_a, make_path(2, 101, 1, true, DisplayPathKind::Virtual)};
      };
      hooks.enumerate_monitors = [&]() {
        return std::vector<MonitorInfo>{
            make_vmon(0x1000, R"(\\.\DISPLAY2)", 100)};
      };
      hooks.apply_mode = [&](std::uintptr_t, int, int, int, std::string&) {
        ++mode_calls;
        return 60;
      };
      VirtualDisplayManagerTestAccess::use_driver(mgr, hooks);
      std::string log;
      CHECK(mgr.create_display(11, 1920, 1080, 60, log, "dev-mismatch") == 0);
      CHECK(mode_calls == 0);
      CHECK(removes == 1);
      CHECK(!mgr.has_managed_display(11));
    }

    // Case C: Late arrival of target 101 + GDI rename after mode switch ->
    // hits 101 cleanly and returns the refreshed post-mode handle.
    {
      int query_calls = 0;
      int enum_calls = 0;
      int mode_calls = 0;
      std::uintptr_t mode_handle = 0;
      bool mode_applied = false;
      VirtualDisplayManager mgr;
      VirtualDisplayManagerTestAccess::DriverHooks hooks;
      hooks.add_parsec = [] { return std::optional<int>{3}; };
      hooks.remove_parsec = [](std::uint16_t, std::uint32_t&) { return true; };
      hooks.update_parsec = [](std::uint32_t&) { return true; };
      hooks.max_poll_steps = [] { return 6; };
      hooks.query_paths = [&]() {
        ++query_calls;
        if (query_calls <= 2) {
          return std::vector<DisplayPathState>{phys_a};
        }
        return std::vector<DisplayPathState>{
            phys_a, make_path(2, 101, 1, true, DisplayPathKind::Virtual)};
      };
      hooks.enumerate_monitors = [&]() {
        ++enum_calls;
        if (mode_applied) {
          // Renamed and new HMONITOR after ChangeDisplaySettingsExW.
          return std::vector<MonitorInfo>{
              make_vmon(0x1000, R"(\\.\DISPLAY2)", 100),
              make_vmon(0x9101, R"(\\.\DISPLAY9)", 101)};
        }
        if (enum_calls < 3) {
          return std::vector<MonitorInfo>{
              make_vmon(0x1000, R"(\\.\DISPLAY2)", 100)};
        }
        return std::vector<MonitorInfo>{
            make_vmon(0x1000, R"(\\.\DISPLAY2)", 100),
            make_vmon(0x2101, R"(\\.\DISPLAY3)", 101)};
      };
      hooks.apply_mode = [&](std::uintptr_t h, int, int, int, std::string&) {
        ++mode_calls;
        mode_handle = h;
        mode_applied = true;
        return 60;
      };
      VirtualDisplayManagerTestAccess::use_driver(mgr, hooks);
      std::string log;
      const std::uintptr_t h =
          mgr.create_display(12, 1920, 1080, 60, log, "dev-late");
      CHECK(h == 0x9101U);
      CHECK(mode_calls == 1 && mode_handle == 0x2101U);
    }
  }

  // --- P1-2 Table: verify_extended_topology_result physical integrity checks.
  {
    // Row 1: Before A=0, B=off; Final A=0, B=0, V=1 -> detect internal panel on!
    const auto snap_a_only = build_display_path_snapshot({
        make_path(1, 10, 0, true, DisplayPathKind::Physical),
        make_path(1, 11, 0, false, DisplayPathKind::Physical),
    });
    const auto v_row1 = verify_extended_topology_result(
        snap_a_only,
        {make_path(1, 10, 0, true, DisplayPathKind::Physical),
         make_path(1, 11, 0, true, DisplayPathKind::Physical),
         make_path(1, 90, 1, true, DisplayPathKind::Virtual)},
        DisplayPathAddress{1, 0, 90});
    CHECK(!v_row1.ok);
    CHECK(v_row1.reason.find("unexpected_physical_activated") !=
          std::string::npos);

    // Row 2: Before A=0, B=0 (physical clone); Final A=0, B=1, V=2 -> detect split!
    const auto snap_clone = build_display_path_snapshot({
        make_path(1, 10, 0, true, DisplayPathKind::Physical),
        make_path(1, 11, 0, true, DisplayPathKind::Physical),
    });
    const auto v_row2 = verify_extended_topology_result(
        snap_clone,
        {make_path(1, 10, 0, true, DisplayPathKind::Physical),
         make_path(1, 11, 1, true, DisplayPathKind::Physical),
         make_path(1, 90, 2, true, DisplayPathKind::Virtual)},
        DisplayPathAddress{1, 0, 90});
    CHECK(!v_row2.ok);
    CHECK(v_row2.reason.find("physical_clone_group_split") !=
          std::string::npos);

    // Renumbered source IDs preserving the same physical clone group (0 -> 2)
    // must NOT false-positive!
    const auto v_renum = verify_extended_topology_result(
        snap_clone,
        {make_path(1, 10, 2, true, DisplayPathKind::Physical),
         make_path(1, 11, 2, true, DisplayPathKind::Physical),
         make_path(1, 90, 0, true, DisplayPathKind::Virtual)},
        DisplayPathAddress{1, 0, 90});
    CHECK(v_renum.ok);

    // Row 3: Before A=0, B=off; Final A=0, B=off, V=1 -> pass!
    const auto v_row3 = verify_extended_topology_result(
        snap_a_only,
        {make_path(1, 10, 0, true, DisplayPathKind::Physical),
         make_path(1, 11, 0, false, DisplayPathKind::Physical),
         make_path(1, 90, 1, true, DisplayPathKind::Virtual)},
        DisplayPathAddress{1, 0, 90});
    CHECK(v_row3.ok);

    // Primary / position / mode changes are caught using resolved source mode
    // metadata while ignoring cross-query modeInfoIdx differences.
    DisplayPathState a_before =
        make_path(1, 10, 0, true, DisplayPathKind::Physical);
    a_before.source_mode_index = 3;
    a_before.source_mode = {true, 2560, 1440, 0, 0, true};
    const auto snap_mode = build_display_path_snapshot({a_before});

    DisplayPathState a_idx_only = a_before;
    a_idx_only.source_mode_index = 9;  // Different table index, same mode -> OK
    CHECK(verify_extended_topology_result(
              snap_mode,
              {a_idx_only, make_path(1, 90, 1, true, DisplayPathKind::Virtual)},
              DisplayPathAddress{1, 0, 90})
              .ok);

    DisplayPathState a_primary_lost = a_before;
    a_primary_lost.source_mode.is_primary = false;
    const auto v_prim = verify_extended_topology_result(
        snap_mode,
        {a_primary_lost, make_path(1, 90, 1, true, DisplayPathKind::Virtual)},
        DisplayPathAddress{1, 0, 90});
    CHECK(!v_prim.ok &&
          v_prim.reason.find("physical_primary_changed") != std::string::npos);

    DisplayPathState a_moved = a_before;
    a_moved.source_mode.pos_x = 1920;
    const auto v_pos = verify_extended_topology_result(
        snap_mode,
        {a_moved, make_path(1, 90, 1, true, DisplayPathKind::Virtual)},
        DisplayPathAddress{1, 0, 90});
    CHECK(!v_pos.ok &&
          v_pos.reason.find("physical_position_changed") != std::string::npos);

    DisplayPathState a_resized = a_before;
    a_resized.source_mode.width = 1920;
    a_resized.source_mode.height = 1080;
    const auto v_res = verify_extended_topology_result(
        snap_mode,
        {a_resized, make_path(1, 90, 1, true, DisplayPathKind::Virtual)},
        DisplayPathAddress{1, 0, 90});
    CHECK(!v_res.ok &&
          v_res.reason.find("physical_mode_changed") != std::string::npos);

    // Concurrent hotplug/unplug detection vs spurious wake-up.
    CHECK(!has_concurrent_physical_topology_change(
        snap_a_only, {make_path(1, 10, 0, true, DisplayPathKind::Physical),
                      make_path(1, 11, 0, true, DisplayPathKind::Physical),
                      make_path(1, 90, 1, true, DisplayPathKind::Virtual)}));
    CHECK(has_concurrent_physical_topology_change(
        snap_a_only, {make_path(1, 11, 0, true, DisplayPathKind::Physical),
                      make_path(1, 90, 1, true, DisplayPathKind::Virtual)}));
    const auto resampled = resample_physical_snapshot_baseline(
        snap_a_only, {make_path(1, 11, 0, true, DisplayPathKind::Physical),
                      make_path(1, 90, 1, true, DisplayPathKind::Virtual)});
    CHECK(resampled.valid);
    CHECK(resampled.active_physical_bindings.size() == 1U &&
          resampled.active_physical_bindings[0].address.target_id == 11U);
    // Resampled baseline still identifies V(90) as the newly added virtual!
    const auto res_new = resolve_new_virtual_target(
        resampled, {make_path(1, 11, 0, true, DisplayPathKind::Physical),
                    make_path(1, 90, 1, true, DisplayPathKind::Virtual)});
    CHECK(res_new.target.has_value() && res_new.target->target_id == 90U);
  }

  // --- P1-2 Production create_display: planning succeeds, then final query
  //     shows internal panel lit / clone split / target vanished / user unplug /
  //     empty post-mode monitor enum -> fails with diff & rolls back only this
  //     instance (retaining tracking if rollback fails).
  {
    enum class FinalFault {
      InternalPanelLit,
      CloneGroupSplit,
      TargetVanished,
      UserUnplugged,
      EmptyMonitorAfterMode,
    };
    for (FinalFault fault :
         {FinalFault::InternalPanelLit, FinalFault::CloneGroupSplit,
          FinalFault::TargetVanished, FinalFault::UserUnplugged,
          FinalFault::EmptyMonitorAfterMode}) {
      int removes = 0;
      int query_calls = 0;
      bool mode_done = false;
      const bool fail_remove = (fault == FinalFault::UserUnplugged);
      VirtualDisplayManager mgr;
      VirtualDisplayManagerTestAccess::DriverHooks hooks;
      hooks.add_parsec = [] { return std::optional<int>{5}; };
      hooks.remove_parsec = [&](std::uint16_t, std::uint32_t& err) {
        ++removes;
        err = fail_remove ? 5U : 0U;
        return !fail_remove;
      };
      hooks.update_parsec = [](std::uint32_t&) { return true; };
      hooks.query_paths = [&]() {
        ++query_calls;
        if (query_calls == 1) {
          if (fault == FinalFault::CloneGroupSplit) {
            return std::vector<DisplayPathState>{
                make_path(1, 10, 0, true, DisplayPathKind::Physical),
                make_path(1, 11, 0, true, DisplayPathKind::Physical)};
          }
          return std::vector<DisplayPathState>{
              make_path(1, 10, 0, true, DisplayPathKind::Physical),
              make_path(1, 11, 0, false, DisplayPathKind::Physical)};
        }
        if (!mode_done) {
          return std::vector<DisplayPathState>{
              make_path(1, 10, 0, true, DisplayPathKind::Physical),
              make_path(2, 101, 1, true, DisplayPathKind::Virtual)};
        }
        switch (fault) {
          case FinalFault::InternalPanelLit:
            return std::vector<DisplayPathState>{
                make_path(1, 10, 0, true, DisplayPathKind::Physical),
                make_path(1, 11, 0, true, DisplayPathKind::Physical),
                make_path(2, 101, 1, true, DisplayPathKind::Virtual)};
          case FinalFault::CloneGroupSplit:
            return std::vector<DisplayPathState>{
                make_path(1, 10, 0, true, DisplayPathKind::Physical),
                make_path(1, 11, 1, true, DisplayPathKind::Physical),
                make_path(2, 101, 2, true, DisplayPathKind::Virtual)};
          case FinalFault::TargetVanished:
            return std::vector<DisplayPathState>{
                make_path(1, 10, 0, true, DisplayPathKind::Physical)};
          case FinalFault::UserUnplugged:
            return std::vector<DisplayPathState>{
                make_path(1, 11, 0, true, DisplayPathKind::Physical),
                make_path(2, 101, 1, true, DisplayPathKind::Virtual)};
          case FinalFault::EmptyMonitorAfterMode:
            return std::vector<DisplayPathState>{
                make_path(1, 10, 0, true, DisplayPathKind::Physical),
                make_path(2, 101, 1, true, DisplayPathKind::Virtual)};
        }
        return std::vector<DisplayPathState>{};
      };
      hooks.enumerate_monitors = [&]() {
        if (mode_done && fault == FinalFault::EmptyMonitorAfterMode) {
          return std::vector<MonitorInfo>{};
        }
        return std::vector<MonitorInfo>{
            make_vmon(0x5101, R"(\\.\DISPLAY5)", 101)};
      };
      hooks.apply_mode = [&](std::uintptr_t, int, int, int, std::string&) {
        mode_done = true;
        return 60;
      };
      VirtualDisplayManagerTestAccess::use_driver(mgr, hooks);
      std::string log;
      CHECK(mgr.create_display(20, 1920, 1080, 60, log, "dev-verify") == 0);
      CHECK(removes == 1);
      if (fail_remove) {
        CHECK(mgr.has_managed_display(20));
      } else {
        CHECK(!mgr.has_managed_display(20));
      }
      if (fault == FinalFault::InternalPanelLit) {
        CHECK(log.find("unexpected_physical_activated") != std::string::npos);
      } else if (fault == FinalFault::CloneGroupSplit) {
        CHECK(log.find("physical_clone_group_split") != std::string::npos);
      } else if (fault == FinalFault::TargetVanished) {
        CHECK(log.find("target_not_active") != std::string::npos);
      } else if (fault == FinalFault::UserUnplugged) {
        CHECK(log.find("protected_physical_missing") != std::string::npos);
      }
    }
  }
}

void test_round3_create_backoff_scope_and_streak_continuity() {
  using namespace deskmate::windows;

  auto make_path = [](std::uint32_t adapter_low, std::uint32_t target_id,
                      std::uint32_t source_id, bool active,
                      DisplayPathKind kind) {
    DisplayPathState s;
    s.address.adapter_low = adapter_low;
    s.address.target_id = target_id;
    s.source_adapter_low = adapter_low;
    s.source_id = source_id;
    s.active = active;
    s.target_available = true;
    s.kind = kind;
    return s;
  };

  // --- P2-1: Error classification distinguishes deterministic config errors
  //     (87 / 50 / 1610) from transient access/hardware/busy errors.
  CHECK(is_deterministic_display_config_error(
      TopologyEnsureOutcome::ValidateFailed, 87U));
  CHECK(is_deterministic_display_config_error(
      TopologyEnsureOutcome::ApplyFailed, 50U));
  CHECK(is_deterministic_display_config_error(
      TopologyEnsureOutcome::ApplyFailed, 1610U));
  CHECK(!is_deterministic_display_config_error(
      TopologyEnsureOutcome::ValidateFailed, 5U));   // ERROR_ACCESS_DENIED
  CHECK(!is_deterministic_display_config_error(
      TopologyEnsureOutcome::ApplyFailed, 31U));     // ERROR_GEN_FAILURE
  CHECK(!is_deterministic_display_config_error(
      TopologyEnsureOutcome::ValidateFailed, 170U)); // ERROR_BUSY
  CHECK(!is_deterministic_display_config_error(
      TopologyEnsureOutcome::ValidateFailed, 0U));
  CHECK(!is_deterministic_display_config_error(
      TopologyEnsureOutcome::VerifyFailed, 87U));

  // --- P2-1 Exact Table on VirtualDisplayCreateBackoff AND production
  //     VirtualDisplayManager::create_display() with simulated clock!
  const std::string fp_phys_a = build_physical_topology_fingerprint(
      {make_path(1, 10, 0, true, DisplayPathKind::Physical)});
  const std::string fp_phys_a_vdd = build_physical_topology_fingerprint(
      {make_path(1, 10, 0, true, DisplayPathKind::Physical),
       make_path(2, 101, 1, true, DisplayPathKind::Virtual)});
  const std::string fp_phys_b = build_physical_topology_fingerprint(
      {make_path(1, 10, 0, true, DisplayPathKind::Physical),
       make_path(1, 11, 1, true, DisplayPathKind::Physical)});
  CHECK(fp_phys_a == fp_phys_a_vdd);
  CHECK(fp_phys_a != fp_phys_b);

  {
    std::int64_t clock_ms = 0;
    int add_calls = 0;
    TopologyEnsureOutcome next_outcome = TopologyEnsureOutcome::ValidateFailed;
    std::uint32_t next_err = 87U;
    bool expose_ok = true;
    std::vector<DisplayPathState> current_phys{
        make_path(1, 10, 0, true, DisplayPathKind::Physical)};

    VirtualDisplayManager mgr;
    VirtualDisplayManagerTestAccess::DriverHooks hooks;
    hooks.now_ms = [&] { return clock_ms; };
    hooks.add_parsec = [&] { return std::optional<int>{++add_calls}; };
    hooks.remove_parsec = [](std::uint16_t, std::uint32_t&) { return true; };
    hooks.update_parsec = [](std::uint32_t&) { return true; };
    hooks.capture_snapshot = [&] {
      return build_display_path_snapshot(current_phys);
    };
    hooks.expose_monitor = [&] {
      MonitorInfo m;
      if (expose_ok) {
        m.handle = 0x4200 + static_cast<std::uintptr_t>(add_calls);
        m.is_virtual = true;
        m.name = R"(\\.\DISPLAY4)";
        m.adapter_low = 2;
        m.target_id = 101;
      }
      return m;
    };
    hooks.ensure_topology = [&](const DisplayPathSnapshot&, bool,
                                std::optional<DisplayPathAddress>&,
                                std::string& log, std::uint32_t& err) {
      err = next_err;
      log = "topo";
      return next_outcome;
    };
    VirtualDisplayManagerTestAccess::use_driver(mgr, hooks);

    std::string log;
    // 0 ms: Request A (1920x1080@60) fails validate with 87 -> finite backoff.
    clock_ms = 0;
    next_outcome = TopologyEnsureOutcome::ValidateFailed;
    next_err = 87U;
    CHECK(mgr.create_display(1, 1920, 1080, 60, log, "dev-A") == 0);
    CHECK(add_calls == 1);

    // 12000 ms: Request A retries and hits a request-scoped transient failure
    // (exposure failure / non-deterministic error). Breaks A's 87 streak and
    // backs off ONLY A, never B!
    clock_ms = 12000;
    expose_ok = false;
    next_outcome = TopologyEnsureOutcome::NoChange;
    next_err = 0U;
    CHECK(mgr.create_display(1, 1920, 1080, 60, log, "dev-A") == 0);
    CHECK(add_calls == 2);

    // 12001 ms: A is throttled (add_calls unchanged), while B (2560x1600@60)
    // is completely unaffected and succeeds!
    clock_ms = 12001;
    expose_ok = true;
    next_outcome = TopologyEnsureOutcome::Applied;
    CHECK(mgr.create_display(1, 1920, 1080, 60, log, "dev-A") == 0);
    CHECK(add_calls == 2);  // A stayed blocked!
    const std::uintptr_t hb =
        mgr.create_display(2, 2560, 1600, 60, log, "dev-B");
    CHECK(hb != 0);
    CHECK(add_calls == 3);  // B succeeded!
    CHECK(mgr.destroy_display(2, log) == VirtualDisplayDestroyResult::Removed);

    // 25000 ms: A hits validate 87 again -> treated as NEW first 87 (NOT paused!).
    clock_ms = 25000;
    next_outcome = TopologyEnsureOutcome::ValidateFailed;
    next_err = 87U;
    CHECK(mgr.create_display(1, 1920, 1080, 60, log, "dev-A") == 0);
    CHECK(add_calls == 4);

    // 35000 ms (after 10 s backoff): A is allowed to retry!
    // Second CONSECUTIVE validate 87 NOW triggers pause for dev-A.
    clock_ms = 35000;
    CHECK(mgr.create_display(1, 1920, 1080, 60, log, "dev-A") == 0);
    CHECK(add_calls == 5);

    // 999999 ms: dev-A is paused even if it reconnects with a NEW link_id (99)!
    clock_ms = 999999;
    CHECK(mgr.create_display(99, 1920, 1080, 60, log, "dev-A") == 0);
    CHECK(add_calls == 5);

    // VDD-only add/remove in snapshot does NOT clear dev-A's pause!
    current_phys = {make_path(1, 10, 0, true, DisplayPathKind::Physical),
                    make_path(2, 200, 1, true, DisplayPathKind::Virtual)};
    CHECK(mgr.create_display(99, 1920, 1080, 60, log, "dev-A") == 0);
    CHECK(add_calls == 5);

    // Two tablets with the SAME spec (1920x1080@60) do NOT share pause state!
    next_outcome = TopologyEnsureOutcome::Applied;
    const std::uintptr_t h_twin =
        mgr.create_display(3, 1920, 1080, 60, log, "dev-A-twin");
    CHECK(h_twin != 0);
    CHECK(add_calls == 6);
    CHECK(mgr.destroy_display(3, log) == VirtualDisplayDestroyResult::Removed);

    // dev-A is STILL paused after dev-A-twin succeeded!
    CHECK(mgr.create_display(99, 1920, 1080, 60, log, "dev-A") == 0);
    CHECK(add_calls == 6);

    // External physical topology change clears dev-A's pause automatically!
    current_phys = {make_path(1, 10, 0, true, DisplayPathKind::Physical),
                    make_path(1, 11, 1, true, DisplayPathKind::Physical)};
    const std::uintptr_t h_recovered =
        mgr.create_display(99, 1920, 1080, 60, log, "dev-A");
    CHECK(h_recovered != 0);
    CHECK(add_calls == 7);
    CHECK(mgr.destroy_display(99, log) == VirtualDisplayDestroyResult::Removed);

    // Manual retry clears pause; repeated non-deterministic error (Win32=5)
    // never permanently pauses.
    next_outcome = TopologyEnsureOutcome::ValidateFailed;
    next_err = 5U;  // ERROR_ACCESS_DENIED (transient)
    clock_ms = 2000000;
    CHECK(mgr.create_display(100, 1920, 1080, 60, log, "dev-A") == 0);
    clock_ms = 2020000;
    CHECK(mgr.create_display(100, 1920, 1080, 60, log, "dev-A") == 0);
    clock_ms = 2050000;
    next_outcome = TopologyEnsureOutcome::Applied;
    const std::uintptr_t h_after_transient =
        mgr.create_display(100, 1920, 1080, 60, log, "dev-A");
    CHECK(h_after_transient != 0);
    CHECK(mgr.destroy_display(100, log) ==
          VirtualDisplayDestroyResult::Removed);

    // Global failure (e.g. driver/snapshot failure) throttles EVEN a scope
    // that already has an expired scoped failure entry (global checked first).
    VirtualDisplayCreateBackoff bo;
    bo.record_deterministic_failure_scoped(0, true, fp_phys_a,
                                           "dev-A|1920x1080@60", "validate",
                                           87U);
    CHECK(bo.allows_scoped(15000, fp_phys_a, "dev-A|1920x1080@60"));
    bo.record_failure(15000, false);  // global failure!
    CHECK(!bo.allows_scoped(15001, fp_phys_a, "dev-A|1920x1080@60"));
    CHECK(!bo.allows_scoped(15001, fp_phys_a, "dev-B|2560x1600@60"));
    CHECK(bo.allows_scoped(25000, fp_phys_a, "dev-A|1920x1080@60"));
  }
}

void test_round4_p1_1_virtual_target_rebind_strict() {
  using namespace deskmate::windows;

  auto make_path = [](std::uint32_t adapter_low, std::uint32_t target_id,
                      std::uint32_t source_id, bool active,
                      DisplayPathKind kind) {
    DisplayPathState s;
    s.address.adapter_low = adapter_low;
    s.address.target_id = target_id;
    s.source_adapter_low = adapter_low;
    s.source_id = source_id;
    s.active = active;
    s.target_available = true;
    s.kind = kind;
    return s;
  };
  auto make_mon = [](std::uintptr_t h, const char* name, bool virt,
                     std::uint32_t adapter_low, std::uint32_t target_id,
                     int w = 1920, int ht = 1080, int hz = 60) {
    MonitorInfo m;
    m.handle = h;
    m.name = name;
    m.is_virtual = virt;
    m.adapter_low = adapter_low;
    m.adapter_high = 0;
    m.target_id = target_id;
    m.width = w;
    m.height = ht;
    m.refresh_hz = hz;
    return m;
  };

  // 1. Minimal strict target lookup vs general find_monitor_by_identity:
  //    Target (2,0,100) vanishes, leaving same-name physical screen (2,0,88).
  const MonitorInfo phys_same_name = make_mon(900, "V1", false, 2, 88);
  const MonitorInfo phys_same_handle = make_mon(1, "PHYS_OTHER", false, 2, 89);
  const MonitorInfo virt_sibling_same_name = make_mon(901, "V1", true, 2, 101);
  CHECK(find_virtual_monitor_by_target({phys_same_name}, {2, 0, 100}) ==
        nullptr);
  CHECK(find_virtual_monitor_by_target({phys_same_handle}, {2, 0, 100}) ==
        nullptr);
  CHECK(find_virtual_monitor_by_target({virt_sibling_same_name}, {2, 0, 100}) ==
        nullptr);
  CHECK(find_virtual_monitor_by_target({}, {2, 0, 100}) == nullptr);
  // Manual/physical lookup keeps existing fallback behavior.
  CHECK(find_monitor_by_identity({phys_same_name}, 2, 0, 100, "V1", 1) !=
        nullptr);

  // 2. Managed VirtualDisplayManager::refresh_link_monitor strictly requires
  //    (2,0,100) + is_virtual + handle!=0, returning 0 on every mismatch and
  //    never overwriting the expected target address.
  {
    MonitorInfo v100 = make_mon(1, "V1", true, 2, 100);
    VirtualDisplayManager mgr;
    int q = 0;
    VirtualDisplayManagerTestAccess::DriverHooks hooks;
    hooks.add_parsec = [] { return std::optional<int>{1}; };
    hooks.remove_parsec = [](std::uint16_t, std::uint32_t&) { return true; };
    hooks.update_parsec = [](std::uint32_t&) { return true; };
    hooks.query_paths = [&]() {
      if (q++ == 0) {
        return std::vector<DisplayPathState>{
            make_path(1, 10, 0, true, DisplayPathKind::Physical)};
      }
      return std::vector<DisplayPathState>{
          make_path(1, 10, 0, true, DisplayPathKind::Physical),
          make_path(2, 100, 1, true, DisplayPathKind::Virtual)};
    };
    hooks.enumerate_monitors = [&]() { return std::vector<MonitorInfo>{v100}; };
    VirtualDisplayManagerTestAccess::use_driver(mgr, hooks);
    std::string log;
    CHECK(mgr.create_display(1, 1920, 1080, 60, log, "dev-p11") == 1U);
    CHECK(mgr.refresh_link_monitor(1, {phys_same_name}) == 0U);
    CHECK(mgr.refresh_link_monitor(1, {phys_same_handle}) == 0U);
    CHECK(mgr.refresh_link_monitor(1, {virt_sibling_same_name}) == 0U);
    CHECK(mgr.refresh_link_monitor(1, {}) == 0U);
    const auto t = mgr.target_for_link(1);
    CHECK(t.has_value() && t->target_id == 100U);
    // Positive: target 100 keeps target_id=100 while name & handle both change.
    const MonitorInfo v100_renamed = make_mon(9001, "V9", true, 2, 100);
    std::string refreshed_name;
    CHECK(mgr.refresh_link_monitor(1, {phys_same_name, v100_renamed},
                                   &refreshed_name) == 9001U);
    CHECK(refreshed_name == "V9");
  }

  // 3. Production controller pipeline prepare_auto_virtual_display_for_capture
  //    on reused virtual screen across all 5 negative cases + positive control.
  enum class RebindCase {
    SameNamePhysical,
    SameHandleDiffNamePhysical,
    SameNameSiblingVirtual,
    EmptyEnumAfterMode,
    VanishedAfterRearrange,
    PositiveRenamedNewHandle,
  };
  for (RebindCase tc :
       {RebindCase::SameNamePhysical, RebindCase::SameHandleDiffNamePhysical,
        RebindCase::SameNameSiblingVirtual, RebindCase::EmptyEnumAfterMode,
        RebindCase::VanishedAfterRearrange,
        RebindCase::PositiveRenamedNewHandle}) {
    VirtualDisplayManager mgr;
    VirtualDisplayManagerTestAccess::DriverHooks hooks;
    hooks.ensure_reuse_topology =
        [](std::string&, bool, std::optional<DisplayPathAddress> target) {
          return (target.has_value() &&
                  (target->target_id == 100U || target->target_id == 101U))
                     ? TopologyEnsureOutcome::NoChange
                     : TopologyEnsureOutcome::AmbiguousTarget;
        };
    VirtualDisplayManagerTestAccess::use_driver(mgr, hooks);

    AutoVirtualDisplayChannelState ch;
    ch.link_id = 42;
    ch.stable_device_scope = "tablet-p11";
    AutoVirtualDisplayPrepareParams params;
    params.width = 2560;
    params.height = 1600;
    params.target_hz_int = 120;
    params.prev_hz = 60.0;
    params.target_hz = 120.0;
    params.desired_scale = DisplayScalePreset::Standard;
    params.desired_scale_percent = 150;
    params.max_rebind_attempts = 2;

    bool mode_done = false;
    bool rearrange_done = false;
    int wrong_mode_calls = 0;
    int wrong_dpi_calls = 0;
    int wrong_layout_calls = 0;
    int wrong_touch_calls = 0;
    int right_touch_calls = 0;
    int capture_start_calls = 0;
    std::uintptr_t captured_handle = 0;

    AutoVirtualDisplayPrepareCallbacks cb;
    cb.enumerate_monitors = [&]() -> std::vector<MonitorInfo> {
      if (!mode_done) {
        return {make_mon(1, "V1", true, 2, 100, 1920, 1080, 60)};
      }
      if (tc == RebindCase::VanishedAfterRearrange) {
        if (!rearrange_done) {
          return {make_mon(1002, "V1", true, 2, 100, 2560, 1600, 120)};
        }
        return {phys_same_name, virt_sibling_same_name};
      }
      switch (tc) {
        case RebindCase::SameNamePhysical:
          return {phys_same_name};
        case RebindCase::SameHandleDiffNamePhysical:
          return {phys_same_handle};
        case RebindCase::SameNameSiblingVirtual:
          return {virt_sibling_same_name};
        case RebindCase::EmptyEnumAfterMode:
          return {};
        case RebindCase::PositiveRenamedNewHandle:
          return {phys_same_name, virt_sibling_same_name,
                  make_mon(9001, "V9", true, 2, 100, 2560, 1600, 120)};
        case RebindCase::VanishedAfterRearrange:
          return {};
      }
      return {};
    };
    cb.apply_mode = [&](std::uintptr_t h, int, int, int, std::string& log) {
      if (h != 1U) {
        ++wrong_mode_calls;
      }
      mode_done = true;
      log = " mode=2560x1600@120";
      return true;
    };
    cb.apply_dpi = [&](std::uintptr_t h, DisplayScalePreset, int,
                       std::string&) {
      if (h != 1002U && h != 9001U) {
        ++wrong_dpi_calls;
      }
      return true;
    };
    cb.rearrange_monitors = [&](const DisplayPathAddress& target,
                                const MonitorInfo& mon) {
      if (target.target_id != 100U || mon.target_id != 100U || !mon.is_virtual) {
        ++wrong_layout_calls;
      }
      rearrange_done = true;
    };
    cb.bind_touch_target = [&](const MonitorInfo& mon) {
      if (mon.is_virtual && mon.target_id == 100U && mon.handle == 9001U) {
        ++right_touch_calls;
      } else {
        ++wrong_touch_calls;
      }
    };

    const auto prep =
        prepare_auto_virtual_display_for_capture(mgr, ch, params, cb);
    if (prep.ready) {
      ++capture_start_calls;
      captured_handle = prep.resolved_monitor.handle;
    }

    if (tc == RebindCase::SameNameSiblingVirtual) {
      const auto retry =
          prepare_auto_virtual_display_for_capture(mgr, ch, params, cb);
      CHECK(!retry.ready);
      CHECK(ch.monitor_target_id == 100U);
      CHECK(wrong_mode_calls == 0 && wrong_dpi_calls == 0 &&
            wrong_layout_calls == 0 && wrong_touch_calls == 0);
    }

    CHECK(wrong_mode_calls == 0);
    CHECK(wrong_dpi_calls == 0);
    CHECK(wrong_layout_calls == 0);
    CHECK(wrong_touch_calls == 0);
    if (tc == RebindCase::PositiveRenamedNewHandle) {
      CHECK(prep.ready);
      CHECK(right_touch_calls == 1);
      CHECK(capture_start_calls == 1);
      CHECK(captured_handle == 9001U);
      CHECK(ch.monitor_handle == 9001U && ch.monitor_device_name == "V9" &&
            ch.monitor_target_id == 100U);
    } else {
      CHECK(!prep.ready);
      CHECK(right_touch_calls == 0);
      CHECK(capture_start_calls == 0);
      CHECK(ch.monitor_handle == 0U);
      CHECK(ch.monitor_target_id == 100U);  // Expected target never overwritten
      CHECK(prep.error_detail.find("2:0/100") != std::string::npos);
    }
  }
}

void test_round4_p1_2_rollback_failure_blocks_capture() {
  using namespace deskmate::windows;

  auto make_path = [](std::uint32_t adapter_low, std::uint32_t target_id,
                      std::uint32_t source_id, bool active,
                      DisplayPathKind kind) {
    DisplayPathState s;
    s.address.adapter_low = adapter_low;
    s.address.target_id = target_id;
    s.source_adapter_low = adapter_low;
    s.source_id = source_id;
    s.active = active;
    s.target_available = true;
    s.kind = kind;
    return s;
  };
  auto make_vmon = [](std::uintptr_t h, const char* name,
                      std::uint32_t target_id) {
    MonitorInfo m;
    m.handle = h;
    m.name = name;
    m.is_virtual = true;
    m.adapter_low = 2;
    m.target_id = target_id;
    m.width = 1920;
    m.height = 1080;
    m.refresh_hz = 60;
    return m;
  };

  int add_calls = 0;
  int remove_calls = 0;
  int update_calls = 0;
  bool remove_fails = true;
  bool update_fails = false;
  bool ambiguous_mode = true;
  int query_phase = 0;
  int mode_calls = 0;
  int touch_bind_calls = 0;
  int capture_start_calls = 0;
  bool exposed_unused_virtuals = false;

  VirtualDisplayManager mgr;
  VirtualDisplayManagerTestAccess::DriverHooks hooks;
  hooks.add_parsec = [&] {
    ++add_calls;
    return std::optional<int>{add_calls == 1 ? 4 : 5};
  };
  hooks.remove_parsec = [&](std::uint16_t, std::uint32_t& err) {
    ++remove_calls;
    err = remove_fails ? 5U : 0U;
    return !remove_fails;
  };
  hooks.update_parsec = [&](std::uint32_t& err) {
    ++update_calls;
    err = update_fails ? 31U : 0U;
    return !update_fails;
  };
  hooks.query_paths = [&]() {
    ++query_phase;
    if (query_phase == 1) {
      return std::vector<DisplayPathState>{
          make_path(1, 10, 0, true, DisplayPathKind::Physical)};
    }
    if (ambiguous_mode) {
      return std::vector<DisplayPathState>{
          make_path(1, 10, 0, true, DisplayPathKind::Physical),
          make_path(2, 100, 1, true, DisplayPathKind::Virtual),
          make_path(2, 101, 2, true, DisplayPathKind::Virtual)};
    }
    return std::vector<DisplayPathState>{
        make_path(1, 10, 0, true, DisplayPathKind::Physical),
        make_path(2, 200, 1, true, DisplayPathKind::Virtual)};
  };
  hooks.enumerate_monitors = [&]() -> std::vector<MonitorInfo> {
    if (!ambiguous_mode) {
      return {make_vmon(0x2200, R"(\\.\DISPLAY6)", 200)};
    }
    if (exposed_unused_virtuals) {
      return {make_vmon(0x1100, R"(\\.\DISPLAY4)", 100),
              make_vmon(0x1101, R"(\\.\DISPLAY5)", 101)};
    }
    return {};
  };
  VirtualDisplayManagerTestAccess::use_driver(mgr, hooks);

  AutoVirtualDisplayChannelState ch;
  ch.link_id = 7;
  ch.stable_device_scope = "tablet-p12";
  AutoVirtualDisplayPrepareParams params;
  params.width = 1920;
  params.height = 1080;
  params.target_hz_int = 60;
  params.target_hz = 60.0;
  AutoVirtualDisplayPrepareCallbacks cb;
  cb.enumerate_monitors = [&]() -> std::vector<MonitorInfo> {
    if (!ambiguous_mode) {
      return {make_vmon(0x2200, R"(\\.\DISPLAY6)", 200)};
    }
    if (exposed_unused_virtuals) {
      return {make_vmon(0x1100, R"(\\.\DISPLAY4)", 100),
              make_vmon(0x1101, R"(\\.\DISPLAY5)", 101)};
    }
    return {};
  };
  cb.apply_mode = [&](std::uintptr_t, int, int, int, std::string&) {
    ++mode_calls;
    return true;
  };
  cb.bind_touch_target = [&](const MonitorInfo&) { ++touch_bind_calls; };
  cb.on_vdd_mutated = [&]() {
    // Immediately after create_display returns 0, two unrelated unused virtual
    // monitors appear in system enumeration.
    exposed_unused_virtuals = true;
  };

  // Step 1: Create fails (ambiguous 100/101) and REMOVE fails (Win32=5).
  // Controller retains cleanup duty, does NOT fall back to unused 100/101, and
  // performs 0 mode/touch/capture operations.
  const auto step1 =
      prepare_auto_virtual_display_for_capture(mgr, ch, params, cb);
  CHECK(!step1.ready);
  CHECK(step1.failure_stage == "create_failed");
  CHECK(add_calls == 1);
  CHECK(mgr.has_managed_display(7));
  CHECK(mgr.is_cleanup_pending(7));
  CHECK(mgr.monitor_for_link(7) == 0U);
  CHECK(ch.owns_virtual_display);
  CHECK(mode_calls == 0 && touch_bind_calls == 0 && capture_start_calls == 0);

  // Step 2: Next retry while cleanup is still pending: must NOT enter
  // reuse_existing_vdd, must NOT grab unused 100/101, must NOT issue a 2nd ADD.
  const auto step2 =
      prepare_auto_virtual_display_for_capture(mgr, ch, params, cb);
  CHECK(!step2.ready);
  CHECK(step2.failure_stage == "cleanup_pending");
  CHECK(add_calls == 1);
  CHECK(ch.owns_virtual_display);
  CHECK(mode_calls == 0 && touch_bind_calls == 0 && capture_start_calls == 0);

  AutoVirtualDisplayChannelState next_link;
  next_link.link_id = 11;
  const auto cross_link =
      prepare_auto_virtual_display_for_capture(mgr, next_link, params, cb);
  CHECK(!cross_link.ready);
  CHECK(add_calls == 1 && touch_bind_calls == 0);

  // Step 3: Cleanup runs (REMOVE succeeds, UPDATE fails -> retained; second
  // destroy retries ONLY UPDATE without repeating REMOVE -> Removed), then
  // controller recovers cleanly and creates/verifies/captures target 200.
  std::string destroy_log;
  remove_fails = false;
  update_fails = true;
  const int removes_before = remove_calls;
  CHECK(mgr.destroy_display(7, destroy_log) ==
        VirtualDisplayDestroyResult::Retained);
  CHECK(remove_calls == removes_before + 1);
  CHECK(mgr.is_cleanup_pending(7));
  CHECK(!prepare_auto_virtual_display_for_capture(mgr, next_link, params, cb).ready);
  CHECK(add_calls == 1 && touch_bind_calls == 0);


  update_fails = false;
  mgr.retry_pending_cleanup(destroy_log);
  CHECK(remove_calls == removes_before + 1);  // Only UPDATE was retried!
  CHECK(!mgr.has_managed_display(7));
  ch.owns_virtual_display = false;

  ambiguous_mode = false;
  exposed_unused_virtuals = false;
  query_phase = 0;
  mgr.reset_create_backoff();
  // Initial enumeration has no unused virtual monitors so create_display runs.
  bool created_yet = false;
  cb.enumerate_monitors = [&]() -> std::vector<MonitorInfo> {
    if (!created_yet) {
      return {};
    }
    return {make_vmon(0x2200, R"(\\.\DISPLAY6)", 200)};
  };
  cb.on_vdd_mutated = [&]() { created_yet = true; };

  const auto step3 =
      prepare_auto_virtual_display_for_capture(mgr, next_link, params, cb);
  if (step3.ready) {
    ++capture_start_calls;
  }
  CHECK(step3.ready);
  CHECK(add_calls == 2);
  CHECK(touch_bind_calls == 1);
  CHECK(capture_start_calls == 1);
  CHECK(step3.resolved_monitor.handle == 0x2200U &&
        step3.resolved_monitor.target_id == 200U);

  int topology_checks = 0;
  int topology_writes = 0;
  auto outcome = TopologyEnsureOutcome::VerifyFailed;
  hooks.ensure_reuse_topology =
      [&](std::string&, bool, std::optional<DisplayPathAddress> target) {
        ++topology_checks;
        if (target != DisplayPathAddress{2, 0, 200}) {
          return TopologyEnsureOutcome::AmbiguousTarget;
        }
        if (outcome == TopologyEnsureOutcome::Applied) {
          ++topology_writes;
          cb.enumerate_monitors = [&]() {
            return std::vector<MonitorInfo>{make_vmon(0x9900, "V9", 200)};
          };
        }
        return outcome;
      };
  VirtualDisplayManagerTestAccess::use_driver(mgr, hooks);
  for (const auto failure : {TopologyEnsureOutcome::VerifyFailed,
                             TopologyEnsureOutcome::QueryFailed}) {
    outcome = failure;
    const auto managed_retry = prepare_auto_virtual_display_for_capture(
        mgr, next_link, params, cb);
    CHECK(!managed_retry.ready);
    CHECK(managed_retry.failure_stage == "reuse_topology_verify");
  }
  CHECK(topology_checks == 2 && topology_writes == 0 && touch_bind_calls == 1);
  outcome = TopologyEnsureOutcome::Applied;
  const auto repaired = prepare_auto_virtual_display_for_capture(mgr, next_link,
                                                                  params, cb);
  CHECK(repaired.ready && repaired.resolved_monitor.handle == 0x9900);
  CHECK(topology_checks == 3 && topology_writes == 1 && touch_bind_calls == 2);
  outcome = TopologyEnsureOutcome::NoChange;
  const auto unchanged = prepare_auto_virtual_display_for_capture(mgr, next_link,
                                                                   params, cb);
  CHECK(unchanged.ready && unchanged.reused_existing_unchanged);
  CHECK(topology_checks == 4 && topology_writes == 1 && touch_bind_calls == 3);

  // A failed cleanup with a known address isolates just that target.
  remove_fails = true;
  CHECK(mgr.destroy_display(next_link.link_id, destroy_log) ==
        VirtualDisplayDestroyResult::Retained);
  AutoVirtualDisplayChannelState third;
  third.link_id = 12;
  hooks.ensure_reuse_topology =
      [](std::string&, bool, std::optional<DisplayPathAddress> target) {
        return target == DisplayPathAddress{2, 0, 201}
                   ? TopologyEnsureOutcome::NoChange
                   : TopologyEnsureOutcome::VerifyFailed;
      };
  VirtualDisplayManagerTestAccess::use_driver(mgr, hooks);
  cb.enumerate_monitors = [&] {
    return std::vector<MonitorInfo>{make_vmon(0x9900, "V9", 200),
                                    make_vmon(0x9910, "V10", 201)};
  };
  const auto independent = prepare_auto_virtual_display_for_capture(mgr, third,
                                                                     params, cb);
  CHECK(independent.ready && independent.resolved_monitor.target_id == 201);
  CHECK(add_calls == 2);
  remove_fails = false;
  mgr.retry_pending_cleanup(destroy_log);
  CHECK(!mgr.has_managed_display(next_link.link_id));
}

deskmate::windows::MonitorInfo round5_monitor(
    std::uintptr_t handle, std::uint32_t target_id, const char* name,
    bool is_virtual = true) {
  deskmate::windows::MonitorInfo monitor;
  monitor.handle = handle;
  monitor.display_id = target_id;
  monitor.name = name;
  monitor.is_virtual = is_virtual;
  monitor.independent_virtual_source = is_virtual;
  monitor.adapter_low = is_virtual ? 2 : 1;
  monitor.target_id = target_id;
  monitor.width = 1920;
  monitor.height = 1080;
  monitor.refresh_hz = 60;
  return monitor;
}

void test_round5_strict_capture_source() {
  using namespace deskmate::windows;
  const DisplayPathAddress target{2, 0, 100};
  const auto original = round5_monitor(1, 100, "V1");
  const auto renamed = round5_monitor(99, 100, "V9");
  auto clone = original;
  clone.independent_virtual_source = false;

  auto lookup = [&](std::vector<MonitorInfo> monitors) -> std::uintptr_t {
    const auto* result = resolve_strict_virtual_capture_source(monitors, target);
    return result == nullptr ? 0 : result->handle;
  };
  CHECK(lookup({original}) == 1);
  CHECK(lookup({round5_monitor(1, 88, "V1", false)}) == 0);
  CHECK(lookup({round5_monitor(1, 101, "V1")}) == 0);
  CHECK(lookup({clone}) == 0);
  CHECK(lookup({original, renamed}) == 0);
  CHECK(lookup({round5_monitor(1, 101, "V1"), renamed}) == 99);
}

void test_round5_capture_reservations() {
  using namespace deskmate::windows;
  VirtualDisplayManager mgr;
  VirtualDisplayManagerTestAccess::DriverHooks hooks;
  hooks.add_parsec = [] { return std::optional<int>{-1}; };
  hooks.ensure_reuse_topology =
      [](std::string&, bool, std::optional<DisplayPathAddress>) {
        return TopologyEnsureOutcome::NoChange;
      };
  VirtualDisplayManagerTestAccess::use_driver(mgr, hooks);
  AutoVirtualDisplayChannelState first;
  first.link_id = 31;
  // A previous mirror/tablet target is channel state, not a VDD reservation.
  first.monitor_adapter_low = 1;
  first.monitor_target_id = 88;
  AutoVirtualDisplayChannelState second;
  second.link_id = 32;
  AutoVirtualDisplayPrepareParams params;
  params.width = 1920;
  params.height = 1080;
  AutoVirtualDisplayPrepareCallbacks cb;
  std::vector<MonitorInfo> monitors{round5_monitor(2, 101, "V2")};
  cb.enumerate_monitors = [&] { return monitors; };
  CHECK(prepare_auto_virtual_display_for_capture(mgr, first, params, cb).ready);
  first.monitor_handle = 0;
  monitors = {round5_monitor(9999, 101, "V8")};
  CHECK(!prepare_auto_virtual_display_for_capture(mgr, second, params, cb).ready);
  CHECK(prepare_auto_virtual_display_for_capture(mgr, first, params, cb).ready);
  CHECK(first.monitor_handle == 9999U && first.monitor_target_id == 101U);
  std::string log;
  CHECK(mgr.destroy_display(first.link_id, log) ==
        VirtualDisplayDestroyResult::NotManaged);

  std::promise<void> go;
  const auto start = go.get_future().share();
  auto prepare = [&](AutoVirtualDisplayChannelState& channel) {
    start.wait();
    return prepare_auto_virtual_display_for_capture(mgr, channel, params, cb);
  };
  auto a = std::async(std::launch::async, prepare, std::ref(first));
  auto b = std::async(std::launch::async, prepare, std::ref(second));
  go.set_value();
  const auto a_result = a.get();
  const auto b_result = b.get();
  CHECK(a_result.ready != b_result.ready);
  const auto winner = a_result.ready ? first.link_id : second.link_id;
  const auto loser = a_result.ready ? second.link_id : first.link_id;
  const DisplayPathAddress address{2, 0, 101};
  CHECK(mgr.capture_target_for_link(winner) == address);
  CHECK(!mgr.capture_target_for_link(loser).has_value());
}

void test_round5_manual_virtual_display_adjustment() {
  using namespace deskmate::windows;
  VirtualDisplayManager mgr;
  auto monitor = round5_monitor(1, 100, "V1");
  AutoVirtualDisplayPrepareParams params;
  params.width = 2560;
  params.height = 1600;
  params.target_hz = 120;
  params.target_hz_int = 120;
  params.desired_scale_percent = 150;
  AutoVirtualDisplayPrepareCallbacks cb;
  cb.enumerate_monitors = [&] { return std::vector<MonitorInfo>{monitor}; };
  int mode_calls = 0;
  int dpi_calls = 0;
  cb.apply_mode = [&](std::uintptr_t handle, int w, int h, int hz, std::string&) {
    if (handle != 1 || w != 2560 || h != 1600 || hz != 120) {
      return false;
    }
    ++mode_calls;
    monitor = round5_monitor(99, 100, "V9");
    monitor.width = w;
    monitor.height = h;
    monitor.refresh_hz = hz;
    return true;
  };
  cb.apply_dpi = [&](std::uintptr_t handle, DisplayScalePreset, int percent,
                     std::string&) {
    if (handle != 99 || percent != 150) {
      return false;
    }
    ++dpi_calls;
    return true;
  };
  bool scaled = false;
  const auto initial = monitor;
  const auto resized = prepare_manual_capture_monitor(mgr, initial, scaled, params, cb);
  CHECK(resized.has_value() && resized->handle == 99 && scaled);
  CHECK(mode_calls == 1 && dpi_calls == 1);
  CHECK(prepare_manual_capture_monitor(mgr, initial, scaled, params, cb).has_value());
  CHECK(mode_calls == 1 && dpi_calls == 1);
  CHECK(prepare_manual_capture_monitor(
            mgr, round5_monitor(3, 88, "P1", false), scaled, params, cb).has_value());
  CHECK(mode_calls == 1 && dpi_calls == 1);
  monitor.target_id = 101;
  CHECK(!prepare_manual_capture_monitor(mgr, initial, scaled, params, cb).has_value());

  // When DisplayConfig target_id is unavailable (0), a unique virtual display
  // with the same GDI name should survive an HMONITOR refresh across mode apply,
  // while duplicate virtual displays sharing that name remain rejected.
  auto zero_id_mon = round5_monitor(10, 0, R"(\\.\DISPLAY5)", true);
  zero_id_mon.adapter_low = 0;
  zero_id_mon.target_id = 0;
  const auto zero_id_initial = zero_id_mon;
  std::vector<MonitorInfo> zero_id_list{zero_id_mon};
  AutoVirtualDisplayPrepareCallbacks zero_cb;
  zero_cb.enumerate_monitors = [&] { return zero_id_list; };
  zero_cb.apply_mode = [&](std::uintptr_t, int w, int h, int hz, std::string&) {
    zero_id_list[0].handle = 777;
    zero_id_list[0].width = w;
    zero_id_list[0].height = h;
    zero_id_list[0].refresh_hz = hz;
    return true;
  };
  zero_cb.apply_dpi = [&](std::uintptr_t handle, DisplayScalePreset, int,
                          std::string&) { return handle == 777; };
  bool zero_scaled = false;
  const auto zero_res = prepare_manual_capture_monitor(
      mgr, zero_id_initial, zero_scaled, params, zero_cb);
  CHECK(zero_res.has_value() && zero_res->handle == 777 && zero_scaled);
  zero_id_list.push_back(round5_monitor(778, 0, R"(\\.\DISPLAY5)", true));
  zero_id_list.back().adapter_low = 0;
  zero_id_list.back().target_id = 0;
  CHECK(!prepare_manual_capture_monitor(
             mgr, zero_id_initial, zero_scaled, params, zero_cb)
             .has_value());
}

#ifndef _WIN32
void test_round5_controller_mode_transitions() {
  using namespace deskmate::windows;
  using namespace deskmate::protocol;

  class Session final : public LinkSession {
   public:
    std::uint64_t id() const override { return 31; }
    const deskmate::platform::AoaIdentity& identity() const override {
      return identity_;
    }
    SessionState state() const override { return SessionState::Streaming; }
    std::string negotiated_summary() const override { return {}; }
    LinkStats stats() const override { return {}; }
    void submit_video(std::vector<std::uint8_t>, std::uint64_t, bool) override {}
    std::vector<InputEvent> take_input() override { return {}; }
    std::uint32_t take_keyframe_request() override { return 0; }
    bool capture_requested() const override { return true; }
    bool input_requested() const override { return true; }
    std::optional<StreamProfile> negotiated_profile() const override {
      return StreamProfile{VideoEncoder::H264, PixelFormat::Nv12, {1920, 1080, 60}};
    }
    WorkMode work_mode() const override { return mode; }
    void pump() override {}
    void stop() override {}

    WorkMode mode{WorkMode::MirrorDisplay};
    deskmate::platform::AoaIdentity identity_;
  };

  class Capture final : public CaptureEncoder {
   public:
    explicit Capture(std::vector<CaptureOptions>& calls) : calls_(calls) {}
    bool start(const CaptureOptions& options, FrameCallback, FailureCallback,
               std::string&) override {
      calls_.push_back(options);
      running_ = true;
      return true;
    }
    void request_keyframe() override {}
    void stop() override { running_ = false; }
    bool running() const override { return running_; }

   private:
    std::vector<CaptureOptions>& calls_;
    bool running_{false};
  };

  for (const auto physical_mode : {WorkMode::MirrorDisplay, WorkMode::DrawingTablet}) {
    MockTouchSink sink;
    MockTouchSink other_sink;
    auto physical = round5_monitor(4, 88, "P1", false);
    physical.primary = true;
    auto virtual_monitor = round5_monitor(5, 100, "V1");
    virtual_monitor.top = 1080;
    auto other_monitor = round5_monitor(6, 101, "V2");
    other_monitor.left = -1920;
    std::vector<MonitorInfo> monitors{physical, virtual_monitor, other_monitor};
    std::vector<CaptureOptions> starts;
    std::vector<int> touch_origins;
    std::vector<MonitorPlacement> placements;
    bool topology_fails = false;
    VirtualDisplayManagerTestAccess::DriverHooks driver;
    driver.add_parsec = [] { return std::optional<int>{-1}; };
    driver.ensure_reuse_topology =
        [&](std::string&, bool, std::optional<DisplayPathAddress>) {
          return topology_fails ? TopologyEnsureOutcome::VerifyFailed
                                : TopologyEnsureOutcome::NoChange;
        };

    HostController controller;
    HostControllerDisplayTestAccess::Operations ops;
    ops.enumerate = [&] { return monitors; };
    ops.apply_layout = [&](const std::vector<MonitorPlacement>& requested,
                           MonitorLayoutApplyResult*) {
      placements = requested;
      for (const auto& placement : requested) {
        for (auto& monitor : monitors) {
          if (placement.handle == monitor.handle) {
            monitor.left = placement.left;
            monitor.top = placement.top;
          }
        }
      }
      return true;
    };
    ops.make_capture = [&] { return std::make_unique<Capture>(starts); };
    HostControllerDisplayTestAccess::setup(controller, std::move(ops), driver);
    auto ch = std::make_shared<HostControllerDisplayTestAccess::Channel>();
    auto session = std::make_shared<Session>();
    session->mode = physical_mode;
    ch->link_id = 31;
    ch->session = session;
    ch->position = DisplayPosition::Right;
    ch->injector = std::make_unique<InputInjector>(
        InjectorTarget{0, 0, 1920, 1080}, &sink);
    sink.on_topology_notify = [&, channel = ch.get()] {
      touch_origins.push_back(channel->injector->target().left);
    };
    HostControllerDisplayTestAccess::add(controller, ch);

    auto other = std::make_shared<HostControllerDisplayTestAccess::Channel>();
    auto other_session = std::make_shared<Session>();
    other_session->mode = WorkMode::MirrorDisplay;
    other->link_id = 32;
    other->session = other_session;
    other->injector = std::make_unique<InputInjector>(
        InjectorTarget{0, 0, 1920, 1080}, &other_sink);
    HostControllerDisplayTestAccess::add(controller, other);
    HostControllerDisplayTestAccess::sync(controller, other);
    const auto other_handle = other->monitor_handle;

    HostControllerDisplayTestAccess::sync(controller, ch);
    CHECK(ch->capture_work_mode == physical_mode);
    CHECK(ch->monitor_target_id == 88);
    starts.clear();
    touch_origins.clear();

    session->mode = WorkMode::ExtendedDisplay;
    HostControllerDisplayTestAccess::sync(controller, ch);
    CHECK(starts.size() == 1);
    const DisplayPathAddress expected{2, 0, 100};
    CHECK(starts.back().strict_virtual_target == expected);
    CHECK(std::any_of(placements.begin(), placements.end(), [&](const auto& placement) {
      return placement.strict_virtual_target == expected && placement.left != 0;
    }));
    CHECK(!touch_origins.empty());
    CHECK(std::none_of(touch_origins.begin(), touch_origins.end(),
                       [](int x) { return x == 0; }));
    CHECK(ch->input_target_mode == WorkMode::ExtendedDisplay);

    session->mode = physical_mode;
    HostControllerDisplayTestAccess::sync(controller, ch);
    CHECK(ch->capture_work_mode == physical_mode && ch->monitor_target_id == 88);
    CHECK(ch->input_target_mode == physical_mode);
    const auto capture_count = starts.size();
    touch_origins.clear();
    placements.clear();

    topology_fails = true;
    session->mode = WorkMode::ExtendedDisplay;
    HostControllerDisplayTestAccess::sync(controller, ch);
    CHECK(starts.size() == capture_count);
    CHECK(touch_origins.empty() && placements.empty());
    CHECK(!ch->input_target_mode.has_value() && ch->monitor_handle == 0);
    CHECK(other->monitor_handle == other_handle && other->display_binding_ready);
    sink.on_topology_notify = {};
  }
}

void test_round6_strict_recovery_and_binding_lifecycle() {
  using namespace deskmate::windows;
  using namespace deskmate::protocol;

  class ScriptedSession final : public LinkSession {
   public:
    explicit ScriptedSession(std::uint64_t link_id) : id_(link_id) {}
    std::uint64_t id() const override { return id_; }
    const deskmate::platform::AoaIdentity& identity() const override {
      return identity_;
    }
    SessionState state() const override { return SessionState::Streaming; }
    std::string negotiated_summary() const override { return "1920x1080@60"; }
    LinkStats stats() const override { return {}; }
    void submit_video(std::vector<std::uint8_t>, std::uint64_t, bool) override {}
    std::vector<InputEvent> take_input() override { return {}; }
    std::uint32_t take_keyframe_request() override { return 0; }
    bool capture_requested() const override { return true; }
    bool input_requested() const override { return true; }
    std::optional<StreamProfile> negotiated_profile() const override {
      return StreamProfile{VideoEncoder::H264, PixelFormat::Nv12, {1920, 1080, 60}};
    }
    WorkMode work_mode() const override { return mode; }
    void pump() override {}
    void stop() override {}

    std::uint64_t id_{31};
    WorkMode mode{WorkMode::ExtendedDisplay};
    deskmate::platform::AoaIdentity identity_;
  };

  struct CaptureState {
    int start_calls{0};
    int stop_calls{0};
    bool next_start_ok{true};
    std::function<void(const CaptureOptions&)> on_start;
    CaptureEncoder::FailureCallback last_on_failure;
  };

  class ScriptedCapture final : public CaptureEncoder {
   public:
    explicit ScriptedCapture(std::shared_ptr<CaptureState> state)
        : state_(std::move(state)) {}
    bool start(const CaptureOptions& options, FrameCallback,
               FailureCallback on_failure, std::string& error) override {
      ++state_->start_calls;
      state_->last_on_failure = on_failure;
      if (state_->on_start) {
        state_->on_start(options);
      }
      if (!state_->next_start_ok) {
        error = "scripted capture start failure";
        running_ = false;
        return false;
      }
      running_ = true;
      return true;
    }
    void request_keyframe() override {}
    void stop() override {
      ++state_->stop_calls;
      running_ = false;
    }
    bool running() const override { return running_; }

    void fail_strict_unavailable() {
      running_ = false;
      if (state_->last_on_failure) {
        state_->last_on_failure(std::string(kStrictVirtualOutputUnavailable));
      }
    }

   private:
    std::shared_ptr<CaptureState> state_;
    bool running_{false};
  };

  // A. Natural recovery after kStrictVirtualOutputUnavailable (no force_restart).
  {
    MockTouchSink sink;
    auto phys = round5_monitor(1, 10, "P1", false);
    phys.primary = true;
    auto v100 = round5_monitor(2, 100, "V1", true);
    v100.left = 1920;
    std::vector<MonitorInfo> monitors{phys, v100};
    auto cap_state = std::make_shared<CaptureState>();
    ScriptedCapture* active_cap = nullptr;

    VirtualDisplayManagerTestAccess::DriverHooks driver;
    driver.add_parsec = [] { return std::optional<int>{-1}; };
    driver.ensure_reuse_topology =
        [](std::string&, bool, std::optional<DisplayPathAddress>) {
          return TopologyEnsureOutcome::NoChange;
        };

    HostController controller;
    HostControllerDisplayTestAccess::Operations ops;
    ops.enumerate = [&] { return monitors; };
    ops.apply_layout = [](const std::vector<MonitorPlacement>&,
                          MonitorLayoutApplyResult*) { return true; };
    ops.make_capture = [&] {
      auto c = std::make_unique<ScriptedCapture>(cap_state);
      active_cap = c.get();
      return c;
    };
    HostControllerDisplayTestAccess::setup(controller, std::move(ops), driver);

    auto ch = std::make_shared<HostControllerDisplayTestAccess::Channel>();
    auto session = std::make_shared<ScriptedSession>(31);
    ch->link_id = 31;
    ch->session = session;
    ch->injector = std::make_unique<InputInjector>(
        InjectorTarget{0, 0, 1920, 1080}, &sink);
    HostControllerDisplayTestAccess::add(controller, ch);

    HostControllerDisplayTestAccess::sync_natural(controller, ch);
    CHECK(cap_state->start_calls == 1);
    CHECK(ch->capture_active.load() && ch->display_binding_ready &&
          ch->input_target_mode == WorkMode::ExtendedDisplay);

    active_cap->fail_strict_unavailable();
    CHECK(!ch->capture_active.load() && !ch->display_binding_ready &&
          !ch->input_target_mode.has_value());

    // Inside retry backoff window: natural sync must wait without spinning starts.
    HostControllerDisplayTestAccess::sync_natural(controller, ch);
    CHECK(cap_state->start_calls == 1);

    // After backoff expires and V100 returns on a new HMONITOR: natural sync
    // must tear down the dead encoder and restart capture cleanly.
    monitors = {phys, round5_monitor(9001, 100, "V9", true)};
    monitors.back().left = 1920;
    HostControllerDisplayTestAccess::clear_retry_after(ch);
    HostControllerDisplayTestAccess::sync_natural(controller, ch);
    CHECK(cap_state->start_calls == 2 && cap_state->stop_calls == 1);
    CHECK(ch->capture_active.load() && ch->display_binding_ready &&
          ch->input_target_mode == WorkMode::ExtendedDisplay &&
          ch->monitor_handle == 9001U);
  }

  // B. Target losing independence or mode changing during capture->start()
  //    must stop the capture immediately and keep binding/input cleared.
  for (bool change_mode : {false, true}) {
    MockTouchSink sink;
    auto phys = round5_monitor(1, 10, "P1", false);
    phys.primary = true;
    auto v100 = round5_monitor(2, 100, "V1", true);
    v100.left = 1920;
    std::vector<MonitorInfo> monitors{phys, v100};
    auto cap_state = std::make_shared<CaptureState>();
    auto session = std::make_shared<ScriptedSession>(31);
    cap_state->on_start = [&](const CaptureOptions&) {
      if (change_mode) {
        session->mode = WorkMode::MirrorDisplay;
      } else {
        monitors[1].independent_virtual_source = false;
      }
    };

    VirtualDisplayManagerTestAccess::DriverHooks driver;
    driver.add_parsec = [] { return std::optional<int>{-1}; };
    driver.ensure_reuse_topology =
        [](std::string&, bool, std::optional<DisplayPathAddress>) {
          return TopologyEnsureOutcome::NoChange;
        };

    HostController controller;
    HostControllerDisplayTestAccess::Operations ops;
    ops.enumerate = [&] { return monitors; };
    ops.apply_layout = [](const std::vector<MonitorPlacement>&,
                          MonitorLayoutApplyResult*) { return true; };
    ops.make_capture = [&] { return std::make_unique<ScriptedCapture>(cap_state); };
    HostControllerDisplayTestAccess::setup(controller, std::move(ops), driver);

    auto ch = std::make_shared<HostControllerDisplayTestAccess::Channel>();
    ch->link_id = 31;
    ch->session = session;
    ch->injector = std::make_unique<InputInjector>(
        InjectorTarget{0, 0, 1920, 1080}, &sink);
    HostControllerDisplayTestAccess::add(controller, ch);

    HostControllerDisplayTestAccess::sync_natural(controller, ch);
    CHECK(cap_state->start_calls == 1 && cap_state->stop_calls == 1);
    CHECK(!ch->capture_active.load() && !ch->display_binding_ready &&
          !ch->input_target_mode.has_value());
  }

  // C. Manual extended and Mirror modes must leave touch unbound on start failure.
  for (const auto mode : {WorkMode::ExtendedDisplay, WorkMode::MirrorDisplay}) {
    MockTouchSink sink;
    auto phys = round5_monitor(1, 10, "P1", false);
    phys.primary = true;
    auto v100 = round5_monitor(2, 100, "V1", true);
    v100.left = 1920;
    std::vector<MonitorInfo> monitors{phys, v100};
    auto cap_state = std::make_shared<CaptureState>();
    cap_state->next_start_ok = false;

    VirtualDisplayManagerTestAccess::DriverHooks driver;
    driver.add_parsec = [] { return std::optional<int>{-1}; };

    HostController controller;
    HostControllerDisplayTestAccess::Operations ops;
    ops.enumerate = [&] { return monitors; };
    ops.apply_layout = [](const std::vector<MonitorPlacement>&,
                          MonitorLayoutApplyResult*) { return true; };
    ops.make_capture = [&] { return std::make_unique<ScriptedCapture>(cap_state); };
    HostControllerDisplayTestAccess::setup(controller, std::move(ops), driver);
    HostControllerDisplayTestAccess::set_manual_selection(controller, v100);

    auto ch = std::make_shared<HostControllerDisplayTestAccess::Channel>();
    auto session = std::make_shared<ScriptedSession>(31);
    session->mode = mode;
    ch->link_id = 31;
    ch->session = session;
    ch->injector = std::make_unique<InputInjector>(
        InjectorTarget{0, 0, 1920, 1080}, &sink);
    HostControllerDisplayTestAccess::add(controller, ch);

    HostControllerDisplayTestAccess::sync_natural(controller, ch);
    CHECK(cap_state->start_calls == 1);
    CHECK(!ch->capture_active.load() && !ch->display_binding_ready &&
          !ch->input_target_mode.has_value());
  }

  // D. Switching from auto-created managed virtual display to manual physical
  //    monitor destroys the managed virtual display rather than leaving an orphan.
  {
    MockTouchSink sink;
    auto phys = round5_monitor(1, 10, "P1", false);
    phys.primary = true;
    auto v100 = round5_monitor(2, 100, "V1", true);
    v100.left = 1920;
    bool v100_created = false;
    int remove_calls = 0;

    VirtualDisplayManagerTestAccess::DriverHooks driver;
    driver.add_parsec = [&] {
      v100_created = true;
      return std::optional<int>{1};
    };
    driver.remove_parsec = [&](std::uint16_t, std::uint32_t&) {
      ++remove_calls;
      v100_created = false;
      return true;
    };
    driver.update_parsec = [](std::uint32_t&) { return true; };
    driver.query_paths = [&]() {
      DisplayPathState p;
      p.address = {1, 0, 10};
      p.source_adapter_low = 1;
      p.source_id = 0;
      p.active = true;
      p.target_available = true;
      p.kind = DisplayPathKind::Physical;
      std::vector<DisplayPathState> out{p};
      if (v100_created) {
        DisplayPathState v;
        v.address = {2, 0, 100};
        v.source_adapter_low = 2;
        v.source_id = 1;
        v.active = true;
        v.target_available = true;
        v.kind = DisplayPathKind::Virtual;
        out.push_back(v);
      }
      return out;
    };
    driver.enumerate_monitors = [&]() {
      if (v100_created) {
        return std::vector<MonitorInfo>{phys, v100};
      }
      return std::vector<MonitorInfo>{phys};
    };
    driver.ensure_reuse_topology =
        [](std::string&, bool, std::optional<DisplayPathAddress>) {
          return TopologyEnsureOutcome::NoChange;
        };

    auto cap_state = std::make_shared<CaptureState>();
    HostController controller;
    HostControllerDisplayTestAccess::Operations ops;
    ops.enumerate = driver.enumerate_monitors;
    ops.apply_layout = [](const std::vector<MonitorPlacement>&,
                          MonitorLayoutApplyResult*) { return true; };
    ops.make_capture = [&] { return std::make_unique<ScriptedCapture>(cap_state); };
    HostControllerDisplayTestAccess::setup(controller, std::move(ops), driver);

    auto ch = std::make_shared<HostControllerDisplayTestAccess::Channel>();
    auto session = std::make_shared<ScriptedSession>(31);
    ch->link_id = 31;
    ch->session = session;
    ch->injector = std::make_unique<InputInjector>(
        InjectorTarget{0, 0, 1920, 1080}, &sink);
    HostControllerDisplayTestAccess::add(controller, ch);

    HostControllerDisplayTestAccess::sync_natural(controller, ch);
    CHECK(HostControllerDisplayTestAccess::vdd(controller).has_managed_display(31));
    CHECK(ch->owns_virtual_display && ch->monitor_target_id == 100U);

    HostControllerDisplayTestAccess::set_manual_selection(controller, phys);
    HostControllerDisplayTestAccess::sync(controller, ch);
    CHECK(remove_calls == 1);
    CHECK(!HostControllerDisplayTestAccess::vdd(controller).has_managed_display(31));
    CHECK(!ch->owns_virtual_display && ch->monitor_target_id == 10U);
    CHECK(ch->capture_active.load() && ch->display_binding_ready &&
          ch->input_target_mode == WorkMode::ExtendedDisplay);
  }
}

void test_controller_hevc_start_failure_falls_back_to_h264() {
  using namespace deskmate::windows;
  using namespace deskmate::protocol;

  class FallbackSession final : public LinkSession {
   public:
    std::uint64_t id() const override { return 42; }
    const deskmate::platform::AoaIdentity& identity() const override {
      return identity_;
    }
    SessionState state() const override { return SessionState::Streaming; }
    std::string negotiated_summary() const override { return "2000x1200@60"; }
    LinkStats stats() const override { return {}; }
    void submit_video(std::vector<std::uint8_t>, std::uint64_t, bool) override {}
    std::vector<InputEvent> take_input() override { return {}; }
    std::uint32_t take_keyframe_request() override { return 0; }
    bool capture_requested() const override { return true; }
    bool input_requested() const override { return true; }
    std::optional<StreamProfile> negotiated_profile() const override {
      return profile;
    }
    WorkMode work_mode() const override { return WorkMode::MirrorDisplay; }
    bool request_encoder_reconfigure(VideoEncoder target_encoder) override {
      reconfigure_calls.push_back(target_encoder);
      profile.encoder = target_encoder;
      if (target_encoder == VideoEncoder::H264) {
        profile.pixel_format = PixelFormat::Nv12;
      }
      return true;
    }
    void pump() override {}
    void stop() override {}

    StreamProfile profile{VideoEncoder::Hevc, PixelFormat::Nv12,
                          DisplayResolution{2000, 1200, 60}};
    std::vector<VideoEncoder> reconfigure_calls;
    deskmate::platform::AoaIdentity identity_;
  };

  class HevcFailingCapture final : public CaptureEncoder {
   public:
    explicit HevcFailingCapture(std::vector<bool>& started_hevc,
                                bool flag_hevc_fallback)
        : started_hevc_(started_hevc),
          flag_hevc_fallback_(flag_hevc_fallback) {}
    bool start(const CaptureOptions& options, FrameCallback, FailureCallback,
               std::string& error) override {
      started_hevc_.push_back(options.hevc);
      if (options.hevc) {
        hevc_fallback_ = flag_hevc_fallback_;
        error =
            "Intel® Hardware H265 Encoder MFT SetOutputType failed: 0xC00D6D76";
        return false;
      }
      running_ = true;
      return true;
    }
    void request_keyframe() override {}
    void stop() override { running_ = false; }
    bool running() const override { return running_; }
    bool runtime_hevc_fallback() const override { return hevc_fallback_; }

   private:
    std::vector<bool>& started_hevc_;
    bool flag_hevc_fallback_{true};
    bool hevc_fallback_{false};
    bool running_{false};
  };

  // Case 1: HEVC encoder failure (runtime_hevc_fallback=true) triggers H.264
  // reconfigure and recovers cleanly on the next sync.
  {
    MockTouchSink sink;
    auto phys = round5_monitor(1, 10, "P1", false);
    phys.primary = true;
    std::vector<MonitorInfo> monitors{phys};
    std::vector<bool> started_hevc;
    VirtualDisplayManagerTestAccess::DriverHooks driver;
    HostController controller;
    HostControllerDisplayTestAccess::Operations ops;
    ops.enumerate = [&] { return monitors; };
    ops.apply_layout = [](const std::vector<MonitorPlacement>&,
                          MonitorLayoutApplyResult*) { return true; };
    ops.make_capture = [&] {
      return std::make_unique<HevcFailingCapture>(started_hevc, true);
    };
    HostControllerDisplayTestAccess::setup(controller, std::move(ops), driver);
    auto ch = std::make_shared<HostControllerDisplayTestAccess::Channel>();
    auto session = std::make_shared<FallbackSession>();
    ch->link_id = 42;
    ch->session = session;
    ch->injector = std::make_unique<InputInjector>(
        InjectorTarget{0, 0, 1920, 1080}, &sink);
    HostControllerDisplayTestAccess::add(controller, ch);

    HostControllerDisplayTestAccess::sync_natural(controller, ch);
    CHECK(started_hevc.size() == 1U && started_hevc[0]);
    CHECK(session->reconfigure_calls.size() == 1U &&
          session->reconfigure_calls[0] == VideoEncoder::H264);
    CHECK(!ch->capture_active.load());

    // Next sync runs with the renegotiated H.264 profile and succeeds.
    HostControllerDisplayTestAccess::sync_natural(controller, ch);
    CHECK(started_hevc.size() == 2U && !started_hevc[1]);
    CHECK(ch->capture_active.load());
    CHECK(ch->display_binding_ready);
  }

  // Case 2: Non-encoder capture failure (runtime_hevc_fallback=false) must NOT
  // downgrade HEVC to H.264.
  {
    MockTouchSink sink;
    auto phys = round5_monitor(1, 10, "P1", false);
    phys.primary = true;
    std::vector<MonitorInfo> monitors{phys};
    std::vector<bool> started_hevc;
    VirtualDisplayManagerTestAccess::DriverHooks driver;
    HostController controller;
    HostControllerDisplayTestAccess::Operations ops;
    ops.enumerate = [&] { return monitors; };
    ops.apply_layout = [](const std::vector<MonitorPlacement>&,
                          MonitorLayoutApplyResult*) { return true; };
    ops.make_capture = [&] {
      return std::make_unique<HevcFailingCapture>(started_hevc, false);
    };
    HostControllerDisplayTestAccess::setup(controller, std::move(ops), driver);
    auto ch = std::make_shared<HostControllerDisplayTestAccess::Channel>();
    auto session = std::make_shared<FallbackSession>();
    ch->link_id = 43;
    ch->session = session;
    ch->injector = std::make_unique<InputInjector>(
        InjectorTarget{0, 0, 1920, 1080}, &sink);
    HostControllerDisplayTestAccess::add(controller, ch);

    HostControllerDisplayTestAccess::sync_natural(controller, ch);
    CHECK(started_hevc.size() == 1U && started_hevc[0]);
    CHECK(session->reconfigure_calls.empty());
  }
}
#endif

void test_round4_p1_3_late_inactive_virtual_target_activation() {
  using namespace deskmate::windows;

  auto make_path = [](std::uint32_t adapter_low, std::uint32_t target_id,
                      std::uint32_t source_id, bool active,
                      DisplayPathKind kind) {
    DisplayPathState s;
    s.address.adapter_low = adapter_low;
    s.address.target_id = target_id;
    s.source_adapter_low = adapter_low;
    s.source_id = source_id;
    s.active = active;
    s.target_available = true;
    s.kind = kind;
    return s;
  };

  // Shared activation trigger predicate check.
  const DisplayPathAddress v3{2, 0, 303};
  CHECK(!should_attempt_virtual_target_activation(0, false, v3, false));
  CHECK(!should_attempt_virtual_target_activation(2, false, std::nullopt,
                                                  false));
  CHECK(should_attempt_virtual_target_activation(2, false, v3, false));
  CHECK(!should_attempt_virtual_target_activation(4, true, v3, false));
  CHECK(!should_attempt_virtual_target_activation(4, false, v3, true));

  // Table rows: V3 first appears inactive on query #2 and on query #6.
  for (int appear_query : {2, 6}) {
    int query_count = 0;
    int activate_calls = 0;
    int remove_calls = 0;
    bool v3_active = false;
    VirtualDisplayManager mgr;
    VirtualDisplayManagerTestAccess::DriverHooks hooks;
    hooks.add_parsec = [] { return std::optional<int>{3}; };
    hooks.remove_parsec = [&](std::uint16_t, std::uint32_t&) {
      ++remove_calls;
      return true;
    };
    hooks.update_parsec = [](std::uint32_t&) { return true; };
    hooks.max_poll_steps = [] { return 10; };
    hooks.query_paths = [&]() {
      ++query_count;
      std::vector<DisplayPathState> out{
          make_path(1, 10, 0, true, DisplayPathKind::Physical)};
      if (query_count >= appear_query) {
        out.push_back(
            make_path(2, 303, 1, v3_active, DisplayPathKind::Virtual));
      }
      return out;
    };
    hooks.ensure_topology = [&](const DisplayPathSnapshot&,
                                bool activate_inactive,
                                std::optional<DisplayPathAddress>& target,
                                std::string&, std::uint32_t&) {
      if (!target.has_value() || target->target_id != 303U) {
        return TopologyEnsureOutcome::NoChange;
      }
      if (activate_inactive) {
        ++activate_calls;
        v3_active = true;
        return TopologyEnsureOutcome::Applied;
      }
      return TopologyEnsureOutcome::NoChange;
    };
    hooks.enumerate_monitors = [&]() {
      if (!v3_active) {
        return std::vector<MonitorInfo>{};
      }
      MonitorInfo m;
      m.handle = 0x3303;
      m.name = R"(\\.\DISPLAY3)";
      m.is_virtual = true;
      m.adapter_low = 2;
      m.target_id = 303;
      return std::vector<MonitorInfo>{m};
    };
    VirtualDisplayManagerTestAccess::use_driver(mgr, hooks);
    std::string log;
    const std::uintptr_t h =
        mgr.create_display(30, 1920, 1080, 60, log, "dev-p13");
    CHECK(h == 0x3303U);
    CHECK(activate_calls == 1);
    CHECK(remove_calls == 0);
  }

  // Case 1: Target never appears -> 0 activations, 1 rollback.
  {
    int activate_calls = 0;
    int remove_calls = 0;
    VirtualDisplayManager mgr;
    VirtualDisplayManagerTestAccess::DriverHooks hooks;
    hooks.add_parsec = [] { return std::optional<int>{4}; };
    hooks.remove_parsec = [&](std::uint16_t, std::uint32_t&) {
      ++remove_calls;
      return true;
    };
    hooks.update_parsec = [](std::uint32_t&) { return true; };
    hooks.max_poll_steps = [] { return 10; };
    hooks.query_paths = [&]() {
      return std::vector<DisplayPathState>{
          make_path(1, 10, 0, true, DisplayPathKind::Physical)};
    };
    hooks.ensure_topology = [&](const DisplayPathSnapshot&, bool act,
                                std::optional<DisplayPathAddress>&,
                                std::string&, std::uint32_t&) {
      if (act) ++activate_calls;
      return TopologyEnsureOutcome::NoChange;
    };
    hooks.enumerate_monitors = []() { return std::vector<MonitorInfo>{}; };
    VirtualDisplayManagerTestAccess::use_driver(mgr, hooks);
    std::string log;
    CHECK(mgr.create_display(31, 1920, 1080, 60, log, "dev-never") == 0U);
    CHECK(activate_calls == 0);
    CHECK(remove_calls == 1);
  }

  // Case 2: Target already active with handle -> 0 activations, 0 rollbacks.
  {
    int query_count = 0;
    int activate_calls = 0;
    int remove_calls = 0;
    VirtualDisplayManager mgr;
    VirtualDisplayManagerTestAccess::DriverHooks hooks;
    hooks.add_parsec = [] { return std::optional<int>{5}; };
    hooks.remove_parsec = [&](std::uint16_t, std::uint32_t&) {
      ++remove_calls;
      return true;
    };
    hooks.update_parsec = [](std::uint32_t&) { return true; };
    hooks.max_poll_steps = [] { return 10; };
    hooks.query_paths = [&]() {
      ++query_count;
      std::vector<DisplayPathState> out{
          make_path(1, 10, 0, true, DisplayPathKind::Physical)};
      if (query_count >= 2) {
        out.push_back(make_path(2, 303, 1, true, DisplayPathKind::Virtual));
      }
      return out;
    };
    hooks.ensure_topology = [&](const DisplayPathSnapshot&, bool act,
                                std::optional<DisplayPathAddress>&,
                                std::string&, std::uint32_t&) {
      if (act) ++activate_calls;
      return TopologyEnsureOutcome::NoChange;
    };
    hooks.enumerate_monitors = [&]() {
      MonitorInfo m;
      m.handle = 0x3304;
      m.name = R"(\\.\DISPLAY4)";
      m.is_virtual = true;
      m.adapter_low = 2;
      m.target_id = 303;
      return std::vector<MonitorInfo>{m};
    };
    VirtualDisplayManagerTestAccess::use_driver(mgr, hooks);
    std::string log;
    CHECK(mgr.create_display(32, 1920, 1080, 60, log, "dev-active") == 0x3304U);
    CHECK(activate_calls == 0);
    CHECK(remove_calls == 0);
  }

  // Case 3: Multiple new targets appear (ambiguous) -> 0 activations, 1 rollback.
  {
    int query_count = 0;
    int activate_calls = 0;
    int remove_calls = 0;
    VirtualDisplayManager mgr;
    VirtualDisplayManagerTestAccess::DriverHooks hooks;
    hooks.add_parsec = [] { return std::optional<int>{6}; };
    hooks.remove_parsec = [&](std::uint16_t, std::uint32_t&) {
      ++remove_calls;
      return true;
    };
    hooks.update_parsec = [](std::uint32_t&) { return true; };
    hooks.max_poll_steps = [] { return 10; };
    hooks.query_paths = [&]() {
      ++query_count;
      std::vector<DisplayPathState> out{
          make_path(1, 10, 0, true, DisplayPathKind::Physical)};
      if (query_count >= 4) {
        out.push_back(make_path(2, 303, 1, false, DisplayPathKind::Virtual));
        out.push_back(make_path(2, 304, 2, false, DisplayPathKind::Virtual));
      }
      return out;
    };
    hooks.ensure_topology = [&](const DisplayPathSnapshot&, bool act,
                                std::optional<DisplayPathAddress>&,
                                std::string&, std::uint32_t&) {
      if (act) ++activate_calls;
      return TopologyEnsureOutcome::NoChange;
    };
    hooks.enumerate_monitors = []() { return std::vector<MonitorInfo>{}; };
    VirtualDisplayManagerTestAccess::use_driver(mgr, hooks);
    std::string log;
    CHECK(mgr.create_display(33, 1920, 1080, 60, log, "dev-ambig") == 0U);
    CHECK(activate_calls == 0);
    CHECK(remove_calls == 1);
  }

  // Case 4: Explicit activation fails -> 1 activation, 1 rollback.
  {
    int query_count = 0;
    int activate_calls = 0;
    int remove_calls = 0;
    VirtualDisplayManager mgr;
    VirtualDisplayManagerTestAccess::DriverHooks hooks;
    hooks.add_parsec = [] { return std::optional<int>{7}; };
    hooks.remove_parsec = [&](std::uint16_t, std::uint32_t&) {
      ++remove_calls;
      return true;
    };
    hooks.update_parsec = [](std::uint32_t&) { return true; };
    hooks.max_poll_steps = [] { return 10; };
    hooks.query_paths = [&]() {
      ++query_count;
      std::vector<DisplayPathState> out{
          make_path(1, 10, 0, true, DisplayPathKind::Physical)};
      if (query_count >= 6) {
        out.push_back(make_path(2, 303, 1, false, DisplayPathKind::Virtual));
      }
      return out;
    };
    hooks.ensure_topology = [&](const DisplayPathSnapshot&, bool act,
                                std::optional<DisplayPathAddress>&,
                                std::string&, std::uint32_t& err) {
      if (act) {
        ++activate_calls;
        err = 87U;
        return TopologyEnsureOutcome::ValidateFailed;
      }
      return TopologyEnsureOutcome::NoChange;
    };
    hooks.enumerate_monitors = []() { return std::vector<MonitorInfo>{}; };
    VirtualDisplayManagerTestAccess::use_driver(mgr, hooks);
    std::string log;
    CHECK(mgr.create_display(34, 1920, 1080, 60, log, "dev-actfail") == 0U);
    CHECK(activate_calls == 1);
    CHECK(remove_calls == 1);
  }
}

void test_round4_p1_4_aoa_cooldown_from_completion_time() {
  using namespace deskmate::windows;

  // Both WinUSB direct and UsbDk fallback: 5000 ms call from 10000 -> 15000 ms
  // must protect for a full 8000 ms after completion (until 23000 ms).
  for (bool use_usbdk_path : {false, true}) {
    AoaCooldownTracker tracker;
    AoaSwitchCandidateMeta cand;
    cand.vendor_id = 0x2717;
    cand.product_id = 0xFF40;
    cand.bus = 2;
    cand.address = 7;
    cand.port_path = "2:1.4";
    cand.allow_usbdk_takeover = true;

    std::int64_t clock_ms = 10000;
    const MonotonicClockMsFn clock_fn = [&] { return clock_ms; };
    int start_calls = 0;
    auto try_winusb = [&]() -> AoaSwitchBackendAttempt {
      if (use_usbdk_path) {
        clock_ms += 1000;  // WinUSB probe took 1000 ms before failing.
        AoaSwitchBackendAttempt a;
        a.found = true;
        a.driver_open_error = true;
        a.open_rc = -12;
        return a;
      }
      clock_ms += 5000;
      ++start_calls;
      AoaSwitchBackendAttempt a;
      a.found = true;
      a.switched = true;
      a.enriched_serial = "SN-SLOW";
      return a;
    };
    auto try_usbdk = [&]() -> AoaSwitchBackendAttempt {
      clock_ms += 4000;  // Total 1000 + 4000 = 5000 ms -> completes at 15000 ms.
      ++start_calls;
      AoaSwitchBackendAttempt a;
      a.found = true;
      a.switched = true;
      a.enriched_serial = "SN-SLOW";
      return a;
    };

    std::mutex mu;
    const auto r0 = execute_aoa_switch_flow(cand, tracker, clock_fn, true,
                                            try_winusb, try_usbdk, &mu);
    CHECK(r0.switched);
    CHECK(clock_ms == 15000);
    CHECK(start_calls == 1);

    // Both original key (no serial) and enriched key (SN-SLOW) stay protected
    // at 15400 / 18100 / 22999 ms, and retry at 23000 ms.
    AoaSwitchCandidateMeta cand_enriched = cand;
    cand_enriched.serial = "SN-SLOW";
    for (std::int64_t probe_ms : {15400LL, 18100LL, 22999LL}) {
      clock_ms = probe_ms;
      const auto r1 = execute_aoa_switch_flow(cand, tracker, clock_fn, true,
                                              try_winusb, try_usbdk, &mu);
      CHECK(r1.skipped_cooldown && start_calls == 1);
      const auto r2 = execute_aoa_switch_flow(
          cand_enriched, tracker, clock_fn, true, try_winusb, try_usbdk, &mu);
      CHECK(r2.skipped_cooldown && start_calls == 1);
    }

    // AOA accessory and same-port swapped device are NOT blocked at 15400 ms.
    clock_ms = 15400;
    AoaSwitchCandidateMeta acc = cand_enriched;
    acc.vendor_id = 0x18D1;
    acc.product_id = 0x2D01;
    acc.in_accessory_mode = true;
    CHECK(!execute_aoa_switch_flow(acc, tracker, clock_fn, true, try_winusb,
                                   try_usbdk, &mu)
               .skipped_cooldown);
    AoaSwitchCandidateMeta swapped = cand;
    swapped.serial = "SN-NEW-DEVICE";
    int swapped_starts = 0;
    CHECK(execute_aoa_switch_flow(
              swapped, tracker, clock_fn, true,
              [&]() {
                ++swapped_starts;
                AoaSwitchBackendAttempt a;
                a.found = true;
                a.switched = true;
                return a;
              },
              {}, &mu)
              .switched);
    CHECK(swapped_starts == 1);

    // At 23000 ms, full 8000 ms elapsed since completion -> retry allowed!
    clock_ms = 23000;
    const auto r_retry = execute_aoa_switch_flow(
        cand, tracker, clock_fn, true, try_winusb, try_usbdk, &mu);
    CHECK(r_retry.switched && start_calls == 2);

    // Manual retry clears immediately.
    tracker.clear();
    CHECK(!tracker.is_in_cooldown(r0.pre_key, 28100));
    CHECK(!tracker.is_in_cooldown(r0.final_key, 28100));
  }

  // Operation taking > 8000 ms (9500 ms: 10000 -> 19500 ms) must STILL protect
  // for a full 8000 ms after completion (until 27500 ms), and slow failure
  // backoffs (3500 ms busy call) must also measure from completion time.
  {
    AoaCooldownTracker tracker;
    AoaSwitchCandidateMeta cand;
    cand.vendor_id = 0x2717;
    cand.product_id = 0xFF40;
    cand.bus = 2;
    cand.address = 7;
    cand.port_path = "2:1.4";

    std::int64_t clock_ms = 10000;
    const MonotonicClockMsFn clock_fn = [&] { return clock_ms; };
    int starts = 0;
    auto slow_ok = [&]() -> AoaSwitchBackendAttempt {
      clock_ms += 9500;
      ++starts;
      AoaSwitchBackendAttempt a;
      a.found = true;
      a.switched = true;
      return a;
    };
    CHECK(execute_aoa_switch_flow(cand, tracker, clock_fn, false, slow_ok)
              .switched);
    CHECK(clock_ms == 19500 && starts == 1);
    for (std::int64_t probe : {19501LL, 23000LL, 27499LL}) {
      clock_ms = probe;
      CHECK(execute_aoa_switch_flow(cand, tracker, clock_fn, false, slow_ok)
                .skipped_cooldown);
      CHECK(starts == 1);
    }
    clock_ms = 27500;
    CHECK(execute_aoa_switch_flow(cand, tracker, clock_fn, false, slow_ok)
              .switched);
    CHECK(starts == 2);

    // Failure backoff: 3500 ms blocking call returning BUSY (2000 ms backoff)
    // starting at 50000 -> finishes at 53500 -> backed off until 55500!
    tracker.clear();
    clock_ms = 50000;
    int busy_calls = 0;
    auto slow_busy = [&]() -> AoaSwitchBackendAttempt {
      clock_ms += 3500;
      ++busy_calls;
      AoaSwitchBackendAttempt a;
      a.found = true;
      a.busy = true;
      return a;
    };
    const auto rb =
        execute_aoa_switch_flow(cand, tracker, clock_fn, false, slow_busy);
    CHECK(!rb.switched && rb.port_busy && clock_ms == 53500 && busy_calls == 1);
    clock_ms = 55499;
    CHECK(execute_aoa_switch_flow(cand, tracker, clock_fn, false, slow_busy)
              .skipped_cooldown);
    CHECK(busy_calls == 1);
    clock_ms = 55500;
    CHECK(execute_aoa_switch_flow(cand, tracker, clock_fn, false, slow_busy)
              .port_busy);
    CHECK(busy_calls == 2);
  }
}

#ifdef _WIN32
// Opt-in because Desktop Duplication and Parsec need an interactive desktop.
void test_round5_real_dxgi_recovery() {
  using namespace deskmate::windows;
  using namespace std::chrono_literals;
  VirtualDisplayManager vdd;
  constexpr std::uint64_t link_id = 0x444D5235;
  std::string detail;
  const auto handle = vdd.create_display(link_id, 1280, 720, 60, detail);
  std::printf("DXGI_PROBE_CREATE handle=%llu %s\n",
              static_cast<unsigned long long>(handle), detail.c_str());
  std::fflush(stdout);
  CHECK(handle != 0);
  const auto target = vdd.target_for_link(link_id);
  CHECK(target.has_value());
  if (handle == 0 || !target.has_value()) {
    return;
  }

  auto monitors = enumerate_monitors();
  const auto* selected = resolve_strict_virtual_capture_source(monitors, *target);
  CHECK(selected != nullptr);
  if (selected == nullptr) {
    return;
  }
  const auto old_name = selected->name;
  const auto old_handle = selected->handle;

  CaptureOptions options;
  options.width = 1280;
  options.height = 720;
  options.hevc = false;
  options.is_virtual_display = true;
  options.strict_virtual_target = target;
  options.monitor_adapter_low = target->adapter_low;
  options.monitor_adapter_high = target->adapter_high;
  options.monitor_target_id = target->target_id;
  for (const auto& m : monitors) {
    if (!m.is_virtual && m.primary) {
      // Simulate obsolete name/handle hints that now describe the physical screen.
      options.monitor_handle = m.handle;
      options.monitor_device_name = m.name;
      break;
    }
  }

  auto capture = make_capture_encoder();
  std::mutex failure_mu;
  std::string last_failure;
  const auto on_failure = [&](std::string error) {
    {
      std::lock_guard lock(failure_mu);
      last_failure = error;
    }
    std::printf("DXGI_PROBE_ENCODER %s\n", error.c_str());
    std::fflush(stdout);
  };
  const auto wait_frames = [&](std::uint64_t previous) {
    const auto deadline = std::chrono::steady_clock::now() + 8s;
    while (capture->received_frame_count() <= previous &&
           std::chrono::steady_clock::now() < deadline) {
      std::this_thread::sleep_for(25ms);
    }
    return capture->received_frame_count() > previous;
  };
  const bool started =
      capture->start(options, [](EncodedAccessUnit) {}, on_failure, detail);
  std::printf("DXGI_PROBE_START ok=%d %s\n", started, detail.c_str());
  if (!started) {
    std::printf("DXGI_PROBE_SOURCE name=%s handle=%llu target=%u:%d/%u\n",
                old_name.c_str(),
                static_cast<unsigned long long>(old_handle),
                target->adapter_low, target->adapter_high, target->target_id);
    Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
    if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) {
      for (UINT ai = 0;; ++ai) {
        Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
        if (FAILED(factory->EnumAdapters1(ai, &adapter))) {
          break;
        }
        DXGI_ADAPTER_DESC1 adapter_desc{};
        (void)adapter->GetDesc1(&adapter_desc);
        for (UINT oi = 0;; ++oi) {
          Microsoft::WRL::ComPtr<IDXGIOutput> output;
          if (FAILED(adapter->EnumOutputs(oi, &output))) {
            break;
          }
          DXGI_OUTPUT_DESC desc{};
          if (SUCCEEDED(output->GetDesc(&desc))) {
            std::printf("DXGI_PROBE_OUTPUT name=%ls handle=%llu adapter=%lu:%ld attached=%d\n",
                        desc.DeviceName,
                        static_cast<unsigned long long>(
                            reinterpret_cast<std::uintptr_t>(desc.Monitor)),
                        adapter_desc.AdapterLuid.LowPart,
                        adapter_desc.AdapterLuid.HighPart, desc.AttachedToDesktop);
          }
        }
      }
    }
  }
  std::fflush(stdout);
  CHECK(started);
  if (!started) {
    return;
  }
  const bool first_frame = wait_frames(0);
  std::printf("DXGI_PROBE_INITIAL frame=%d %s\n", first_frame,
              capture->status_summary().c_str());
  std::fflush(stdout);
  CHECK(first_frame);

  const auto frames_before_mode = capture->received_frame_count();
  const auto attempts_before_mode = capture->duplication_attempt_count();
  CHECK(attempts_before_mode > 0);
  const bool changed = vdd.apply_display_mode(old_handle, 1920, 1080, 60, detail);
  std::printf("DXGI_PROBE_MODE ok=%d %s\n", changed, detail.c_str());
  std::fflush(stdout);
  CHECK(changed);
  monitors = enumerate_monitors();
  selected = resolve_strict_virtual_capture_source(monitors, *target);
  CHECK(selected != nullptr);
  if (selected == nullptr) {
    capture->stop();
    return;
  }
  const auto mode_name = selected->name;
  const auto mode_handle = selected->handle;
  const bool recovered = wait_frames(frames_before_mode);
  std::printf("DXGI_PROBE_RECOVERY frame=%d name_changed=%d handle_changed=%d %s\n",
              recovered, mode_name != old_name, mode_handle != old_handle,
              capture->status_summary().c_str());
  std::fflush(stdout);
  CHECK(recovered);
  CHECK(capture->duplication_attempt_count() > attempts_before_mode);

  const auto destroyed = vdd.destroy_display(link_id, detail);
  std::printf("DXGI_PROBE_DESTROY result=%d %s\n",
              static_cast<int>(destroyed), detail.c_str());
  std::fflush(stdout);
  CHECK(destroyed == VirtualDisplayDestroyResult::Removed);
  if (destroyed != VirtualDisplayDestroyResult::Removed) {
    capture->stop();
    return;
  }
  std::this_thread::sleep_for(350ms);
  const auto frames_after_remove = capture->received_frame_count();
  const auto attempts_after_remove = capture->duplication_attempt_count();
  const auto stop_deadline = std::chrono::steady_clock::now() + 6s;
  while (capture->running() &&
         std::chrono::steady_clock::now() < stop_deadline) {
    std::this_thread::sleep_for(50ms);
  }
  CHECK(!capture->running());
  CHECK(capture->received_frame_count() == frames_after_remove);
  CHECK(capture->duplication_attempt_count() == attempts_after_remove);
  {
    std::lock_guard lock(failure_mu);
    CHECK(last_failure == kStrictVirtualOutputUnavailable);
  }
  std::printf("DXGI_PROBE_REMOVED duplicate_calls=0 stopped=%d %s\n",
              !capture->running(), capture->status_summary().c_str());
  std::fflush(stdout);
  capture->stop();
  CHECK(!capture->start(options, [](EncodedAccessUnit) {}, on_failure, detail));
  CHECK(capture->duplication_attempt_count() == 0);
  std::printf("DXGI_PROBE_REMOVED_START duplicate_calls=0 %s\n", detail.c_str());
  std::fflush(stdout);

  // Recreate the Parsec virtual display to verify strict matching still opens
  // and captures when the stable target address persists across handle changes.
  const auto recreated_handle = vdd.create_display(link_id, 1280, 720, 60, detail);
  std::printf("DXGI_PROBE_RECREATE handle=%llu %s\n",
              static_cast<unsigned long long>(recreated_handle), detail.c_str());
  std::fflush(stdout);
  CHECK(recreated_handle != 0);
  const auto recreated_target = vdd.target_for_link(link_id);
  CHECK(recreated_target.has_value());
  if (recreated_handle == 0 || !recreated_target.has_value()) {
    return;
  }
  monitors = enumerate_monitors();
  const auto* recreated =
      resolve_strict_virtual_capture_source(monitors, *recreated_target);
  CHECK(recreated != nullptr);
  if (recreated == nullptr) {
    (void)vdd.destroy_display(link_id, detail);
    return;
  }
  CaptureOptions reattach_options = options;
  reattach_options.strict_virtual_target = recreated_target;
  reattach_options.monitor_adapter_low = recreated_target->adapter_low;
  reattach_options.monitor_adapter_high = recreated_target->adapter_high;
  reattach_options.monitor_target_id = recreated_target->target_id;
  reattach_options.monitor_handle = mode_handle;
  reattach_options.monitor_device_name = mode_name;
  const bool restarted = capture->start(
      reattach_options, [](EncodedAccessUnit) {}, on_failure, detail);
  const bool resumed = restarted && wait_frames(0);
  std::printf("DXGI_PROBE_REATTACH ok=%d frame=%d same_target=%d name_changed=%d handle_changed=%d %s\n",
              restarted, resumed, recreated_target == target,
              recreated->name != mode_name, recreated->handle != mode_handle,
              capture->status_summary().c_str());
  std::fflush(stdout);
  CHECK(restarted);
  CHECK(resumed);
  CHECK(capture->duplication_attempt_count() > 0);
  capture->stop();
  CHECK(vdd.destroy_display(link_id, detail) == VirtualDisplayDestroyResult::Removed);
}

// Opt-in real Windows.Graphics.Capture probe (requires interactive desktop).
void test_real_strict_wgc_probe() {
  using namespace deskmate::windows;
  using namespace std::chrono_literals;
  const HRESULT com_hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  const bool com_owned = SUCCEEDED(com_hr);
  struct ComGuard {
    bool owned;
    ~ComGuard() {
      if (owned) CoUninitialize();
    }
  } com_guard{com_owned};

  VirtualDisplayManager vdd;
  constexpr std::uint64_t link_id = 0x444D5747;  // "DMWG"
  std::string detail;
  const auto handle = vdd.create_display(link_id, 1280, 720, 60, detail);
  std::printf("WGC_PROBE_CREATE handle=%llu %s\n",
              static_cast<unsigned long long>(handle), detail.c_str());
  std::fflush(stdout);
  CHECK(handle != 0);
  const auto target = vdd.target_for_link(link_id);
  CHECK(target.has_value());
  if (handle == 0 || !target.has_value()) {
    return;
  }

  auto monitors = enumerate_monitors();
  const auto* selected = resolve_strict_virtual_capture_source(monitors, *target);
  CHECK(selected != nullptr);
  if (selected == nullptr) {
    (void)vdd.destroy_display(link_id, detail);
    return;
  }
  const auto old_name = selected->name;
  const auto old_handle = selected->handle;

  CaptureOptions options;
  options.width = 1280;
  options.height = 720;
  options.hevc = false;
  options.is_virtual_display = true;
  options.prefer_wgc_for_test = true;
  options.strict_virtual_target = target;
  options.monitor_adapter_low = target->adapter_low;
  options.monitor_adapter_high = target->adapter_high;
  options.monitor_target_id = target->target_id;
  for (const auto& m : monitors) {
    if (!m.is_virtual && m.primary) {
      // Deliberately pass stale physical hints; strict WGC must resolve target.
      options.monitor_handle = m.handle;
      options.monitor_device_name = m.name;
      break;
    }
  }

  auto capture = make_capture_encoder();
  std::mutex failure_mu;
  std::string last_failure;
  const auto on_failure = [&](std::string error) {
    {
      std::lock_guard lock(failure_mu);
      last_failure = error;
    }
    std::printf("WGC_PROBE_ENCODER %s\n", error.c_str());
    std::fflush(stdout);
  };
  const auto wait_frames = [&](std::uint64_t previous) {
    const auto deadline = std::chrono::steady_clock::now() + 8s;
    while (capture->received_frame_count() <= previous &&
           std::chrono::steady_clock::now() < deadline) {
      std::this_thread::sleep_for(25ms);
    }
    return capture->received_frame_count() > previous;
  };

  const bool started =
      capture->start(options, [](EncodedAccessUnit) {}, on_failure, detail);
  std::printf("WGC_PROBE_START ok=%d backend=%s wgc=%d wgcAdapter=\"%s\" %s\n",
              started, capture->capture_backend_label().c_str(),
              capture->wgc_active() ? 1 : 0,
              capture->wgc_adapter_name().c_str(), detail.c_str());
  for (const auto& d : capture->drain_diagnostic_logs()) {
    std::printf("WGC_PROBE_DIAG %s\n", d.c_str());
  }
  std::fflush(stdout);
  CHECK(started);
  if (!started) {
    (void)vdd.destroy_display(link_id, detail);
    return;
  }
  CHECK(capture->wgc_active());
  CHECK(capture->capture_backend_label() == "wgc");
  CHECK(capture->duplication_attempt_count() == 0);

  const bool first_frame = wait_frames(0);
  std::printf("WGC_PROBE_INITIAL frame=%d cap=%llu enc=%llu %s\n", first_frame,
              static_cast<unsigned long long>(capture->received_frame_count()),
              static_cast<unsigned long long>(capture->encoded_frame_count()),
              capture->diagnostic_snapshot().c_str());
  std::fflush(stdout);
  CHECK(first_frame);

  // Switch resolution -> must trigger WGC frame pool Recreate and keep capturing.
  const auto frames_before_mode = capture->received_frame_count();
  const bool changed = vdd.apply_display_mode(old_handle, 1920, 1080, 60, detail);
  std::printf("WGC_PROBE_MODE ok=%d %s\n", changed, detail.c_str());
  std::fflush(stdout);
  CHECK(changed);
  const bool recovered = wait_frames(frames_before_mode);
  std::printf("WGC_PROBE_RECOVERY frame=%d cap=%llu enc=%llu\n", recovered,
              static_cast<unsigned long long>(capture->received_frame_count()),
              static_cast<unsigned long long>(capture->encoded_frame_count()));
  std::fflush(stdout);
  CHECK(recovered);

  // Destroy virtual display -> strict WGC guard must abort with 0 physical leaks.
  const auto destroyed = vdd.destroy_display(link_id, detail);
  std::printf("WGC_PROBE_DESTROY result=%d %s\n",
              static_cast<int>(destroyed), detail.c_str());
  std::fflush(stdout);
  CHECK(destroyed == VirtualDisplayDestroyResult::Removed);
  if (destroyed != VirtualDisplayDestroyResult::Removed) {
    capture->stop();
    return;
  }
  const auto stop_deadline = std::chrono::steady_clock::now() + 6s;
  while (capture->running() &&
         std::chrono::steady_clock::now() < stop_deadline) {
    std::this_thread::sleep_for(50ms);
  }
  CHECK(!capture->running());
  {
    std::lock_guard lock(failure_mu);
    CHECK(last_failure == kStrictVirtualOutputUnavailable);
    std::printf("WGC_PROBE_REMOVED stopped=%d failure=%s\n",
                !capture->running(), last_failure.c_str());
  }
  std::fflush(stdout);
  capture->stop();

  // Starting WGC while target is missing must fail immediately.
  CHECK(!capture->start(options, [](EncodedAccessUnit) {}, on_failure, detail));
  CHECK(!capture->wgc_active());
  CHECK(capture->duplication_attempt_count() == 0);
  std::printf("WGC_PROBE_REMOVED_START rejected=1 %s\n", detail.c_str());
  std::fflush(stdout);

  // Recreate virtual display (possibly new handle) -> WGC resumes cleanly.
  const auto recreated_handle = vdd.create_display(link_id, 1280, 720, 60, detail);
  std::printf("WGC_PROBE_RECREATE handle=%llu %s\n",
              static_cast<unsigned long long>(recreated_handle), detail.c_str());
  std::fflush(stdout);
  CHECK(recreated_handle != 0);
  const auto recreated_target = vdd.target_for_link(link_id);
  CHECK(recreated_target.has_value());
  if (recreated_handle == 0 || !recreated_target.has_value()) {
    return;
  }
  monitors = enumerate_monitors();
  const auto* recreated =
      resolve_strict_virtual_capture_source(monitors, *recreated_target);
  CHECK(recreated != nullptr);
  if (recreated == nullptr) {
    (void)vdd.destroy_display(link_id, detail);
    return;
  }
  CaptureOptions reattach = options;
  reattach.strict_virtual_target = recreated_target;
  reattach.monitor_adapter_low = recreated_target->adapter_low;
  reattach.monitor_adapter_high = recreated_target->adapter_high;
  reattach.monitor_target_id = recreated_target->target_id;
  reattach.monitor_handle = old_handle;
  reattach.monitor_device_name = old_name;
  const bool restarted =
      capture->start(reattach, [](EncodedAccessUnit) {}, on_failure, detail);
  const bool resumed = restarted && wait_frames(0);
  std::printf(
      "WGC_PROBE_REATTACH ok=%d frame=%d same_target=%d handle_changed=%d "
      "cap=%llu enc=%llu %s\n",
      restarted, resumed, recreated_target == target,
      recreated->handle != old_handle,
      static_cast<unsigned long long>(capture->received_frame_count()),
      static_cast<unsigned long long>(capture->encoded_frame_count()),
      capture->status_summary().c_str());
  std::fflush(stdout);
  CHECK(restarted);
  CHECK(resumed);
  capture->stop();
  CHECK(vdd.destroy_display(link_id, detail) ==
        VirtualDisplayDestroyResult::Removed);
  const auto final_monitors = enumerate_monitors();
  std::printf("WGC_PROBE_FINAL monitors=%zu\n", final_monitors.size());
  std::fflush(stdout);
}
#endif

void test_windows_public_lan_firewall_rule_evaluator() {
  using deskmate::windows::evaluate_public_lan_firewall_rules;
  const std::string self_exe = R"(C:\Users\Administrator\Downloads\桌伴副屏(1).exe)";

  // 1. Private-only rules (like a real PC after installer/prompt on Private network)
  {
    const std::vector<std::string> rules = {
        R"(v2.31|Action=Allow|Active=TRUE|Dir=In|Protocol=6|Profile=Private|LPort=19820|App=C:\Users\Administrator\Downloads\桌伴副屏(1).exe|Name=DeskMate LAN Control (TCP 19820)|)",
        R"(v2.31|Action=Allow|Active=TRUE|Dir=In|Protocol=17|Profile=Private|LPort=19821|App=C:\Users\Administrator\Downloads\桌伴副屏(1).exe|Name=DeskMate LAN Video (UDP 19821)|)",
        R"(v2.31|Action=Allow|Active=TRUE|Dir=In|Protocol=17|Profile=Private|LPort=19822|App=C:\Users\Administrator\Downloads\桌伴副屏(1).exe|Name=DeskMate LAN Discovery (UDP 19822)|)",
    };
    const auto cov = evaluate_public_lan_firewall_rules(rules, self_exe);
    CHECK(!cov.tcp_19820);
    CHECK(!cov.udp_19821);
    CHECK(!cov.udp_19822);
    CHECK(!cov.all_covered());
  }

  // 2. Domain + Private only (both repeated Profile= and comma-separated forms)
  {
    const std::vector<std::string> rules = {
        R"(v2.31|Action=Allow|Active=TRUE|Dir=In|Protocol=6|Profile=Domain|Profile=Private|LPort=19820|App=C:\Users\Administrator\Downloads\桌伴副屏(1).exe|)",
        R"(v2.31|Action=Allow|Active=TRUE|Dir=In|Protocol=17|Profile=Domain,Private|LPort=19821,19822|App=C:\Users\Administrator\Downloads\桌伴副屏(1).exe|)",
    };
    const auto cov = evaluate_public_lan_firewall_rules(rules, self_exe);
    CHECK(!cov.all_covered());
    CHECK(!cov.tcp_19820);
    CHECK(!cov.udp_19821);
    CHECK(!cov.udp_19822);
  }

  // 3. Profile=Public and omitted Profile= (Any) matching current exe (case + slash insensitive)
  {
    const std::vector<std::string> rules = {
        R"(v2.31|Action=Allow|Active=TRUE|Dir=In|Protocol=6|Profile=Private|Profile=Public|LPort=19820|App=c:/users/administrator/downloads/桌伴副屏(1).exe|)",
        R"(v2.31|Action=Allow|Active=TRUE|Dir=In|Protocol=17|LPort=19821|App=C:\USERS\ADMINISTRATOR\DOWNLOADS\桌伴副屏(1).EXE|)",
        R"(v2.31|Action=Allow|Active=TRUE|Dir=In|Protocol=17|Profile=public|LPort=19822|App="c:/Users/Administrator/Downloads/桌伴副屏(1).exe"|)",
    };
    const auto cov = evaluate_public_lan_firewall_rules(rules, self_exe);
    CHECK(cov.tcp_19820);
    CHECK(cov.udp_19821);
    CHECK(cov.udp_19822);
    CHECK(cov.all_covered());
  }

  // 4. App= pointing to a different exe path must NOT cover current process
  {
    const std::vector<std::string> rules = {
        R"(v2.31|Action=Allow|Active=TRUE|Dir=In|Protocol=6|LPort=19820|App=D:\applications\deskmate\桌伴副屏.exe|Name=DeskMate LAN Control (TCP 19820)|)",
        R"(v2.31|Action=Allow|Active=TRUE|Dir=In|Protocol=17|LPort=19821|App=D:\applications\deskmate\桌伴副屏.exe|Name=DeskMate LAN Video (UDP 19821)|)",
        R"(v2.31|Action=Allow|Active=TRUE|Dir=In|Protocol=17|LPort=19822|App=D:\applications\deskmate\桌伴副屏.exe|Name=DeskMate LAN Discovery (UDP 19822)|)",
        R"(v2.31|Action=Allow|Active=TRUE|Dir=In|Protocol=17|LPort=19822|App=%SystemRoot%\System32\svchost.exe|Svc=Dnscache|)",
    };
    const auto cov = evaluate_public_lan_firewall_rules(rules, self_exe);
    CHECK(!cov.all_covered());
    CHECK(!cov.tcp_19820);
    CHECK(!cov.udp_19821);
    CHECK(!cov.udp_19822);
  }

  // 5. Inactive / Block / Outbound / Service-scoped rules are ignored
  {
    const std::vector<std::string> rules = {
        R"(v2.31|Action=Allow|Active=FALSE|Dir=In|Protocol=6|LPort=19820|App=C:\Users\Administrator\Downloads\桌伴副屏(1).exe|)",
        R"(v2.31|Action=Block|Active=TRUE|Dir=In|Protocol=6|LPort=19820|App=C:\Users\Administrator\Downloads\桌伴副屏(1).exe|)",
        R"(v2.31|Action=Allow|Active=TRUE|Dir=Out|Protocol=17|LPort=19821|App=C:\Users\Administrator\Downloads\桌伴副屏(1).exe|)",
        R"(v2.31|Action=Allow|Active=TRUE|Dir=In|Protocol=17|LPort=19822|Svc=Dnscache|)",
    };
    const auto cov = evaluate_public_lan_firewall_rules(rules, self_exe);
    CHECK(!cov.all_covered());
    CHECK(!cov.tcp_19820);
    CHECK(!cov.udp_19821);
    CHECK(!cov.udp_19822);
  }

  // 6. Port-only rules (no App=) with Profile=Public or omitted Profile= cover ports
  {
    const std::vector<std::string> rules = {
        R"(v2.31|Action=Allow|Active=TRUE|Dir=In|Protocol=6|Profile=Public|LPort=19820|Name=Custom TCP|)",
        R"(v2.31|Action=Allow|Active=TRUE|Dir=In|Protocol=17|LPort=19821-19822|Name=Custom UDP Range|)",
    };
    const auto cov = evaluate_public_lan_firewall_rules(rules, self_exe);
    CHECK(cov.all_covered());
  }

  // 7. Partial coverage + omitted Protocol= / LPort= matching current exe
  {
    const std::vector<std::string> rules_tcp_only = {
        R"(v2.31|Action=Allow|Active=TRUE|Dir=In|Protocol=6|Profile=Public|App=C:\Users\Administrator\Downloads\桌伴副屏(1).exe|)",
    };
    const auto cov_tcp =
        evaluate_public_lan_firewall_rules(rules_tcp_only, self_exe);
    CHECK(cov_tcp.tcp_19820);
    CHECK(!cov_tcp.udp_19821);
    CHECK(!cov_tcp.udp_19822);
    CHECK(!cov_tcp.all_covered());

    const std::vector<std::string> rules_any = {
        R"(v2.31|Action=Allow|Active=TRUE|Dir=In|Profile=Public|App=C:\Users\Administrator\Downloads\桌伴副屏(1).exe|)",
    };
    const auto cov_any = evaluate_public_lan_firewall_rules(rules_any, self_exe);
    CHECK(cov_any.all_covered());
  }

  // 8. Custom TCP port mismatch
  {
    const std::vector<std::string> rules = {
        R"(v2.31|Action=Allow|Active=TRUE|Dir=In|Protocol=6|Profile=Public|LPort=19820|)",
        R"(v2.31|Action=Allow|Active=TRUE|Dir=In|Protocol=17|Profile=Public|LPort=19821,19822|)",
    };
    const auto cov =
        evaluate_public_lan_firewall_rules(rules, self_exe, 20820, 19821, 19822);
    CHECK(!cov.tcp_19820);
    CHECK(cov.udp_19821);
    CHECK(cov.udp_19822);
    CHECK(!cov.all_covered());
  }
}

void test_windows_unicode_chinese_paths_roundtrip() {
  using deskmate::platform::fs_path_to_utf8;
  using deskmate::platform::utf8_to_fs_path;
  using deskmate::windows::ApplyUpdateArgs;
  using deskmate::windows::parse_apply_update_args;
  using deskmate::windows::SavedDisplayWindow;
  using deskmate::windows::SettingsStore;
  using deskmate::windows::WindowSnapbackManager;
  using deskmate::windows::WindowSnapbackStore;

  std::error_code ec;
  const std::filesystem::path cn_root =
      std::filesystem::temp_directory_path(ec) /
      utf8_to_fs_path("deskmate_中文用户名_张三") /
      utf8_to_fs_path("桌伴副屏目录");
  std::filesystem::remove_all(cn_root.parent_path(), ec);

  // 1. SettingsStore persists and reloads from a Chinese UTF-8 path.
  const std::string settings_path = fs_path_to_utf8(cn_root / "settings.json");
  {
    SettingsStore store(settings_path);
    store.prefs().lan_service_enabled = true;
    store.prefs().lan_tcp_port = 19825;
    store.prefs().preferred_monitor_name = "副屏测试";
    CHECK(store.save());
    CHECK(std::filesystem::exists(utf8_to_fs_path(settings_path), ec));
  }
  {
    SettingsStore reloaded(settings_path);
    CHECK(reloaded.prefs().lan_tcp_port == 19825);
    CHECK(reloaded.prefs().preferred_monitor_name == "副屏测试");
  }

  // 2. WindowSnapbackManager default path & WindowSnapbackStore save/load
  //    preserve Chinese directory components without ANSI mojibake.
  const std::string snapback_path =
      WindowSnapbackManager::default_storage_path_for_settings(settings_path);
  CHECK(snapback_path.find("deskmate_中文用户名_张三") != std::string::npos);
  CHECK(snapback_path.find("window-snapback-v1.json") != std::string::npos);
  {
    WindowSnapbackStore sb_store(snapback_path);
    SavedDisplayWindow win{};
    win.app_id = "notepad.exe";
    win.title = "中文窗口标题";
    win.window_handle = 12345;
    win.rel_x = 0.1;
    win.rel_y = 0.2;
    win.rel_w = 0.5;
    win.rel_h = 0.6;
    CHECK(sb_store.record_sample("lan:abc", {win}, true, 1798000001));
    CHECK(std::filesystem::exists(utf8_to_fs_path(snapback_path), ec));
  }
  {
    WindowSnapbackStore sb_reloaded(snapback_path);
    const auto snap = sb_reloaded.snapshot_for("lan:abc");
    CHECK(snap.has_value());
    if (snap.has_value()) {
      CHECK(snap->windows.size() == 1);
      CHECK(snap->windows[0].title == "中文窗口标题");
    }
  }

  // 3. parse_apply_update_args keeps UTF-8 Chinese --zip/--dst paths.
  const std::string zip_utf8 =
      fs_path_to_utf8(cn_root / utf8_to_fs_path("更新包.zip"));
  const std::string dst_utf8 =
      fs_path_to_utf8(cn_root / utf8_to_fs_path("安装目标目录"));
  const std::string test_sha(64, 'c');
  const std::string test_sig(128, 'd');
  const char* argv_cli[] = {"DeskMateHost.exe",
                            "--apply-update",
                            "--zip",
                            zip_utf8.c_str(),
                            "--dst",
                            dst_utf8.c_str(),
                            "--version",
                            "2.1.1",
                            "--sha256",
                            test_sha.c_str(),
                            "--signature",
                            test_sig.c_str(),
                            "--wait-pid",
                            "0"};
  ApplyUpdateArgs parsed{};
  std::string parse_err;
  CHECK(parse_apply_update_args(
      static_cast<int>(std::size(argv_cli)), argv_cli, parsed, parse_err));
  CHECK(fs_path_to_utf8(parsed.zip_path) == zip_utf8);
  CHECK(fs_path_to_utf8(parsed.dst_dir) == dst_utf8);
  CHECK(parsed.sha256 == test_sha);
  CHECK(parsed.signature == test_sig);

  std::filesystem::remove_all(cn_root.parent_path(), ec);
}

void test_virtual_display_clone_proxy_to_native_iddcx_target_migration() {
  using namespace deskmate::windows;

  auto make_path = [](std::uint32_t adapter_low, std::uint32_t target_id,
                      std::uint32_t src_adapter_low, std::uint32_t source_id,
                      bool active, DisplayPathKind kind) {
    DisplayPathState s;
    s.address.adapter_low = adapter_low;
    s.address.adapter_high = 0;
    s.address.target_id = target_id;
    s.source_adapter_low = src_adapter_low;
    s.source_adapter_high = 0;
    s.source_id = source_id;
    s.active = active;
    s.target_available = true;
    s.kind = kind;
    if (active) {
      s.source_mode.valid = true;
      s.source_mode.width = 1920;
      s.source_mode.height = 1080;
      s.source_mode.pos_x = (kind == DisplayPathKind::Physical) ? 0 : 1920;
      s.source_mode.pos_y = 0;
      s.source_mode.is_primary = (kind == DisplayPathKind::Physical);
    }
    return s;
  };

  // Exact production reproduction from Windows Parsec VDD log:
  // ADD前: P(77645:0/265988 <- 77645:0/s0)
  // ADD后 (Clone): P(77645:0/265988 <- s0) + V(77645:0/117440768 <- s0)
  // 应用后 (Extend): P(77645:0/265988 <- s0) + V(25896046:0/256 <- 25896046:0/s0)
  const DisplayPathState phys =
      make_path(77645U, 265988U, 77645U, 0U, true, DisplayPathKind::Physical);
  const DisplayPathState clone_proxy =
      make_path(77645U, 117440768U, 77645U, 0U, true, DisplayPathKind::Virtual);
  const DisplayPathState native_iddcx =
      make_path(25896046U, 256U, 25896046U, 0U, true, DisplayPathKind::Virtual);

  const DisplayPathSnapshot before = build_display_path_snapshot({phys});
  const std::vector<DisplayPathState> pre_apply{phys, clone_proxy};
  const std::vector<DisplayPathState> after_apply{phys, native_iddcx};

  // Old clone proxy fails direct verify with target_not_active.
  const auto old_verify =
      verify_extended_topology_result(before, after_apply, clone_proxy.address);
  CHECK(!old_verify.ok);
  CHECK(old_verify.reason == "target_not_active");

  // Migration helper uniquely resolves the native IddCx target and passes
  // verification (even if the old clone proxy lingers as an inactive path).
  DisplayPathState inactive_proxy = clone_proxy;
  inactive_proxy.active = false;
  const std::vector<DisplayPathState> after_with_inactive{phys, native_iddcx,
                                                          inactive_proxy};
  const auto migrated = resolve_migrated_virtual_target_after_apply(
      before, pre_apply, after_with_inactive, clone_proxy.address);
  CHECK(migrated.has_value());
  CHECK(*migrated == native_iddcx.address);
  const auto new_verify =
      verify_extended_topology_result(before, after_with_inactive, *migrated);
  CHECK(new_verify.ok);

  // Multi-tablet safety: a pre-existing active virtual display V_other must
  // never be mistaken for the migrated target.
  const DisplayPathState other_v =
      make_path(9999U, 257U, 9999U, 0U, true, DisplayPathKind::Virtual);
  const DisplayPathSnapshot before_multi =
      build_display_path_snapshot({phys, other_v});
  const std::vector<DisplayPathState> pre_multi{phys, other_v, clone_proxy};
  const std::vector<DisplayPathState> after_multi{phys, other_v, native_iddcx};
  const auto migrated_multi = resolve_migrated_virtual_target_after_apply(
      before_multi, pre_multi, after_multi, clone_proxy.address);
  CHECK(migrated_multi.has_value());
  CHECK(*migrated_multi == native_iddcx.address);

  // Ambiguity safety: two newly active independent virtual targets -> nullopt.
  const DisplayPathState extra_v =
      make_path(25896046U, 258U, 25896046U, 1U, true, DisplayPathKind::Virtual);
  const std::vector<DisplayPathState> after_ambig{phys, native_iddcx, extra_v};
  CHECK(!resolve_migrated_virtual_target_after_apply(
             before, pre_apply, after_ambig, clone_proxy.address)
             .has_value());

  // Cloned target safety: if the newly active virtual target is still cloned,
  // reject migration.
  DisplayPathState still_cloned = native_iddcx;
  still_cloned.source_adapter_low = phys.source_adapter_low;
  still_cloned.source_id = phys.source_id;
  CHECK(!resolve_migrated_virtual_target_after_apply(
             before, pre_apply, {phys, still_cloned}, clone_proxy.address)
             .has_value());

  // End-to-end VirtualDisplayManager::create_display simulation with target
  // migration during clone-split: must succeed with 0 rollbacks and record
  // the migrated native IddCx target on the link.
  {
    bool split_applied = false;
    int remove_calls = 0;
    VirtualDisplayManager mgr;
    VirtualDisplayManagerTestAccess::DriverHooks hooks;
    hooks.add_parsec = [] { return std::optional<int>{0}; };
    hooks.remove_parsec = [&](std::uint16_t, std::uint32_t&) {
      ++remove_calls;
      return true;
    };
    hooks.update_parsec = [](std::uint32_t&) { return true; };
    hooks.capture_snapshot = [&]() { return before; };
    hooks.max_poll_steps = [] { return 6; };
    hooks.query_paths = [&]() {
      return split_applied ? after_apply : pre_apply;
    };
    hooks.ensure_topology = [&](const DisplayPathSnapshot& snap,
                                bool activate_inactive,
                                std::optional<DisplayPathAddress>& target,
                                std::string&, std::uint32_t&) {
      if (activate_inactive && !split_applied && target.has_value() &&
          *target == clone_proxy.address) {
        split_applied = true;
        const auto next = resolve_migrated_virtual_target_after_apply(
            snap, pre_apply, after_apply, *target);
        if (!next.has_value()) {
          return TopologyEnsureOutcome::VerifyFailed;
        }
        *target = *next;
        return TopologyEnsureOutcome::Applied;
      }
      return TopologyEnsureOutcome::NoChange;
    };
    hooks.enumerate_monitors = [&]() {
      if (!split_applied) {
        return std::vector<MonitorInfo>{};
      }
      MonitorInfo m;
      m.handle = 0x5256;
      m.name = R"(\\.\DISPLAY2)";
      m.is_virtual = true;
      m.adapter_low = native_iddcx.address.adapter_low;
      m.adapter_high = native_iddcx.address.adapter_high;
      m.target_id = native_iddcx.address.target_id;
      return std::vector<MonitorInfo>{m};
    };
    VirtualDisplayManagerTestAccess::use_driver(mgr, hooks);
    std::string log;
    const std::uintptr_t h =
        mgr.create_display(77, 2000, 1200, 60, log, "dev-clone-migrate");
    CHECK(h == 0x5256U);
    CHECK(remove_calls == 0);
    const auto tracked = mgr.target_for_link(77);
    CHECK(tracked.has_value());
    CHECK(*tracked == native_iddcx.address);
  }
}

void test_mft_vendor_ranking_and_fresh_instance_activation_plan() {
  using namespace deskmate::windows;

  // Vendor inference from attribute and friendly name.
  CHECK(infer_mft_vendor_id(
            {"Intel® Hardware H265 Encoder MFT", "VEN_8086", false, 0}) ==
        0x8086U);
  CHECK(infer_mft_vendor_id({"NVIDIA HEVC Encoder MFT", "", false, 0}) ==
        0x10DEU);
  CHECK(infer_mft_vendor_id({"AMDh265Encoder", "VEN_1022", false, 0}) ==
        0x1002U);
  CHECK(infer_mft_vendor_id({"Generic MFT", "", false, 0}) == 0U);

  // Cross-vendor mismatch detection.
  const MftCandidateInfo intel_mft{"Intel® Hardware H265 Encoder MFT",
                                   "VEN_8086", true, 0x100ULL};
  const MftCandidateInfo nvidia_mft{"NVIDIA HEVC Encoder MFT", "VEN_10DE", true,
                                    0x200ULL};
  const MftCandidateInfo generic_mft{"Generic HW HEVC MFT", "", false, 0ULL};
  CHECK(is_mft_cross_vendor_mismatch(0x10DEU, intel_mft));
  CHECK(!is_mft_cross_vendor_mismatch(0x8086U, intel_mft));
  CHECK(!is_mft_cross_vendor_mismatch(0x1414U, intel_mft));
  CHECK(!is_mft_cross_vendor_mismatch(0x10DEU, generic_mft));

  // Candidate ordering: exact LUID > matching vendor > unknown > cross-vendor.
  const std::vector<MftCandidateInfo> cands{intel_mft, generic_mft, nvidia_mft};
  const auto nv_order =
      order_mft_candidate_indices(0x10DEU, true, 0x200ULL, cands);
  CHECK(nv_order.size() == 3U);
  CHECK(nv_order[0] == 2U);  // NVIDIA exact LUID
  CHECK(nv_order[1] == 1U);  // generic
  CHECK(nv_order[2] == 0U);  // Intel cross-vendor last

  const auto intel_order =
      order_mft_candidate_indices(0x8086U, true, 0x100ULL, cands);
  CHECK(intel_order[0] == 0U);  // Intel exact LUID
  CHECK(intel_order[1] == 1U);  // generic
  CHECK(intel_order[2] == 2U);  // NVIDIA cross-vendor last

  // Fresh-instance activation attempts:
  // 1. Same-vendor 8-bit NV12: D3D11+pre -> D3D11+post -> CPU+post.
  const auto same_nv12 = plan_mft_activation_attempts(true, false, false);
  CHECK(same_nv12.size() == 3U);
  CHECK(same_nv12[0].attach_d3d_manager && same_nv12[0].apply_pre_type_codec_api);
  CHECK(same_nv12[1].attach_d3d_manager && !same_nv12[1].apply_pre_type_codec_api);
  CHECK(!same_nv12[2].attach_d3d_manager && !same_nv12[2].apply_pre_type_codec_api);

  // 2. Cross-vendor 8-bit NV12: never attach mismatched D3D11 manager.
  const auto cross_nv12 = plan_mft_activation_attempts(true, false, true);
  CHECK(!cross_nv12.empty());
  for (const auto& a : cross_nv12) {
    CHECK(!a.attach_d3d_manager);
  }

  // 3. P010 Main10: no CPU fallback; cross-vendor skipped cleanly.
  const auto same_p010 = plan_mft_activation_attempts(true, true, false);
  CHECK(same_p010.size() == 2U);
  CHECK(same_p010[0].attach_d3d_manager && same_p010[0].apply_pre_type_codec_api);
  CHECK(same_p010[1].attach_d3d_manager && !same_p010[1].apply_pre_type_codec_api);
  CHECK(plan_mft_activation_attempts(true, true, true).empty());
  CHECK(plan_mft_activation_attempts(false, true, false).empty());
}

void test_session_link_hevc_encoder_reconfigure_fallback() {
  using namespace deskmate::protocol;
  using namespace deskmate::windows;

  struct DuplexPipe {
    std::mutex mutex;
    std::vector<std::uint8_t> host_to_client;
    std::vector<std::uint8_t> client_to_host;
  };
  class HostPipeTransport final : public LinkTransport {
   public:
    explicit HostPipeTransport(std::shared_ptr<DuplexPipe> p)
        : pipe_(std::move(p)) {}
    IoResult read(std::span<std::uint8_t> dst) override {
      std::lock_guard lock(pipe_->mutex);
      if (pipe_->client_to_host.empty()) {
        return {IoStatus::WouldBlock, 0};
      }
      const std::size_t n = std::min(dst.size(), pipe_->client_to_host.size());
      std::memcpy(dst.data(), pipe_->client_to_host.data(), n);
      pipe_->client_to_host.erase(pipe_->client_to_host.begin(),
                                  pipe_->client_to_host.begin() +
                                      static_cast<std::ptrdiff_t>(n));
      return {IoStatus::Ok, n};
    }
    IoResult write(std::span<const std::uint8_t> src) override {
      std::lock_guard lock(pipe_->mutex);
      pipe_->host_to_client.insert(pipe_->host_to_client.end(), src.begin(),
                                   src.end());
      return {IoStatus::Ok, src.size()};
    }
    [[nodiscard]] bool alive() const override { return true; }

   private:
    std::shared_ptr<DuplexPipe> pipe_;
  };
  class ClientPipeTransport final : public ByteIo {
   public:
    explicit ClientPipeTransport(std::shared_ptr<DuplexPipe> p)
        : pipe_(std::move(p)) {}
    IoResult read(std::span<std::uint8_t> dst) override {
      std::lock_guard lock(pipe_->mutex);
      if (pipe_->host_to_client.empty()) {
        return {IoStatus::WouldBlock, 0};
      }
      const std::size_t n = std::min(dst.size(), pipe_->host_to_client.size());
      std::memcpy(dst.data(), pipe_->host_to_client.data(), n);
      pipe_->host_to_client.erase(pipe_->host_to_client.begin(),
                                  pipe_->host_to_client.begin() +
                                      static_cast<std::ptrdiff_t>(n));
      return {IoStatus::Ok, n};
    }
    IoResult write(std::span<const std::uint8_t> src) override {
      std::lock_guard lock(pipe_->mutex);
      pipe_->client_to_host.insert(pipe_->client_to_host.end(), src.begin(),
                                   src.end());
      return {IoStatus::Ok, src.size()};
    }

   private:
    std::shared_ptr<DuplexPipe> pipe_;
  };

  auto run_scenario = [&](bool start_with_reconfig_awaiting_idr) {
    auto pipe = std::make_shared<DuplexPipe>();
    deskmate::platform::AoaIdentity id;
    id.product = "Tablet2K";
    id.port_path = "1:2";
    SessionLink host(std::make_unique<HostPipeTransport>(pipe), id, 1U, 777U,
                     1U, 1920, 1080, 60, /*allow_hevc=*/true,
                     /*accept_device_resolution=*/true, false, false);
    DeviceSessionConfig dcfg{};
    dcfg.session_nonce = 888U;
    dcfg.client_platform = ClientPlatform::HarmonyOS;
    dcfg.capabilities.encoders = {VideoEncoder::Hevc, VideoEncoder::H264};
    dcfg.capabilities.pixel_formats = {PixelFormat::Nv12};
    dcfg.capabilities.resolutions = {DisplayResolution{1920, 1080, 60},
                                     DisplayResolution{2000, 1200, 60}};
    ClientPipeTransport client_transport(pipe);
    ManualClock clock;
    DeviceSession dev(client_transport, clock, dcfg, nullptr);
    dev.start();

    auto pump_both = [&](int rounds = 30) {
      for (int i = 0; i < rounds; ++i) {
        host.pump();
        dev.pump();
        clock.advance_ns(5'000'000ULL);
      }
    };
    pump_both();
    CHECK(host.state() == SessionState::Streaming);
    CHECK(host.negotiated_profile().has_value());
    CHECK(host.negotiated_profile()->encoder == VideoEncoder::Hevc);

    if (start_with_reconfig_awaiting_idr) {
      host.submit_video({0x00, 0x00, 0x00, 0x01, 0x26, 0x01, 0xAF}, 1000, true);
      pump_both(15);
      CHECK(dev.state() == SessionState::Streaming);
      CHECK(host.request_resolution_reconfigure(2000, 1200, 60));
      bool reached_awaiting_idr = false;
      for (int i = 0; i < 30; ++i) {
        host.pump();
        dev.pump();
        clock.advance_ns(5'000'000ULL);
        if (host.is_awaiting_first_idr()) {
          reached_awaiting_idr = true;
          break;
        }
      }
      CHECK(reached_awaiting_idr);
      CHECK(host.is_reconfiguring());
    }

    CHECK(host.request_encoder_reconfigure(VideoEncoder::H264));
    bool reached_h264_idr = false;
    for (int i = 0; i < 40; ++i) {
      host.pump();
      dev.pump();
      clock.advance_ns(5'000'000ULL);
      if (host.is_awaiting_first_idr() && host.negotiated_profile().has_value() &&
          host.negotiated_profile()->encoder == VideoEncoder::H264) {
        reached_h264_idr = true;
        break;
      }
    }
    CHECK(reached_h264_idr);
    CHECK(host.negotiated_profile().has_value());
    CHECK(host.negotiated_profile()->encoder == VideoEncoder::H264);
    CHECK(host.negotiated_profile()->pixel_format == PixelFormat::Nv12);
    if (start_with_reconfig_awaiting_idr) {
      CHECK(host.negotiated_profile()->resolution.width == 2000U);
      CHECK(host.negotiated_profile()->resolution.height == 1200U);
    }
    host.submit_video({0x00, 0x00, 0x00, 0x01, 0x65, 0x88, 0x01}, 3000, true);
    pump_both(15);
    CHECK(!host.is_reconfiguring());
    CHECK(host.state() == SessionState::Streaming);
    CHECK(dev.state() == SessionState::Streaming);
  };

  // Case 1: Initial Streaming HEVC -> request_encoder_reconfigure(H264).
  run_scenario(false);
  // Case 2: Reconfiguring (AwaitingFirstIdr, HEVC 2000x1200@60) -> cancel and
  // immediately switch to H264 2000x1200@60.
  run_scenario(true);
}

void test_windows_phase1b_security_contracts() {
  using deskmate::windows::quote_windows_cli_arg;
  using deskmate::windows::SavedDisplayPlacement;
  using deskmate::windows::SettingsStore;

  // 1. Windows CLI argument quoting handles trailing backslashes and quotes.
  CHECK(quote_windows_cli_arg(L"C:\\Program Files\\DeskMate\\") ==
        L"\"C:\\Program Files\\DeskMate\\\\\"");
  CHECK(quote_windows_cli_arg(L"a\\\"b\\") == L"\"a\\\\\\\"b\\\\\"");
  CHECK(quote_windows_cli_arg(L"plain") == L"\"plain\"");

  std::error_code ec;
  const std::filesystem::path root =
      std::filesystem::temp_directory_path(ec) / "deskmate_phase1b_settings";
  std::filesystem::remove_all(root, ec);
  std::filesystem::create_directories(root, ec);

  // 2. Non-finite double coordinates are sanitized to 0.0 on save.
  const std::string settings_path = (root / "settings.json").string();
  {
    SettingsStore store(settings_path);
    deskmate::windows::PairedDevice dev{};
    dev.id = "dev-nonfinite";
    dev.default_name = "Test";
    SavedDisplayPlacement pl{};
    pl.anchor_key = "primary";
    pl.offset_x = std::numeric_limits<double>::quiet_NaN();
    pl.offset_y = std::numeric_limits<double>::infinity();
    pl.anchor_width = -std::numeric_limits<double>::infinity();
    pl.anchor_height = 1080.0;
    pl.target_width = 1920.0;
    pl.target_height = 1200.0;
    dev.preferred_placement = pl;
    store.prefs().paired_devices.push_back(dev);
    CHECK(store.save());
  }
  {
    SettingsStore reloaded(settings_path);
    CHECK(reloaded.prefs().paired_devices.size() == 1);
    const auto& pl = reloaded.prefs().paired_devices[0].preferred_placement;
    CHECK(pl.has_value());
    if (pl.has_value()) {
      CHECK(pl->offset_x == 0.0);
      CHECK(pl->offset_y == 0.0);
      CHECK(pl->anchor_width == 0.0);
      CHECK(pl->anchor_height == 1080.0);
    }
  }

  // 3. Deeply nested JSON (> 64) is rejected on load.
  {
    const std::string deep_path = (root / "deep.json").string();
    std::string deep;
    for (int i = 0; i < 80; ++i) {
      deep += "{\"a\":";
    }
    deep += "1";
    for (int i = 0; i < 80; ++i) {
      deep += "}";
    }
    {
      std::ofstream out(deep_path, std::ios::binary | std::ios::trunc);
      out << deep;
    }
    SettingsStore s(deep_path);
    CHECK(!s.load());
  }

  std::filesystem::remove_all(root, ec);
}

void test_windows_phase4_regressions() {
  using namespace deskmate::windows;
  using deskmate::protocol::InputEvent;
  using deskmate::protocol::InputKind;
  using deskmate::protocol::TouchBarActionKind;
  using deskmate::protocol::TouchBarActionMessage;

  // 1. Touch Bar policy matrix, SSRF cover URL validation & albummid validation.
  {
    TouchBarLinkPolicy normal{};
    CHECK(is_touchbar_action_allowed(TouchBarActionKind::SetVolumeAbsolute, normal));
    CHECK(is_touchbar_action_allowed(TouchBarActionKind::MediaPlayPause, normal));
    CHECK(is_touchbar_action_allowed(TouchBarActionKind::CopyTextToClipboard, normal));

    TouchBarLinkPolicy no_input{};
    no_input.allow_input = false;
    no_input.allow_clipboard_write = true;
    CHECK(!is_touchbar_action_allowed(TouchBarActionKind::SetVolumeAbsolute, no_input));
    CHECK(!is_touchbar_action_allowed(TouchBarActionKind::LockScreen, no_input));
    CHECK(!is_touchbar_action_allowed(TouchBarActionKind::TriggerScreenshot, no_input));
    CHECK(is_touchbar_action_allowed(TouchBarActionKind::CopyTextToClipboard, no_input));

    TouchBarLinkPolicy no_clip{};
    no_clip.allow_input = true;
    no_clip.allow_clipboard_write = false;
    CHECK(is_touchbar_action_allowed(TouchBarActionKind::MediaPlayPause, no_clip));
    CHECK(!is_touchbar_action_allowed(TouchBarActionKind::CopyTextToClipboard, no_clip));

    TouchBarLinkPolicy locked{};
    locked.screen_locked = true;
    CHECK(!is_touchbar_action_allowed(TouchBarActionKind::MediaPlayPause, locked));
    CHECK(!is_touchbar_action_allowed(TouchBarActionKind::CopyTextToClipboard, locked));

    TouchBarLinkPolicy silenced{};
    silenced.lan_silenced = true;
    CHECK(!is_touchbar_action_allowed(TouchBarActionKind::SetVolumeAbsolute, silenced));
    CHECK(!is_touchbar_action_allowed(TouchBarActionKind::CopyTextToClipboard, silenced));

    // Verify coordinator routes CopyTextToClipboard via callback and enforces policy.
    TouchBarCoordinator tb;
    std::vector<std::string> clips;
    tb.set_clipboard_write_callback([&](const std::string& utf8) {
      clips.push_back(utf8);
    });
    TouchBarActionMessage act{};
    act.action_kind = TouchBarActionKind::CopyTextToClipboard;
    act.payload = "hello-tb";
    const auto encoded = deskmate::protocol::encode_touch_bar_action(act);
    CHECK(encoded.has_value());
    deskmate::protocol::ReceivedTouchBarMessage rx{};
    rx.opcode = deskmate::protocol::ControlOpcode::TouchBarAction;
    rx.body = encoded.value();
    tb.handle_incoming(1, rx, {}, no_clip);
    CHECK(clips.empty());
    tb.handle_incoming(1, rx, {}, locked);
    CHECK(clips.empty());
    tb.handle_incoming(1, rx, {}, silenced);
    CHECK(clips.empty());
    tb.handle_incoming(1, rx, {}, no_input);
    CHECK(clips.size() == 1U && clips[0] == "hello-tb");

    // Cover URL allowlist & HTTPS upgrade.
    CHECK(validate_touchbar_cover_url("http://p1.music.126.net/abc/123.jpg") ==
          "https://p1.music.126.net/abc/123.jpg");
    CHECK(validate_touchbar_cover_url("https://music.126.net/cover.png") ==
          "https://music.126.net/cover.png");
    CHECK(validate_touchbar_cover_url("https://y.gtimg.cn/music/photo_new/T002R150x150M000001.jpg") ==
          "https://y.gtimg.cn/music/photo_new/T002R150x150M000001.jpg");
    CHECK(validate_touchbar_cover_url("http://y.gtimg.cn/a.jpg").empty());
    CHECK(validate_touchbar_cover_url("http://127.0.0.1/secret").empty());
    CHECK(validate_touchbar_cover_url("https://evil.example/a.jpg").empty());
    CHECK(validate_touchbar_cover_url("https://music.126.net.evil.com/a.jpg").empty());
    CHECK(validate_touchbar_cover_url("https://evil.com@music.126.net/a.jpg").empty());
    CHECK(validate_touchbar_cover_url("https://p1.music.126.net:8443/a.jpg").empty());
    CHECK(validate_touchbar_cover_url("http://p1.music.126.net:8080/a.jpg").empty());
    CHECK(validate_touchbar_cover_url("https://p1.music.126.net\\evil/a.jpg").empty());
    CHECK(validate_touchbar_cover_url("file:///etc/passwd").empty());

    // QQ album MID validation.
    CHECK(is_valid_qq_album_mid("001AbC_9-z"));
    CHECK(!is_valid_qq_album_mid(""));
    CHECK(!is_valid_qq_album_mid("../secret"));
    CHECK(!is_valid_qq_album_mid("abc?x=1"));
    CHECK(!is_valid_qq_album_mid("abc/def"));
    CHECK(!is_valid_qq_album_mid(std::string(65, 'a')));
  }

  // 2. parse_lrc() overflow/non-finite safety (no UB under UBSan).
  {
    const auto neg_off = touchbar_detail::parse_lrc(
        "[offset:-99999999999999999999]\n[00:10.00]Hello\n");
    CHECK(neg_off.size() == 1U);
    CHECK(neg_off[0].time_ms == 3'610'000U);

    const auto pos_off = touchbar_detail::parse_lrc(
        "[offset:99999999999999999999]\n[00:10.00]ClampedZero\n");
    CHECK(pos_off.size() == 1U);
    CHECK(pos_off[0].time_ms == 0U);

    const auto bad_ts = touchbar_detail::parse_lrc(
        "[00:inf]BadInf\n[00:nan]BadNan\n[00:-1.0]BadNeg\n"
        "[99999:00.00]BadMm\n[01:02.50]Good\n");
    CHECK(bad_ts.size() == 1U);
    CHECK(bad_ts[0].text == "Good");
    CHECK(bad_ts[0].time_ms == 62'500U);
  }

  // 3. TrackpadEngine multi-touch frame reconciliation evicts dropped TouchUp.
  {
    MockTouchSink sink;

    auto mt_flags = [](std::uint32_t count, bool commit) -> std::uint32_t {
      return deskmate::protocol::kInputFlagTrackpadSurface |
             deskmate::protocol::kInputFlagMultiTouchFrame |
             ((count << deskmate::protocol::kInputFlagContactCountShift) &
              deskmate::protocol::kInputFlagContactCountMask) |
             (commit ? deskmate::protocol::kInputFlagFrameCommit : 0U);
    };

    TrackpadEngine engine(&sink);
    // Two fingers down.
    InputEvent d0{};
    d0.kind = InputKind::TouchDown;
    d0.pointer_id = 0;
    d0.x = 0.2F;
    d0.y = 0.5F;
    d0.flags = mt_flags(2, false);
    CHECK(engine.process_event(d0, 1.0));
    InputEvent d1{};
    d1.kind = InputKind::TouchDown;
    d1.pointer_id = 1;
    d1.x = 0.4F;
    d1.y = 0.5F;
    d1.flags = mt_flags(2, true);
    CHECK(engine.process_event(d1, 1.0));
    CHECK(engine.has_active_touch_or_momentum());

    // Drop TouchUp for pointer 0; next committed frame reports only pointer 1
    // (contact count == 1). Engine must evict orphaned pointer 0.
    InputEvent m1{};
    m1.kind = InputKind::TouchMove;
    m1.pointer_id = 1;
    m1.x = 0.42F;
    m1.y = 0.5F;
    m1.flags = mt_flags(1, true);
    CHECK(engine.process_event(m1, 1.02));

    // Now pointer 1 lifts cleanly with reported count 0 -> zero contacts left!
    InputEvent u1{};
    u1.kind = InputKind::TouchUp;
    u1.pointer_id = 1;
    u1.x = 0.42F;
    u1.y = 0.5F;
    u1.flags = mt_flags(0, true);
    CHECK(engine.process_event(u1, 1.04));
    CHECK(!engine.has_active_touch_or_momentum());
  }

  // 4. convert_bgra_to_nv12_bt709_limited rejects odd dimensions.
  {
    const std::vector<std::uint8_t> bgra(4U * 4U * 4U, 128U);
    std::vector<std::uint8_t> out(16U, 0xAAU);
    convert_bgra_to_nv12_bt709_limited(bgra.data(), 16, 4, 4, 3, 4, out);
    CHECK(out.empty());
    out.assign(16U, 0xAAU);
    convert_bgra_to_nv12_bt709_limited(bgra.data(), 16, 4, 4, 4, 3, out);
    CHECK(out.empty());
    convert_bgra_to_nv12_bt709_limited(bgra.data(), 16, 4, 4, 4, 4, out);
    CHECK(out.size() == 24U);

    // SDR 10-bit R10G10B10A2 -> P010 produces valid MSB-aligned P010 buffer.
    const std::uint32_t mid_gray =
        (512U) | (512U << 10U) | (512U << 20U) | (3U << 30U);
    std::vector<std::uint32_t> r10(4U * 4U, mid_gray);
    std::vector<std::uint8_t> p010;
    convert_r10g10b10a2_to_p010_sdr10(
        reinterpret_cast<const std::uint8_t*>(r10.data()), 16, 4, 4, 4, 4,
        CaptureTransferMode::SdrSrgb, 80.0F, false, false, p010);
    CHECK(p010.size() == 4U * 4U * 3U);
    const std::uint16_t y0 = static_cast<std::uint16_t>(p010[0]) |
                             (static_cast<std::uint16_t>(p010[1]) << 8U);
    CHECK((y0 & 0x3FU) == 0U);
    CHECK((y0 >> 6U) > 400U && (y0 >> 6U) < 600U);
  }

  // 5. Short-lived UpdateManager check_for_updates + immediate destruction.
  {
    for (int i = 0; i < 8; ++i) {
      UpdateManager mgr;
      mgr.set_preferences(true, {});
      mgr.check_for_updates(i % 2 == 0);
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
}

void test_windows_clone_topology_and_watchdogs_p0_p5() {
  using namespace deskmate::windows;
  // P0 helpers
  CHECK(format_duplication_failure_reason(0x887A0022U) ==
        "not_currently_available");
  CHECK(format_duplication_failure_reason(0x887A0026U) == "access_lost");
  CHECK(format_duplication_failure_reason(0x80070005U) == "access_denied");
  CHECK(format_duplication_failure_reason(0x887A0004U) == "unsupported");
  CHECK(format_duplication_failure_reason(0x80004005U) == "other");
  CHECK(!describe_windows_os_version().empty());
  CHECK(kStrictVirtualNoPresent == "strict_virtual_no_present");
  CHECK(kEncoderStalled == "encoder_stalled");
  CHECK(std::string_view(kStrictVirtualNoPresentHint).find("扩展这些显示器") !=
        std::string_view::npos);
  CHECK(std::string_view(kDxgiNotAvailableHint).find("录屏或远程桌面") !=
        std::string_view::npos);

  // P1 DisplayConfigApi seam: VALIDATE never saves, APPLY saves, never uses
  // SDC_TOPOLOGY_*.
  {
    std::vector<std::uint32_t> calls;
    DisplayConfigApi api;
    api.set_display_config = [&](std::uint32_t flags) -> std::int32_t {
      calls.push_back(flags);
      return 0;
    };
    const auto tx = run_display_config_transaction(api, true);
    CHECK(tx.ok);
    CHECK(calls.size() == 2U);
    CHECK((calls[0] & kSdcValidate) != 0U);
    CHECK((calls[0] & kSdcSaveToDatabase) == 0U);
    CHECK((calls[0] & kSdcTopologyMask) == 0U);
    CHECK((calls[1] & kSdcApply) != 0U);
    CHECK((calls[1] & kSdcUseSuppliedDisplayConfig) != 0U);
    CHECK((calls[1] & kSdcAllowChanges) != 0U);
    CHECK((calls[1] & kSdcSaveToDatabase) != 0U);
    CHECK((calls[1] & kSdcTopologyMask) == 0U);
  }
  {
    std::vector<std::uint32_t> calls;
    DisplayConfigApi api;
    api.set_display_config = [&](std::uint32_t flags) -> std::int32_t {
      calls.push_back(flags);
      return 87;  // ERROR_INVALID_PARAMETER on validate
    };
    const auto tx = run_display_config_transaction(api, true);
    CHECK(!tx.ok);
    CHECK(tx.stage == "validate");
    CHECK(tx.win32_error == 87U);
    CHECK(calls.size() == 1U);
  }
  {
    std::vector<std::uint32_t> calls;
    DisplayConfigApi api;
    api.set_display_config = [&](std::uint32_t flags) -> std::int32_t {
      calls.push_back(flags);
      return (flags & kSdcApply) != 0U ? 50 : 0;
    };
    const auto tx = run_display_config_transaction(api, true);
    CHECK(!tx.ok);
    CHECK(tx.stage == "apply");
    CHECK(tx.win32_error == 50U);
    CHECK(calls.size() == 2U);
  }

  // P1 hybrid topology: two physical screens cloned + virtual target cloned ->
  // detach ONLY the virtual target while preserving the physical clone group.
  {
    const DisplayPathAddress phys_a{78399U, 0, 1001U};
    const DisplayPathAddress phys_b{78399U, 0, 1002U};
    const DisplayPathAddress virt{78399U, 0, 100663552U};
    std::vector<DisplayPathState> before_paths = {
        {phys_a, 78399U, 0, 0U, true, true, DisplayPathKind::Physical, 0U, 0U,
         {true, 1920U, 1080U, 0, 0, true}},
        {phys_b, 78399U, 0, 0U, true, true, DisplayPathKind::Physical, 0U, 1U,
         {true, 1920U, 1080U, 0, 0, true}},
    };
    const auto before_snap = build_display_path_snapshot(before_paths);
    std::vector<DisplayPathState> add_paths = before_paths;
    add_paths.push_back(
        {virt, 78399U, 0, 0U, true, true, DisplayPathKind::Virtual, 0U, 2U,
         {true, 1920U, 1080U, 0, 0, true}});
    DisplayPathPlanOptions opts;
    opts.strict_target_whitelist = true;
    opts.target_whitelist = {virt};
    opts.protected_targets = before_snap.active_targets;
    opts.protected_physical_bindings = before_snap.active_physical_bindings;
    const auto plan = plan_display_path_activation(add_paths, opts);
    CHECK(plan.changed);
    CHECK(plan.paths[0].source_id == plan.paths[1].source_id);
    CHECK(plan.paths[2].source_id != plan.paths[0].source_id);
    const auto verify =
        verify_extended_topology_result(before_snap, plan.paths, virt);
    CHECK(verify.ok);
  }

  // P2 regression: after migration to native IddCx target 117527:0/256, CCD
  // layout preserves independent virtual target & physical clone group.
  {
    const DisplayPathAddress phys_a{78399U, 0, 1001U};
    const DisplayPathAddress phys_b{78399U, 0, 1002U};
    const DisplayPathAddress virt_native{117527U, 0, 256U};
    const std::vector<CcdLayoutPathEntry> entries = {
        {phys_a, {78399U, 0, 0U}, R"(\\.\DISPLAY1)", true,
         DisplayPathKind::Physical, 0U, true, 0, 0, 1920U, 1080U},
        {phys_b, {78399U, 0, 0U}, R"(\\.\DISPLAY1)", true,
         DisplayPathKind::Physical, 0U, true, 0, 0, 1920U, 1080U},
        {virt_native, {117527U, 0, 0U}, R"(\\.\DISPLAY5)", true,
         DisplayPathKind::Virtual, 1U, true, 1920, 0, 2000U, 1200U},
    };
    const std::vector<CcdLayoutRequest> reqs = {
        {false, {}, R"(\\.\DISPLAY1)", 1, 0, 0, true},
        {true, virt_native, R"(\\.\OLD_NAME)", 99, -2000, 0, false},
    };
    const auto plan = plan_ccd_monitor_layout(entries, reqs);
    CHECK(plan.ok);
    CHECK(plan.changed);
    CHECK(plan.source_updates.size() == 1U);
    CHECK(plan.source_updates[0].source_mode_index == 1U);
    CHECK(plan.source_updates[0].pos_x == -2000);
    CHECK(plan.source_updates[0].pos_y == 0);

    // Verify both cloned physical paths sharing source_mode_index 0 only emit
    // ONE source update when moved together.
    const std::vector<CcdLayoutRequest> clone_move = {
        {false, {}, R"(\\.\DISPLAY1)", 1, 100, 200, false},
        {false, {}, R"(\\.\DISPLAY1)", 2, 100, 200, false},
    };
    const auto clone_plan = plan_ccd_monitor_layout(entries, clone_move);
    CHECK(clone_plan.ok);
    CHECK(clone_plan.changed);
    CHECK(clone_plan.source_updates.size() == 1U);
    CHECK(clone_plan.source_updates[0].source_mode_index == 0U);
    CHECK(clone_plan.source_updates[0].pos_x == 100);
    CHECK(clone_plan.source_updates[0].pos_y == 200);

    // Conflicting shared source position is rejected.
    const std::vector<CcdLayoutRequest> clone_conflict = {
        {false, {}, R"(\\.\DISPLAY1)", 1, 100, 200, false},
        {false, {}, R"(\\.\DISPLAY1)", 2, 300, 400, false},
    };
    const auto conflict_plan = plan_ccd_monitor_layout(entries, clone_conflict);
    CHECK(!conflict_plan.ok);
    CHECK(!conflict_plan.changed);
    CHECK(conflict_plan.source_updates.empty());

    // Missing strict virtual target is rejected.
    const std::vector<CcdLayoutRequest> missing = {
        {true, {117527U, 0, 999U}, R"(\\.\DISPLAY5)", 99, 1920, 0, false},
    };
    const auto miss_plan = plan_ccd_monitor_layout(entries, missing);
    CHECK(!miss_plan.ok);
    CHECK(!miss_plan.changed);
    CHECK(miss_plan.item_results[0].status ==
          CcdLayoutItemStatus::ResolveFailed);

    // Verify target 117527:0/256 remains independently active after layout.
    const std::vector<DisplayPathState> pre = {
        {phys_a, 78399U, 0, 0U, true, true, DisplayPathKind::Physical, 0U, 0U,
         {true, 1920U, 1080U, 0, 0, true}},
        {phys_b, 78399U, 0, 0U, true, true, DisplayPathKind::Physical, 0U, 1U,
         {true, 1920U, 1080U, 0, 0, true}},
    };
    const std::vector<DisplayPathState> post = {
        {phys_a, 78399U, 0, 0U, true, true, DisplayPathKind::Physical, 0U, 0U,
         {true, 1920U, 1080U, 0, 0, true}},
        {phys_b, 78399U, 0, 0U, true, true, DisplayPathKind::Physical, 0U, 1U,
         {true, 1920U, 1080U, 0, 0, true}},
        {virt_native, 117527U, 0, 0U, true, true, DisplayPathKind::Virtual, 1U,
         2U, {true, 2000U, 1200U, -2000, 0, false}},
    };
    CHECK(verify_extended_topology_result(build_display_path_snapshot(pre),
                                          post, virt_native)
              .ok);
  }

  // P3 CCD virtual display mode pure planner
  {
    const DisplayPathAddress phys{78399U, 0, 1001U};
    const DisplayPathAddress virt{117527U, 0, 256U};
    const std::vector<CcdModePathInfo> mode_paths = {
        {phys, true, DisplayPathKind::Physical, 0U, 0U, true, 1920U, 1080U,
         60U, 1U, CcdRotation::Identity},
        {virt, true, DisplayPathKind::Virtual, 1U, 1U, true, 1280U, 720U, 60U,
         1U, CcdRotation::Identity},
    };
    // Landscape
    const auto land = plan_ccd_virtual_display_mode(mode_paths, virt, 2000,
                                                    1200, 60, false);
    CHECK(land.ok);
    CHECK(land.changed);
    CHECK(land.width == 2000U);
    CHECK(land.height == 1200U);
    CHECK(land.refresh_hz == 60U);
    CHECK(land.rotation == CcdRotation::Identity);
    CHECK(land.new_target_mode_index == kDisplayPathModeIndexInvalid);

    // Portrait swaps width/height and sets Rotate90 + INVALID target mode index
    const auto port = plan_ccd_virtual_display_mode(mode_paths, virt, 2000,
                                                    1200, 60, true);
    CHECK(port.ok);
    CHECK(port.changed);
    CHECK(port.width == 1200U);
    CHECK(port.height == 2000U);
    CHECK(port.rotation == CcdRotation::Rotate90);
    CHECK(port.new_target_mode_index == kDisplayPathModeIndexInvalid);

    // Unchanged mode
    const auto same = plan_ccd_virtual_display_mode(mode_paths, virt, 1280,
                                                    720, 60, false);
    CHECK(same.ok);
    CHECK(!same.changed);

    // Physical target is strictly rejected
    const auto rej = plan_ccd_virtual_display_mode(mode_paths, phys, 2000,
                                                   1200, 60, false);
    CHECK(!rej.ok);
    CHECK(rej.rejected_physical);
  }

  // P4 strict first-frame watchdog (updated for Phase D: 2.5s + 2.5s and
  // duplNull=true && duplLost>0 blind-spot fix + WGC active tracking)
  {
    StrictFirstFrameWatchdog wd;
    wd.arm(1000);
    CHECK(wd.evaluate(3499, true, true, 0) == StrictWatchdogAction::None);
    CHECK(wd.evaluate(3500, true, true, 0) ==
          StrictWatchdogAction::RecoverTopologyAndReopen);
    // Does not re-trigger recovery
    CHECK(wd.evaluate(4500, true, true, 0) == StrictWatchdogAction::None);
    CHECK(wd.evaluate(5999, true, true, 0) == StrictWatchdogAction::None);
    CHECK(wd.evaluate(6000, true, true, 0) ==
          StrictWatchdogAction::FailNoPresent);
    CHECK(wd.evaluate(10000, true, true, 0) == StrictWatchdogAction::None);

    // Frame arriving clears watchdog
    wd.arm(1000);
    CHECK(wd.evaluate(2000, true, true, 1) == StrictWatchdogAction::None);
    CHECK(wd.evaluate(6000, true, true, 1) == StrictWatchdogAction::None);

    // Truly invalid duplication (no lost events, no WGC) suppresses failure
    wd.arm(1000);
    CHECK(wd.evaluate(4000, true, false, 0, 0, false) ==
          StrictWatchdogAction::None);

    // Optimus MX130 regression: duplNull=true with duplLost>0 MUST advance timer
    wd.arm(1000);
    CHECK(wd.evaluate(3499, true, false, 0, 31, false) ==
          StrictWatchdogAction::None);
    CHECK(wd.evaluate(3500, true, false, 0, 31, false) ==
          StrictWatchdogAction::RecoverTopologyAndReopen);
    CHECK(wd.evaluate(5999, true, false, 0, 31, false) ==
          StrictWatchdogAction::None);
    CHECK(wd.evaluate(6000, true, false, 0, 31, false) ==
          StrictWatchdogAction::FailNoPresent);

    // WGC active with 0 frames also advances timer
    wd.arm(1000);
    CHECK(wd.evaluate(3500, true, false, 0, 0, true) ==
          StrictWatchdogAction::RecoverTopologyAndReopen);
    CHECK(wd.evaluate(6000, true, false, 0, 0, true) ==
          StrictWatchdogAction::FailNoPresent);
  }

  // Phase A-D: Escalation policy, acquire diagnostics, WGC strict guard, hints
  {
    // Strict mode: dxgi1 -(3 fatal)-> dxgi0 -(3 fatal)-> wgc (monotonic)
    DxgiCaptureEscalationPolicy p;
    p.reset(true, CaptureBackend::Dxgi1);
    CHECK(!p.duplicate_output1_disabled());
    CHECK(p.on_acquire_fatal_failure(0) == CaptureEscalationAction::None);
    CHECK(p.on_acquire_fatal_failure(0) == CaptureEscalationAction::None);
    CHECK(p.on_acquire_fatal_failure(0) ==
          CaptureEscalationAction::DowngradeToDxgi0AndRecreateDevice);
    CHECK(p.backend == CaptureBackend::Dxgi0);
    CHECK(p.duplicate_output1_disabled());
    CHECK(p.on_acquire_fatal_failure(0) == CaptureEscalationAction::None);
    CHECK(p.on_acquire_fatal_failure(0) == CaptureEscalationAction::None);
    CHECK(p.on_acquire_fatal_failure(0) ==
          CaptureEscalationAction::EscalateToWgc);
    CHECK(p.backend == CaptureBackend::Wgc);
    CHECK(p.on_acquire_fatal_failure(0) == CaptureEscalationAction::None);
    CHECK(p.on_wgc_unavailable() == CaptureEscalationAction::None);

    // Receiving a frame locks backend and suppresses future escalation
    p.reset(true, CaptureBackend::Dxgi1);
    p.on_frame_received();
    for (int i = 0; i < 10; ++i) {
      CHECK(p.on_acquire_fatal_failure(1) == CaptureEscalationAction::None);
      CHECK(p.on_acquire_fatal_failure(0) == CaptureEscalationAction::None);
    }
    CHECK(p.backend == CaptureBackend::Dxgi1);

    // Non-strict mirror mode: initial DXGI failure -> WGC -> GDI if unavailable
    p.reset(false, CaptureBackend::Dxgi1);
    CHECK(p.on_initial_duplication_failure() ==
          CaptureEscalationAction::EscalateToWgc);
    CHECK(p.backend == CaptureBackend::Wgc);
    CHECK(p.on_wgc_unavailable() == CaptureEscalationAction::FallbackToGdi);
    CHECK(p.backend == CaptureBackend::Gdi);

    // Strict mode: initial duplication failure never falls back to GDI
    p.reset(true, CaptureBackend::Dxgi1);
    CHECK(p.on_initial_duplication_failure() == CaptureEscalationAction::None);
    CHECK(p.backend == CaptureBackend::Dxgi1);

    // Acquire failure breakdown + formatting
    AcquireFailureCounts counts;
    counts.record(0x887A0026U);  // ACCESS_LOST
    counts.record(0x887A0001U);  // INVALID_CALL
    counts.record(0x80070005U);  // E_ACCESSDENIED
    counts.record(0x887A0027U);  // SESSION_DISCONNECTED -> other
    const std::string diag =
        format_acquire_diagnostics(CaptureBackend::Dxgi0, 0x887A0026U, counts);
    CHECK(diag ==
          "backend=dxgi0 lastAcquireHr=0x887A0026 acqFail{al=1,ic=1,ad=1,ot=1}");

    // Hybrid GPU hint appended only on repeated duplLost + non-primary adapter
    const std::string plain_hint = format_strict_no_present_hint(4, true);
    CHECK(plain_hint.find("节能") == std::string::npos);
    const std::string same_gpu_hint = format_strict_no_present_hint(10, false);
    CHECK(same_gpu_hint.find("节能") == std::string::npos);
    const std::string hybrid_hint = format_strict_no_present_hint(5, true);
    CHECK(hybrid_hint.find("节能") != std::string::npos);
    CHECK(hybrid_hint.find("扩展这些显示器") != std::string::npos);

    // WGC strict target guard
    const DisplayPathAddress target{5391273U, 0, 256U};
    MonitorInfo valid_virt;
    valid_virt.handle = 0x1234;
    valid_virt.name = R"(\\.\DISPLAY17)";
    valid_virt.is_virtual = true;
    valid_virt.independent_virtual_source = true;
    valid_virt.adapter_low = target.adapter_low;
    valid_virt.adapter_high = target.adapter_high;
    valid_virt.target_id = target.target_id;
    MonitorInfo phys;
    phys.handle = 0x9999;
    phys.name = R"(\\.\DISPLAY1)";
    phys.primary = true;
    phys.is_virtual = false;
    phys.adapter_low = 80230U;
    phys.target_id = 1U;
    CHECK(validate_strict_wgc_target({phys, valid_virt}, target, 0x1234,
                                     R"(\\.\display17)", false));
    // Closed item -> reject
    CHECK(!validate_strict_wgc_target({phys, valid_virt}, target, 0x1234,
                                      R"(\\.\DISPLAY17)", true));
    // Missing target -> reject
    CHECK(!validate_strict_wgc_target({phys}, target, 0x1234,
                                      R"(\\.\DISPLAY17)", false));
    // Handle drifted -> reject
    CHECK(!validate_strict_wgc_target({phys, valid_virt}, target, 0x5678,
                                      R"(\\.\DISPLAY17)", false));
    // Non-independent (cloned) -> reject
    MonitorInfo cloned_virt = valid_virt;
    cloned_virt.independent_virtual_source = false;
    CHECK(!validate_strict_wgc_target({phys, cloned_virt}, target, 0x1234,
                                      R"(\\.\DISPLAY17)", false));
    // Device name mismatch -> reject
    CHECK(!validate_strict_wgc_target({phys, valid_virt}, target, 0x1234,
                                      R"(\\.\DISPLAY1)", false));
    // Non-strict mode always allowed
    CHECK(validate_strict_wgc_target({phys}, std::nullopt, 0x9999,
                                     R"(\\.\DISPLAY1)", false));
  }

  // P5 mid-stream async MFT stall watchdog (3-tier recovery + bounded fail)
  {
    AsyncMftStallWatchdog mft;
    mft.reset(0, 0);
    // Normal streaming up to frame 135 (matches user report #4)
    mft.on_output(14500, 135);
    CHECK(mft.evaluate(16499, true, 135) == AsyncMftStallAction::None);
    // Idle (no pending/in-flight) never triggers
    CHECK(mft.evaluate(20000, false, 135) == AsyncMftStallAction::None);
    // Pending input with 2s stall triggers step 1 -> step 2 -> step 3 -> fail
    CHECK(mft.evaluate(16500, true, 135) ==
          AsyncMftStallAction::ForceKeyframeAndRecreate);
    CHECK(mft.evaluate(18499, true, 135) == AsyncMftStallAction::None);
    CHECK(mft.evaluate(18500, true, 135) ==
          AsyncMftStallAction::FallbackToSyncMft);
    CHECK(mft.evaluate(20500, true, 135) ==
          AsyncMftStallAction::FallbackToSoftwareEncoder);
    CHECK(mft.evaluate(22500, true, 135) ==
          AsyncMftStallAction::FailEncoderStalled);
    // Bounded: never loops again
    CHECK(mft.evaluate(30000, true, 135) == AsyncMftStallAction::None);
  }
}

void test_windows_update_scheduler_skip_and_notifications() {
  using deskmate::windows::SettingsStore;
  using deskmate::windows::UpdateCheckScheduler;
  using deskmate::windows::UpdatePhase;
  using deskmate::windows::UpdateUiState;
  using deskmate::windows::format_update_last_checked_text;
  using deskmate::windows::kUpdateMinThrottleIntervalSeconds;
  using deskmate::windows::kUpdatePeriodicIntervalSeconds;
  using deskmate::windows::kUpdateStartupDelaySeconds;
  using deskmate::windows::should_emit_update_notification;
  using deskmate::windows::should_suppress_update_for_skip;

  // 1. Constants match aligned spec: 4s startup, 2h periodic, 30m throttle.
  CHECK(kUpdateStartupDelaySeconds == 4);
  CHECK(kUpdatePeriodicIntervalSeconds == 7200);
  CHECK(kUpdateMinThrottleIntervalSeconds == 1800);

  // 2. Startup delay and 2h periodic schedule.
  {
    UpdateCheckScheduler s;
    s.reset(1000);
    CHECK(!s.is_due(1000));
    CHECK(!s.is_due(1003));
    CHECK(s.next_wait_seconds(1000) == 4);
    CHECK(s.is_due(1004));
    // Startup pending blocks premature wake/window-shown checks before 4s.
    CHECK(!s.should_check_on_wake(1001));
    CHECK(!s.should_check_on_window_shown(1002));
    CHECK(s.should_check_on_wake(1004));

    s.record_attempt(1004);
    s.record_result(/*manual=*/false, /*succeeded=*/true, 1005);
    CHECK(s.retry_count() == 0);
    CHECK(s.next_check_s() == 1005 + 7200);
    CHECK(!s.is_due(1005 + 7199));
    CHECK(s.is_due(1005 + 7200));
  }

  // 3. 30m throttle on system resume & window reopen (plus disabled & negative delta).
  {
    UpdateCheckScheduler s;
    s.reset(0);
    s.record_attempt(1000);
    s.record_result(/*manual=*/false, /*succeeded=*/true, 1000);
    CHECK(!s.should_check_on_wake(999));
    CHECK(!s.should_check_on_wake(1000 + 1799));
    CHECK(!s.should_check_on_window_shown(1000 + 1799));
    CHECK(s.should_check_on_wake(1000 + 1800));
    CHECK(s.should_check_on_window_shown(1000 + 1800));

    // Disabling auto-check suppresses scheduled & wake/reopen checks.
    s.set_auto_check_enabled(false, 1000 + 2000);
    CHECK(s.next_wait_seconds(1000 + 2000) == -1);
    CHECK(!s.is_due(1000 + 10000));
    CHECK(!s.should_check_on_wake(1000 + 10000));
    CHECK(!s.should_check_on_window_shown(1000 + 10000));

    // Re-enabling after >=30m makes check immediately due; within 30m throttles.
    s.set_auto_check_enabled(true, 1000 + 1200);
    CHECK(s.next_wait_seconds(1000 + 1200) == 600);
    s.set_auto_check_enabled(false, 1000 + 1200);
    s.set_auto_check_enabled(true, 1000 + 2000);
    CHECK(s.next_wait_seconds(1000 + 2000) == 0);
    CHECK(s.is_due(1000 + 2000));
  }

  // 4. Exponential retry backoff: 30s -> 120s -> 600s (max 3 retries), then 2h periodic.
  {
    UpdateCheckScheduler s;
    s.reset(0);
    s.record_result(false, false, 100);
    CHECK(s.retry_count() == 1);
    CHECK(s.next_check_s() == 130);

    s.record_result(false, false, 130);
    CHECK(s.retry_count() == 2);
    CHECK(s.next_check_s() == 250);

    s.record_result(false, false, 250);
    CHECK(s.retry_count() == 3);
    CHECK(s.next_check_s() == 850);

    // 4th consecutive failure exhausts retries -> returns to 2h periodic and resets counter.
    s.record_result(false, false, 850);
    CHECK(s.retry_count() == 0);
    CHECK(s.next_check_s() == 850 + 7200);

    // Success resets retry count mid-backoff.
    s.record_result(false, false, 10000);
    CHECK(s.retry_count() == 1);
    CHECK(s.next_check_s() == 10030);
    s.record_result(false, true, 10030);
    CHECK(s.retry_count() == 0);
    CHECK(s.next_check_s() == 10030 + 7200);

    // Manual check (even if failing) resets retry count and schedules 2h periodic.
    s.record_result(false, false, 20000);
    CHECK(s.retry_count() == 1);
    s.record_result(true, false, 20010);
    CHECK(s.retry_count() == 0);
    CHECK(s.next_check_s() == 20010 + 7200);
  }

  // 5. Skip-version persistence round-trip & backwards-compatible load.
  {
    const auto dir = std::filesystem::temp_directory_path() /
                     "deskmate-update-prefs-test";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);
    const auto path = (dir / "settings.json").string();

    // Legacy file without new keys loads cleanly with empty defaults.
    {
      std::ofstream out(path, std::ios::binary);
      out << "{\"auto_check_updates\": true, \"update_mirror_prefix\": \"\"}\n";
    }
    {
      SettingsStore legacy(path);
      CHECK(legacy.prefs().auto_check_updates);
      CHECK(legacy.prefs().skipped_update_version.empty());
      CHECK(legacy.prefs().last_notified_update_version.empty());
      legacy.prefs().skipped_update_version = "2.4.0";
      legacy.prefs().last_notified_update_version = "2.4.0";
      CHECK(legacy.save());
    }
    {
      SettingsStore reloaded(path);
      CHECK(reloaded.prefs().skipped_update_version == "2.4.0");
      CHECK(reloaded.prefs().last_notified_update_version == "2.4.0");
    }
    std::filesystem::remove_all(dir, ec);
  }

  // 6. Skip suppression on auto check, visibility on manual, auto-clear on newer version.
  {
    CHECK(should_suppress_update_for_skip("2.4.0", "2.4.0", false));
    CHECK(should_suppress_update_for_skip("2.3.9", "2.4.0", false));
    CHECK(!should_suppress_update_for_skip("2.4.1", "2.4.0", false));
    CHECK(!should_suppress_update_for_skip("2.4.0", "2.4.0", true));
    CHECK(!should_suppress_update_for_skip("2.4.0", "", false));
  }

  // 7. UpdateUiState::has_visible_update() and one-shot notification dedup.
  {
    UpdateUiState u;
    u.phase = UpdatePhase::Idle;
    CHECK(!u.has_visible_update());
    CHECK(!should_emit_update_notification(u, ""));

    u.phase = UpdatePhase::Available;
    u.available_version = "2.4.0";
    u.is_skipped = false;
    CHECK(u.has_visible_update());
    CHECK(should_emit_update_notification(u, ""));
    CHECK(should_emit_update_notification(u, "2.3.9"));
    CHECK(!should_emit_update_notification(u, "2.4.0"));
    CHECK(!should_emit_update_notification(u, "2.5.0"));

    u.is_skipped = true;
    CHECK(!u.has_visible_update());
    CHECK(!should_emit_update_notification(u, ""));

    u.is_skipped = false;
    u.phase = UpdatePhase::Downloading;
    CHECK(u.has_visible_update());
    CHECK(!should_emit_update_notification(u, ""));
    u.phase = UpdatePhase::Verifying;
    CHECK(u.has_visible_update());
    u.phase = UpdatePhase::Installing;
    CHECK(u.has_visible_update());
    u.phase = UpdatePhase::UpToDate;
    CHECK(!u.has_visible_update());
    u.phase = UpdatePhase::Failed;
    CHECK(!u.has_visible_update());
  }

  // 8. format_update_last_checked_text.
  {
    CHECK(format_update_last_checked_text(0, 1000).empty());
    CHECK(format_update_last_checked_text(1000, 1020) == "上次检查：刚刚");
    CHECK(format_update_last_checked_text(1000, 1000 + 300) ==
          "上次检查：5 分钟前");
    CHECK(format_update_last_checked_text(1000, 1000 + 7200) ==
          "上次检查：2 小时前");
    CHECK(format_update_last_checked_text(1000, 1000 + 172800) ==
          "上次检查：2 天前");
  }
}

void test_audio_capture_5ms_packetizer_and_resampler() {
  using deskmate::windows::AudioCapture;
  using deskmate::windows::PcmConverterAndPacketizer;
  using deskmate::windows::PcmSampleEncoding;

  static_assert(AudioCapture::kSampleRateHz == 48000U);
  static_assert(AudioCapture::kChannels == 2U);
  static_assert(AudioCapture::kFrameSamplesPerChannel == 240U);
  static_assert(AudioCapture::kFrameBytes == 960U);

  auto read_s16 = [](const std::vector<std::uint8_t>& bytes,
                     std::size_t idx) -> std::int16_t {
    const std::uint16_t u =
        static_cast<std::uint16_t>(bytes[idx * 2]) |
        static_cast<std::uint16_t>(static_cast<std::uint16_t>(bytes[idx * 2 + 1]) << 8U);
    return static_cast<std::int16_t>(u);
  };

  // 1. 48 kHz stereo S16LE fast-path: exact 5 ms (240 frame / 960 B) chunks
  // and sample continuity across split pushes.
  {
    PcmConverterAndPacketizer pkt;
    pkt.reset(48000, 2, PcmSampleEncoding::Int16, 2);

    std::vector<std::vector<std::uint8_t>> packets;
    auto cb = [&](const std::uint8_t* data, std::size_t size, std::uint64_t pts) {
      CHECK(pts > 0U);
      packets.emplace_back(data, data + size);
    };

    std::vector<std::uint8_t> pcm(600U * 4U);
    for (std::uint32_t i = 0; i < 600U; ++i) {
      const std::int16_t l = static_cast<std::int16_t>(i * 10U - 3000);
      const std::int16_t r = static_cast<std::int16_t>(3000 - i * 10U);
      std::memcpy(&pcm[i * 4U], &l, 2);
      std::memcpy(&pcm[i * 4U + 2U], &r, 2);
    }

    pkt.push(pcm.data(), 600U, false, cb);
    CHECK(packets.size() == 2U);
    CHECK(packets[0].size() == 960U);
    CHECK(packets[1].size() == 960U);
    CHECK(pkt.buffered_bytes() == 120U * 4U);

    // Push remaining 120 frames to complete the 3rd 5 ms packet.
    std::vector<std::uint8_t> tail(120U * 4U);
    for (std::uint32_t i = 0; i < 120U; ++i) {
      const std::uint32_t idx = 600U + i;
      const std::int16_t l = static_cast<std::int16_t>(idx * 10U - 3000);
      const std::int16_t r = static_cast<std::int16_t>(3000 - idx * 10U);
      std::memcpy(&tail[i * 4U], &l, 2);
      std::memcpy(&tail[i * 4U + 2U], &r, 2);
    }
    pkt.push(tail.data(), 120U, false, cb);
    CHECK(packets.size() == 3U);
    CHECK(packets[2].size() == 960U);
    CHECK(pkt.buffered_bytes() == 0U);

    for (std::uint32_t i = 0; i < 720U; ++i) {
      const auto& p = packets[i / 240U];
      const std::size_t off = (i % 240U) * 2U;
      CHECK(read_s16(p, off) == static_cast<std::int16_t>(i * 10U - 3000));
      CHECK(read_s16(p, off + 1U) == static_cast<std::int16_t>(3000 - i * 10U));
    }
  }

  // 2. 48 kHz Float32 conversion with clamping + silence injection.
  {
    PcmConverterAndPacketizer pkt;
    pkt.reset(48000, 2, PcmSampleEncoding::Float32, 4);

    std::vector<std::vector<std::uint8_t>> packets;
    auto cb = [&](const std::uint8_t* data, std::size_t size, std::uint64_t) {
      packets.emplace_back(data, data + size);
    };

    std::vector<float> floats(240U * 2U);
    for (std::size_t i = 0; i < 240U; ++i) {
      floats[i * 2U] = (i == 0) ? 1.5F : ((i == 1) ? -1.5F : 0.5F);
      floats[i * 2U + 1U] = -0.25F;
    }
    pkt.push(reinterpret_cast<const std::uint8_t*>(floats.data()), 240U, false, cb);
    CHECK(packets.size() == 1U);
    CHECK(packets[0].size() == 960U);
    CHECK(read_s16(packets[0], 0U) == 32767);
    CHECK(read_s16(packets[0], 2U) == -32767);
    CHECK(std::abs(read_s16(packets[0], 4U) - 16384) <= 1);
    CHECK(std::abs(read_s16(packets[0], 1U) - (-8192)) <= 1);

    // Silence packet must emit exact zeros.
    pkt.push(reinterpret_cast<const std::uint8_t*>(floats.data()), 240U, true, cb);
    CHECK(packets.size() == 2U);
    CHECK(packets[1].size() == 960U);
    for (std::uint8_t b : packets[1]) {
      CHECK(b == 0U);
    }
  }

  // 3. 44.1 kHz stereo Float32 linear resampling across multiple input blocks.
  {
    PcmConverterAndPacketizer pkt;
    pkt.reset(44100, 2, PcmSampleEncoding::Float32, 4);

    std::vector<std::vector<std::uint8_t>> packets;
    auto cb = [&](const std::uint8_t* data, std::size_t size, std::uint64_t) {
      packets.emplace_back(data, data + size);
    };

    // Feed 10 blocks of 441 frames (100 ms total) of a continuous linear ramp
    // so we can verify both exact packet count/size and sample continuity.
    constexpr std::uint32_t kBlocks = 10U;
    constexpr std::uint32_t kBlockFrames = 441U;
    constexpr double kTotalInputFrames = static_cast<double>(kBlocks * kBlockFrames);
    for (std::uint32_t b = 0; b < kBlocks; ++b) {
      std::vector<float> block(kBlockFrames * 2U);
      for (std::uint32_t i = 0; i < kBlockFrames; ++i) {
        const double global_idx = static_cast<double>(b * kBlockFrames + i);
        const float ramp = static_cast<float>(global_idx / kTotalInputFrames);
        block[i * 2U] = ramp;
        block[i * 2U + 1U] = -ramp;
      }
      pkt.push(reinterpret_cast<const std::uint8_t*>(block.data()), kBlockFrames,
               false, cb);
    }

    // 100 ms @ 48 kHz = 4800 frames = 20 packets of 240 frames (allow +/- 1
    // frame rounding edge leaving 19 or 20 full packets).
    CHECK(packets.size() == 20U || packets.size() == 19U);
    std::int16_t prev_l = -1;
    std::int16_t prev_r = 1;
    for (const auto& p : packets) {
      CHECK(p.size() == 960U);
      for (std::size_t i = 0; i < 240U; ++i) {
        const std::int16_t l = read_s16(p, i * 2U);
        const std::int16_t r = read_s16(p, i * 2U + 1U);
        CHECK(l >= prev_l);
        CHECK(r <= prev_r);
        CHECK(std::abs(l + r) <= 1);
        if (prev_l >= 0) {
          // Each 48 kHz step advances the ramp by ~7 samples; ensure no jump.
          CHECK((l - prev_l) <= 32);
        }
        prev_l = l;
        prev_r = r;
      }
    }

    // reset() discards partial packet buffer cleanly.
    pkt.reset(48000, 2, PcmSampleEncoding::Int16, 2);
    CHECK(pkt.buffered_bytes() == 0U);
  }
}

void test_session_link_audio_flush_and_pending_encrypted_tx() {
  using namespace deskmate::protocol;
  using namespace deskmate::windows;

  struct DuplexState {
    std::mutex mutex;
    std::vector<std::uint8_t> host_to_client_raw;
    std::vector<std::uint8_t> client_to_host_raw;
    std::vector<std::uint8_t> wire_packet_types;
    bool block_host_writes{false};
    int flush_calls{0};
    int max_bytes_per_write{0};
  };
  auto state = std::make_shared<DuplexState>();

  class HostInnerPipe final : public ByteIo {
   public:
    explicit HostInnerPipe(std::shared_ptr<DuplexState> s)
        : state_(std::move(s)) {}
    IoResult read(std::span<std::uint8_t> dst) override {
      std::lock_guard lock(state_->mutex);
      if (state_->client_to_host_raw.empty()) {
        return {IoStatus::WouldBlock, 0};
      }
      const std::size_t n =
          std::min(dst.size(), state_->client_to_host_raw.size());
      std::memcpy(dst.data(), state_->client_to_host_raw.data(), n);
      state_->client_to_host_raw.erase(
          state_->client_to_host_raw.begin(),
          state_->client_to_host_raw.begin() + static_cast<std::ptrdiff_t>(n));
      return {IoStatus::Ok, n};
    }
    IoResult write(std::span<const std::uint8_t> src) override {
      std::lock_guard lock(state_->mutex);
      if (state_->block_host_writes) {
        return {IoStatus::WouldBlock, 0};
      }
      const std::size_t n =
          state_->max_bytes_per_write > 0
              ? std::min<std::size_t>(
                    src.size(), static_cast<std::size_t>(
                                    state_->max_bytes_per_write))
              : src.size();
      state_->host_to_client_raw.insert(state_->host_to_client_raw.end(),
                                        src.data(), src.data() + n);
      return {IoStatus::Ok, n};
    }

   private:
    std::shared_ptr<DuplexState> state_;
  };

  class ClientInnerPipe final : public ByteIo {
   public:
    explicit ClientInnerPipe(std::shared_ptr<DuplexState> s)
        : state_(std::move(s)) {}
    IoResult read(std::span<std::uint8_t> dst) override {
      std::lock_guard lock(state_->mutex);
      if (state_->host_to_client_raw.empty()) {
        return {IoStatus::WouldBlock, 0};
      }
      const std::size_t n =
          std::min(dst.size(), state_->host_to_client_raw.size());
      std::memcpy(dst.data(), state_->host_to_client_raw.data(), n);
      state_->host_to_client_raw.erase(
          state_->host_to_client_raw.begin(),
          state_->host_to_client_raw.begin() + static_cast<std::ptrdiff_t>(n));
      return {IoStatus::Ok, n};
    }
    IoResult write(std::span<const std::uint8_t> src) override {
      std::lock_guard lock(state_->mutex);
      state_->client_to_host_raw.insert(state_->client_to_host_raw.end(),
                                        src.begin(), src.end());
      return {IoStatus::Ok, src.size()};
    }

   private:
    std::shared_ptr<DuplexState> state_;
  };

  class RecordingEncryptedTransport final : public LinkTransport,
                                            public EncryptedTxTransport {
   public:
    RecordingEncryptedTransport(
        std::shared_ptr<DuplexState> s,
        std::array<std::uint8_t, deskmate::lan::kAeadKeySize> tx_key,
        std::array<std::uint8_t, deskmate::lan::kAeadKeySize> rx_key,
        std::uint32_t nonce)
        : state_(std::move(s)),
          inner_(state_),
          enc_(inner_, tx_key, rx_key, nonce) {}

    IoResult read(std::span<std::uint8_t> dst) override {
      const auto res = enc_.read(dst);
      pending_tx_.store(enc_.has_pending_tx(), std::memory_order_release);
      return res;
    }
    IoResult write(std::span<const std::uint8_t> src) override {
      if (src.size() >= kWireHeaderSize) {
        std::lock_guard lock(state_->mutex);
        state_->wire_packet_types.push_back(src[3]);
      }
      const auto res = enc_.write(src);
      const bool pending = enc_.has_pending_tx();
      pending_tx_.store(pending, std::memory_order_release);
      if (res.status == IoStatus::WouldBlock || pending) {
        write_blocked_.store(true, std::memory_order_release);
      }
      return res;
    }
    IoResult write_with_completion(
        std::span<const std::uint8_t> src,
        std::function<void(WriteCompletion)> on_complete) override {
      if (src.size() >= kWireHeaderSize) {
        std::lock_guard lock(state_->mutex);
        state_->wire_packet_types.push_back(src[3]);
      }
      const auto res = enc_.write_with_completion(src, std::move(on_complete));
      const bool pending = enc_.has_pending_tx();
      pending_tx_.store(pending, std::memory_order_release);
      if (res.status == IoStatus::WouldBlock || pending) {
        write_blocked_.store(true, std::memory_order_release);
      }
      return res;
    }
    [[nodiscard]] bool alive() const override { return !enc_.failed(); }
    [[nodiscard]] bool consume_write_blocked() noexcept override {
      return write_blocked_.exchange(false, std::memory_order_acq_rel);
    }
    [[nodiscard]] bool has_pending_encrypted_tx() const noexcept override {
      return pending_tx_.load(std::memory_order_acquire);
    }
    IoStatus flush_pending_encrypted_tx() override {
      {
        std::lock_guard lock(state_->mutex);
        ++state_->flush_calls;
      }
      const auto st = enc_.flush_pending_tx();
      const bool pending = enc_.has_pending_tx();
      pending_tx_.store(pending, std::memory_order_release);
      if (st == IoStatus::WouldBlock || pending) {
        write_blocked_.store(true, std::memory_order_release);
      }
      return st;
    }

   private:
    std::shared_ptr<DuplexState> state_;
    HostInnerPipe inner_;
    deskmate::lan::EncryptedByteIo enc_;
    std::atomic<bool> pending_tx_{false};
    std::atomic<bool> write_blocked_{false};
  };

  std::array<std::uint8_t, deskmate::lan::kAeadKeySize> k_h2c{};
  std::array<std::uint8_t, deskmate::lan::kAeadKeySize> k_c2h{};
  k_h2c.fill(0x11);
  k_c2h.fill(0x22);
  constexpr std::uint32_t kNonce = 0x12345678U;

  deskmate::platform::AoaIdentity id;
  id.product = "AudioTestPad";
  id.port_path = "3:4";
  SessionLink host_link(
      std::make_unique<RecordingEncryptedTransport>(state, k_h2c, k_c2h,
                                                    kNonce),
      id, 42U, 0xCAFEBABEU, 1U, 1920, 1200, 60, false, true);

  ClientInnerPipe client_inner(state);
  deskmate::lan::EncryptedByteIo client_enc(client_inner, k_c2h, k_h2c, kNonce);
  DeviceSessionConfig dev_cfg{};
  dev_cfg.session_nonce = 999U;
  dev_cfg.client_platform = ClientPlatform::Android;
  dev_cfg.capabilities.resolutions = {{1920, 1200, 60}};
  dev_cfg.capabilities.encoders = {VideoEncoder::H264};
  dev_cfg.capabilities.pixel_formats = {PixelFormat::Nv12};
  ManualClock clock;
  DeviceSession client_session(client_enc, clock, dev_cfg, nullptr);
  client_session.start();

  for (int i = 0; i < 30; ++i) {
    host_link.pump();
    client_session.pump();
    clock.advance_ns(5'000'000ULL);
  }
  CHECK(host_link.state() == SessionState::Streaming);
  // Prime with an initial IDR so subsequent P-frames are accepted.
  host_link.submit_video(
      std::vector<std::uint8_t>{0x00, 0x00, 0x00, 0x01, 0x65, 0x88}, 1000U,
      true);
  for (int i = 0; i < 5; ++i) {
    host_link.pump();
    client_session.pump();
  }
  CHECK(client_session.state() == SessionState::Streaming);

  // 1. Verify audio is flushed strictly ahead of video in the same pump().
  {
    std::lock_guard lock(state->mutex);
    state->wire_packet_types.clear();
  }
  std::vector<std::uint8_t> pcm_chunk(960U, 0x5A);
  host_link.submit_audio(pcm_chunk, 2000U);
  host_link.submit_video(
      std::vector<std::uint8_t>{0x00, 0x00, 0x00, 0x01, 0x41, 0x9A}, 2001U,
      false);
  host_link.pump();
  {
    std::lock_guard lock(state->mutex);
    const auto audio_type = static_cast<std::uint8_t>(MessageType::Audio);
    const auto video_type = static_cast<std::uint8_t>(MessageType::Video);
    std::size_t first_audio = state->wire_packet_types.size();
    std::size_t first_video = state->wire_packet_types.size();
    for (std::size_t i = 0; i < state->wire_packet_types.size(); ++i) {
      if (first_audio == state->wire_packet_types.size() &&
          state->wire_packet_types[i] == audio_type) {
        first_audio = i;
      }
      if (first_video == state->wire_packet_types.size() &&
          state->wire_packet_types[i] == video_type) {
        first_video = i;
      }
    }
    CHECK(first_audio < state->wire_packet_types.size());
    CHECK(first_video < state->wire_packet_types.size());
    CHECK(first_audio < first_video);
  }
  // Drain client side before next sub-test.
  for (int i = 0; i < 5; ++i) {
    client_session.pump();
  }
  (void)client_session.take_audio_frames();

  // 2. Verify kMaxPendingAudioFrames == 6 drop-oldest cap behavior.
  for (std::uint8_t marker = 1; marker <= 8; ++marker) {
    std::vector<std::uint8_t> tagged_pcm(960U, marker);
    host_link.submit_audio(std::move(tagged_pcm),
                           3000U + static_cast<std::uint64_t>(marker) * 5000U);
  }
  std::vector<ReceivedAudioFrame> received_audio;
  for (int i = 0; i < 10; ++i) {
    host_link.pump();
    client_session.pump();
    auto chunk = client_session.take_audio_frames();
    for (auto& f : chunk) {
      received_audio.push_back(std::move(f));
    }
  }
  CHECK(received_audio.size() == 6U);
  for (std::size_t i = 0; i < 6U; ++i) {
    const std::uint8_t expected = static_cast<std::uint8_t>(i + 3U);
    CHECK(received_audio[i].frame.data.size() == 960U);
    CHECK(received_audio[i].frame.data[0] == expected);
  }

  // 3. Verify SessionLink::has_pending_output() stays true while
  //    EncryptedByteIo holds buffered ciphertext and clears once flushed.
  {
    std::lock_guard lock(state->mutex);
    state->block_host_writes = true;
    state->flush_calls = 0;
  }
  host_link.submit_audio(std::vector<std::uint8_t>(960U, 0x7E), 50000U);
  host_link.pump();
  CHECK(host_link.has_pending_output());
  CHECK(host_link.consume_write_blocked());

  // Unblock underlying TCP pipe and pump again -> flushed cleanly!
  {
    std::lock_guard lock(state->mutex);
    state->block_host_writes = false;
  }
  host_link.pump();
  CHECK(!host_link.has_pending_output());
  {
    std::lock_guard lock(state->mutex);
    CHECK(state->flush_calls >= 2);
  }
  client_session.pump();
  auto flushed_audio = client_session.take_audio_frames();
  CHECK(flushed_audio.size() == 1U);
  CHECK(flushed_audio[0].frame.data[0] == 0x7E);

  host_link.stop();
}

void test_topology_sort_strict_weak_ordering_all_permutations() {
  using deskmate::windows::sort_topology_displays;
  using deskmate::windows::TopologyDisplayItem;

  auto make_item = [](std::uint32_t id, double x, double y, bool primary) {
    TopologyDisplayItem item;
    item.id = id;
    item.x = x;
    item.y = y;
    item.width = 1920;
    item.height = 1080;
    item.is_primary = primary;
    return item;
  };

  auto extract_ids = [](const std::vector<TopologyDisplayItem>& items) {
    std::vector<std::uint32_t> ids;
    ids.reserve(items.size());
    for (const auto& item : items) {
      ids.push_back(item.id);
    }
    return ids;
  };

  // Regression: A(0,2160), B(6,1080), C(12,0) previously violated strict weak
  // ordering under pairwise |a.x - b.x| <= 8. Every one of the 3! = 6 input
  // permutations must yield the exact same deterministic order: [B, A, C].
  {
    std::vector<TopologyDisplayItem> items = {
        make_item(1, 0.0, 2160.0, false),
        make_item(2, 6.0, 1080.0, false),
        make_item(3, 12.0, 0.0, false),
    };
    std::sort(items.begin(), items.end(),
              [](const auto& a, const auto& b) { return a.id < b.id; });
    std::size_t perm_count = 0;
    const std::vector<std::uint32_t> expected{2, 1, 3};
    do {
      auto copy = items;
      sort_topology_displays(copy);
      CHECK(extract_ids(copy) == expected);
      ++perm_count;
    } while (std::next_permutation(
        items.begin(), items.end(),
        [](const auto& a, const auto& b) { return a.id < b.id; }));
    CHECK(perm_count == 6);
  }

  // 4-monitor layout (primary + 3 chained non-primary displays within 8px
  // pairwise spacing): all 4! = 24 permutations must produce [primary, B, A, C].
  {
    std::vector<TopologyDisplayItem> items = {
        make_item(10, 0.0, 2160.0, false),
        make_item(20, 6.0, 1080.0, false),
        make_item(30, 12.0, 0.0, false),
        make_item(40, 2000.0, 0.0, true),
    };
    std::sort(items.begin(), items.end(),
              [](const auto& a, const auto& b) { return a.id < b.id; });
    std::size_t perm_count = 0;
    const std::vector<std::uint32_t> expected{40, 20, 10, 30};
    do {
      auto copy = items;
      sort_topology_displays(copy);
      CHECK(extract_ids(copy) == expected);
      ++perm_count;
    } while (std::next_permutation(
        items.begin(), items.end(),
        [](const auto& a, const auto& b) { return a.id < b.id; }));
    CHECK(perm_count == 24);
  }
}

#ifndef _WIN32
void test_concurrent_mic_start_preemption_single_owner() {
  using namespace deskmate::windows;
  using namespace deskmate::protocol;

  class RecordingMicSession final : public LinkSession {
   public:
    explicit RecordingMicSession(std::uint64_t id) : id_(id) {}
    std::uint64_t id() const override { return id_; }
    const deskmate::platform::AoaIdentity& identity() const override {
      return identity_;
    }
    SessionState state() const override { return SessionState::Streaming; }
    std::string negotiated_summary() const override { return {}; }
    LinkStats stats() const override { return {}; }
    void submit_video(std::vector<std::uint8_t>, std::uint64_t, bool) override {}
    std::vector<InputEvent> take_input() override { return {}; }
    std::uint32_t take_keyframe_request() override { return 0; }
    bool capture_requested() const override { return true; }
    bool input_requested() const override { return true; }
    std::optional<StreamProfile> negotiated_profile() const override {
      return std::nullopt;
    }
    WorkMode work_mode() const override { return WorkMode::ExtendedDisplay; }
    void pump() override {}
    void stop() override {}
    bool send_mic_control(MicControlMessage msg) override {
      std::lock_guard lock(mu_);
      sent_.push_back(msg);
      return true;
    }

    std::vector<MicControlMessage> take_sent() {
      std::lock_guard lock(mu_);
      std::vector<MicControlMessage> out;
      out.swap(sent_);
      return out;
    }

   private:
    std::uint64_t id_{0};
    deskmate::platform::AoaIdentity identity_;
    std::mutex mu_;
    std::vector<MicControlMessage> sent_;
  };

  HostController controller;
  constexpr std::size_t kDeviceCount = 4;
  std::vector<std::shared_ptr<HostControllerDisplayTestAccess::Channel>>
      channels;
  std::vector<std::shared_ptr<RecordingMicSession>> sessions;
  for (std::size_t i = 0; i < kDeviceCount; ++i) {
    auto ch = std::make_shared<HostControllerDisplayTestAccess::Channel>();
    ch->link_id = static_cast<std::uint64_t>(i + 1);
    auto sess = std::make_shared<RecordingMicSession>(ch->link_id);
    ch->session = sess;
    HostControllerDisplayTestAccess::add(controller, ch);
    channels.push_back(ch);
    sessions.push_back(sess);
  }

  std::uint64_t prev_gen =
      HostControllerDisplayTestAccess::mic_owner_gen(controller);
  for (int round = 0; round < 50; ++round) {
    std::mutex start_mu;
    std::condition_variable start_cv;
    bool go = false;
    std::vector<std::thread> racers;
    std::vector<HostControllerDisplayTestAccess::MicAcquireResult> results(
        kDeviceCount);

    for (std::size_t i = 0; i < kDeviceCount; ++i) {
      racers.emplace_back([&, i] {
        MicControlMessage ack{};
        ack.command = MicControlCommand::StatusReport;
        ack.flags = kMicControlFlagAck;
        ack.channels = kDefaultMicChannels;
        ack.sample_rate_hz = kDefaultMicSampleRateHz;
        {
          std::unique_lock lk(start_mu);
          start_cv.wait(lk, [&] { return go; });
        }
        results[i] = HostControllerDisplayTestAccess::acquire_mic(
            controller, channels[i], ack);
      });
    }
    {
      std::lock_guard lk(start_mu);
      go = true;
    }
    start_cv.notify_all();
    for (auto& t : racers) {
      t.join();
    }

    const std::uint64_t active_id =
        HostControllerDisplayTestAccess::active_mic_link_id(controller);
    const std::uint64_t cur_gen =
        HostControllerDisplayTestAccess::mic_owner_gen(controller);
    CHECK(active_id >= 1 && active_id <= kDeviceCount);
    CHECK(cur_gen == prev_gen + kDeviceCount);
    prev_gen = cur_gen;

    int enabled_count = 0;
    for (std::size_t i = 0; i < kDeviceCount; ++i) {
      CHECK(results[i].acquired);
      const bool enabled = channels[i]->mic_enabled.load(std::memory_order_acquire);
      if (enabled) {
        ++enabled_count;
        CHECK(channels[i]->link_id == active_id);
        CHECK(HostControllerDisplayTestAccess::is_mic_owner_current(
            controller, channels[i]->link_id, results[i].generation));
      } else {
        CHECK(channels[i]->link_id != active_id);
        CHECK(!HostControllerDisplayTestAccess::is_mic_owner_current(
            controller, channels[i]->link_id, results[i].generation));
      }

      const auto sent = sessions[i]->take_sent();
      CHECK(!sent.empty());
      if (channels[i]->link_id == active_id) {
        CHECK(sent.back().command == MicControlCommand::StatusReport);
        CHECK((sent.back().flags & kMicControlFlagAck) != 0);
      } else {
        // Any preempted device that received an Ack must end with Stop.
        CHECK(sent.back().command == MicControlCommand::Stop);
      }
    }
    CHECK(enabled_count == 1);

    // Clear ownership cleanly before next round so initial claim is also raced.
    HostControllerDisplayTestAccess::release_mic(
        controller, channels[static_cast<std::size_t>(active_id - 1)]);
    CHECK(HostControllerDisplayTestAccess::active_mic_link_id(controller) == 0);
    ++prev_gen;
    for (const auto& ch : channels) {
      CHECK(!ch->mic_enabled.load(std::memory_order_acquire));
    }
  }
}
#endif

void test_windows_v250_smart_idle_presets_priority_and_readiness() {
  using namespace deskmate::windows;
  using deskmate::protocol::kInputCapReadinessFeedback;
  using deskmate::protocol::ReadinessStage;
  using deskmate::protocol::SessionReadinessMessage;

  // 1) T23: Smart idle frame pacing schedule (PRD 7.2) + mode ids
  CHECK(std::string_view(idle_fps_policy_mode_id(false, 0)) == "off");
  CHECK(std::string_view(idle_fps_policy_mode_id(true, -2)) == "auto");
  CHECK(std::string_view(idle_fps_policy_mode_id(true, -1)) == "match_target");
  CHECK(std::string_view(idle_fps_policy_mode_id(true, 15)) == "fixed");
  CHECK(normalize_idle_fps_value(true, -2) == -2);
  CHECK(normalize_idle_fps_value(false, -2) == 0);
  CHECK(resolve_smart_idle_keepalive_hz(60.0, true, -2, 0) == 60.0);
  CHECK(resolve_smart_idle_keepalive_hz(60.0, true, -2, 999'999) == 60.0);
  CHECK(resolve_smart_idle_keepalive_hz(60.0, true, -2, 1'000'000) == 30.0);
  CHECK(resolve_smart_idle_keepalive_hz(60.0, true, -2, 4'999'999) == 30.0);
  CHECK(resolve_smart_idle_keepalive_hz(60.0, true, -2, 5'000'000) == 10.0);
  CHECK(resolve_smart_idle_keepalive_hz(60.0, true, -2, 29'999'999) == 10.0);
  CHECK(resolve_smart_idle_keepalive_hz(60.0, true, -2, 30'000'000) == 2.0);
  CHECK(resolve_smart_idle_keepalive_hz(120.0, true, -2, 35'000'000) == 2.0);
  CHECK(resolve_smart_idle_keepalive_hz(120.0, true, -1, 60'000'000) == 120.0);
  CHECK(resolve_smart_idle_keepalive_hz(60.0, true, 15, 60'000'000) == 15.0);
  CHECK(resolve_smart_idle_keepalive_hz(60.0, false, -2, 60'000'000) == 0.0);

  // 2) T25/T35: Preset & priority helpers + SettingsStore round-trip
  CHECK(normalize_performance_preset_id("SMART_BALANCED") == "smart_balanced");
  CHECK(normalize_performance_preset_id("power_saver") == "power_saver");
  CHECK(!normalize_performance_preset_id("bogus_preset").has_value());
  CHECK(normalize_priority_tier_id("prioritized") == "prioritized");
  CHECK(normalize_priority_tier_id("background") == "background");
  CHECK(!normalize_priority_tier_id("invalid").has_value());
  CHECK(priority_tier_weight("prioritized") > priority_tier_weight("auto"));
  CHECK(priority_tier_weight("auto") > priority_tier_weight("background"));
  CHECK(priority_tier_weight("background") > 0.0);

  const std::string tmp =
      (std::filesystem::temp_directory_path() / "deskmate_v250_prefs.json")
          .string();
  std::error_code ec;
  std::filesystem::remove(tmp, ec);
  {
    SettingsStore store(tmp);
    store.prefs().idle_fps_policy_enabled = true;
    store.prefs().idle_fps = -2;
    store.prefs().performance_preset = "text_office";
    store.record_seen_device("dev-a", "MatePad", "HUAWEI", "SN-A", {}, true);
    store.set_performance_preset("dev-a", std::string("low_latency"), "SN-A");
    store.set_priority_tier("dev-a", "prioritized", "SN-A");
    CHECK(store.save());
  }
  {
    SettingsStore reloaded(tmp);
    CHECK(reloaded.prefs().idle_fps_policy_enabled);
    CHECK(reloaded.prefs().idle_fps == -2);
    CHECK(reloaded.prefs().performance_preset == "text_office");
    CHECK(reloaded.performance_preset_for("dev-a", "SN-A") == "low_latency");
    CHECK(reloaded.priority_tier_for("dev-a", "SN-A") == "prioritized");
    reloaded.set_performance_preset("dev-a", std::nullopt, "SN-A");
    CHECK(!reloaded.performance_preset_for("dev-a", "SN-A").has_value());
  }
  std::filesystem::remove(tmp, ec);

  // 3) T02: SessionLink advertises kInputCapReadinessFeedback & exposes queue depth
  struct PairPipe {
    std::mutex mutex;
    std::deque<std::uint8_t> bytes;
  };
  class PipeTransport final : public LinkTransport {
   public:
    PipeTransport(std::shared_ptr<PairPipe> rx, std::shared_ptr<PairPipe> tx)
        : rx_(std::move(rx)), tx_(std::move(tx)) {}
    deskmate::protocol::IoResult read(std::span<std::uint8_t> dst) override {
      std::lock_guard lock(rx_->mutex);
      if (rx_->bytes.empty()) {
        return {deskmate::protocol::IoStatus::WouldBlock, 0};
      }
      const std::size_t n = std::min(dst.size(), rx_->bytes.size());
      for (std::size_t i = 0; i < n; ++i) {
        dst[i] = rx_->bytes.front();
        rx_->bytes.pop_front();
      }
      return {deskmate::protocol::IoStatus::Ok, n};
    }
    deskmate::protocol::IoResult write(
        std::span<const std::uint8_t> src) override {
      std::lock_guard lock(tx_->mutex);
      tx_->bytes.insert(tx_->bytes.end(), src.begin(), src.end());
      return {deskmate::protocol::IoStatus::Ok, src.size()};
    }
    [[nodiscard]] bool alive() const override { return true; }

   private:
    std::shared_ptr<PairPipe> rx_;
    std::shared_ptr<PairPipe> tx_;
  };

  auto h2d = std::make_shared<PairPipe>();
  auto d2h = std::make_shared<PairPipe>();
  deskmate::platform::AoaIdentity id;
  id.manufacturer = "Test";
  id.product = "Tablet";
  id.serial = "SN-R";
  id.port_path = "usb:test-readiness";
  SessionLink link(std::make_unique<PipeTransport>(d2h, h2d), id, 1, 100, 1,
                   1920, 1200, 60, true);
  PipeTransport dev_io(h2d, d2h);
  deskmate::protocol::SteadyClock clock;
  auto dev_cfg = deskmate::platform::make_device_session_config(
      77U, 1920, 1200, 60, true);
  dev_cfg.supports_readiness_feedback = true;
  deskmate::protocol::DeviceSession device(dev_io, clock, dev_cfg, nullptr);
  device.start();
  for (int i = 0; i < 16; ++i) {
    device.pump();
    link.pump();
    if (link.state() == deskmate::protocol::SessionState::Streaming) {
      break;
    }
  }
  CHECK(link.state() == deskmate::protocol::SessionState::Streaming);
  CHECK(device.peer_supports_readiness_feedback());
  CHECK(link.peer_supports_readiness_feedback());
  CHECK((link.peer_protocol_caps() & kInputCapReadinessFeedback) != 0);
  CHECK(link.pending_video_frames() == 0);
  SessionReadinessMessage rmsg{};
  rmsg.work_mode = deskmate::protocol::WorkMode::ExtendedDisplay;
  rmsg.stage = ReadinessStage::SystemPresented;
  rmsg.surface_generation = 42;
  CHECK(device.send_session_readiness(rmsg) ==
        deskmate::protocol::SessionCommandStatus::Ok);
  device.pump();
  link.pump();
  const auto drained = link.take_session_readiness_messages();
  CHECK(drained.size() == 1U);
  if (!drained.empty()) {
    CHECK(drained[0].stage == ReadinessStage::SystemPresented);
    CHECK(drained[0].surface_generation == 42U);
  }
  link.stop();
  link.close_transport();
}

void test_w2a_rebind_pause_gate_policy() {
  using deskmate::windows::RebindPauseDecision;
  using deskmate::windows::evaluate_rebind_pause_result;

  // Timeout while still running must abort rebind and skip cleanup_resources().
  CHECK(evaluate_rebind_pause_result(false, false, true) ==
        RebindPauseDecision::AbortAndTeardown);
  // Concurrent stop woke wait_for before encoder thread confirmed pause:
  // encoder thread may still be inside an MFT driver call, so must abort.
  CHECK(evaluate_rebind_pause_result(true, false, false) ==
        RebindPauseDecision::AbortAndTeardown);
  // Concurrent stop while paused also wakes encoder_loop()'s wait, so abort.
  CHECK(evaluate_rebind_pause_result(true, true, false) ==
        RebindPauseDecision::AbortAndTeardown);
  // Wait not satisfied must never proceed even if encoder_paused flag is set.
  CHECK(evaluate_rebind_pause_result(false, true, true) ==
        RebindPauseDecision::AbortAndTeardown);
  // Only a satisfied wait with encoder confirmed paused and still running
  // may safely enter cleanup_resources() for DXGI/WGC rebind.
  CHECK(evaluate_rebind_pause_result(true, true, true) ==
        RebindPauseDecision::Proceed);
}

void test_w2a_virtual_display_keepalive_join_concurrency() {
  using deskmate::windows::MonitorInfo;
  using deskmate::windows::VirtualDisplayManager;
  using deskmate::windows::VirtualDisplayManagerTestAccess;

  // Subcase A: concurrent create_display(same link_id) and create_display(other)
  // during the unlocked exiting-keepalive join window must NOT trigger a
  // duplicate VDD_IOCTL_ADD.
  {
    VirtualDisplayManager mgr;
    std::atomic<int> add_count{0};
    std::atomic<int> remove_count{0};
    std::atomic<int> active_displays{0};
    std::atomic<bool> add_entered{false};
    std::atomic<bool> release_exiting{false};
    std::mutex gate_mu;
    std::condition_variable gate_cv;

    VirtualDisplayManagerTestAccess::DriverHooks hooks;
    hooks.add_parsec = [&]() -> std::optional<int> {
      const int idx = add_count.fetch_add(1, std::memory_order_acq_rel);
      active_displays.fetch_add(1, std::memory_order_acq_rel);
      if (idx == 0) {
        std::thread exiting([&]() {
          std::unique_lock lk(gate_mu);
          gate_cv.wait(lk, [&] {
            return release_exiting.load(std::memory_order_acquire);
          });
        });
        VirtualDisplayManagerTestAccess::inject_exiting_keepalive_locked(
            mgr, std::move(exiting));
        add_entered.store(true, std::memory_order_release);
      }
      return idx;
    };
    hooks.remove_parsec = [&](std::uint16_t, std::uint32_t& err) {
      err = 0;
      remove_count.fetch_add(1, std::memory_order_acq_rel);
      active_displays.fetch_sub(1, std::memory_order_acq_rel);
      return true;
    };
    hooks.update_parsec = [](std::uint32_t& err) {
      err = 0;
      return true;
    };
    hooks.expose_monitor = []() {
      MonitorInfo m;
      m.handle = 0xABCD1ULL;
      m.name = R"(\\.\DISPLAY9)";
      m.width = 1920;
      m.height = 1080;
      m.refresh_hz = 60;
      m.is_virtual = true;
      return m;
    };
    VirtualDisplayManagerTestAccess::use_driver(mgr, hooks);

    std::uintptr_t created_handle = 0;
    std::string create_log;
    std::thread creator([&]() {
      created_handle = mgr.create_display(1, 1920, 1080, 60, create_log);
    });

    // Wait deterministically until creator has moved keepalive_thread_ into
    // its local `exiting` variable and unlocked mutex_ for exiting.join().
    while (!add_entered.load(std::memory_order_acquire) ||
           VirtualDisplayManagerTestAccess::keepalive_thread_joinable(mgr)) {
      std::this_thread::yield();
    }

    std::string dup_log;
    CHECK(mgr.create_display(1, 1920, 1080, 60, dup_log) == 0);
    std::string other_log;
    CHECK(mgr.create_display(2, 1920, 1080, 60, other_log) == 0);
    CHECK(add_count.load(std::memory_order_acquire) == 1);

    {
      std::lock_guard lk(gate_mu);
      release_exiting.store(true, std::memory_order_release);
    }
    gate_cv.notify_all();
    creator.join();

    CHECK(created_handle == 0xABCD1ULL);
    CHECK(mgr.has_managed_display(1));
    CHECK(add_count.load(std::memory_order_acquire) == 1);

    std::string destroy_log;
    mgr.destroy_all(destroy_log);
    CHECK(remove_count.load(std::memory_order_acquire) == 1);
    CHECK(active_displays.load(std::memory_order_acquire) == 0);
  }

  // Subcase B: concurrent destroy_all() during the unlocked exiting-keepalive
  // join window must find and remove the in-flight display (no leaked ADD),
  // and the resuming create_display() must abort and return 0.
  {
    VirtualDisplayManager mgr;
    std::atomic<int> add_count{0};
    std::atomic<int> remove_count{0};
    std::atomic<int> active_displays{0};
    std::atomic<bool> add_entered{false};
    std::atomic<bool> release_exiting{false};
    std::mutex gate_mu;
    std::condition_variable gate_cv;

    VirtualDisplayManagerTestAccess::DriverHooks hooks;
    hooks.add_parsec = [&]() -> std::optional<int> {
      const int idx = add_count.fetch_add(1, std::memory_order_acq_rel);
      active_displays.fetch_add(1, std::memory_order_acq_rel);
      if (idx == 0) {
        std::thread exiting([&]() {
          std::unique_lock lk(gate_mu);
          gate_cv.wait(lk, [&] {
            return release_exiting.load(std::memory_order_acquire);
          });
        });
        VirtualDisplayManagerTestAccess::inject_exiting_keepalive_locked(
            mgr, std::move(exiting));
        add_entered.store(true, std::memory_order_release);
      }
      return idx;
    };
    hooks.remove_parsec = [&](std::uint16_t, std::uint32_t& err) {
      err = 0;
      remove_count.fetch_add(1, std::memory_order_acq_rel);
      active_displays.fetch_sub(1, std::memory_order_acq_rel);
      return true;
    };
    hooks.update_parsec = [](std::uint32_t& err) {
      err = 0;
      return true;
    };
    hooks.expose_monitor = []() {
      MonitorInfo m;
      m.handle = 0xABCD2ULL;
      m.name = R"(\\.\DISPLAY10)";
      m.width = 1920;
      m.height = 1080;
      m.refresh_hz = 60;
      m.is_virtual = true;
      return m;
    };
    VirtualDisplayManagerTestAccess::use_driver(mgr, hooks);

    std::uintptr_t created_handle = 0xDEADULL;
    std::string create_log;
    std::thread creator([&]() {
      created_handle = mgr.create_display(1, 1920, 1080, 60, create_log);
    });

    while (!add_entered.load(std::memory_order_acquire) ||
           VirtualDisplayManagerTestAccess::keepalive_thread_joinable(mgr)) {
      std::this_thread::yield();
    }

    std::string destroy_log;
    mgr.destroy_all(destroy_log);
    CHECK(remove_count.load(std::memory_order_acquire) == 1);
    CHECK(active_displays.load(std::memory_order_acquire) == 0);
    CHECK(!mgr.has_managed_display(1));

    {
      std::lock_guard lk(gate_mu);
      release_exiting.store(true, std::memory_order_release);
    }
    gate_cv.notify_all();
    creator.join();

    CHECK(created_handle == 0);
    CHECK(!mgr.has_managed_display(1));
    CHECK(add_count.load(std::memory_order_acquire) == 1);
    CHECK(remove_count.load(std::memory_order_acquire) == 1);
    CHECK(active_displays.load(std::memory_order_acquire) == 0);
  }

  // Subcase C: actively mutate managed_ (create_display / destroy_all) right
  // as exiting.join() unblocks (no artificial wait for destroy_all to finish
  // before releasing exiting), proving ensure_keepalive_started_locked()
  // re-acquires mutex_ before inspecting keepalive_thread_ and managed_.
  for (int iter = 0; iter < 25; ++iter) {
    VirtualDisplayManager mgr;
    std::atomic<int> add_count{0};
    std::atomic<int> remove_count{0};
    std::atomic<int> active_displays{0};
    std::atomic<bool> add_entered{false};
    std::atomic<bool> release_exiting{false};
    std::mutex gate_mu;
    std::condition_variable gate_cv;

    VirtualDisplayManagerTestAccess::DriverHooks hooks;
    hooks.add_parsec = [&]() -> std::optional<int> {
      const int idx = add_count.fetch_add(1, std::memory_order_acq_rel);
      active_displays.fetch_add(1, std::memory_order_acq_rel);
      if (idx == 0) {
        std::thread exiting([&]() {
          std::unique_lock lk(gate_mu);
          gate_cv.wait(lk, [&] {
            return release_exiting.load(std::memory_order_acquire);
          });
        });
        VirtualDisplayManagerTestAccess::inject_exiting_keepalive_locked(
            mgr, std::move(exiting));
        add_entered.store(true, std::memory_order_release);
      }
      return idx;
    };
    hooks.remove_parsec = [&](std::uint16_t, std::uint32_t& err) {
      err = 0;
      remove_count.fetch_add(1, std::memory_order_acq_rel);
      active_displays.fetch_sub(1, std::memory_order_acq_rel);
      return true;
    };
    hooks.update_parsec = [](std::uint32_t& err) {
      err = 0;
      return true;
    };
    hooks.expose_monitor = []() {
      MonitorInfo m;
      m.handle = 0xABCD3ULL;
      m.name = R"(\\.\DISPLAY11)";
      m.width = 1920;
      m.height = 1080;
      m.refresh_hz = 60;
      m.is_virtual = true;
      return m;
    };
    VirtualDisplayManagerTestAccess::use_driver(mgr, hooks);

    std::string create_log;
    std::thread creator([&]() {
      (void)mgr.create_display(1, 1920, 1080, 60, create_log);
    });

    while (!add_entered.load(std::memory_order_acquire) ||
           VirtualDisplayManagerTestAccess::keepalive_thread_joinable(mgr)) {
      std::this_thread::yield();
    }

    std::atomic<bool> start_mutators{false};
    std::thread mutator([&]() {
      while (!start_mutators.load(std::memory_order_acquire)) {
        std::this_thread::yield();
      }
      std::string log;
      mgr.destroy_all(log);
      (void)mgr.create_display(2, 1920, 1080, 60, log);
      mgr.destroy_all(log);
    });
    std::thread releaser([&]() {
      while (!start_mutators.load(std::memory_order_acquire)) {
        std::this_thread::yield();
      }
      {
        std::lock_guard lk(gate_mu);
        release_exiting.store(true, std::memory_order_release);
      }
      gate_cv.notify_all();
    });
    start_mutators.store(true, std::memory_order_release);
    mutator.join();
    releaser.join();
    creator.join();

    std::string final_log;
    mgr.destroy_all(final_log);
    CHECK(add_count.load(std::memory_order_acquire) ==
          remove_count.load(std::memory_order_acquire));
    CHECK(active_displays.load(std::memory_order_acquire) == 0);
  }
}

void test_capture_sync_worker_concurrent_stop_and_join() {
  deskmate::windows::CaptureSyncWorker worker;
  std::mutex start_mu;
  std::condition_variable start_cv;
  bool cb_started = false;
  std::atomic<bool> cb_finished{false};

  worker.start([&]() {
    {
      std::lock_guard lk(start_mu);
      cb_started = true;
    }
    start_cv.notify_all();
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    cb_finished.store(true, std::memory_order_release);
  });

  worker.request_sync(true);
  {
    std::unique_lock lk(start_mu);
    CHECK(start_cv.wait_for(lk, std::chrono::seconds(2),
                            [&] { return cb_started; }));
  }

  constexpr int kCallers = 4;
  std::mutex barrier_mu;
  std::condition_variable barrier_cv;
  int ready = 0;
  bool go = false;
  std::atomic<int> exceptions{0};
  std::atomic<int> saw_finished{0};
  std::vector<std::thread> callers;
  callers.reserve(kCallers);
  for (int i = 0; i < kCallers; ++i) {
    callers.emplace_back([&]() {
      {
        std::unique_lock lk(barrier_mu);
        ++ready;
        if (ready == kCallers) {
          go = true;
          barrier_cv.notify_all();
        } else {
          barrier_cv.wait(lk, [&] { return go; });
        }
      }
      try {
        worker.stop_and_join();
        if (cb_finished.load(std::memory_order_acquire)) {
          saw_finished.fetch_add(1, std::memory_order_acq_rel);
        }
      } catch (...) {
        exceptions.fetch_add(1, std::memory_order_acq_rel);
      }
    });
  }
  for (auto& t : callers) {
    t.join();
  }

  CHECK(exceptions.load(std::memory_order_acquire) == 0);
  CHECK(cb_finished.load(std::memory_order_acquire));
  CHECK(saw_finished.load(std::memory_order_acquire) == kCallers);

  // Subsequent stop_and_join() call must be an idempotent no-op.
  worker.stop_and_join();
}

void test_w2a_updater_work_dir_validation() {
  using deskmate::windows::resolve_update_work_dir;

  std::filesystem::path out_dir;
  std::string err;

  // Error code set: must reject even if path is non-empty.
  std::error_code ec;
  const auto valid_tmp = std::filesystem::temp_directory_path(ec);
  CHECK(!ec && !valid_tmp.empty() && valid_tmp.is_absolute());

  const auto fail_ec = std::make_error_code(std::errc::no_such_file_or_directory);
  CHECK(!resolve_update_work_dir(valid_tmp, fail_ec, 12345U, out_dir, err));
  CHECK(out_dir.empty());
  CHECK(!err.empty());

  // Empty temp dir with clear error code: must reject (never build relative path).
  CHECK(!resolve_update_work_dir({}, std::error_code{}, 12345U, out_dir, err));
  CHECK(out_dir.empty());
  CHECK(!err.empty());

  // Relative temp dir: must reject (never pass relative path to remove_all).
  CHECK(!resolve_update_work_dir(std::filesystem::path("relative/tmp"),
                                 std::error_code{}, 12345U, out_dir, err));
  CHECK(out_dir.empty());
  CHECK(!err.empty());

  // Valid absolute temp dir with no error code: returns <tmp>/DeskMateUpdate-<pid>.
  CHECK(resolve_update_work_dir(valid_tmp, std::error_code{}, 12345U, out_dir,
                                err));
  CHECK(err.empty());
  CHECK(out_dir.is_absolute());
  CHECK(out_dir == valid_tmp / std::filesystem::path(L"DeskMateUpdate-12345"));
  CHECK(out_dir.filename() == std::filesystem::path(L"DeskMateUpdate-12345"));

  // Explicitly verify both without and with a trailing directory separator.
  const auto tmp_no_slash =
      (valid_tmp / std::filesystem::path(L"dm-tmp-dir")).lexically_normal();
  const auto tmp_with_slash = tmp_no_slash / "";
  CHECK(resolve_update_work_dir(tmp_no_slash, std::error_code{}, 12345U,
                                out_dir, err));
  CHECK(err.empty());
  CHECK(out_dir == tmp_no_slash / std::filesystem::path(L"DeskMateUpdate-12345"));
  CHECK(out_dir.parent_path() == tmp_no_slash);
  CHECK(out_dir.filename() == std::filesystem::path(L"DeskMateUpdate-12345"));

  CHECK(resolve_update_work_dir(tmp_with_slash, std::error_code{}, 12345U,
                                out_dir, err));
  CHECK(err.empty());
  CHECK(out_dir ==
        tmp_with_slash / std::filesystem::path(L"DeskMateUpdate-12345"));
  CHECK(out_dir.parent_path() == tmp_no_slash);
  CHECK(out_dir.filename() == std::filesystem::path(L"DeskMateUpdate-12345"));
}

void test_cr2_session_ending_joins_capture_before_reading_display_state() {
#ifndef _WIN32
  using namespace deskmate::windows;

  std::atomic<int> remove_calls{0};
  std::atomic<bool> capture_started{false};
  std::atomic<bool> capture_finished{false};
  std::atomic<bool> saw_capture_finished_at_destroy{false};
  std::atomic<bool> mutex_unlocked_at_destroy{false};
  std::mutex start_mu;
  std::condition_variable start_cv;

  VirtualDisplayManagerTestAccess::DriverHooks driver;
  driver.add_parsec = [&]() -> std::optional<int> { return 0; };
  driver.update_parsec = [&](std::uint32_t& err) {
    err = 0;
    return true;
  };
  driver.expose_monitor = [&]() {
    MonitorInfo info;
    info.handle = 0x7701U;
    info.name = "\\\\.\\DISPLAY77";
    info.friendly_name = "Parsec Virtual Display Adapter";
    info.width = 1920;
    info.height = 1080;
    info.refresh_hz = 60;
    info.is_virtual = true;
    info.adapter_low = 0x77U;
    info.target_id = 0x7701U;
    return info;
  };

  HostController controller;
  driver.remove_parsec = [&](std::uint16_t, std::uint32_t& err) {
    err = 0;
    remove_calls.fetch_add(1, std::memory_order_acq_rel);
    saw_capture_finished_at_destroy.store(
        capture_finished.load(std::memory_order_acquire),
        std::memory_order_release);
    std::unique_lock<std::mutex> try_lk(
        HostControllerDisplayTestAccess::mutex(controller), std::try_to_lock);
    mutex_unlocked_at_destroy.store(try_lk.owns_lock(),
                                    std::memory_order_release);
    return true;
  };

  HostControllerDisplayTestAccess::Operations ops;
  HostControllerDisplayTestAccess::setup(controller, std::move(ops), driver);
  auto& vdd = HostControllerDisplayTestAccess::vdd(controller);

  std::string log;
  const std::uintptr_t h = vdd.create_display(1, 1920, 1080, 60, log);
  CHECK(h != 0);

  auto ch = std::make_shared<HostControllerDisplayTestAccess::Channel>();
  ch->link_id = 1;
  ch->key = "cr2-session-end-race";
  ch->device_id = "cr2-race-dev";
  ch->owns_virtual_display = false;
  ch->monitor_handle = 0;
  ch->capture_work_mode = deskmate::protocol::WorkMode::MirrorDisplay;
  HostControllerDisplayTestAccess::add(controller, ch);

  ch->capture_sync.start([&]() {
    {
      std::lock_guard lk(start_mu);
      capture_started.store(true, std::memory_order_release);
    }
    start_cv.notify_all();
    std::this_thread::sleep_for(std::chrono::milliseconds(40));
    {
      std::lock_guard lock(HostControllerDisplayTestAccess::mutex(controller));
      ch->owns_virtual_display = true;
      ch->monitor_handle = h;
      ch->capture_work_mode = deskmate::protocol::WorkMode::ExtendedDisplay;
    }
    capture_finished.store(true, std::memory_order_release);
  });
  ch->capture_sync.request_sync(true);

  {
    std::unique_lock lk(start_mu);
    CHECK(start_cv.wait_for(lk, std::chrono::seconds(2), [&] {
      return capture_started.load(std::memory_order_acquire);
    }));
  }

  controller.handle_host_system_event(HostSystemEvent::SessionEnding);

  CHECK(capture_finished.load(std::memory_order_acquire));
  CHECK(saw_capture_finished_at_destroy.load(std::memory_order_acquire));
  CHECK(mutex_unlocked_at_destroy.load(std::memory_order_acquire));
  CHECK(remove_calls.load(std::memory_order_acquire) == 1);
  CHECK(ch->capture_work_mode == deskmate::protocol::WorkMode::ExtendedDisplay);
  CHECK(!ch->owns_virtual_display);
#endif
}

void test_w3a_session_ending_vs_will_sleep() {
  using namespace deskmate::windows;

  const auto sleep_policy =
      evaluate_host_system_event_policy(HostSystemEvent::WillSleep);
  CHECK(!sleep_policy.destroy_virtual_displays);
  CHECK(!sleep_policy.stop_captures);
  CHECK(sleep_policy.stop_audio_and_mic);
  CHECK(sleep_policy.forward_will_sleep);
  CHECK(sleep_policy.preserve_sleep_resume_state);

  const auto end_policy =
      evaluate_host_system_event_policy(HostSystemEvent::SessionEnding);
  CHECK(end_policy.destroy_virtual_displays);
  CHECK(end_policy.stop_captures);
  CHECK(end_policy.stop_audio_and_mic);
  CHECK(end_policy.forward_will_sleep);
  CHECK(!end_policy.preserve_sleep_resume_state);

#ifndef _WIN32
  std::atomic<int> add_calls{0};
  std::atomic<int> remove_calls{0};
  std::atomic<int> active_displays{0};
  VirtualDisplayManagerTestAccess::DriverHooks driver;
  driver.add_parsec = [&]() -> std::optional<int> {
    add_calls.fetch_add(1);
    active_displays.fetch_add(1);
    return 0;
  };
  driver.remove_parsec = [&](std::uint16_t, std::uint32_t& err) {
    err = 0;
    remove_calls.fetch_add(1);
    if (active_displays.load() > 0) {
      active_displays.fetch_sub(1);
    }
    return true;
  };
  driver.update_parsec = [&](std::uint32_t& err) {
    err = 0;
    return true;
  };
  driver.expose_monitor = [&]() {
    MonitorInfo info;
    info.handle = 0x5501U;
    info.name = "\\\\.\\DISPLAY55";
    info.friendly_name = "Parsec Virtual Display Adapter";
    info.width = 1920;
    info.height = 1080;
    info.refresh_hz = 60;
    info.is_virtual = true;
    info.adapter_low = 0x55U;
    info.target_id = 0x5501U;
    return info;
  };

  HostController controller;
  HostControllerDisplayTestAccess::Operations ops;
  HostControllerDisplayTestAccess::setup(controller, std::move(ops), driver);
  auto& vdd = HostControllerDisplayTestAccess::vdd(controller);

  std::string log;
  const std::uintptr_t h = vdd.create_display(1, 1920, 1080, 60, log);
  CHECK(h != 0);
  CHECK(vdd.has_managed_display(1));
  CHECK(add_calls.load() == 1);
  CHECK(remove_calls.load() == 0);

  auto ch = std::make_shared<HostControllerDisplayTestAccess::Channel>();
  ch->link_id = 1;
  ch->key = "w3a-session-end";
  ch->owns_virtual_display = true;
  ch->monitor_handle = h;
  ch->capture_work_mode = deskmate::protocol::WorkMode::ExtendedDisplay;
  HostControllerDisplayTestAccess::add(controller, ch);

  // WillSleep must preserve the virtual display for sleep-resume.
  controller.handle_host_system_event(HostSystemEvent::WillSleep);
  CHECK(remove_calls.load() == 0);
  CHECK(vdd.has_managed_display(1));
  CHECK(ch->owns_virtual_display);

  // SessionEnding (WM_ENDSESSION) must destroy all virtual displays cleanly.
  controller.handle_host_system_event(HostSystemEvent::SessionEnding);
  CHECK(remove_calls.load() == 1);
  CHECK(active_displays.load() == 0);
  CHECK(!vdd.has_managed_display(1));
  CHECK(!ch->owns_virtual_display);
#endif
}

void test_w3a_usb_conflict_poll_and_vendor_scoping() {
  using namespace deskmate::windows;

  // Busy cleared while a device is still attached (!scanned_empty): auto-detected
  // conflicts MUST be cleared immediately.
  {
    const auto d = evaluate_usb_conflict_poll({false, false, false, false, false});
    CHECK(d.clear_conflicts);
    CHECK(d.clear_dismissed);
    CHECK(!d.trigger_scan);
  }
  // Busy cleared with empty scan: clear conflicts as well.
  {
    const auto d = evaluate_usb_conflict_poll({false, false, true, false, false});
    CHECK(d.clear_conflicts);
    CHECK(d.clear_dismissed);
    CHECK(!d.trigger_scan);
  }
  // Explicit manual scan stays visible while no channel is connected and port
  // is not busy.
  {
    const auto d = evaluate_usb_conflict_poll({false, false, false, true, false});
    CHECK(!d.clear_conflicts);
    CHECK(!d.clear_dismissed);
    CHECK(!d.clear_manual_flag);
    CHECK(!d.trigger_scan);
  }
  // When port becomes busy, polling takes over and clears manual_scan_active.
  {
    const auto d = evaluate_usb_conflict_poll({false, true, false, true, true});
    CHECK(!d.clear_conflicts);
    CHECK(d.clear_manual_flag);
    CHECK(d.trigger_scan);
  }
  // Connected channel clears all conflict UI state unconditionally.
  {
    const auto d = evaluate_usb_conflict_poll({true, true, false, true, true});
    CHECK(d.clear_conflicts);
    CHECK(d.clear_dismissed);
    CHECK(d.clear_message);
    CHECK(d.clear_manual_flag);
    CHECK(!d.trigger_scan);
  }

  // Vendor scoping checks.
  UsbConflictInfo adb{"adb.exe", "ADB", "", "", UsbConflictKind::Adb, false, {1}};
  UsbConflictInfo hdc{"hdc.exe", "HDC", "", "", UsbConflictKind::Hdc, false, {2}};
  UsbConflictInfo hisuite{"HiSuite.exe", "HiSuite", "", "",
                          UsbConflictKind::HuaweiAssistant, false, {3}};
  UsbConflictInfo samsung{"SmartSwitch.exe", "Smart Switch", "", "",
                          UsbConflictKind::VendorAssistant, false, {4}};
  UsbConflictInfo scrcpy{"scrcpy.exe", "scrcpy", "", "",
                         UsbConflictKind::VendorAssistant, false, {5}};
  const std::vector<UsbConflictInfo> all{adb, hdc, hisuite, samsung, scrcpy};

  // Unscoped (empty busy_vendor_ids) or AOA mode (0x18D1) keeps all entries.
  CHECK(filter_usb_conflicts_for_busy_devices(all, {}).size() == 5);
  CHECK(filter_usb_conflicts_for_busy_devices(all, {0x18D1}).size() == 5);

  // Non-Huawei Android busy device (Xiaomi 0x2717) excludes hdc & HiSuite.
  const auto android_scoped =
      filter_usb_conflicts_for_busy_devices(all, {0x2717});
  CHECK(android_scoped.size() == 3);
  for (const auto& item : android_scoped) {
    CHECK(item.kind != UsbConflictKind::Hdc);
    CHECK(item.kind != UsbConflictKind::HuaweiAssistant);
  }

  // Huawei busy device (0x12D1) keeps hdc, HiSuite, adb, scrcpy; drops SmartSwitch.
  const auto huawei_scoped =
      filter_usb_conflicts_for_busy_devices(all, {0x12D1});
  CHECK(huawei_scoped.size() == 4);
  for (const auto& item : huawei_scoped) {
    CHECK(item.process_name != "SmartSwitch.exe");
  }
}

void test_w3a_parsec_elevation_retry_guard() {
  using deskmate::windows::ParsecElevationRetryGuard;

  ParsecElevationRetryGuard guard;
  const std::int64_t t0 = 1000;

  // Initial attempt starts; concurrent in-flight attempt is suppressed.
  CHECK(guard.try_begin_attempt(2560, 1600, 120, 0, t0));
  CHECK(!guard.try_begin_attempt(2560, 1600, 120, 0, t0 + 50));
  // Unrelated resolution/slot is independent.
  CHECK(guard.try_begin_attempt(1920, 1080, 60, 1, t0));
  guard.record_result(1920, 1080, 60, 1, false, t0);

  // Cancelled/failed attempt suppresses rapid auto-retries within cooldown.
  guard.record_result(2560, 1600, 120, 0, false, t0 + 100);
  CHECK(!guard.try_begin_attempt(2560, 1600, 120, 0, t0 + 500));
  CHECK(!guard.try_begin_attempt(
      2560, 1600, 120, 0,
      t0 + 100 + ParsecElevationRetryGuard::kFailureCooldownMs - 1));

  // Explicit retry bypasses cooldown immediately.
  CHECK(guard.try_begin_attempt(2560, 1600, 120, 0, t0 + 500, true));
  guard.record_result(2560, 1600, 120, 0, false, t0 + 500);

  // After cooldown expires, automatic retry is permitted again (no permanent latch).
  CHECK(guard.try_begin_attempt(
      2560, 1600, 120, 0,
      t0 + 500 + ParsecElevationRetryGuard::kFailureCooldownMs));
  guard.record_result(
      2560, 1600, 120, 0, true,
      t0 + 500 + ParsecElevationRetryGuard::kFailureCooldownMs);

  // After success, auto-retry is suppressed, while explicit retry or reset allows it.
  CHECK(!guard.try_begin_attempt(
      2560, 1600, 120, 0,
      t0 + 1000 + ParsecElevationRetryGuard::kFailureCooldownMs * 2));
  CHECK(guard.try_begin_attempt(
      2560, 1600, 120, 0,
      t0 + 1000 + ParsecElevationRetryGuard::kFailureCooldownMs * 2, true));
  guard.record_result(2560, 1600, 120, 0, false, t0 + 2000);
  guard.reset();
  CHECK(guard.try_begin_attempt(2560, 1600, 120, 0, t0 + 2001));
}

void test_w3a_mft_reaper_bounds_retries_and_exposes_stats() {
  using namespace deskmate::windows;
  using namespace deskmate::windows::capture_detail;
  using namespace std::chrono_literals;

  // Stuck callback stays actively executing past max_retries=3.
  auto stuck_life = std::make_shared<MftEventLifecycle>();
  CHECK(stuck_life->begin([] { return true; }) ==
        MftEventLifecycle::BeginResult::Started);
  CHECK(stuck_life->enter_callback() ==
        MftEventLifecycle::CallbackEntry::Claimed);

  auto stuck_res = std::make_shared<MockMftShutdown>();
  const std::weak_ptr<MockMftShutdown> stuck_weak = stuck_res;
  std::atomic<int> stuck_shutdown_calls{0};

  MftReaper reaper(15ms, 2ms, 3);
  reaper.retire(stuck_life, [stuck_res = std::move(stuck_res),
                             &stuck_shutdown_calls] {
    ++stuck_shutdown_calls;
    stuck_res->run();
  });

  // Reaper must stop endlessly re-draining after 3 attempts and become idle on queue_.
  CHECK(reaper.wait_until_idle(1s));
  const auto after_abandon = reaper.stats();
  CHECK(after_abandon.pending_count == 0);
  CHECK(after_abandon.abandoned_count == 1);
  CHECK(after_abandon.reaped_count == 0);
  // Safety guarantee: live callback resources must NEVER be force-freed.
  CHECK(!stuck_weak.expired());
  CHECK(stuck_shutdown_calls.load() == 0);

  // An already-idle bundle retired afterwards must still reap promptly.
  auto idle_life = std::make_shared<MftEventLifecycle>();
  std::atomic<int> idle_shutdown_calls{0};
  reaper.retire(idle_life, [&] { ++idle_shutdown_calls; });
  CHECK(reaper.wait_until_idle(1s));
  CHECK(idle_shutdown_calls.load() == 1);
  const auto after_idle = reaper.stats();
  CHECK(after_idle.pending_count == 0);
  CHECK(after_idle.abandoned_count == 1);
  CHECK(after_idle.reaped_count == 1);

  // Once the stuck callback finally finishes and exits, subsequent wake-up
  // reaps it cleanly.
  CHECK(stuck_life->finish_callback(true, false, false, [] { return true; }) ==
        MftEventLifecycle::RearmResult::Stopped);
  stuck_life->exit_callback();
  auto trigger_life = std::make_shared<MftEventLifecycle>();
  std::atomic<int> trigger_shutdown_calls{0};
  reaper.retire(trigger_life, [&] { ++trigger_shutdown_calls; });
  CHECK(reaper.wait_until_idle(1s));
  const auto after_recover = reaper.stats();
  CHECK(after_recover.pending_count == 0);
  CHECK(after_recover.abandoned_count == 0);
  CHECK(after_recover.reaped_count == 3);
  CHECK(stuck_weak.expired());
  CHECK(stuck_shutdown_calls.load() == 1);
  CHECK(trigger_shutdown_calls.load() == 1);
}

void test_cr2_mft_reaper_reaps_abandoned_without_new_task() {
  using namespace deskmate::windows;
  using namespace deskmate::windows::capture_detail;
  using namespace std::chrono_literals;

  auto stuck_life = std::make_shared<MftEventLifecycle>();
  CHECK(stuck_life->begin([] { return true; }) ==
        MftEventLifecycle::BeginResult::Started);
  CHECK(stuck_life->enter_callback() ==
        MftEventLifecycle::CallbackEntry::Claimed);

  auto stuck_res = std::make_shared<MockMftShutdown>();
  const std::weak_ptr<MockMftShutdown> stuck_weak = stuck_res;
  std::atomic<int> shutdown_calls{0};

  MftReaper reaper(15ms, 2ms, 3);
  reaper.retire(stuck_life,
                [stuck_res = std::move(stuck_res), &shutdown_calls] {
                  ++shutdown_calls;
                  stuck_res->run();
                });

  CHECK(reaper.wait_until_idle(1s));
  const auto after_abandon = reaper.stats();
  CHECK(after_abandon.pending_count == 0);
  CHECK(after_abandon.abandoned_count == 1);
  CHECK(after_abandon.reaped_count == 0);
  CHECK(!stuck_weak.expired());
  CHECK(shutdown_calls.load() == 0);

  // Late callback exits; do NOT enqueue any extra trigger task.
  CHECK(stuck_life->finish_callback(true, false, false, [] { return true; }) ==
        MftEventLifecycle::RearmResult::Stopped);
  stuck_life->exit_callback();

  const auto deadline = std::chrono::steady_clock::now() + 1s;
  MftReaper::Stats final_stats{};
  while (std::chrono::steady_clock::now() < deadline) {
    final_stats = reaper.stats();
    if (final_stats.abandoned_count == 0 && shutdown_calls.load() == 1) {
      break;
    }
    std::this_thread::sleep_for(5ms);
  }
  CHECK(final_stats.pending_count == 0);
  CHECK(final_stats.abandoned_count == 0);
  CHECK(final_stats.reaped_count == 1);
  CHECK(shutdown_calls.load() == 1);
  CHECK(stuck_weak.expired());
}

void test_w4a_updater_url_allowlist_and_download_limit() {
  using deskmate::platform::kMaxUpdateArtifactBytes;
  using deskmate::windows::effective_update_download_limit;
  using deskmate::windows::is_allowed_update_artifact_url;

  // Allowed official GitHub release & asset CDN URLs.
  CHECK(is_allowed_update_artifact_url(
      "https://github.com/SupremacySakura/desk-mate/releases/download/v2.5.2/"
      "DeskMate-v2.5.2-windows-x64.zip"));
  CHECK(is_allowed_update_artifact_url(
      "https://GitHub.COM/SupremacySakura/desk-mate/releases/download/v2.5.2/"
      "DeskMate-v2.5.2-windows-x64.zip"));
  CHECK(is_allowed_update_artifact_url(
      "https://objects.githubusercontent.com/github-production-release-asset/"
      "12345/app.zip"));
  CHECK(is_allowed_update_artifact_url(
      "https://release-assets.githubusercontent.com/12345/app.zip"));

  // HTTP downgrade, non-HTTPS schemes, empty.
  CHECK(!is_allowed_update_artifact_url(""));
  CHECK(!is_allowed_update_artifact_url(
      "http://github.com/SupremacySakura/desk-mate/releases/download/v2.5.2/"
      "app.zip"));
  CHECK(!is_allowed_update_artifact_url(
      "http://objects.githubusercontent.com/12345/app.zip"));
  CHECK(!is_allowed_update_artifact_url("file:///C:/Temp/app.zip"));

  // Other GitHub repos, wrong path, evil lookalike hosts, explicit ports.
  CHECK(!is_allowed_update_artifact_url(
      "https://github.com/OtherUser/desk-mate/releases/download/v2.5.2/"
      "app.zip"));
  CHECK(!is_allowed_update_artifact_url(
      "https://github.com/SupremacySakura/other-repo/releases/download/v2.5.2/"
      "app.zip"));
  CHECK(!is_allowed_update_artifact_url(
      "https://github.com/SupremacySakura/desk-mate/archive/refs/heads/main.zip"));
  CHECK(!is_allowed_update_artifact_url(
      "https://github.com:443/SupremacySakura/desk-mate/releases/download/"
      "v2.5.2/app.zip"));
  CHECK(!is_allowed_update_artifact_url(
      "https://github.com.evil.example/SupremacySakura/desk-mate/releases/"
      "download/v2.5.2/app.zip"));
  CHECK(!is_allowed_update_artifact_url(
      "https://evil.example/https://github.com/SupremacySakura/desk-mate/"
      "releases/download/v2.5.2/app.zip"));

  // Userinfo, whitespace/control chars, backslash, path traversal & %2e%2e.
  CHECK(!is_allowed_update_artifact_url(
      "https://user:pass@github.com/SupremacySakura/desk-mate/releases/"
      "download/v2.5.2/app.zip"));
  CHECK(!is_allowed_update_artifact_url(
      "https://objects.githubusercontent.com/a b/app.zip"));
  CHECK(!is_allowed_update_artifact_url(
      "https://objects.githubusercontent.com/a\r\nX:1/app.zip"));
  CHECK(!is_allowed_update_artifact_url(
      "https://github.com/SupremacySakura/desk-mate/releases/download/"
      "v2.5.2\\app.zip"));
  CHECK(!is_allowed_update_artifact_url(
      "https://github.com/SupremacySakura/desk-mate/releases/download/"
      "v2.5.2/../../OtherUser/evil.zip"));
  CHECK(!is_allowed_update_artifact_url(
      "https://github.com/SupremacySakura/desk-mate/releases/download/"
      "v2.5.2/.."));
  CHECK(!is_allowed_update_artifact_url(
      "https://github.com/SupremacySakura/desk-mate/releases/download/"
      "v2.5.2/%2e%2e/evil.zip"));
  CHECK(!is_allowed_update_artifact_url(
      "https://github.com/SupremacySakura/desk-mate/releases/download/"
      "v2.5.2/%2E%2E/evil.zip"));

  // Configured HTTPS mirror host support and strict validation.
  CHECK(is_allowed_update_artifact_url(
      "https://ghfast.top/https://github.com/SupremacySakura/desk-mate/"
      "releases/download/v2.5.2/app.zip",
      "https://ghfast.top"));
  CHECK(is_allowed_update_artifact_url(
      "https://GHFAST.TOP/https://github.com/SupremacySakura/desk-mate/"
      "releases/download/v2.5.2/app.zip",
      "  https://ghfast.top/  "));
  CHECK(!is_allowed_update_artifact_url(
      "https://other-mirror.example/app.zip", "https://ghfast.top"));
  CHECK(!is_allowed_update_artifact_url(
      "https://ghfast.top:8443/app.zip", "https://ghfast.top"));
  CHECK(!is_allowed_update_artifact_url(
      "https://evil.example/app.zip", "http://evil.example"));
  // Even if mirror is set to github.com, official repo path restriction holds.
  CHECK(!is_allowed_update_artifact_url(
      "https://github.com/OtherUser/other-repo/releases/download/v1/app.zip",
      "https://github.com"));

  // Effective streaming download limit.
  CHECK(effective_update_download_limit(0) == kMaxUpdateArtifactBytes);
  CHECK(effective_update_download_limit(1024) == 1024);
  CHECK(effective_update_download_limit(kMaxUpdateArtifactBytes) ==
        kMaxUpdateArtifactBytes);
  CHECK(effective_update_download_limit(kMaxUpdateArtifactBytes + 1) ==
        kMaxUpdateArtifactBytes);
  CHECK(effective_update_download_limit(
            std::numeric_limits<std::uint64_t>::max()) ==
        kMaxUpdateArtifactBytes);
}

void test_p0_04_resume_preserves_screen_lock_state() {
  using namespace deskmate::windows;

  // Pure policy matrix: resume must never clear a previously latched lock.
  CHECK(resolve_screen_locked_on_resume(true, true));
  CHECK(resolve_screen_locked_on_resume(true, false));
  CHECK(resolve_screen_locked_on_resume(true, std::nullopt));
  // If unlocked before sleep, stay unlocked unless OS reports locked on wake.
  CHECK(!resolve_screen_locked_on_resume(false, false));
  CHECK(!resolve_screen_locked_on_resume(false, std::nullopt));
  CHECK(resolve_screen_locked_on_resume(false, true));

#ifndef _WIN32
  HostController controller;
  HostControllerDisplayTestAccess::Operations ops;
  ops.enumerate = []() { return std::vector<MonitorInfo>{}; };
  VirtualDisplayManagerTestAccess::DriverHooks driver;
  HostControllerDisplayTestAccess::setup(controller, std::move(ops), driver);

  // Scenario 1: Lock -> Suspend -> Resume (OS reports locked)
  // screen_locked_ must remain true, blocking clipboard and Touch Bar actions,
  // while system_sleeping_ is cleared.
  HostControllerDisplayTestAccess::set_session_lock_query(
      controller, []() -> std::optional<bool> { return true; });
  CHECK(!controller.is_screen_locked());
  CHECK(!controller.is_system_sleeping());

  controller.handle_screen_lock_changed(true);
  CHECK(controller.is_screen_locked());

  controller.handle_host_event(deskmate::protocol::HostEvent::WillSleep);
  CHECK(controller.is_system_sleeping());
  CHECK(controller.is_screen_locked());

  controller.handle_system_resume();
  CHECK(!controller.is_system_sleeping());
  CHECK(controller.is_screen_locked());

  // Reverse clipboard reception must remain blocked while locked after resume.
  CHECK(controller.handle_remote_clipboard_text("secret-while-locked") ==
        ClipboardWriteResult::Skipped);
  // Touch Bar reverse actions must remain blocked while locked after resume.
  TouchBarLinkPolicy locked_tb_policy{};
  locked_tb_policy.allow_input = true;
  locked_tb_policy.allow_clipboard_write = true;
  locked_tb_policy.screen_locked = controller.is_screen_locked();
  CHECK(!is_touchbar_action_allowed(
      deskmate::protocol::TouchBarActionKind::CopyTextToClipboard,
      locked_tb_policy));
  CHECK(!is_touchbar_action_allowed(
      deskmate::protocol::TouchBarActionKind::MediaPlayPause,
      locked_tb_policy));

  // Scenario 2: Resume when OS session lock query is indeterminate (nullopt)
  // after a prior lock must still stay locked until explicit unlock.
  HostControllerDisplayTestAccess::set_session_lock_query(
      controller, []() -> std::optional<bool> { return std::nullopt; });
  controller.handle_host_event(deskmate::protocol::HostEvent::WillSleep);
  controller.handle_system_resume();
  CHECK(!controller.is_system_sleeping());
  CHECK(controller.is_screen_locked());

  // Scenario 3: Resume when OS query momentarily reports unlocked before
  // WTS_SESSION_UNLOCK arrives must still stay locked until explicit unlock.
  HostControllerDisplayTestAccess::set_session_lock_query(
      controller, []() -> std::optional<bool> { return false; });
  controller.handle_host_event(deskmate::protocol::HostEvent::WillSleep);
  controller.handle_system_resume();
  CHECK(!controller.is_system_sleeping());
  CHECK(controller.is_screen_locked());

  // Explicit WTS_SESSION_UNLOCK clears screen_locked_ and re-enables actions.
  controller.handle_screen_lock_changed(false);
  CHECK(!controller.is_screen_locked());
  CHECK(controller.handle_remote_clipboard_text("allowed-after-unlock") ==
        ClipboardWriteResult::Written);
  TouchBarLinkPolicy unlocked_tb_policy = locked_tb_policy;
  unlocked_tb_policy.screen_locked = controller.is_screen_locked();
  CHECK(is_touchbar_action_allowed(
      deskmate::protocol::TouchBarActionKind::CopyTextToClipboard,
      unlocked_tb_policy));
  CHECK(is_touchbar_action_allowed(
      deskmate::protocol::TouchBarActionKind::MediaPlayPause,
      unlocked_tb_policy));

  // Scenario 4: Suspend without lock -> Resume (OS unlocked) works normally.
  HostControllerDisplayTestAccess::set_session_lock_query(
      controller, []() -> std::optional<bool> { return false; });
  controller.handle_host_event(deskmate::protocol::HostEvent::WillSleep);
  CHECK(controller.is_system_sleeping());
  CHECK(!controller.is_screen_locked());
  controller.handle_system_resume();
  CHECK(!controller.is_system_sleeping());
  CHECK(!controller.is_screen_locked());
  CHECK(controller.handle_remote_clipboard_text("normal-resume") ==
        ClipboardWriteResult::Written);

  // Scenario 5: Suspend without prior lock event -> Resume when OS reports
  // locked (e.g. "require sign-in on wakeup") must latch screen_locked_.
  HostControllerDisplayTestAccess::set_session_lock_query(
      controller, []() -> std::optional<bool> { return true; });
  controller.handle_host_event(deskmate::protocol::HostEvent::WillSleep);
  CHECK(!controller.is_screen_locked());
  controller.handle_system_resume();
  CHECK(!controller.is_system_sleeping());
  CHECK(controller.is_screen_locked());
  CHECK(controller.handle_remote_clipboard_text("blocked-by-os-lock") ==
        ClipboardWriteResult::Skipped);
  controller.handle_screen_lock_changed(false);
  CHECK(!controller.is_screen_locked());
#endif
}

void test_p1_07_clipboard_write_transaction_safety() {
  using namespace deskmate::windows;

  struct FakeClipboardState {
    std::string contents{"previous-user-text"};
    std::vector<std::string> trace;
    std::uintptr_t last_open_hwnd{0};
    std::uintptr_t last_set_mem{0};
    std::uintptr_t last_free_mem{0};
    std::uintptr_t last_destroy_hwnd{0};
    std::uintptr_t next_mem{0xBEEF};
    std::vector<std::uintptr_t> freed_mems;
    std::vector<std::uint16_t> backup_text_utf16;
    std::vector<std::uint16_t> last_failed_backup_utf16;
    bool has_backup_text{true};
    bool fail_backup_alloc{false};
    bool fail_backup_set{false};
    bool on_write_failed_called{false};
    bool on_write_failed_backup_restored{false};
    int alloc_count{0};
    int free_count{0};
    int create_owner_count{0};
    int destroy_owner_count{0};
    int open_count{0};
    int close_count{0};
    int empty_count{0};
    int set_count{0};
    int snapshot_count{0};
    bool fail_convert{false};
    bool fail_alloc{false};
    bool fail_create_owner{false};
    bool fail_open{false};
    bool fail_empty{false};
    bool fail_set{false};

    ClipboardWriteOps make_ops() {
      ClipboardWriteOps ops;
      ops.convert_to_utf16 = [this](const std::string& utf8,
                                    std::vector<std::uint16_t>& out) {
        trace.push_back("convert");
        if (fail_convert) {
          return false;
        }
        for (unsigned char c : utf8) {
          out.push_back(static_cast<std::uint16_t>(c));
        }
        out.push_back(0);
        return true;
      };
      ops.prepare_global_mem = [this](const std::vector<std::uint16_t>& utf16) {
        trace.push_back("alloc");
        ++alloc_count;
        const bool is_backup = (alloc_count > 1);
        if (fail_alloc || (is_backup && fail_backup_alloc)) {
          return std::uintptr_t{0};
        }
        if (is_backup) {
          backup_text_utf16 = utf16;
          return std::uintptr_t{0xCAFE0001};
        }
        return next_mem;
      };
      ops.free_global_mem = [this](std::uintptr_t mem) {
        last_free_mem = mem;
        freed_mems.push_back(mem);
        trace.push_back("free");
        ++free_count;
      };
      ops.create_owner_window = [this]() {
        trace.push_back("create_owner");
        ++create_owner_count;
        if (fail_create_owner) {
          return std::uintptr_t{0};
        }
        return std::uintptr_t{0xCAFE};
      };
      ops.destroy_owner_window = [this](std::uintptr_t hwnd) {
        last_destroy_hwnd = hwnd;
        trace.push_back("destroy_owner");
        ++destroy_owner_count;
      };
      ops.open_clipboard = [this](std::uintptr_t hwnd) {
        trace.push_back("open");
        last_open_hwnd = hwnd;
        ++open_count;
        if (fail_open) {
          return false;
        }
        return hwnd != 0;
      };
      ops.snapshot_existing_utf16 = [this](std::vector<std::uint16_t>& out) {
        trace.push_back("snapshot");
        ++snapshot_count;
        if (!has_backup_text) {
          return false;
        }
        out.clear();
        for (unsigned char c : contents) {
          out.push_back(static_cast<std::uint16_t>(c));
        }
        out.push_back(0);
        return true;
      };
      ops.before_empty_clipboard = [this]() {
        trace.push_back("before_empty");
      };
      ops.on_write_failed =
          [this](bool backup_restored,
                 const std::vector<std::uint16_t>& backup_utf16) {
            trace.push_back("on_write_failed");
            on_write_failed_called = true;
            on_write_failed_backup_restored = backup_restored;
            last_failed_backup_utf16 = backup_utf16;
          };
      ops.empty_clipboard = [this]() {
        trace.push_back("empty");
        ++empty_count;
        if (fail_empty) {
          return false;
        }
        contents.clear();
        return true;
      };
      ops.set_clipboard_data = [this](std::uintptr_t mem) {
        last_set_mem = mem;
        trace.push_back("set");
        ++set_count;
        if (mem == 0xCAFE0001) {
          if (fail_backup_set) {
            return false;
          }
          std::string restored;
          for (std::uint16_t ch : backup_text_utf16) {
            if (ch == 0) {
              break;
            }
            restored.push_back(static_cast<char>(ch));
          }
          contents = std::move(restored);
          return true;
        }
        if (fail_set) {
          return false;
        }
        contents = "new-remote-text";
        return true;
      };
      ops.close_clipboard = [this]() {
        trace.push_back("close");
        ++close_count;
      };
      return ops;
    }
  };

  // Happy path: convert & alloc happen before open/empty, valid non-null owner
  // window is passed to OpenClipboard, memory is NOT freed once SetClipboardData
  // takes ownership, and CloseClipboard runs before DestroyWindow.
  {
    FakeClipboardState st;
    const auto res =
        execute_clipboard_write_transaction("new-remote-text", st.make_ops());
    CHECK(res.ok);
    CHECK(res.error_stage == nullptr);
    CHECK(!res.original_lost);
    CHECK(!res.backup_restored);
    CHECK(!st.on_write_failed_called);
    CHECK(st.contents == "new-remote-text");
    CHECK(st.last_open_hwnd == 0xCAFE);
    CHECK(st.last_set_mem == 0xBEEF);
    CHECK(st.last_destroy_hwnd == 0xCAFE);
    CHECK(st.free_count == 0);
    CHECK(st.open_count == 1);
    CHECK(st.close_count == 1);
    CHECK(st.create_owner_count == 1);
    CHECK(st.destroy_owner_count == 1);
    const std::vector<std::string> expected{
        "convert", "alloc", "create_owner", "open", "snapshot",
        "before_empty", "empty", "set", "close", "destroy_owner"};
    CHECK(st.trace == expected);
  }

  // Conversion failure: clipboard is never opened or emptied.
  {
    FakeClipboardState st;
    st.fail_convert = true;
    const auto res =
        execute_clipboard_write_transaction("bad", st.make_ops());
    CHECK(!res.ok);
    CHECK(std::string_view(res.error_stage) == "convert_utf16");
    CHECK(res.original_preserved);
    CHECK(!res.original_lost);
    CHECK(!res.backup_restored);
    CHECK(st.contents == "previous-user-text");
    CHECK(st.alloc_count == 0);
    CHECK(st.open_count == 0);
    CHECK(st.empty_count == 0);
    CHECK(st.close_count == 0);
  }

  // GlobalAlloc failure: clipboard is never opened or emptied; previous
  // clipboard content stays completely intact.
  {
    FakeClipboardState st;
    st.fail_alloc = true;
    const auto res =
        execute_clipboard_write_transaction("hello", st.make_ops());
    CHECK(!res.ok);
    CHECK(std::string_view(res.error_stage) == "alloc_global_mem");
    CHECK(res.original_preserved);
    CHECK(!res.original_lost);
    CHECK(!res.backup_restored);
    CHECK(st.contents == "previous-user-text");
    CHECK(st.open_count == 0);
    CHECK(st.empty_count == 0);
    CHECK(st.close_count == 0);
    CHECK(st.free_count == 0);
  }

  // Owner window creation failure: frees pre-allocated memory, never opens or
  // empties clipboard.
  {
    FakeClipboardState st;
    st.fail_create_owner = true;
    const auto res =
        execute_clipboard_write_transaction("hello", st.make_ops());
    CHECK(!res.ok);
    CHECK(std::string_view(res.error_stage) == "create_owner_window");
    CHECK(res.original_preserved);
    CHECK(!res.original_lost);
    CHECK(!res.backup_restored);
    CHECK(st.contents == "previous-user-text");
    CHECK(st.free_count == 1);
    CHECK(st.open_count == 0);
    CHECK(st.empty_count == 0);
    CHECK(st.destroy_owner_count == 0);
  }

  // OpenClipboard failure: destroys owner, frees memory, never calls
  // EmptyClipboard or CloseClipboard.
  {
    FakeClipboardState st;
    st.fail_open = true;
    const auto res =
        execute_clipboard_write_transaction("hello", st.make_ops());
    CHECK(!res.ok);
    CHECK(std::string_view(res.error_stage) == "open_clipboard");
    CHECK(res.original_preserved);
    CHECK(!res.original_lost);
    CHECK(!res.backup_restored);
    CHECK(st.contents == "previous-user-text");
    CHECK(st.empty_count == 0);
    CHECK(st.close_count == 0);
    CHECK(st.destroy_owner_count == 1);
    CHECK(st.free_count == 1);
  }

  // EmptyClipboard failure: original content was never emptied, rolls back
  // loop guard suppression, closes clipboard, destroys owner, frees memory.
  {
    FakeClipboardState st;
    st.fail_empty = true;
    const auto res =
        execute_clipboard_write_transaction("hello", st.make_ops());
    CHECK(!res.ok);
    CHECK(std::string_view(res.error_stage) == "empty_clipboard");
    CHECK(res.original_preserved);
    CHECK(!res.original_lost);
    CHECK(!res.backup_restored);
    CHECK(st.on_write_failed_called);
    CHECK(!st.on_write_failed_backup_restored);
    CHECK(st.contents == "previous-user-text");
    CHECK(st.set_count == 0);
    CHECK(st.close_count == 1);
    CHECK(st.destroy_owner_count == 1);
    CHECK(st.free_count == 1);
  }

  // SetClipboardData failure WITH text backup: failed remote buffer is freed,
  // previous CF_UNICODETEXT is restored via SetClipboardData while clipboard is
  // still open, original_preserved == true, backup_restored == true, and
  // on_write_failed(true, backup_utf16) rolls back remote suppression.
  {
    FakeClipboardState st;
    st.fail_set = true;
    const auto res =
        execute_clipboard_write_transaction("hello", st.make_ops());
    CHECK(!res.ok);
    CHECK(std::string_view(res.error_stage) == "set_clipboard_data");
    CHECK(res.original_preserved);
    CHECK(!res.original_lost);
    CHECK(res.backup_restored);
    CHECK(st.contents == "previous-user-text");
    CHECK(st.snapshot_count == 1);
    CHECK(st.alloc_count == 2);
    CHECK(st.set_count == 2);
    CHECK(st.close_count == 1);
    CHECK(st.destroy_owner_count == 1);
    CHECK(st.free_count == 1);
    CHECK(st.freed_mems == std::vector<std::uintptr_t>{0xBEEF});
    CHECK(st.last_destroy_hwnd == 0xCAFE);
    CHECK(st.on_write_failed_called);
    CHECK(st.on_write_failed_backup_restored);
    CHECK(!st.last_failed_backup_utf16.empty());
    const std::vector<std::string> expected{
        "convert", "alloc", "create_owner", "open", "snapshot",
        "before_empty", "empty", "set", "free", "alloc", "set",
        "on_write_failed", "close", "destroy_owner"};
    CHECK(st.trace == expected);
  }

  // SetClipboardData failure when backup restore ALSO fails: reports
  // original_preserved == false, original_lost == true, frees both remote and
  // backup global buffers, and notifies on_write_failed(false, ...).
  {
    FakeClipboardState st;
    st.fail_set = true;
    st.fail_backup_set = true;
    const auto res =
        execute_clipboard_write_transaction("hello", st.make_ops());
    CHECK(!res.ok);
    CHECK(std::string_view(res.error_stage) == "set_clipboard_data");
    CHECK(!res.original_preserved);
    CHECK(res.original_lost);
    CHECK(!res.backup_restored);
    CHECK(st.contents.empty());
    CHECK(st.set_count == 2);
    CHECK(st.free_count == 2);
    CHECK(st.freed_mems ==
          (std::vector<std::uintptr_t>{0xBEEF, 0xCAFE0001}));
    CHECK(st.on_write_failed_called);
    CHECK(!st.on_write_failed_backup_restored);
    CHECK(st.close_count == 1);
    CHECK(st.destroy_owner_count == 1);
  }

  // SetClipboardData failure with NO text backup (e.g. image/non-text data):
  // reports original_preserved == false, original_lost == true.
  {
    FakeClipboardState st;
    st.fail_set = true;
    st.has_backup_text = false;
    const auto res =
        execute_clipboard_write_transaction("hello", st.make_ops());
    CHECK(!res.ok);
    CHECK(std::string_view(res.error_stage) == "set_clipboard_data");
    CHECK(!res.original_preserved);
    CHECK(res.original_lost);
    CHECK(!res.backup_restored);
    CHECK(st.alloc_count == 1);
    CHECK(st.set_count == 1);
    CHECK(st.free_count == 1);
    CHECK(st.freed_mems == std::vector<std::uintptr_t>{0xBEEF});
    CHECK(st.on_write_failed_called);
    CHECK(!st.on_write_failed_backup_restored);
    CHECK(st.close_count == 1);
    CHECK(st.destroy_owner_count == 1);
  }

  // HostController validation & result propagation checks.
  const auto tmp_settings =
      std::filesystem::temp_directory_path() /
      ("deskmate-win-p1-07-" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()) +
       ".json");
  HostController controller({}, tmp_settings.string());
  CHECK(controller.handle_remote_clipboard_text("") ==
        ClipboardWriteResult::Skipped);
  CHECK(controller.handle_remote_clipboard_text(std::string("\xFF\xFE")) ==
        ClipboardWriteResult::Skipped);
  controller.handle_screen_lock_changed(true);
  CHECK(controller.handle_remote_clipboard_text("locked-text") ==
        ClipboardWriteResult::Skipped);
  controller.handle_screen_lock_changed(false);
  controller.set_clipboard_sync_enabled(false);
  CHECK(controller.handle_remote_clipboard_text("disabled-text") ==
        ClipboardWriteResult::Skipped);
  controller.set_clipboard_sync_enabled(true);
#ifndef _WIN32
  CHECK(controller.handle_remote_clipboard_text("valid-text") ==
        ClipboardWriteResult::Written);
#endif
  std::error_code ec;
  std::filesystem::remove(tmp_settings, ec);
}

void test_p0_05_lan_trust_revocation_persist_failure() {
  using namespace deskmate::windows;
  namespace fs = std::filesystem;

  const auto stamp =
      std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
  const auto tmp_settings =
      fs::temp_directory_path() / ("deskmate-win-p0-05-" + stamp + ".json");
  HostController controller({}, tmp_settings.string());

  // Unloaded trust store and empty fingerprint must report false.
  CHECK(!controller.revoke_lan_device(""));
  CHECK(!controller.revoke_lan_device("deadbeef"));
  CHECK(!controller.clear_lan_trusted_devices());

  std::error_code ec;
#ifndef _WIN32
  const fs::path dir =
      fs::temp_directory_path() / ("deskmate-win-p0-05-lan-" + stamp);
  fs::remove_all(dir, ec);
  fs::create_directories(dir, ec);
  const fs::path trust_file = dir / "lan_trust.json";
  const fs::path backup_file = dir / "lan_trust.json.bak";
  {
    std::ofstream out(trust_file);
    out << "{\n"
        << "  \"version\": 2,\n"
        << "  \"host_ed25519_seed\": \"" << std::string(64, '2') << "\",\n"
        << "  \"trusted_devices\": [\n"
        << "    {\n"
        << "      \"fingerprint\": \"placeholder\",\n"
        << "      \"ed25519_public\": \"" << std::string(64, '5') << "\",\n"
        << "      \"device_name\": \"WinTest Tablet\",\n"
        << "      \"platform\": 2,\n"
        << "      \"last_seen_epoch_s\": 1700000001\n"
        << "    }\n"
        << "  ]\n"
        << "}\n";
  }

  auto store = std::make_unique<deskmate::platform::LanIdentityStore>();
  CHECK(store->load_or_create(trust_file.string()));
  CHECK(store->trusted_count() == 1);
  const std::string fp = store->trusted_devices()[0].fingerprint;
  CHECK(!fp.empty());
  HostControllerDisplayTestAccess::set_lan_trust_store(controller,
                                                       std::move(store));

  auto ch = std::make_shared<HostControllerDisplayTestAccess::Channel>();
  ch->link_id = 7001;
  ch->is_lan = true;
  ch->lan_fingerprint = fp;
  HostControllerDisplayTestAccess::add(controller, ch);

  // Replace trust file with directory so atomic rename fails deterministically.
  fs::rename(trust_file, backup_file, ec);
  CHECK(!ec);
  fs::create_directory(trust_file, ec);
  CHECK(!ec);

  CHECK(!controller.revoke_lan_device(fp));
  CHECK(ch->disconnect_requested.load(std::memory_order_acquire));
  CHECK(HostControllerDisplayTestAccess::lan_trust_store(controller)
            ->trusted_count() == 0);
  // Retry while still unwritable must keep returning false.
  CHECK(!controller.revoke_lan_device(fp));

  // Restore trust file and verify retry persists cleanly and returns true.
  fs::remove(trust_file, ec);
  fs::rename(backup_file, trust_file, ec);
  CHECK(!ec);
  CHECK(controller.revoke_lan_device(fp));

  // Clear trusted devices must also disconnect active LAN links and fail on save error.
  ch->disconnect_requested.store(false, std::memory_order_release);
  fs::rename(trust_file, backup_file, ec);
  fs::create_directory(trust_file, ec);
  CHECK(!controller.clear_lan_trusted_devices());
  CHECK(ch->disconnect_requested.load(std::memory_order_acquire));

  fs::remove(trust_file, ec);
  fs::rename(backup_file, trust_file, ec);
  CHECK(controller.clear_lan_trusted_devices());

  fs::remove_all(dir, ec);
#endif

  std::filesystem::remove(tmp_settings, ec);
}

void test_p1_06_dual_device_mic_preemption_no_stale_pcm() {
  using namespace deskmate::windows;
  using namespace deskmate::protocol;

  auto make_pcm_bytes = [](std::int16_t val, std::size_t frames) {
    std::vector<std::uint8_t> out(frames * sizeof(std::int16_t));
    for (std::size_t i = 0; i < frames; ++i) {
      std::memcpy(out.data() + i * sizeof(std::int16_t), &val, sizeof(val));
    }
    return out;
  };
  auto near_f = [](float a, float b) { return std::fabs(a - b) < 1e-4F; };

  constexpr std::int16_t kSigA = 10000;
  constexpr std::int16_t kSigB = -10000;
  constexpr std::int16_t kSigNewA = 20000;
  const float f_sig_a = static_cast<float>(kSigA) / 32768.0F;
  const float f_sig_b = static_cast<float>(kSigB) / 32768.0F;
  const float f_sig_new_a = static_cast<float>(kSigNewA) / 32768.0F;
  const auto pcm_a = make_pcm_bytes(kSigA, 128);
  const auto pcm_b = make_pcm_bytes(kSigB, 128);
  const auto pcm_new_a = make_pcm_bytes(kSigNewA, 128);

  // Part 1: Cross-platform VirtualMicOutput atomic owner/gen + clear + ABA.
  {
    VirtualMicOutput vm;
    float rms = -1.0F;

    // Without owner, writes are rejected.
    CHECK(!vm.write_pcm_s16_if_owner(1, 1, pcm_a.data(), pcm_a.size(), 1, false,
                                     &rms));
    CHECK(rms == -1.0F);
    CHECK(vm.available_frames() == 0);

    // Owner A (gen 1) writes PCM signature +10000.
    vm.set_owner_and_clear(1, 1);
    CHECK(vm.write_pcm_s16_if_owner(1, 1, pcm_a.data(), pcm_a.size(), 1, false,
                                    &rms));
    CHECK(rms > 0.0F);
    CHECK(vm.available_frames() == 128);

    // Preempt to B (gen 2): residual samples from A must be cleared atomically.
    vm.set_owner_and_clear(2, 2);
    CHECK(vm.available_frames() == 0);

    // Stale A (gen 1) write must be dropped without mutating buffer or rms.
    rms = -1.0F;
    CHECK(!vm.write_pcm_s16_if_owner(1, 1, pcm_a.data(), pcm_a.size(), 1, false,
                                     &rms));
    CHECK(rms == -1.0F);
    CHECK(vm.available_frames() == 0);

    // B writes -10000; only B's signature is present.
    CHECK(vm.write_pcm_s16_if_owner(2, 2, pcm_b.data(), pcm_b.size(), 1, false,
                                    &rms));
    std::vector<float> out(128, 0.0F);
    CHECK(vm.pop_frames_for_test(out.data(), out.size(), 1) == 128);
    for (float s : out) {
      CHECK(!near_f(s, f_sig_a));
      CHECK(near_f(s, f_sig_b));
    }

    // ABA: A (gen 1) -> B (gen 2) -> A (gen 3); stale gen 1 must be rejected.
    vm.set_owner_and_clear(1, 3);
    CHECK(vm.available_frames() == 0);
    rms = -1.0F;
    CHECK(!vm.write_pcm_s16_if_owner(1, 1, pcm_a.data(), pcm_a.size(), 1, false,
                                     &rms));
    CHECK(rms == -1.0F);
    CHECK(vm.available_frames() == 0);
    CHECK(vm.write_pcm_s16_if_owner(1, 3, pcm_new_a.data(), pcm_new_a.size(), 1,
                                    false, &rms));
    CHECK(vm.pop_frames_for_test(out.data(), out.size(), 1) == 128);
    for (float s : out) {
      CHECK(!near_f(s, f_sig_a));
      CHECK(near_f(s, f_sig_new_a));
    }

    // Mute clears residual audio and prevents pre-mute unmuted writes from
    // injecting non-zero audio.
    CHECK(vm.write_pcm_s16_if_owner(1, 3, pcm_new_a.data(), pcm_new_a.size(), 1,
                                    false, &rms));
    CHECK(vm.set_owner_muted(1, 3, true, /*clear_ring=*/true));
    CHECK(vm.available_frames() == 0);
    CHECK(vm.write_pcm_s16_if_owner(1, 3, pcm_new_a.data(), pcm_new_a.size(), 1,
                                    false, &rms));
    CHECK(rms == 0.0F);
    CHECK(vm.pop_frames_for_test(out.data(), out.size(), 1) == 128);
    for (float s : out) {
      CHECK(s == 0.0F);
    }

    // Stale clear from wrong owner/gen must not affect current owner.
    CHECK(!vm.clear_owner_if_matches(1, 1));
    CHECK(!vm.clear_owner_if_matches(2, 3));
    CHECK(vm.clear_owner_if_matches(1, 3));
    CHECK(!vm.write_pcm_s16_if_owner(1, 3, pcm_new_a.data(), pcm_new_a.size(),
                                     1, false, &rms));
  }

#ifndef _WIN32
  // Part 2: Full HostController dual-device concurrent preemption stress test.
  {
    struct NoopMicSession final : public LinkSession {
      explicit NoopMicSession(std::uint64_t id) : id_(id) {
        identity_.serial = "p1-06-mic-" + std::to_string(id);
      }
      std::uint64_t id() const override { return id_; }
      const deskmate::platform::AoaIdentity& identity() const override {
        return identity_;
      }
      SessionState state() const override { return SessionState::Streaming; }
      std::string negotiated_summary() const override { return {}; }
      LinkStats stats() const override { return {}; }
      void submit_video(std::vector<std::uint8_t>, std::uint64_t, bool) override {}
      std::vector<InputEvent> take_input() override { return {}; }
      std::uint32_t take_keyframe_request() override { return 0; }
      bool capture_requested() const override { return true; }
      bool input_requested() const override { return true; }
      std::optional<StreamProfile> negotiated_profile() const override {
        return std::nullopt;
      }
      WorkMode work_mode() const override { return WorkMode::ExtendedDisplay; }
      void pump() override {}
      void stop() override {}
      bool send_mic_control(MicControlMessage) override { return true; }
      std::uint64_t id_{0};
      deskmate::platform::AoaIdentity identity_;
    };

    HostController controller;
    auto& vm = HostControllerDisplayTestAccess::virtual_mic(controller);
    auto ch_a = std::make_shared<HostControllerDisplayTestAccess::Channel>();
    ch_a->link_id = 501;
    ch_a->session = std::make_shared<NoopMicSession>(ch_a->link_id);
    auto ch_b = std::make_shared<HostControllerDisplayTestAccess::Channel>();
    ch_b->link_id = 502;
    ch_b->session = std::make_shared<NoopMicSession>(ch_b->link_id);
    HostControllerDisplayTestAccess::add(controller, ch_a);
    HostControllerDisplayTestAccess::add(controller, ch_b);

    MicControlMessage ack{};
    ack.command = MicControlCommand::StatusReport;
    ack.flags = kMicControlFlagAck;
    ack.channels = kDefaultMicChannels;
    ack.sample_rate_hz = kDefaultMicSampleRateHz;

    const auto acq_a1 =
        HostControllerDisplayTestAccess::acquire_mic(controller, ch_a, ack);
    CHECK(acq_a1.acquired);
    CHECK(ch_a->mic_owner_gen.load(std::memory_order_acquire) ==
          acq_a1.generation);

    // Concurrent writers for A and B racing with A -> B -> A -> B preemption.
    std::atomic<bool> stop{false};
    std::atomic<std::uint64_t> gen_a{acq_a1.generation};
    std::atomic<std::uint64_t> gen_b{0};
    std::atomic<std::uint64_t> stale_samples{0};

    std::thread writer_a([&]() {
      while (!stop.load(std::memory_order_acquire)) {
        const std::uint64_t g = gen_a.load(std::memory_order_acquire);
        if (g != 0) {
          float rms = 0.0F;
          (void)vm.write_pcm_s16_if_owner(ch_a->link_id, g, pcm_a.data(),
                                          pcm_a.size(), 1, false, &rms);
        }
      }
    });
    std::thread writer_b([&]() {
      while (!stop.load(std::memory_order_acquire)) {
        const std::uint64_t g = gen_b.load(std::memory_order_acquire);
        if (g != 0) {
          float rms = 0.0F;
          (void)vm.write_pcm_s16_if_owner(ch_b->link_id, g, pcm_b.data(),
                                          pcm_b.size(), 1, false, &rms);
        }
      }
    });

    for (int i = 0; i < 400; ++i) {
      if (i % 2 == 0) {
        gen_b.store(0, std::memory_order_release);
        const auto res =
            HostControllerDisplayTestAccess::acquire_mic(controller, ch_b, ack);
        CHECK(res.acquired);
        CHECK(vm.available_frames() == 0);
        // Stale gen from A must fail immediately after B takes ownership.
        if (vm.write_pcm_s16_if_owner(ch_a->link_id, acq_a1.generation,
                                      pcm_a.data(), pcm_a.size(), 1, false,
                                      nullptr)) {
          stale_samples.fetch_add(1, std::memory_order_relaxed);
        }
        gen_b.store(res.generation, std::memory_order_release);
      } else {
        gen_a.store(0, std::memory_order_release);
        const auto res =
            HostControllerDisplayTestAccess::acquire_mic(controller, ch_a, ack);
        CHECK(res.acquired);
        CHECK(vm.available_frames() == 0);
        // ABA: A's original gen_a1 must STILL be rejected even though A owns!
        if (vm.write_pcm_s16_if_owner(ch_a->link_id, acq_a1.generation,
                                      pcm_a.data(), pcm_a.size(), 1, false,
                                      nullptr)) {
          stale_samples.fetch_add(1, std::memory_order_relaxed);
        }
        gen_a.store(res.generation, std::memory_order_release);
      }
      std::this_thread::yield();
    }

    const std::uint64_t final_active =
        HostControllerDisplayTestAccess::active_mic_link_id(controller);
    HostControllerDisplayTestAccess::release_mic(
        controller, final_active == ch_a->link_id ? ch_a : ch_b);
    gen_a.store(0, std::memory_order_release);
    gen_b.store(0, std::memory_order_release);
    stop.store(true, std::memory_order_release);
    writer_a.join();
    writer_b.join();

    CHECK(stale_samples.load() == 0);
    CHECK(vm.available_frames() == 0);
    CHECK(HostControllerDisplayTestAccess::active_mic_link_id(controller) == 0);
    CHECK(ch_a->mic_owner_gen.load(std::memory_order_acquire) == 0);
    CHECK(ch_b->mic_owner_gen.load(std::memory_order_acquire) == 0);
  }
#endif
}

#ifndef _WIN32
void test_p0_02_mic_start_stop_send_failure_and_deferred_stop() {
  using namespace deskmate::windows;
  using namespace deskmate::protocol;

  struct ControllableMicSession final : public LinkSession {
    explicit ControllableMicSession(std::uint64_t id) : id_(id) {
      identity_.serial = "p0-02-mic-" + std::to_string(id);
    }
    std::uint64_t id() const override { return id_; }
    const deskmate::platform::AoaIdentity& identity() const override {
      return identity_;
    }
    SessionState state() const override {
      return state_.load(std::memory_order_acquire);
    }
    std::string negotiated_summary() const override { return {}; }
    LinkStats stats() const override { return {}; }
    void submit_video(std::vector<std::uint8_t>, std::uint64_t, bool) override {}
    std::vector<InputEvent> take_input() override { return {}; }
    std::uint32_t take_keyframe_request() override { return 0; }
    bool capture_requested() const override { return true; }
    bool input_requested() const override { return true; }
    std::optional<StreamProfile> negotiated_profile() const override {
      return std::nullopt;
    }
    WorkMode work_mode() const override { return WorkMode::ExtendedDisplay; }
    void pump() override {}
    void stop() override {}
    bool send_mic_control(MicControlMessage msg) override {
      std::lock_guard lock(mu_);
      if (force_fail_send_.load(std::memory_order_acquire) ||
          state_.load(std::memory_order_acquire) != SessionState::Streaming) {
        rejected_.push_back(msg);
        return false;
      }
      sent_.push_back(msg);
      return true;
    }

    std::uint64_t id_{0};
    deskmate::platform::AoaIdentity identity_;
    std::atomic<SessionState> state_{SessionState::Streaming};
    std::atomic<bool> force_fail_send_{false};
    std::mutex mu_;
    std::vector<MicControlMessage> sent_;
    std::vector<MicControlMessage> rejected_;
  };

  HostController controller;
  auto& vm = HostControllerDisplayTestAccess::virtual_mic(controller);
  auto ch_a = std::make_shared<HostControllerDisplayTestAccess::Channel>();
  ch_a->link_id = 801;
  auto sess_a = std::make_shared<ControllableMicSession>(ch_a->link_id);
  ch_a->session = sess_a;
  auto ch_b = std::make_shared<HostControllerDisplayTestAccess::Channel>();
  ch_b->link_id = 802;
  auto sess_b = std::make_shared<ControllableMicSession>(ch_b->link_id);
  ch_b->session = sess_b;
  HostControllerDisplayTestAccess::add(controller, ch_a);
  HostControllerDisplayTestAccess::add(controller, ch_b);

  MicControlMessage start_msg{};
  start_msg.command = MicControlCommand::Start;
  start_msg.channels = kDefaultMicChannels;
  start_msg.sample_rate_hz = kDefaultMicSampleRateHz;

  // 1) Start in non-Streaming state (Paused) must fail cleanly without claiming
  // ownership or setting mic_enabled.
  sess_a->state_.store(SessionState::Paused, std::memory_order_release);
  const auto paused_start =
      HostControllerDisplayTestAccess::acquire_mic(controller, ch_a, start_msg);
  CHECK(!paused_start.acquired);
  CHECK(paused_start.send_failed);
  CHECK(!ch_a->mic_enabled.load(std::memory_order_acquire));
  CHECK(ch_a->mic_owner_gen.load(std::memory_order_acquire) == 0);
  CHECK(HostControllerDisplayTestAccess::active_mic_link_id(controller) == 0);

  // 2) Start when state() is Streaming but send_mic_control returns false must
  // roll back ownership and keep virtual mic stopped/silenced.
  sess_a->state_.store(SessionState::Streaming, std::memory_order_release);
  sess_a->force_fail_send_.store(true, std::memory_order_release);
  const auto fail_send_start =
      HostControllerDisplayTestAccess::acquire_mic(controller, ch_a, start_msg);
  CHECK(!fail_send_start.acquired);
  CHECK(fail_send_start.send_failed);
  CHECK(!ch_a->mic_enabled.load(std::memory_order_acquire));
  CHECK(ch_a->mic_owner_gen.load(std::memory_order_acquire) == 0);
  CHECK(HostControllerDisplayTestAccess::active_mic_link_id(controller) == 0);
  CHECK(vm.available_frames() == 0);
  sess_a->force_fail_send_.store(false, std::memory_order_release);

  // 3) Valid Start succeeds; write PCM sample to confirm active owner.
  const auto ok_start =
      HostControllerDisplayTestAccess::acquire_mic(controller, ch_a, start_msg);
  CHECK(ok_start.acquired);
  CHECK(!ok_start.send_failed);
  CHECK(ch_a->mic_enabled.load(std::memory_order_acquire));
  std::vector<std::uint8_t> pcm(128 * sizeof(std::int16_t), 0x20);
  CHECK(vm.write_pcm_s16_if_owner(ch_a->link_id, ok_start.generation,
                                  pcm.data(), pcm.size(), 1, false, nullptr));
  CHECK(vm.available_frames() == 128);

  // 4) Non-Streaming Start on B must NOT preempt active owner A.
  sess_b->state_.store(SessionState::Reconfiguring, std::memory_order_release);
  const auto bad_b =
      HostControllerDisplayTestAccess::acquire_mic(controller, ch_b, start_msg);
  CHECK(!bad_b.acquired);
  CHECK(bad_b.send_failed);
  CHECK(HostControllerDisplayTestAccess::active_mic_link_id(controller) ==
        ch_a->link_id);
  CHECK(ch_a->mic_enabled.load(std::memory_order_acquire));

  // 5) Stop on A while transiently Reconfiguring: immediately releases local
  // ownership & silences virtual mic, latches mic_stop_pending, and flushes
  // Stop once session returns to Streaming.
  sess_a->state_.store(SessionState::Reconfiguring, std::memory_order_release);
  bool stop_deferred = false;
  CHECK(!HostControllerDisplayTestAccess::release_mic_and_send_stop(
      controller, ch_a, &stop_deferred));
  CHECK(stop_deferred);
  CHECK(!ch_a->mic_enabled.load(std::memory_order_acquire));
  CHECK(ch_a->mic_owner_gen.load(std::memory_order_acquire) == 0);
  CHECK(HostControllerDisplayTestAccess::active_mic_link_id(controller) == 0);
  CHECK(vm.available_frames() == 0);
  CHECK(!vm.write_pcm_s16_if_owner(ch_a->link_id, ok_start.generation,
                                   pcm.data(), pcm.size(), 1, false, nullptr));
  CHECK(ch_a->mic_stop_pending.load(std::memory_order_acquire));
  // Still Reconfiguring -> flush does not send yet.
  CHECK(!HostControllerDisplayTestAccess::flush_pending_mic_stop(controller,
                                                                 ch_a));
  CHECK(ch_a->mic_stop_pending.load(std::memory_order_acquire));
  // Return to Streaming -> deferred Stop is sent and flag cleared.
  sess_a->state_.store(SessionState::Streaming, std::memory_order_release);
  CHECK(HostControllerDisplayTestAccess::flush_pending_mic_stop(controller,
                                                                ch_a));
  CHECK(!ch_a->mic_stop_pending.load(std::memory_order_acquire));
  {
    std::lock_guard lock(sess_a->mu_);
    CHECK(!sess_a->sent_.empty());
    CHECK(sess_a->sent_.back().command == MicControlCommand::Stop);
  }

  // 6) Preemption when old owner A is non-Streaming: immediately releases A's
  // local ownership, latches A's mic_stop_pending, starts B, and flushes A's
  // deferred Stop once A returns to Streaming.
  const auto a2 =
      HostControllerDisplayTestAccess::acquire_mic(controller, ch_a, start_msg);
  CHECK(a2.acquired);
  sess_a->state_.store(SessionState::Paused, std::memory_order_release);
  sess_b->state_.store(SessionState::Streaming, std::memory_order_release);
  const auto b_ok =
      HostControllerDisplayTestAccess::acquire_mic(controller, ch_b, start_msg);
  CHECK(b_ok.acquired);
  CHECK(b_ok.preempted == ch_a);
  CHECK(b_ok.preempted_stop_deferred);
  CHECK(!ch_a->mic_enabled.load(std::memory_order_acquire));
  CHECK(ch_a->mic_stop_pending.load(std::memory_order_acquire));
  CHECK(ch_b->mic_enabled.load(std::memory_order_acquire));
  CHECK(HostControllerDisplayTestAccess::active_mic_link_id(controller) ==
        ch_b->link_id);
  {
    std::lock_guard lock(sess_a->mu_);
    sess_a->sent_.clear();
  }
  sess_a->state_.store(SessionState::Streaming, std::memory_order_release);
  CHECK(HostControllerDisplayTestAccess::flush_pending_mic_stop(controller,
                                                                ch_a));
  CHECK(!ch_a->mic_stop_pending.load(std::memory_order_acquire));
  {
    std::lock_guard lock(sess_a->mu_);
    CHECK(sess_a->sent_.size() == 1);
    CHECK(sess_a->sent_[0].command == MicControlCommand::Stop);
  }

  // 7) Fresh Start success clears any stale mic_stop_pending on that link.
  ch_b->mic_stop_pending.store(true, std::memory_order_release);
  const auto b_refresh =
      HostControllerDisplayTestAccess::acquire_mic(controller, ch_b, start_msg);
  CHECK(b_refresh.acquired);
  CHECK(!ch_b->mic_stop_pending.load(std::memory_order_acquire));

  HostControllerDisplayTestAccess::release_mic(controller, ch_b);
}
#endif

void test_windows_external_mouse_injection() {
  using deskmate::protocol::InputEvent;
  using deskmate::protocol::InputKind;
  using deskmate::windows::DesktopRect;
  using deskmate::windows::InjectorTarget;
  using deskmate::windows::InputInjector;
  using deskmate::windows::MouseActionKind;
  using deskmate::windows::MouseButtonKind;

  auto make_mouse = [](std::uint8_t action, std::uint16_t flags,
                       std::uint32_t button, float x, float y, float dx,
                       float dy) {
    InputEvent ev{};
    ev.kind = InputKind::Mouse;
    ev.pointer_id = action;
    ev.flags = flags;
    ev.keycode = button;
    ev.x = x;
    ev.y = y;
    ev.dx = dx;
    ev.dy = dy;
    return ev;
  };

  // 1) Relative move with fractional remainder accumulation + gain scaling.
  {
    MockTouchSink sink;
    InputInjector injector(InjectorTarget{0, 0, 0, 0}, &sink);
    injector.set_pointer_speed_gain(1.0);
    // Positive slow movement: 0.4 + 0.4 + 0.4 = 1.2 -> emits (1, 0), rem 0.2.
    CHECK(injector.inject(make_mouse(deskmate::protocol::kMouseActionMove,
                                     deskmate::protocol::kMouseFlagRelative, 0,
                                     0.0F, 0.0F, 0.4F, -0.4F)));
    CHECK(sink.relative_moves.empty());
    CHECK(injector.inject(make_mouse(deskmate::protocol::kMouseActionMove,
                                     deskmate::protocol::kMouseFlagRelative, 0,
                                     0.0F, 0.0F, 0.4F, -0.4F)));
    CHECK(sink.relative_moves.empty());
    CHECK(injector.inject(make_mouse(deskmate::protocol::kMouseActionMove,
                                     deskmate::protocol::kMouseFlagRelative, 0,
                                     0.0F, 0.0F, 0.4F, -0.4F)));
    CHECK(sink.relative_moves.size() == 1U);
    CHECK(sink.relative_moves[0].first == 1);
    CHECK(sink.relative_moves[0].second == -1);

    // Gain scaling: 1.5x * 2.0 = 3.0.
    sink.relative_moves.clear();
    injector.set_pointer_speed_gain(2.0);
    CHECK(injector.inject(make_mouse(deskmate::protocol::kMouseActionMove,
                                     deskmate::protocol::kMouseFlagRelative, 0,
                                     0.0F, 0.0F, 1.5F, -2.5F)));
    CHECK(sink.relative_moves.size() == 1U);
    CHECK(sink.relative_moves[0].first == 3);
    CHECK(sink.relative_moves[0].second == -5);
  }

  // 2) Absolute move within target bounds, primary screen override, and
  //    work_mode=2 empty target fallback.
  {
    MockTouchSink sink;
    sink.primary_bounds = DesktopRect{0, 0, 2560, 1440};
    InputInjector injector(InjectorTarget{1920, 100, 1001, 501}, &sink);

    CHECK(injector.inject(make_mouse(deskmate::protocol::kMouseActionMove, 0, 0,
                                     0.5F, 0.5F, 0.0F, 0.0F)));
    CHECK(sink.mouse_events.size() == 1U);
    CHECK(sink.mouse_events[0].first == MouseActionKind::Move);
    CHECK(sink.mouse_events[0].second.first == 2420);
    CHECK(sink.mouse_events[0].second.second == 350);

    // kMouseFlagPrimaryScreen routes to primary_bounds even with active target.
    CHECK(injector.inject(make_mouse(
        deskmate::protocol::kMouseActionMove,
        deskmate::protocol::kMouseFlagPrimaryScreen, 0, 1.0F, 1.0F, 0.0F,
        0.0F)));
    CHECK(sink.mouse_events.size() == 2U);
    CHECK(sink.mouse_events[1].second.first == 2559);
    CHECK(sink.mouse_events[1].second.second == 1439);

    // Empty target (work_mode=2 KeyboardTrackpad) still works and falls back
    // to primary_screen_bounds.
    InputInjector no_display_inj(InjectorTarget{0, 0, 0, 0}, &sink);
    sink.mouse_events.clear();
    CHECK(no_display_inj.inject(make_mouse(deskmate::protocol::kMouseActionMove,
                                           0, 0, 0.0F, 0.5F, 0.0F, 0.0F)));
    CHECK(sink.mouse_events.size() == 1U);
    CHECK(sink.mouse_events[0].second.first == 0);
    CHECK(sink.mouse_events[0].second.second == 720);
  }

  // 3) All 5 buttons down/up, positioned click, duplicate down & unmatched up.
  {
    MockTouchSink sink;
    InputInjector injector(InjectorTarget{0, 0, 1001, 501}, &sink);
    const std::array<std::pair<std::uint32_t, MouseButtonKind>, 5> kAllBtns = {{
        {deskmate::protocol::kMouseButtonLeft, MouseButtonKind::Left},
        {deskmate::protocol::kMouseButtonRight, MouseButtonKind::Right},
        {deskmate::protocol::kMouseButtonMiddle, MouseButtonKind::Middle},
        {deskmate::protocol::kMouseButtonBack, MouseButtonKind::Back},
        {deskmate::protocol::kMouseButtonForward, MouseButtonKind::Forward},
    }};
    for (const auto& [code, kind] : kAllBtns) {
      // Unmatched up must be ignored.
      CHECK(injector.inject(
          make_mouse(deskmate::protocol::kMouseActionButtonUp, 0, code, 0.0F,
                     0.0F, 0.0F, 0.0F)));
      CHECK(sink.button_events.empty());

      // Down with position moves cursor first, then presses button.
      CHECK(injector.inject(make_mouse(
          deskmate::protocol::kMouseActionButtonDown,
          deskmate::protocol::kMouseFlagHasPosition, code, 0.5F, 0.5F, 0.0F,
          0.0F)));
      CHECK(sink.mouse_events.size() == 1U);
      CHECK(sink.mouse_events[0].second.first == 500);
      CHECK(sink.mouse_events[0].second.second == 250);
      CHECK(sink.button_events.size() == 1U);
      CHECK(sink.button_events[0].first == kind);
      CHECK(sink.button_events[0].second);

      // Duplicate down must be ignored.
      CHECK(injector.inject(
          make_mouse(deskmate::protocol::kMouseActionButtonDown, 0, code, 0.0F,
                     0.0F, 0.0F, 0.0F)));
      CHECK(sink.button_events.size() == 1U);

      // Up releases button.
      CHECK(injector.inject(
          make_mouse(deskmate::protocol::kMouseActionButtonUp, 0, code, 0.0F,
                     0.0F, 0.0F, 0.0F)));
      CHECK(sink.button_events.size() == 2U);
      CHECK(sink.button_events[1].first == kind);
      CHECK(!sink.button_events[1].second);

      sink.mouse_events.clear();
      sink.button_events.clear();
    }
    CHECK(injector.pressed_mouse_button_mask() == 0);

    // Invalid action / invalid button rejected cleanly.
    const auto before_drop = injector.dropped_events();
    CHECK(!injector.inject(make_mouse(99, 0, 1, 0.0F, 0.0F, 0.0F, 0.0F)));
    CHECK(!injector.inject(make_mouse(
        deskmate::protocol::kMouseActionButtonDown, 0, 99, 0.0F, 0.0F, 0.0F,
        0.0F)));
    CHECK(injector.dropped_events() == before_drop + 2U);
  }

  // 4) Discrete scroll, smooth scroll accumulation, and overflow clamping.
  {
    MockTouchSink sink;
    InputInjector injector(InjectorTarget{0, 0, 0, 0}, &sink);

    CHECK(injector.inject(make_mouse(deskmate::protocol::kMouseActionScroll, 0,
                                     0, 0.0F, 0.0F, 2.0F, -3.0F)));
    CHECK(sink.wheel_deltas.size() == 1U);
    CHECK(sink.wheel_deltas[0].first == 240);
    CHECK(sink.wheel_deltas[0].second == -360);

    // Overflow clamping to safe signed 16-bit WHEEL_DELTA multiple (±32760).
    sink.wheel_deltas.clear();
    CHECK(injector.inject(make_mouse(deskmate::protocol::kMouseActionScroll, 0,
                                     0, 0.0F, 0.0F, 1.0e9F, -1.0e9F)));
    CHECK(sink.wheel_deltas.size() == 1U);
    CHECK(sink.wheel_deltas[0].first == 32760);
    CHECK(sink.wheel_deltas[0].second == -32760);

    // Smooth scroll accumulates sub-unit deltas cleanly.
    sink.wheel_deltas.clear();
    CHECK(injector.inject(make_mouse(
        deskmate::protocol::kMouseActionScroll,
        deskmate::protocol::kMouseFlagSmoothScroll, 0, 0.0F, 0.0F, 0.1F,
        -0.15F)));
    CHECK(sink.wheel_deltas.empty());
    CHECK(injector.inject(make_mouse(
        deskmate::protocol::kMouseActionScroll,
        deskmate::protocol::kMouseFlagSmoothScroll, 0, 0.0F, 0.0F, 0.2F,
        -0.15F)));
    CHECK(sink.wheel_deltas.size() == 1U);
    CHECK(sink.wheel_deltas[0].first == 1);
    CHECK(sink.wheel_deltas[0].second == -1);
  }

  // 5) ReleaseAll and reset() release all held buttons & clear fractional rem.
  {
    MockTouchSink sink;
    InputInjector injector(InjectorTarget{0, 0, 0, 0}, &sink);
    CHECK(injector.inject(make_mouse(
        deskmate::protocol::kMouseActionButtonDown, 0,
        deskmate::protocol::kMouseButtonLeft, 0.0F, 0.0F, 0.0F, 0.0F)));
    CHECK(injector.inject(make_mouse(
        deskmate::protocol::kMouseActionButtonDown, 0,
        deskmate::protocol::kMouseButtonBack, 0.0F, 0.0F, 0.0F, 0.0F)));
    CHECK(injector.inject(make_mouse(deskmate::protocol::kMouseActionMove,
                                     deskmate::protocol::kMouseFlagRelative, 0,
                                     0.0F, 0.0F, 0.6F, 0.0F)));
    sink.button_events.clear();
    sink.relative_moves.clear();

    CHECK(injector.inject(make_mouse(deskmate::protocol::kMouseActionReleaseAll,
                                     0, 0, 0.0F, 0.0F, 0.0F, 0.0F)));
    CHECK(injector.pressed_mouse_button_mask() == 0);
    CHECK(sink.button_events.size() == 2U);
    CHECK(!sink.button_events[0].second);
    CHECK(!sink.button_events[1].second);

    // Fractional remainder was cleared: +0.6 should NOT cross 1.0 now.
    CHECK(injector.inject(make_mouse(deskmate::protocol::kMouseActionMove,
                                     deskmate::protocol::kMouseFlagRelative, 0,
                                     0.0F, 0.0F, 0.6F, 0.0F)));
    CHECK(sink.relative_moves.empty());

    // reset() also releases held buttons and clears remainders.
    CHECK(injector.inject(make_mouse(
        deskmate::protocol::kMouseActionButtonDown, 0,
        deskmate::protocol::kMouseButtonForward, 0.0F, 0.0F, 0.0F, 0.0F)));
    sink.button_events.clear();
    injector.reset();
    CHECK(injector.pressed_mouse_button_mask() == 0);
    CHECK(sink.button_events.size() == 1U);
    CHECK(sink.button_events[0].first == MouseButtonKind::Forward);
    CHECK(!sink.button_events[0].second);

    CHECK(injector.inject(make_mouse(deskmate::protocol::kMouseActionMove,
                                     deskmate::protocol::kMouseFlagRelative, 0,
                                     0.0F, 0.0F, 0.6F, 0.0F)));
    CHECK(sink.relative_moves.empty());
  }
}

void test_p1_04_priority_bitrate_hard_ceiling_and_abr_guard() {
  using namespace deskmate::windows;
  // User max bitrate resolution (manual clamp + Auto preset/USB-speed caps).
  CHECK(resolve_user_max_bitrate_kbps(
            deskmate::protocol::StreamQualityPreset::Standard, 15, false) ==
        15000U);
  CHECK(resolve_user_max_bitrate_kbps(
            deskmate::protocol::StreamQualityPreset::Standard, 3, false) ==
        5000U);
  CHECK(resolve_user_max_bitrate_kbps(
            deskmate::protocol::StreamQualityPreset::TextSharp, 200, false) ==
        120000U);
  CHECK(resolve_user_max_bitrate_kbps(
            deskmate::protocol::StreamQualityPreset::Standard, 0, false) ==
        24000U);
  CHECK(resolve_user_max_bitrate_kbps(
            deskmate::protocol::StreamQualityPreset::TextSharp, 0, true) ==
        36000U);
  CHECK(resolve_user_max_bitrate_kbps(
            deskmate::protocol::StreamQualityPreset::TextSharp, 0, false) ==
        60000U);

  // Unified constraint formula: min(user_max, link_abr, multi_device_budget,
  // encoder_max) clamped to [encoder_min, encoder_max].
  CHECK(compute_constrained_bitrate_kbps(BitrateConstraintInput{
            15000U, 0U, 22326U, kMinDynamicBitrateKbps,
            kMaxDynamicBitrateKbps}) == 15000U);
  CHECK(compute_constrained_bitrate_kbps(BitrateConstraintInput{
            15000U, 10000U, 14884U, kMinDynamicBitrateKbps,
            kMaxDynamicBitrateKbps}) == 10000U);
  CHECK(compute_constrained_bitrate_kbps(BitrateConstraintInput{
            15000U, 15000U, 7674U, kMinDynamicBitrateKbps,
            kMaxDynamicBitrateKbps}) == 7674U);
  CHECK(compute_constrained_bitrate_kbps(BitrateConstraintInput{
            15000U, 2000U, 15000U, kMinDynamicBitrateKbps,
            kMaxDynamicBitrateKbps}) == kMinDynamicBitrateKbps);
  CHECK(compute_constrained_bitrate_kbps(BitrateConstraintInput{
            0U, 150000U, 140000U, kMinDynamicBitrateKbps,
            kMaxDynamicBitrateKbps}) == kMaxDynamicBitrateKbps);

  // Report example: user cap 15 Mbps, prioritized (1.6) vs background (0.55).
  {
    const std::vector<PriorityBudgetEntry> entries{
        PriorityBudgetEntry{15000U, 0U, 15000U,
                            priority_tier_weight("prioritized"),
                            kMinDynamicBitrateKbps, kMaxDynamicBitrateKbps},
        PriorityBudgetEntry{15000U, 0U, 15000U,
                            priority_tier_weight("background"),
                            kMinDynamicBitrateKbps, kMaxDynamicBitrateKbps},
    };
    const auto allocs = allocate_priority_bitrate_budgets(entries);
    CHECK(allocs.size() == 2U);
    CHECK(allocs[0].relative_share > 1.48 && allocs[0].relative_share < 1.50);
    CHECK(allocs[0].multi_device_budget_kbps > 15000U);
    CHECK(allocs[0].final_bitrate_kbps == 15000U);
    CHECK(allocs[1].final_bitrate_kbps > 7600U &&
          allocs[1].final_bitrate_kbps < 7750U);
    CHECK(allocs[1].final_bitrate_kbps < allocs[0].final_bitrate_kbps);
  }

  // Weak-network ABR drop: prioritized device at 10 Mbps ABR must NOT be
  // pulled back up to the 15 Mbps user cap by priority weighting.
  {
    const std::vector<PriorityBudgetEntry> entries{
        PriorityBudgetEntry{15000U, 10000U, 15000U,
                            priority_tier_weight("prioritized"),
                            kMinDynamicBitrateKbps, kMaxDynamicBitrateKbps},
        PriorityBudgetEntry{15000U, 15000U, 15000U,
                            priority_tier_weight("background"),
                            kMinDynamicBitrateKbps, kMaxDynamicBitrateKbps},
    };
    const auto allocs = allocate_priority_bitrate_budgets(entries);
    CHECK(allocs.size() == 2U);
    CHECK(allocs[0].final_bitrate_kbps == 10000U);
    CHECK(allocs[1].final_bitrate_kbps < 15000U);
  }
}

void test_p1_05_dynamic_bitrate_failure_backoff_and_recreate() {
  using namespace deskmate::windows;
  // Scenario 1: first failure does not update applied -> backoff -> retry succeeds.
  {
    DynamicBitratePolicy policy;
    policy.sync_applied(15000U);
    CHECK(policy.last_applied_kbps == 15000U);

    policy.request(10000U);
    CHECK(policy.evaluate(0) == DynamicBitrateAction::ApplyNow);
    CHECK(!policy.record_failure(0));
    CHECK(policy.last_applied_kbps == 15000U);
    CHECK(policy.requested_kbps == 10000U);
    CHECK(policy.pending);
    CHECK(policy.consecutive_failures == 1U);

    // Repeating the same request during backoff must not clear backoff.
    policy.request(10000U);
    CHECK(policy.evaluate(100) == DynamicBitrateAction::None);
    CHECK(policy.evaluate(249) == DynamicBitrateAction::None);
    CHECK(policy.evaluate(250) == DynamicBitrateAction::ApplyNow);

    policy.record_success(10000U);
    CHECK(policy.last_applied_kbps == 10000U);
    CHECK(!policy.pending);
    CHECK(!policy.recreate_needed);
    CHECK(policy.consecutive_failures == 0U);
  }

  // Scenario 2: consecutive failures reach threshold -> controlled recreate.
  {
    DynamicBitratePolicy policy;
    policy.sync_applied(15000U);
    policy.request(8000U);

    CHECK(policy.evaluate(0) == DynamicBitrateAction::ApplyNow);
    CHECK(!policy.record_failure(0));
    CHECK(policy.last_applied_kbps == 15000U);
    CHECK(policy.evaluate(249) == DynamicBitrateAction::None);

    CHECK(policy.evaluate(250) == DynamicBitrateAction::ApplyNow);
    CHECK(!policy.record_failure(250));
    CHECK(policy.last_applied_kbps == 15000U);
    CHECK(policy.evaluate(749) == DynamicBitrateAction::None);

    CHECK(policy.evaluate(750) == DynamicBitrateAction::ApplyNow);
    CHECK(policy.record_failure(750));
    CHECK(policy.last_applied_kbps == 15000U);
    CHECK(policy.recreate_needed);
    CHECK(policy.evaluate(750) == DynamicBitrateAction::RecreateEncoder);

    // Failed recreate backs off instead of tight-looping.
    policy.record_recreate_result(false, 0U, 750);
    CHECK(policy.recreate_needed);
    CHECK(policy.last_applied_kbps == 15000U);
    CHECK(policy.evaluate(2749) == DynamicBitrateAction::None);
    CHECK(policy.evaluate(2750) == DynamicBitrateAction::RecreateEncoder);

    // Successful recreate commits the new applied bitrate.
    policy.record_recreate_result(true, 8000U, 2750);
    CHECK(policy.last_applied_kbps == 8000U);
    CHECK(!policy.pending);
    CHECK(!policy.recreate_needed);
    CHECK(policy.consecutive_failures == 0U);
  }

  // Scenario 3: resetting applied state preserves requested target.
  {
    DynamicBitratePolicy policy;
    policy.sync_applied(15000U);
    policy.request(9000U);
    policy.reset_applied();
    CHECK(policy.last_applied_kbps == 0U);
    CHECK(policy.requested_kbps == 9000U);
    CHECK(policy.pending);
    CHECK(policy.evaluate(0) == DynamicBitrateAction::ApplyNow);
  }
}

void test_p1_06_cpu_readback_pending_frame_not_lost() {
  using namespace deskmate::windows;
  PendingCaptureFrameState state;
  // Last desktop change lands in CPU staging buffer and is skipped due to congestion.
  state.on_cpu_frame_copied();
  state.on_encode_submitted(false, false);
  CHECK(state.cpu_frame_unencoded);
  CHECK(state.has_valid_cpu_staging);
  CHECK(!state.vp_frame_unencoded);

  // While congested or pacing-blocked, nothing is submitted.
  CHECK(state.choose_idle_action(true, true, false) ==
        IdleCaptureRetryAction::None);
  CHECK(state.choose_idle_action(false, false, false) ==
        IdleCaptureRetryAction::None);

  // Desktop is now permanently static; once congestion clears, pending CPU frame
  // must be flushed BEFORE cursor-only or static repeat frames.
  CHECK(state.choose_idle_action(false, true, true) ==
        IdleCaptureRetryAction::SubmitPendingCpuFrame);
  CHECK(state.choose_idle_action(false, true, false) ==
        IdleCaptureRetryAction::SubmitPendingCpuFrame);

  // Transient submit failure keeps pending CPU frame armed for retry.
  state.on_encode_submitted(false, false);
  CHECK(state.cpu_frame_unencoded);
  CHECK(state.choose_idle_action(false, true, false) ==
        IdleCaptureRetryAction::SubmitPendingCpuFrame);

  // Once submitted successfully, static repeats resume with the updated frame.
  state.on_encode_submitted(false, true);
  CHECK(!state.cpu_frame_unencoded);
  CHECK(state.choose_idle_action(false, true, false) ==
        IdleCaptureRetryAction::SubmitCachedFrameIfDue);

  // Switching capture paths clears the superseded buffer's pending flag.
  state.on_vp_frame_copied();
  CHECK(state.vp_frame_unencoded);
  state.on_cpu_frame_copied();
  CHECK(state.cpu_frame_unencoded);
  CHECK(!state.vp_frame_unencoded);

  // VP rebuild must not drop a valid pending CPU frame.
  state.reset_vp();
  CHECK(state.cpu_frame_unencoded);
  CHECK(!state.has_valid_vp_input);

  // Full reset and CPU reset clear pending CPU state.
  state.reset_cpu();
  CHECK(!state.cpu_frame_unencoded);
  CHECK(!state.has_valid_cpu_staging);
  state.on_cpu_frame_copied();
  state.on_vp_frame_copied();
  state.reset();
  CHECK(!state.cpu_frame_unencoded);
  CHECK(!state.has_valid_cpu_staging);
  CHECK(!state.vp_frame_unencoded);
  CHECK(!state.has_valid_vp_input);
}

void test_v261_windows_virtual_display_compat_fixes() {
  using namespace deskmate::windows;

  const std::string kExpectedResolutionConflictMsg =
      "创建扩展屏时检测到电脑主屏分辨率发生变化，已停止扩展以保护原有显示设置。请重试，或切换至镜像主屏。";

  auto make_path = [](std::uint32_t adapter_low, std::uint32_t target_id,
                      std::uint32_t source_id, bool active,
                      DisplayPathKind kind, std::uint32_t sm_idx,
                      std::uint32_t tm_idx, std::uint32_t width,
                      std::uint32_t height, std::int32_t pos_x,
                      std::int32_t pos_y, std::uint32_t refresh_num,
                      std::uint32_t refresh_den, bool is_primary,
                      CcdRotation rot = CcdRotation::Identity,
                      bool available = true) {
    DisplayPathState s;
    s.address = {adapter_low, 0, target_id};
    s.source_adapter_low = adapter_low;
    s.source_adapter_high = 0;
    s.source_id = source_id;
    s.active = active;
    s.target_available = available;
    s.kind = kind;
    s.source_mode_index = sm_idx;
    s.target_mode_index = tm_idx;
    s.source_mode.valid = true;
    s.source_mode.width = width;
    s.source_mode.height = height;
    s.source_mode.pos_x = pos_x;
    s.source_mode.pos_y = pos_y;
    s.source_mode.is_primary = is_primary;
    s.source_mode.refresh_num = refresh_num;
    s.source_mode.refresh_den = refresh_den;
    s.source_mode.rotation = rot;
    return s;
  };

  auto make_vmon = [](std::uintptr_t handle, const char* name,
                      std::uint32_t adapter_low, std::uint32_t target_id,
                      int width = 2560, int height = 1600, int hz = 60) {
    MonitorInfo m;
    m.handle = handle;
    m.name = name;
    m.is_virtual = true;
    m.primary = false;
    m.adapter_low = adapter_low;
    m.adapter_high = 0;
    m.target_id = target_id;
    m.width = width;
    m.height = height;
    m.refresh_hz = hz;
    return m;
  };

  const DisplayPathState phys_1920 =
      make_path(1, 10, 0, true, DisplayPathKind::Physical, 0, 1, 1920, 1200, 0,
                0, 120, 1, true, CcdRotation::Identity);
  const DisplayPathState phys_2560 =
      make_path(1, 10, 0, true, DisplayPathKind::Physical, 0, 1, 2560, 1600, 0,
                0, 60, 1, true, CcdRotation::Identity);
  const DisplayPathState virt_2560 =
      make_path(2, 101, 1, true, DisplayPathKind::Virtual, 2, 3, 2560, 1600,
                1920, 0, 60, 1, false, CcdRotation::Rotate90);
  const DisplayPathAddress virt_target{2, 0, 101};

  // --- 1. Phase 1 diagnostic snapshots & Phase 2 strict-first SetDisplayConfig
  {
    const std::string pre_snap =
        format_display_config_snapshot("pre_add", {phys_1920});
    CHECK(pre_snap.find("stage=pre_add") != std::string::npos);
    CHECK(pre_snap.find("1920x1200@120Hz") != std::string::npos);
    CHECK(pre_snap.find("pos=(0,0)") != std::string::npos);
    CHECK(pre_snap.find("rot=0") != std::string::npos);
    CHECK(pre_snap.find("src=1:0/s0") != std::string::npos);
    CHECK(pre_snap.find("sm=0 tm=1") != std::string::npos);

    const std::string post_snap =
        format_display_config_snapshot("post_mode_apply",
                                       {phys_1920, virt_2560});
    CHECK(post_snap.find("stage=post_mode_apply") != std::string::npos);
    CHECK(post_snap.find("1920x1200@120Hz") != std::string::npos);
    CHECK(post_snap.find("2560x1600@60Hz") != std::string::npos);
    CHECK(post_snap.find("pos=(1920,0)") != std::string::npos);
    CHECK(post_snap.find("rot=90") != std::string::npos);
    CHECK(post_snap.find("src=2:0/s1") != std::string::npos);
    CHECK(post_snap.find("sm=2 tm=3") != std::string::npos);

    const auto before_snap = build_display_path_snapshot({phys_1920});
    const std::string diff =
        format_physical_mode_change_detail(before_snap, {phys_2560, virt_2560});
    CHECK(diff.find("before=1920x1200@120Hz") != std::string::npos);
    CHECK(diff.find("after=2560x1600@60Hz") != std::string::npos);

    // Strict succeeds, persist=false.
    {
      std::vector<std::uint32_t> calls;
      DisplayConfigApi api;
      api.set_display_config = [&](std::uint32_t flags) -> std::int32_t {
        calls.push_back(flags);
        return 0;
      };
      const auto res =
          run_display_config_transaction_strict_first(api, false, true);
      CHECK(res.ok);
      CHECK(!res.used_allow_changes);
      CHECK(!res.persisted);
      CHECK(res.strict_validate_error == 0U);
      CHECK(res.strict_apply_error == 0U);
      CHECK(calls.size() == 2U);
      for (std::uint32_t f : calls) {
        CHECK((f & kSdcAllowChanges) == 0U);
        CHECK((f & kSdcSaveToDatabase) == 0U);
        CHECK((f & kSdcTopologyMask) == 0U);
      }
      CHECK(res.validate_flags == kSdcStrictValidateFlags);
      CHECK(res.apply_flags == kSdcStrictApplyFlags);
    }

    // Strict fails (validate=87) -> compat fallback respects persist=false.
    {
      std::vector<std::uint32_t> calls;
      DisplayConfigApi api;
      api.set_display_config = [&](std::uint32_t flags) -> std::int32_t {
        calls.push_back(flags);
        if ((flags & kSdcAllowChanges) == 0U) {
          return 87;
        }
        return 0;
      };
      const auto res =
          run_display_config_transaction_strict_first(api, false, true);
      CHECK(res.ok);
      CHECK(res.used_allow_changes);
      CHECK(!res.persisted);
      CHECK(res.strict_validate_error == 87U);
      CHECK(calls.size() == 3U);
      CHECK((calls[1] & kSdcAllowChanges) != 0U);
      CHECK((calls[2] & kSdcAllowChanges) != 0U);
      CHECK((calls[1] & kSdcSaveToDatabase) == 0U);
      CHECK((calls[2] & kSdcSaveToDatabase) == 0U);
      CHECK((calls[1] & kSdcTopologyMask) == 0U);
      CHECK((calls[2] & kSdcTopologyMask) == 0U);
    }

    // Strict succeeds, persist=true -> save flag ONLY on apply.
    {
      std::vector<std::uint32_t> calls;
      DisplayConfigApi api;
      api.set_display_config = [&](std::uint32_t flags) -> std::int32_t {
        calls.push_back(flags);
        return 0;
      };
      const auto res =
          run_display_config_transaction_strict_first(api, true, true);
      CHECK(res.ok);
      CHECK(!res.used_allow_changes);
      CHECK(res.persisted);
      CHECK(calls.size() == 2U);
      CHECK((calls[0] & kSdcSaveToDatabase) == 0U);
      CHECK((calls[1] & kSdcSaveToDatabase) != 0U);
      CHECK((calls[0] & kSdcAllowChanges) == 0U);
      CHECK((calls[1] & kSdcAllowChanges) == 0U);
      CHECK((calls[0] & kSdcTopologyMask) == 0U);
      CHECK((calls[1] & kSdcTopologyMask) == 0U);
    }

    // allow_changes_fallback=false -> stops at strict failure.
    {
      std::vector<std::uint32_t> calls;
      DisplayConfigApi api;
      api.set_display_config = [&](std::uint32_t flags) -> std::int32_t {
        calls.push_back(flags);
        return 87;
      };
      const auto res =
          run_display_config_transaction_strict_first(api, false, false);
      CHECK(!res.ok);
      CHECK(res.stage == "validate");
      CHECK(res.win32_error == 87U);
      CHECK(res.strict_validate_error == 87U);
      CHECK(!res.used_allow_changes);
      CHECK(calls.size() == 1U);
    }
  }

  // --- 2. Scenario 1: 物理屏分辨率短暂变化后恢复
  {
    const auto before_snap = build_display_path_snapshot({phys_1920});
    int poll_idx = 0;
    int recovery_calls = 0;
    TopologySettleRecoveryOps ops;
    ops.query_paths = [&]() -> std::vector<DisplayPathState> {
      ++poll_idx;
      if (poll_idx < 2) {
        return {phys_2560, virt_2560};
      }
      return {phys_1920, virt_2560};
    };
    ops.sleep_ms = [](int) {};
    ops.apply_physical_recovery = [&](const PhysicalModeRecoveryPlan&,
                                      std::string&) {
      ++recovery_calls;
      return true;
    };
    const auto direct = run_topology_settle_and_recovery(
        before_snap, {phys_2560, virt_2560}, virt_target, ops);
    CHECK(direct.ok);
    CHECK(direct.status == TopologySettleRecoveryStatus::RecoveredBySettle);
    CHECK(direct.polls == 2);
    CHECK(direct.recovery_attempts == 0);
    CHECK(recovery_calls == 0);

    // End-to-end create_display via DriverHooks.
    int removes = 0;
    int mode_applied = 0;
    int final_queries = 0;
    int e2e_recovery = 0;
    VirtualDisplayManager mgr;
    VirtualDisplayManagerTestAccess::DriverHooks hooks;
    hooks.add_parsec = [] { return std::optional<int>{1}; };
    hooks.remove_parsec = [&](std::uint16_t, std::uint32_t&) {
      ++removes;
      return true;
    };
    hooks.update_parsec = [](std::uint32_t&) { return true; };
    hooks.settle_sleep_ms = [](int) {};
    hooks.capture_snapshot = [&] { return before_snap; };
    hooks.query_paths = [&]() -> std::vector<DisplayPathState> {
      if (mode_applied == 0) {
        return {phys_1920, virt_2560};
      }
      ++final_queries;
      if (final_queries <= 2) {
        return {phys_2560, virt_2560};
      }
      return {phys_1920, virt_2560};
    };
    hooks.enumerate_monitors = [&]() {
      return std::vector<MonitorInfo>{
          make_vmon(0x1101, R"(\\.\DISPLAY5)", 2, 101)};
    };
    hooks.apply_mode = [&](std::uintptr_t, int, int, int, std::string&) {
      ++mode_applied;
      return 60;
    };
    hooks.apply_physical_recovery = [&](const PhysicalModeRecoveryPlan&,
                                        std::string&) {
      ++e2e_recovery;
      return true;
    };
    VirtualDisplayManagerTestAccess::use_driver(mgr, hooks);
    std::string log;
    const std::uintptr_t h =
        mgr.create_display(1, 2560, 1600, 60, log, "tab-s1");
    CHECK(h == 0x1101U);
    CHECK(removes == 0);
    CHECK(e2e_recovery == 0);
    CHECK(final_queries == 3);
    CHECK(mgr.has_created_display(1));
  }

  // --- 3. Scenario 2: 物理屏分辨率持续变化且可安全恢复
  {
    const auto before_snap = build_display_path_snapshot({phys_1920});
    bool recovered = false;
    int recovery_calls = 0;
    PhysicalModeRecoveryPlan captured_plan;
    TopologySettleRecoveryOps ops;
    ops.query_paths = [&]() -> std::vector<DisplayPathState> {
      return recovered ? std::vector<DisplayPathState>{phys_1920, virt_2560}
                       : std::vector<DisplayPathState>{phys_2560, virt_2560};
    };
    ops.sleep_ms = [](int) {};
    ops.apply_physical_recovery = [&](const PhysicalModeRecoveryPlan& plan,
                                      std::string& detail_out) {
      ++recovery_calls;
      captured_plan = plan;
      recovered = true;
      detail_out = "restored_1920x1200@120Hz";
      return true;
    };
    const auto direct = run_topology_settle_and_recovery(
        before_snap, {phys_2560, virt_2560}, virt_target, ops);
    CHECK(direct.ok);
    CHECK(direct.status ==
          TopologySettleRecoveryStatus::RecoveredBySafeRestore);
    CHECK(direct.waited_ms == 800);
    CHECK(direct.recovery_attempts == 1);
    CHECK(recovery_calls == 1);
    CHECK(captured_plan.eligible);
    CHECK(captured_plan.items.size() == 1U);
    CHECK(captured_plan.items[0].restore_width == 1920U);
    CHECK(captured_plan.items[0].restore_height == 1200U);
    CHECK(captured_plan.items[0].restore_refresh_num == 120U);
    CHECK(captured_plan.items[0].restore_refresh_den == 1U);

    // End-to-end create_display via DriverHooks with fresh handle rebind.
    int removes = 0;
    int mode_applied = 0;
    int e2e_recovery = 0;
    bool e2e_recovered = false;
    PhysicalModeRecoveryPlan e2e_plan;
    VirtualDisplayManager mgr;
    VirtualDisplayManagerTestAccess::DriverHooks hooks;
    hooks.add_parsec = [] { return std::optional<int>{2}; };
    hooks.remove_parsec = [&](std::uint16_t, std::uint32_t&) {
      ++removes;
      return true;
    };
    hooks.update_parsec = [](std::uint32_t&) { return true; };
    hooks.settle_sleep_ms = [](int) {};
    hooks.capture_snapshot = [&] { return before_snap; };
    hooks.query_paths = [&]() -> std::vector<DisplayPathState> {
      if (mode_applied == 0 || e2e_recovered) {
        return {phys_1920, virt_2560};
      }
      return {phys_2560, virt_2560};
    };
    hooks.enumerate_monitors = [&]() {
      const std::uintptr_t handle = e2e_recovered ? 0x2202U : 0x2201U;
      return std::vector<MonitorInfo>{
          make_vmon(handle, R"(\\.\DISPLAY6)", 2, 101)};
    };
    hooks.apply_mode = [&](std::uintptr_t, int, int, int, std::string&) {
      ++mode_applied;
      return 60;
    };
    hooks.apply_physical_recovery = [&](const PhysicalModeRecoveryPlan& plan,
                                        std::string& detail_out) {
      ++e2e_recovery;
      e2e_plan = plan;
      e2e_recovered = true;
      detail_out = "restored";
      return true;
    };
    VirtualDisplayManagerTestAccess::use_driver(mgr, hooks);
    std::string log;
    const std::uintptr_t h =
        mgr.create_display(2, 2560, 1600, 60, log, "tab-s2");
    CHECK(h == 0x2202U);
    CHECK(removes == 0);
    CHECK(e2e_recovery == 1);
    CHECK(e2e_plan.items.size() == 1U);
    CHECK(e2e_plan.items[0].restore_width == 1920U);
    CHECK(e2e_plan.items[0].restore_height == 1200U);
    CHECK(e2e_plan.items[0].restore_refresh_num == 120U);
    CHECK(e2e_plan.items[0].restore_refresh_den == 1U);
    CHECK(mgr.monitor_for_link(2) == 0x2202U);
    CHECK(log.find("post_recovery") != std::string::npos);
  }

  // --- 4. Scenario 3: 物理屏恢复失败
  {
    const auto before_snap = build_display_path_snapshot({phys_1920});

    // Subcase A: apply_physical_recovery returns false -> RecoveryApplyFailed.
    {
      int removes = 0;
      int updates = 0;
      int recovery_calls = 0;
      int mode_applied = 0;
      TopologySettleRecoveryOps ops;
      ops.query_paths = [&]() -> std::vector<DisplayPathState> {
        return {phys_2560, virt_2560};
      };
      ops.sleep_ms = [](int) {};
      ops.apply_physical_recovery = [&](const PhysicalModeRecoveryPlan&,
                                        std::string& detail_out) {
        ++recovery_calls;
        detail_out = "ccd_apply_err=5";
        return false;
      };
      const auto direct = run_topology_settle_and_recovery(
          before_snap, {phys_2560, virt_2560}, virt_target, ops);
      CHECK(!direct.ok);
      CHECK(direct.status == TopologySettleRecoveryStatus::RecoveryApplyFailed);
      CHECK(direct.recovery_attempts == 1);
      CHECK(recovery_calls == 1);

      recovery_calls = 0;
      VirtualDisplayManager mgr;
      VirtualDisplayManagerTestAccess::DriverHooks hooks;
      hooks.add_parsec = [] { return std::optional<int>{3}; };
      hooks.remove_parsec = [&](std::uint16_t, std::uint32_t&) {
        ++removes;
        return true;
      };
      hooks.update_parsec = [&](std::uint32_t&) {
        ++updates;
        return true;
      };
      hooks.settle_sleep_ms = [](int) {};
      hooks.capture_snapshot = [&] { return before_snap; };
      hooks.query_paths = [&]() -> std::vector<DisplayPathState> {
        return mode_applied == 0
                   ? std::vector<DisplayPathState>{phys_1920, virt_2560}
                   : std::vector<DisplayPathState>{phys_2560, virt_2560};
      };
      hooks.enumerate_monitors = [&]() {
        return std::vector<MonitorInfo>{
            make_vmon(0x3301, R"(\\.\DISPLAY7)", 2, 101)};
      };
      hooks.apply_mode = [&](std::uintptr_t, int, int, int, std::string&) {
        ++mode_applied;
        return 60;
      };
      hooks.apply_physical_recovery = [&](const PhysicalModeRecoveryPlan&,
                                          std::string& detail_out) {
        ++recovery_calls;
        detail_out = "ccd_apply_err=5";
        return false;
      };
      VirtualDisplayManagerTestAccess::use_driver(mgr, hooks);
      std::string log;
      CHECK(mgr.create_display(3, 2560, 1600, 60, log, "tab-s3a") == 0);
      CHECK(recovery_calls == 1);
      CHECK(removes == 1);
      CHECK(updates >= 2);
      CHECK(!mgr.has_managed_display(3));
      const auto finfo = mgr.last_create_failure("tab-s3a");
      CHECK(finfo.category == VirtualDisplayFailureCategory::ResolutionConflict);
      CHECK(finfo.user_message == kExpectedResolutionConflictMsg);
    }

    // Subcase B: apply returns true, post-recovery query still 2560x1600.
    {
      int removes = 0;
      int updates = 0;
      int recovery_calls = 0;
      int mode_applied = 0;
      TopologySettleRecoveryOps ops;
      ops.query_paths = [&]() -> std::vector<DisplayPathState> {
        return {phys_2560, virt_2560};
      };
      ops.sleep_ms = [](int) {};
      ops.apply_physical_recovery = [&](const PhysicalModeRecoveryPlan&,
                                        std::string& detail_out) {
        ++recovery_calls;
        detail_out = "applied_but_reverted";
        return true;
      };
      const auto direct = run_topology_settle_and_recovery(
          before_snap, {phys_2560, virt_2560}, virt_target, ops);
      CHECK(!direct.ok);
      CHECK(direct.status ==
            TopologySettleRecoveryStatus::RecoveryVerifyFailed);
      CHECK(direct.recovery_attempts == 1);
      CHECK(recovery_calls == 1);

      recovery_calls = 0;
      VirtualDisplayManager mgr;
      VirtualDisplayManagerTestAccess::DriverHooks hooks;
      hooks.add_parsec = [] { return std::optional<int>{4}; };
      hooks.remove_parsec = [&](std::uint16_t, std::uint32_t&) {
        ++removes;
        return true;
      };
      hooks.update_parsec = [&](std::uint32_t&) {
        ++updates;
        return true;
      };
      hooks.settle_sleep_ms = [](int) {};
      hooks.capture_snapshot = [&] { return before_snap; };
      hooks.query_paths = [&]() -> std::vector<DisplayPathState> {
        return mode_applied == 0
                   ? std::vector<DisplayPathState>{phys_1920, virt_2560}
                   : std::vector<DisplayPathState>{phys_2560, virt_2560};
      };
      hooks.enumerate_monitors = [&]() {
        return std::vector<MonitorInfo>{
            make_vmon(0x3302, R"(\\.\DISPLAY7)", 2, 101)};
      };
      hooks.apply_mode = [&](std::uintptr_t, int, int, int, std::string&) {
        ++mode_applied;
        return 60;
      };
      hooks.apply_physical_recovery = [&](const PhysicalModeRecoveryPlan&,
                                          std::string&) {
        ++recovery_calls;
        return true;
      };
      VirtualDisplayManagerTestAccess::use_driver(mgr, hooks);
      std::string log;
      CHECK(mgr.create_display(4, 2560, 1600, 60, log, "tab-s3b") == 0);
      CHECK(recovery_calls == 1);
      CHECK(removes == 1);
      CHECK(updates >= 2);
      CHECK(!mgr.has_managed_display(4));
      const auto finfo = mgr.last_create_failure("tab-s3b");
      CHECK(finfo.category == VirtualDisplayFailureCategory::ResolutionConflict);
      CHECK(finfo.code.find("physical_mode_changed") != std::string::npos);
      CHECK(finfo.user_message == kExpectedResolutionConflictMsg);
    }
  }

  // --- 5. Scenario 4: 虚拟屏与物理屏共享显示源
  {
    CcdModePathInfo p;
    p.target = {1, 0, 10};
    p.active = true;
    p.kind = DisplayPathKind::Physical;
    p.source_mode_index = 0;
    p.has_source_mode = true;
    p.has_source_identity = true;
    p.source = {1, 0, 0};

    CcdModePathInfo v;
    v.target = {2, 0, 101};
    v.active = true;
    v.kind = DisplayPathKind::Virtual;
    v.source_mode_index = 2;  // distinct mode index!
    v.has_source_mode = true;
    v.has_source_identity = true;
    v.source = {1, 0, 0};  // shared CcdSourceIdentity with physical!

    const auto plan =
        plan_ccd_virtual_display_mode({p, v}, v.target, 2560, 1600, 60, false);
    CHECK(!plan.ok);
    CHECK(plan.rejected_shared_source);
    CHECK(plan.reason == "shared_source_with_physical");
  }

  // --- 6. Scenario 5: 虚拟屏与物理屏共享模式索引
  {
    CcdModePathInfo p;
    p.target = {1, 0, 10};
    p.active = true;
    p.kind = DisplayPathKind::Physical;
    p.source_mode_index = 7;
    p.has_source_mode = true;
    p.has_source_identity = true;
    p.source = {1, 0, 0};

    CcdModePathInfo v;
    v.target = {2, 0, 101};
    v.active = true;
    v.kind = DisplayPathKind::Virtual;
    v.source_mode_index = 7;  // shared source_mode_index!
    v.has_source_mode = true;
    v.has_source_identity = true;
    v.source = {2, 0, 1};  // distinct CcdSourceIdentity!

    const auto mode_plan =
        plan_ccd_virtual_display_mode({p, v}, v.target, 2560, 1600, 60, false);
    CHECK(!mode_plan.ok);
    CHECK(mode_plan.rejected_shared_mode_index);
    CHECK(mode_plan.reason == "shared_source_mode_index_with_physical");

    const auto before_snap = build_display_path_snapshot({phys_1920});
    DisplayPathState phys_shared_idx = phys_2560;
    phys_shared_idx.source_mode_index = 7;
    DisplayPathState virt_shared_idx = virt_2560;
    virt_shared_idx.source_mode_index = 7;
    const auto rec_plan = plan_physical_mode_safe_recovery(
        before_snap, {phys_shared_idx, virt_shared_idx}, virt_target);
    CHECK(!rec_plan.eligible);
  }

  // --- 7. Scenario 6: 创建过程中物理屏被拔出
  {
    const auto before_snap = build_display_path_snapshot({phys_1920});
    CHECK(has_concurrent_physical_topology_change(before_snap, {virt_2560}));
    const auto rec_plan =
        plan_physical_mode_safe_recovery(before_snap, {virt_2560}, virt_target);
    CHECK(!rec_plan.eligible);

    int recovery_calls = 0;
    int poll_idx = 0;
    TopologySettleRecoveryOps ops;
    ops.query_paths = [&]() -> std::vector<DisplayPathState> {
      ++poll_idx;
      return {virt_2560};  // physical unplugged during settle wait!
    };
    ops.sleep_ms = [](int) {};
    ops.apply_physical_recovery = [&](const PhysicalModeRecoveryPlan&,
                                      std::string&) {
      ++recovery_calls;
      return true;
    };
    const auto settle = run_topology_settle_and_recovery(
        before_snap, {phys_2560, virt_2560}, virt_target, ops);
    CHECK(!settle.ok);
    CHECK(settle.status ==
          TopologySettleRecoveryStatus::ConcurrentTopologyChange);
    CHECK(settle.recovery_attempts == 0);
    CHECK(recovery_calls == 0);

    // End-to-end create_display rollback on concurrent unplug.
    int removes = 0;
    int mode_applied = 0;
    int e2e_recovery = 0;
    VirtualDisplayManager mgr;
    VirtualDisplayManagerTestAccess::DriverHooks hooks;
    hooks.add_parsec = [] { return std::optional<int>{6}; };
    hooks.remove_parsec = [&](std::uint16_t, std::uint32_t&) {
      ++removes;
      return true;
    };
    hooks.update_parsec = [](std::uint32_t&) { return true; };
    hooks.settle_sleep_ms = [](int) {};
    hooks.capture_snapshot = [&] { return before_snap; };
    hooks.query_paths = [&]() -> std::vector<DisplayPathState> {
      return mode_applied == 0
                 ? std::vector<DisplayPathState>{phys_1920, virt_2560}
                 : std::vector<DisplayPathState>{virt_2560};
    };
    hooks.enumerate_monitors = [&]() {
      return std::vector<MonitorInfo>{
          make_vmon(0x6601, R"(\\.\DISPLAY8)", 2, 101)};
    };
    hooks.apply_mode = [&](std::uintptr_t, int, int, int, std::string&) {
      ++mode_applied;
      return 60;
    };
    hooks.apply_physical_recovery = [&](const PhysicalModeRecoveryPlan&,
                                        std::string&) {
      ++e2e_recovery;
      return true;
    };
    VirtualDisplayManagerTestAccess::use_driver(mgr, hooks);
    std::string log;
    CHECK(mgr.create_display(6, 2560, 1600, 60, log, "tab-s6") == 0);
    CHECK(e2e_recovery == 0);
    CHECK(removes == 1);
    CHECK(!mgr.has_managed_display(6));
  }

  // --- 8. Scenario 7: 物理屏主屏归属或坐标变化（含双物理屏混合变化）
  {
    const DisplayPathState p0_before =
        make_path(1, 10, 0, true, DisplayPathKind::Physical, 0, 1, 1920, 1200, 0,
                  0, 120, 1, true);
    const DisplayPathState p1_before =
        make_path(1, 11, 1, true, DisplayPathKind::Physical, 4, 5, 2560, 1440,
                  1920, 0, 60, 1, false);
    const auto before_2p = build_display_path_snapshot({p0_before, p1_before});

    DisplayPathState p0_resized = p0_before;
    p0_resized.source_mode.width = 2560;
    p0_resized.source_mode.height = 1600;

    DisplayPathState p1_primary_flipped = p1_before;
    p1_primary_flipped.source_mode.is_primary = true;

    DisplayPathState p1_moved = p1_before;
    p1_moved.source_mode.pos_x = 2560;

    for (const auto& bad_p1 : {p1_primary_flipped, p1_moved}) {
      const std::vector<DisplayPathState> cur{p0_resized, bad_p1, virt_2560};
      const auto verify =
          verify_extended_topology_result(before_2p, cur, virt_target);
      CHECK(!verify.ok);
      CHECK(!verify.only_physical_mode_changed);

      int recovery_calls = 0;
      TopologySettleRecoveryOps ops;
      ops.sleep_ms = [](int) {};
      ops.apply_physical_recovery = [&](const PhysicalModeRecoveryPlan&,
                                        std::string&) {
        ++recovery_calls;
        return true;
      };
      const auto settle = run_topology_settle_and_recovery(
          before_2p, cur, virt_target, ops);
      CHECK(!settle.ok);
      CHECK(settle.status ==
            TopologySettleRecoveryStatus::RejectedNonModeChange);
      CHECK(settle.polls == 0);
      CHECK(settle.recovery_attempts == 0);
      CHECK(recovery_calls == 0);
    }

    // Also single-physical primary flip and position move.
    const auto before_1p = build_display_path_snapshot({phys_1920});
    DisplayPathState phys_prim_flip = phys_1920;
    phys_prim_flip.source_mode.is_primary = false;
    DisplayPathState phys_moved = phys_1920;
    phys_moved.source_mode.pos_y = 100;
    for (const auto& bad_p0 : {phys_prim_flip, phys_moved}) {
      const auto verify = verify_extended_topology_result(
          before_1p, {bad_p0, virt_2560}, virt_target);
      CHECK(!verify.ok);
      CHECK(!verify.only_physical_mode_changed);
      int recovery_calls = 0;
      TopologySettleRecoveryOps ops;
      ops.apply_physical_recovery = [&](const PhysicalModeRecoveryPlan&,
                                        std::string&) {
        ++recovery_calls;
        return true;
      };
      const auto settle = run_topology_settle_and_recovery(
          before_1p, {bad_p0, virt_2560}, virt_target, ops);
      CHECK(settle.status ==
            TopologySettleRecoveryStatus::RejectedNonModeChange);
      CHECK(settle.polls == 0);
      CHECK(settle.recovery_attempts == 0);
      CHECK(recovery_calls == 0);
    }
  }

  // --- 9. Scenario 8: 双物理屏原有复制关系
  {
    const DisplayPathState clone_a_before =
        make_path(1, 10, 0, true, DisplayPathKind::Physical, 0, 1, 1920, 1080, 0,
                  0, 60, 1, true);
    const DisplayPathState clone_b_before =
        make_path(1, 11, 0, true, DisplayPathKind::Physical, 0, 2, 1920, 1080, 0,
                  0, 60, 1, true);
    const auto before_clone =
        build_display_path_snapshot({clone_a_before, clone_b_before});

    DisplayPathState clone_a_changed = clone_a_before;
    clone_a_changed.source_mode.width = 1280;
    clone_a_changed.source_mode.height = 720;
    DisplayPathState clone_b_changed = clone_b_before;
    clone_b_changed.source_mode.width = 1280;
    clone_b_changed.source_mode.height = 720;

    // Transient change recovers via settle with clone group preserved.
    int poll = 0;
    TopologySettleRecoveryOps settle_ops;
    settle_ops.sleep_ms = [](int) {};
    settle_ops.query_paths = [&]() -> std::vector<DisplayPathState> {
      ++poll;
      if (poll < 2) {
        return {clone_a_changed, clone_b_changed, virt_2560};
      }
      return {clone_a_before, clone_b_before, virt_2560};
    };
    const auto transient_res = run_topology_settle_and_recovery(
        before_clone, {clone_a_changed, clone_b_changed, virt_2560},
        virt_target, settle_ops);
    CHECK(transient_res.ok);
    CHECK(transient_res.status ==
          TopologySettleRecoveryStatus::RecoveredBySettle);

    // Persistent change plans safe recovery for cloned pair without splitting.
    const auto plan = plan_physical_mode_safe_recovery(
        before_clone, {clone_a_changed, clone_b_changed, virt_2560},
        virt_target);
    CHECK(plan.eligible);
    CHECK(plan.items.size() == 2U);
    CHECK(plan.items[0].restore_width == 1920U &&
          plan.items[0].restore_height == 1080U);
    CHECK(plan.items[1].restore_width == 1920U &&
          plan.items[1].restore_height == 1080U);
    CHECK(plan.items[0].source_mode_index == plan.items[1].source_mode_index);

    const auto post_verify = verify_extended_topology_result(
        before_clone, {clone_a_before, clone_b_before, virt_2560}, virt_target);
    CHECK(post_verify.ok);
  }

  // --- 10. Scenario 9: 多台平板同时连接
  {
    const DisplayPathState virt_t1 =
        make_path(2, 101, 1, true, DisplayPathKind::Virtual, 2, 3, 1920, 1080,
                  1920, 0, 60, 1, false);
    const DisplayPathState virt_t2 =
        make_path(2, 102, 2, true, DisplayPathKind::Virtual, 4, 5, 2560, 1600,
                  3840, 0, 60, 1, false);
    const DisplayPathAddress target_t1{2, 0, 101};
    const DisplayPathAddress target_t2{2, 0, 102};

    for (bool t2_recovers : {true, false}) {
      bool t1_created = false;
      bool t2_mode_applied = false;
      bool t2_recovered = false;
      int next_parsec_idx = 0;
      std::vector<std::uint16_t> removed_indices;
      VirtualDisplayManager mgr;
      VirtualDisplayManagerTestAccess::DriverHooks hooks;
      hooks.add_parsec = [&] { return std::optional<int>{++next_parsec_idx}; };
      hooks.remove_parsec = [&](std::uint16_t idx_wire, std::uint32_t&) {
        removed_indices.push_back(idx_wire);
        return true;
      };
      hooks.update_parsec = [](std::uint32_t&) { return true; };
      hooks.settle_sleep_ms = [](int) {};
      hooks.query_paths = [&]() -> std::vector<DisplayPathState> {
        if (!t1_created) {
          return {phys_1920, virt_t1};
        }
        if (!t2_mode_applied || t2_recovered) {
          return {phys_1920, virt_t1, virt_t2};
        }
        return {phys_2560, virt_t1, virt_t2};
      };
      hooks.capture_snapshot = [&]() {
        return t1_created ? build_display_path_snapshot({phys_1920, virt_t1})
                          : build_display_path_snapshot({phys_1920});
      };
      hooks.enumerate_monitors = [&]() {
        std::vector<MonitorInfo> mons{
            make_vmon(0xA101, R"(\\.\DISPLAY5)", 2, 101, 1920, 1080, 60)};
        if (t1_created) {
          mons.push_back(
              make_vmon(0xB102, R"(\\.\DISPLAY6)", 2, 102, 2560, 1600, 60));
        }
        return mons;
      };
      hooks.apply_mode = [&](std::uintptr_t h, int, int, int, std::string&) {
        if (h == 0xB102U) {
          t2_mode_applied = true;
        }
        return 60;
      };
      hooks.apply_physical_recovery = [&](const PhysicalModeRecoveryPlan&,
                                          std::string&) {
        if (t2_recovers) {
          t2_recovered = true;
          return true;
        }
        return false;
      };
      VirtualDisplayManagerTestAccess::use_driver(mgr, hooks);
      std::string log;
      const std::uintptr_t h1 =
          mgr.create_display(1, 1920, 1080, 60, log, "tablet-1");
      CHECK(h1 == 0xA101U);
      CHECK(mgr.has_created_display(1));
      CHECK(mgr.target_for_link(1) == target_t1);
      t1_created = true;

      const std::uintptr_t h2 =
          mgr.create_display(2, 2560, 1600, 60, log, "tablet-2");
      if (t2_recovers) {
        CHECK(h2 == 0xB102U);
        CHECK(mgr.has_created_display(2));
        CHECK(mgr.target_for_link(2) == target_t2);
        CHECK(removed_indices.empty());
      } else {
        CHECK(h2 == 0);
        CHECK(!mgr.has_managed_display(2));
        CHECK(removed_indices.size() == 1U);
        // Parsec remove wire index for tablet-2 (idx=2), NOT tablet-1 (idx=1).
        CHECK(removed_indices[0] == parsec_vdd_index_wire(2));
      }
      // Tablet 1 is completely untouched in both cases.
      CHECK(mgr.has_created_display(1));
      CHECK(mgr.target_for_link(1) == target_t1);
      CHECK(mgr.monitor_for_link(1) == 0xA101U);
    }
  }

  // --- 11. Scenario 10: 手动重试与自动冷却
  {
    std::int64_t clock_ms = 0;
    int add_calls = 0;
    int mode_applied = 0;
    bool tablet_b_should_succeed = false;
    VirtualDisplayManager mgr;
    VirtualDisplayManagerTestAccess::DriverHooks hooks;
    hooks.now_ms = [&] { return clock_ms; };
    hooks.add_parsec = [&] { return std::optional<int>{++add_calls}; };
    hooks.remove_parsec = [](std::uint16_t, std::uint32_t&) { return true; };
    hooks.update_parsec = [](std::uint32_t&) { return true; };
    hooks.settle_sleep_ms = [](int) {};
    hooks.capture_snapshot = [&] {
      return build_display_path_snapshot({phys_1920});
    };
    hooks.query_paths = [&]() -> std::vector<DisplayPathState> {
      if (tablet_b_should_succeed || mode_applied == 0) {
        return {phys_1920, virt_2560};
      }
      return {phys_2560, virt_2560};
    };
    hooks.enumerate_monitors = [&]() {
      return std::vector<MonitorInfo>{
          make_vmon(0xC101, R"(\\.\DISPLAY9)", 2, 101)};
    };
    hooks.apply_mode = [&](std::uintptr_t, int, int, int, std::string&) {
      ++mode_applied;
      return 60;
    };
    hooks.apply_physical_recovery = [](const PhysicalModeRecoveryPlan&,
                                       std::string&) { return true; };
    VirtualDisplayManagerTestAccess::use_driver(mgr, hooks);

    std::string log;
    clock_ms = 1000;
    CHECK(mgr.create_display(10, 2560, 1600, 60, log, "tablet-a") == 0);
    CHECK(add_calls == 1);
    const auto fail1 = mgr.last_create_failure("tablet-a");
    CHECK(fail1.category == VirtualDisplayFailureCategory::ResolutionConflict);
    CHECK(fail1.code.find("physical_mode_changed") != std::string::npos);
    CHECK(fail1.user_message == kExpectedResolutionConflictMsg);

    // Automatic retry within cooldown is blocked & preserves original failure.
    clock_ms = 2000;
    mode_applied = 0;
    std::string cooldown_log;
    CHECK(mgr.create_display(10, 2560, 1600, 60, cooldown_log, "tablet-a") ==
          0);
    CHECK(add_calls == 1);
    CHECK(cooldown_log.find("resolution_conflict") != std::string::npos);
    CHECK(cooldown_log.find("physical_mode_changed") != std::string::npos);
    CHECK(cooldown_log.find(kExpectedResolutionConflictMsg) !=
          std::string::npos);
    const auto fail_cool = mgr.last_create_failure("tablet-a");
    CHECK(fail_cool.category ==
          VirtualDisplayFailureCategory::ResolutionConflict);
    CHECK(fail_cool.code.find("physical_mode_changed") != std::string::npos);
    CHECK(fail_cool.user_message == kExpectedResolutionConflictMsg);

    // tablet-b is completely unaffected by tablet-a's scoped backoff.
    tablet_b_should_succeed = true;
    const std::uintptr_t hb =
        mgr.create_display(11, 2560, 1600, 60, log, "tablet-b");
    CHECK(hb == 0xC101U);
    CHECK(add_calls == 2);
    CHECK(mgr.destroy_display(11, log) == VirtualDisplayDestroyResult::Removed);
    tablet_b_should_succeed = false;

    // grant_manual_retry_once("tablet-a") allows EXACTLY ONE new attempt.
    clock_ms = 2500;
    mode_applied = 0;
    mgr.grant_manual_retry_once("tablet-a");
    CHECK(mgr.create_display(10, 2560, 1600, 60, log, "tablet-a") == 0);
    CHECK(add_calls == 3);

    // Next automatic retry immediately afterward is STILL blocked by cooldown.
    clock_ms = 2600;
    mode_applied = 0;
    CHECK(mgr.create_display(10, 2560, 1600, 60, log, "tablet-a") == 0);
    CHECK(add_calls == 3);

    // Also verify manual retry overrides a deterministic pause once, then
    // re-blocks the next automatic retry.
    const std::string fp = build_physical_topology_fingerprint({phys_1920});
    VirtualDisplayCreateBackoff bo;
    bo.record_deterministic_failure_scoped(0, true, fp, "tab|2560x1600@60",
                                           "validate", 87U);
    bo.record_deterministic_failure_scoped(15000, true, fp, "tab|2560x1600@60",
                                           "validate", 87U);
    CHECK(!bo.allows_scoped(999999, fp, "tab|2560x1600@60"));
    bo.grant_manual_retry_once("tab");
    CHECK(bo.consume_manual_retry_once("tab|2560x1600@60"));
    CHECK(!bo.consume_manual_retry_once("tab|2560x1600@60"));
    CHECK(!bo.allows_scoped(999999, fp, "tab|2560x1600@60"));
  }

  // --- 12. Scenario 11: 创建失败后首帧超时保留原始失败原因
  {
    std::int64_t clock_ms = 0;
    int add_calls = 0;
    int mode_applied = 0;
    VirtualDisplayManager mgr;
    VirtualDisplayManagerTestAccess::DriverHooks hooks;
    hooks.now_ms = [&] { return clock_ms; };
    hooks.add_parsec = [&] { return std::optional<int>{++add_calls}; };
    hooks.remove_parsec = [](std::uint16_t, std::uint32_t&) { return true; };
    hooks.update_parsec = [](std::uint32_t&) { return true; };
    hooks.settle_sleep_ms = [](int) {};
    hooks.capture_snapshot = [&] {
      return build_display_path_snapshot({phys_1920});
    };
    hooks.query_paths = [&]() -> std::vector<DisplayPathState> {
      return mode_applied == 0
                 ? std::vector<DisplayPathState>{phys_1920, virt_2560}
                 : std::vector<DisplayPathState>{phys_2560, virt_2560};
    };
    hooks.enumerate_monitors = [&]() {
      return std::vector<MonitorInfo>{
          make_vmon(0xD101, R"(\\.\DISPLAY9)", 2, 101)};
    };
    hooks.apply_mode = [&](std::uintptr_t, int, int, int, std::string&) {
      ++mode_applied;
      return 60;
    };
    hooks.apply_physical_recovery = [](const PhysicalModeRecoveryPlan&,
                                       std::string&) { return false; };
    VirtualDisplayManagerTestAccess::use_driver(mgr, hooks);

    AutoVirtualDisplayChannelState ch;
    ch.link_id = 42;
    ch.stable_device_scope = "tablet-timeout";
    AutoVirtualDisplayPrepareParams params;
    params.width = 2560;
    params.height = 1600;
    params.target_hz_int = 60;
    params.entering_extended_mode = true;
    AutoVirtualDisplayPrepareCallbacks cb;
    cb.enumerate_monitors = [] { return std::vector<MonitorInfo>{}; };

    // Initial failure.
    clock_ms = 5000;
    const auto r1 = prepare_auto_virtual_display_for_capture(mgr, ch, params, cb);
    CHECK(!r1.ready);
    CHECK(r1.failure_category ==
          VirtualDisplayFailureCategory::ResolutionConflict);
    CHECK(!r1.failure_code.empty());
    CHECK(r1.user_error_message == kExpectedResolutionConflictMsg);

    // Cooldown failure still preserves category/code/user_error_message.
    clock_ms = 6000;
    const auto r2 = prepare_auto_virtual_display_for_capture(mgr, ch, params, cb);
    CHECK(!r2.ready);
    CHECK(add_calls == 1);
    CHECK(r2.failure_category ==
          VirtualDisplayFailureCategory::ResolutionConflict);
    CHECK(r2.failure_code == r1.failure_code);
    CHECK(r2.user_error_message == kExpectedResolutionConflictMsg);

    // Verify first-frame timeout diagnostic & summary distinguish all 4 categories.
    const VirtualDisplayFailureCategory cats[] = {
        VirtualDisplayFailureCategory::DriverMissing,
        VirtualDisplayFailureCategory::TopologyConflict,
        VirtualDisplayFailureCategory::ResolutionConflict,
        VirtualDisplayFailureCategory::CaptureFailure,
    };
    const char* expected_names[] = {
        "driver_missing",
        "topology_conflict",
        "resolution_conflict",
        "capture_failure",
    };
    const char* codes[] = {
        "driver_missing",
        "shared_source_with_physical",
        "physical_mode_changed:1:0/10",
        "capture_init_failed",
    };
    for (int i = 0; i < 4; ++i) {
      VirtualDisplayFailureInfo vf;
      vf.category = cats[i];
      vf.code = codes[i];
      vf.detail = "detail_" + std::string(expected_names[i]);
      vf.user_message = format_virtual_display_user_error(cats[i], vf.detail);

      FirstFrameTimeoutDiagnosticInput in;
      in.fail_reason = "first_frame_timeout";
      in.active_paths_summary = "active=1";
      in.capture_snapshot = "frames=0";
      in.gpu_hint = "gpu=ok";
      in.vdd_failure = vf;
      const std::string diag = format_first_frame_timeout_diagnostic(in);
      CHECK(diag.find(std::string("vddFailureCategory=") +
                      expected_names[i]) != std::string::npos);
      CHECK(diag.find(std::string("vddFailureCode=") + codes[i]) !=
            std::string::npos);
      CHECK(diag.find(vf.user_message) != std::string::npos);

      const std::string summary =
          format_first_frame_timeout_error_summary("等待首帧超时", vf);
      const std::string expected_tag =
          std::string("[vdd=") + expected_names[i] + ":" + codes[i] + "]";
      CHECK(summary.find(expected_tag) != std::string::npos);
      CHECK(summary.find(vf.user_message) != std::string::npos);
    }
  }
}

int main(int argc, char** argv) {
#ifdef _WIN32
  if (argc == 2 && std::string_view(argv[1]) == "--strict-dxgi-probe") {
    test_round5_real_dxgi_recovery();
    return failures != 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--strict-wgc-probe") {
    test_real_strict_wgc_probe();
    return failures != 0;
  }
#else
  (void)argc;
  (void)argv;
#endif
  test_windows_send_stats_usb_and_lan_semantics();
  test_windows_idr_recovery_diagnostics_and_control_paths();
  test_12k_budget_is_shared();
  test_injector_rejects_non_finite_input();
  test_injector_target_can_be_updated();
  test_primary_button_is_owned_by_the_first_contact();
  test_compatible_gestures_tap_scroll_pinch_and_swipe();
  test_virtual_trackpad_long_press_drag_and_native_touch();
  test_settings_store_round_trip();
  test_session_link_restart_increments_reconnects();
  test_session_link_pumps_terminal_transport_and_reports_error();
  test_virtual_display_adapter_matching_and_mode_selection();
  test_display_topology_snap_swap_and_normalize();
  test_legacy_update_artifact_scan_and_cleanup();
  test_aoa_switch_candidate_policy_and_target_matching();
  test_aoa_cooldown_tracker_and_port_swap();
  test_virtual_display_snapshot_ambiguity_and_verify();
  test_round3_aoa_switch_cooldown_and_port_conflict();
  test_round3_virtual_display_selection_and_topology_verification();
  test_round3_create_backoff_scope_and_streak_continuity();
  test_round4_p1_1_virtual_target_rebind_strict();
  test_round4_p1_2_rollback_failure_blocks_capture();
  test_round5_strict_capture_source();
  test_round5_capture_reservations();
  test_round5_manual_virtual_display_adjustment();
#ifndef _WIN32
  test_round5_controller_mode_transitions();
  test_round6_strict_recovery_and_binding_lifecycle();
  test_controller_hevc_start_failure_falls_back_to_h264();
#endif
  test_round4_p1_3_late_inactive_virtual_target_activation();
  test_round4_p1_4_aoa_cooldown_from_completion_time();
  test_frame_rate_and_bitrate_policy();
  test_high_fps_pacing_uses_absolute_deadlines();
  test_capture_pacing_min_interval_coordination_and_virtual_timeline();
  test_capture_submit_result_failure_and_recovery_regression();
  test_encoder_queue_retries_and_counts_only_replaced_frames();
  test_session_link_oversized_keyframe_requests_local_idr();
  test_bulk_out_chunking_avoids_usb_packet_multiples();
  test_two_slot_frame_queue_and_touch_capability_helper();
  test_idle_keepalive_policy_and_pacing();
  test_annex_b_vcl_detection_filters_parameter_sets();
  test_session_link_video_congestion_probe();
  test_bt709_limited_bgra_to_nv12();
  test_display_path_activation_planner();
  test_virtual_display_rollback_and_backoff_helpers();
  test_parsec_failed_display_survives_disconnect_and_reconnects();
  test_mtt_failed_cleanup_preserves_count_after_resume();
  test_monitor_identity_resolution();
  test_virtual_display_selection_and_mode_change_guard();
  test_windows_trackpad_engine_physics_and_hid_keyboard();
  test_usb_onboarding_classifiers_and_aoa_whitelist();
  test_pro_display_quality_mirror_and_dpi_scaling();
  test_windows_pen_input_injection_bypasses_touch_modes();
  test_windows_pen_state_machine_fallback_and_mirror_cache();
  test_windows_drawing_tablet_trackpad_and_pen_isolation();
  test_windows_pen_hover_exit_and_cancel_preserve_cursor();
  test_capture_sync_worker_nonblocking_and_coalescing();
  test_capture_sync_worker_suspend_and_stop_barrier();
  test_capture_sync_worker_keeps_session_link_pumping_during_slow_setup();
  test_windows_pen_multimonitor_virtual_screen_offset_and_clamping();
  test_windows_pen_topology_change_target_update_and_state_preservation();
  test_windows_synthetic_pen_win32_flag_state_machine();
  test_windows_fault_diagnostics_and_vdd_resume_contract();
  test_installer_path_matching_registry_keys_and_apply_update_cli();
  test_windows_clipboard_sync_session_and_loop_guard();
  test_hdr_wcg_color_pipeline_and_tone_mapping();
  test_windows_canvas_touch_passthrough_fallback_and_palm_guard();
  test_windows_display_placement_persistence_and_resolution();
  test_windows_auto_connect_policy_and_settings_persistence();
  test_windows_virtual_mic_vbcable_match_and_ring_buffer();
  test_windows_default_input_auto_switch_guard();
  test_windows_vibe_coding_f13_f20_and_mic_settings();
  test_pq_oetf_eotf_roundtrip_and_clamping();
  test_scrgb_fp16_to_p010_bt2020_pq_accuracy();
  test_r10g10b10a2_and_sdr10_to_p010_accuracy();
  test_resolve_windows_color_config_matrix();
  test_pixel_format_state_machine_planner_scenarios();
  test_session_link_hdr10_negotiation_reconfigure_and_ack();
  test_windows_ghost_contact_reconciliation_prevents_lockup();
  test_windows_game_touch_mode_full_lifecycle();
  test_windows_virtual_trackpad_offscreen_cursor_recenter();
  test_windows_plan_synthetic_touch_frame_negative_coords_and_primary();
  test_windows_uipi_prompt_state_and_shell_class_filter();
  test_windows_shared_json_parser_boundaries();
  test_windows_window_snapback_planner();
  test_usb_speed_slot_policy_and_congestion_threshold();
  test_usb_effective_speed_joint_endpoint_detection();
  test_usb2_auto_bitrate_and_vbv_cap();
  test_session_link_concurrent_close_and_color_ack_return();
  test_windows_extended_native_reconfigure_and_capture_frame_gate();
  test_windows_resolution_reconfigure_guard_bounds_retries_and_resets();
  test_windows_peer_max_resolution_selects_real_entry_by_area();
  test_windows_multifinger_gestures_all_modes_and_stabilization();
  test_windows_lan_preferences_and_usb_first_arbiter();
#ifndef _WIN32
  test_windows_same_model_usb_and_lan_devices_stay_independent();
#endif
  test_windows_oink_palette_accents_and_ui_prefs_roundtrip();
  test_windows_perf_ring_buffer_and_stability_grading();
  test_windows_settings_10_groups_and_live_search();
  test_windows_qr_encoder_lan_pair_uri();
  test_windows_installer_firewall_rules();
  test_capture_color_request_and_lan_equiv_reuse_matrix();
  test_quality_hot_update_and_startup_timing_diagnostics();
  test_windows_text_input_utf16_conversion();
  test_windows_text_input_lan_silence_and_ordered_fifo();
  test_topology_pointer_up_commit_and_capture_changed();
  test_monitor_layout_apply_result_semantics();
  test_async_event_bridge_revoke_and_capture_metrics_concurrency();
  test_mft_events_wake_encoder_wait();
  test_mft_shutdown_with_idle_subscription();
  test_mft_reaper_retries_late_callback();
  test_mft_reaper_interrupts_exit_drain();
  test_mft_shutdown_protocol_and_topology_primary_normalization();
  test_windows_public_lan_firewall_rule_evaluator();
  test_windows_unicode_chinese_paths_roundtrip();
  test_virtual_display_clone_proxy_to_native_iddcx_target_migration();
  test_mft_vendor_ranking_and_fresh_instance_activation_plan();
  test_session_link_hevc_encoder_reconfigure_fallback();
  test_windows_phase1b_security_contracts();
  test_windows_phase4_regressions();
  test_windows_clone_topology_and_watchdogs_p0_p5();
  test_windows_update_scheduler_skip_and_notifications();
  test_audio_capture_5ms_packetizer_and_resampler();
  test_session_link_audio_flush_and_pending_encrypted_tx();
  test_topology_sort_strict_weak_ordering_all_permutations();
#ifndef _WIN32
  test_concurrent_mic_start_preemption_single_owner();
#endif
  test_windows_v250_smart_idle_presets_priority_and_readiness();
  test_w2a_rebind_pause_gate_policy();
  test_w2a_virtual_display_keepalive_join_concurrency();
  test_capture_sync_worker_concurrent_stop_and_join();
  test_w2a_updater_work_dir_validation();
  test_cr2_session_ending_joins_capture_before_reading_display_state();
  test_w3a_session_ending_vs_will_sleep();
  test_w3a_usb_conflict_poll_and_vendor_scoping();
  test_w3a_parsec_elevation_retry_guard();
  test_w3a_mft_reaper_bounds_retries_and_exposes_stats();
  test_cr2_mft_reaper_reaps_abandoned_without_new_task();
  test_w4a_updater_url_allowlist_and_download_limit();
  test_p0_04_resume_preserves_screen_lock_state();
  test_p1_07_clipboard_write_transaction_safety();
  test_p0_05_lan_trust_revocation_persist_failure();
  test_p1_06_dual_device_mic_preemption_no_stale_pcm();
  test_windows_external_mouse_injection();
  test_p1_04_priority_bitrate_hard_ceiling_and_abr_guard();
  test_p1_05_dynamic_bitrate_failure_backoff_and_recreate();
  test_p1_06_cpu_readback_pending_frame_not_lost();
  test_v261_windows_virtual_display_compat_fixes();
#ifndef _WIN32
  test_p0_02_mic_start_stop_send_failure_and_deferred_stop();
#endif

  if (failures != 0) {
    return 1;
  }
  std::puts("all Windows contract tests passed");
  return 0;
}
