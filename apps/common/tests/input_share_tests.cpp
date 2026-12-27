#include "deskmate/platform/aoa.hpp"
#include "deskmate/platform/aoa_hid.hpp"
#include "deskmate/platform/input_share.hpp"

#include <array>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <map>
#include <span>
#include <type_traits>
#include <vector>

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

class FakeUsbControlTransport final
    : public deskmate::platform::UsbControlTransport {
 public:
  std::uint16_t protocol_version{2};
  int transfer_count{0};
  std::function<int(std::uint8_t, std::uint16_t, std::uint16_t,
                    std::span<const std::uint8_t>)>
      out_interceptor;

  std::map<std::uint16_t, std::vector<std::uint8_t>> descriptors;
  std::map<std::uint16_t, bool> registered;
  std::vector<std::pair<std::uint16_t, std::vector<std::uint8_t>>> events;

  int control_in(std::uint8_t request, std::uint16_t /*value*/,
                 std::uint16_t /*index*/,
                 std::span<std::uint8_t> data) override {
    ++transfer_count;
    if (request == deskmate::platform::kAoaGetProtocol && data.size() >= 2) {
      data[0] = static_cast<std::uint8_t>(protocol_version & 0xFFU);
      data[1] = static_cast<std::uint8_t>((protocol_version >> 8U) & 0xFFU);
      return 2;
    }
    return deskmate::platform::kUsbErrPipe;
  }

  int control_out(std::uint8_t request, std::uint16_t value,
                  std::uint16_t index,
                  std::span<const std::uint8_t> data) override {
    ++transfer_count;
    if (out_interceptor) {
      const int rc = out_interceptor(request, value, index, data);
      if (rc != 0) {
        return rc;
      }
    }

    switch (request) {
      case deskmate::platform::kAoaRegisterHid:
        descriptors[value].assign(index, 0);
        registered[value] = true;
        return 0;
      case deskmate::platform::kAoaSetHidReportDesc: {
        auto it = descriptors.find(value);
        if (it == descriptors.end() || index + data.size() > it->second.size()) {
          return deskmate::platform::kUsbErrIo;
        }
        std::copy(data.begin(), data.end(), it->second.begin() + index);
        return static_cast<int>(data.size());
      }
      case deskmate::platform::kAoaSendHidEvent:
        if (!registered[value]) {
          return deskmate::platform::kUsbErrPipe;
        }
        events.emplace_back(value, std::vector<std::uint8_t>(data.begin(), data.end()));
        return static_cast<int>(data.size());
      case deskmate::platform::kAoaUnregisterHid:
        registered[value] = false;
        return 0;
      default:
        return deskmate::platform::kUsbErrPipe;
    }
  }

  [[nodiscard]] bool any_registered() const {
    for (const auto& [id, active] : registered) {
      (void)id;
      if (active) {
        return true;
      }
    }
    return false;
  }

  [[nodiscard]] std::vector<std::uint8_t> last_event_for(std::uint16_t id) const {
    for (auto it = events.rbegin(); it != events.rend(); ++it) {
      if (it->first == id) {
        return it->second;
      }
    }
    return {};
  }

  [[nodiscard]] std::size_t keyboard_event_count() const {
    std::size_t count = 0;
    for (const auto& ev : events) {
      if (ev.first == deskmate::platform::kAoaHidKeyboardId) {
        ++count;
      }
    }
    return count;
  }
};

deskmate::platform::InputShareEntryConfig verified_config(
    deskmate::platform::InputShareHostOs os =
        deskmate::platform::InputShareHostOs::MacOS) {
  using namespace deskmate::platform;
  InputShareEntryConfig cfg{};
  cfg.host_os = os;
  cfg.combination_verified = true;
  cfg.aoa_protocol_version = 2;
  cfg.is_usb_aoa_transport = true;
  cfg.hotkey_reclaim_available = true;
  cfg.identity_verified_stable = true;
  cfg.lease_ttl_ms = 3000;
  cfg.consent_timeout_ms = 10000;
  cfg.shortcut_mode = InputShareShortcutMode::StandardEditTranslation;
  return cfg;
}

bool enter_active_session(deskmate::platform::InputShareEngine& engine,
                          const deskmate::platform::InputShareEntryConfig& cfg,
                          std::uint64_t now_ms,
                          deskmate::platform::ConsentChoice choice =
                              deskmate::platform::ConsentChoice::GrantOnce) {
  using namespace deskmate::platform;
  if (engine.begin_request(cfg, now_ms) != InputShareGateReason::Ok) {
    return false;
  }
  if (engine.apply_consent_decision(choice, now_ms) !=
      InputShareGateReason::Ok) {
    return false;
  }
  if (engine.commit_standby(now_ms) != InputShareGateReason::Ok) {
    return false;
  }
  return engine.enter_controlling(now_ms, engine.auth_generation()) ==
         InputShareGateReason::Ok;
}

void test_entry_gates_and_default_unverified_blocked() {
  using namespace deskmate::platform;

  // Default config MUST have combination_verified == false.
  InputShareEntryConfig default_cfg{};
  CHECK(!default_cfg.combination_verified);
  CHECK(evaluate_input_share_entry_gates(default_cfg) ==
        InputShareGateReason::UnverifiedPlatformCombination);

  {
    FakeUsbControlTransport usb;
    AoaHidController hid(usb);
    InputShareEngine engine(hid);
    InputShareEntryConfig cfg = verified_config();
    cfg.combination_verified = false;
    CHECK(engine.begin_request(cfg, 100) ==
          InputShareGateReason::UnverifiedPlatformCombination);
    CHECK(engine.state() == InputShareState::Idle);
    CHECK(engine.gate_reason() ==
          InputShareGateReason::UnverifiedPlatformCombination);
    CHECK(usb.transfer_count == 0);
    CHECK(engine.resource_directive() == ResourceDirective{});
  }

  {
    FakeUsbControlTransport usb;
    AoaHidController hid(usb);
    InputShareEngine engine(hid);
    InputShareEntryConfig cfg = verified_config();
    cfg.is_usb_aoa_transport = false;
    CHECK(engine.begin_request(cfg, 100) ==
          InputShareGateReason::NotUsbAoaTransport);
    CHECK(engine.state() == InputShareState::Idle);
    CHECK(usb.transfer_count == 0);
    CHECK(engine.resource_directive() == ResourceDirective{});
  }

  {
    FakeUsbControlTransport usb;
    AoaHidController hid(usb);
    InputShareEngine engine(hid);
    InputShareEntryConfig cfg = verified_config();
    cfg.aoa_protocol_version = 1;
    CHECK(engine.begin_request(cfg, 100) ==
          InputShareGateReason::ProtocolUnsupported);
    CHECK(engine.state() == InputShareState::Idle);
    CHECK(usb.transfer_count == 0);
  }

  {
    FakeUsbControlTransport usb;
    AoaHidController hid(usb);
    InputShareEngine engine(hid);
    InputShareEntryConfig cfg = verified_config();
    cfg.hotkey_reclaim_available = false;
    CHECK(engine.begin_request(cfg, 100) ==
          InputShareGateReason::HotkeyReclaimUnavailable);
    CHECK(engine.state() == InputShareState::Idle);
    CHECK(usb.transfer_count == 0);
  }
}

void test_consent_deny_timeout_cancel_and_weak_identity() {
  using namespace deskmate::platform;

  // Denied
  {
    FakeUsbControlTransport usb;
    AoaHidController hid(usb);
    InputShareEngine engine(hid);
    const auto cfg = verified_config();
    CHECK(engine.begin_request(cfg, 0) == InputShareGateReason::Ok);
    CHECK(engine.state() == InputShareState::AwaitingConsent);
    CHECK(engine.commit_standby(0) == InputShareGateReason::ConsentRequired);
    CHECK(engine.apply_consent_decision(ConsentChoice::Denied, 100) ==
          InputShareGateReason::ConsentDeniedOrTimedOut);
    CHECK(engine.state() == InputShareState::RevokedOrStopped);
    CHECK(!hid.is_registered());
    CHECK(usb.transfer_count == 0);
    CHECK(!engine.is_forwarding_allowed());
  }

  // Timeout via tick()
  {
    FakeUsbControlTransport usb;
    AoaHidController hid(usb);
    InputShareEngine engine(hid);
    auto cfg = verified_config();
    cfg.consent_timeout_ms = 5000;
    CHECK(engine.begin_request(cfg, 1000) == InputShareGateReason::Ok);
    CHECK(engine.tick(5999) == InputShareState::AwaitingConsent);
    CHECK(engine.tick(6000) == InputShareState::RevokedOrStopped);
    CHECK(engine.gate_reason() ==
          InputShareGateReason::ConsentDeniedOrTimedOut);
    CHECK(usb.transfer_count == 0);
    CHECK(!engine.is_forwarding_allowed());
  }

  // Cancel resolves to Denied
  {
    FakeUsbControlTransport usb;
    AoaHidController hid(usb);
    InputShareEngine engine(hid);
    CHECK(engine.begin_request(verified_config(), 0) ==
          InputShareGateReason::Ok);
    engine.cancel_request();
    CHECK(engine.state() == InputShareState::RevokedOrStopped);
    CHECK(engine.gate_reason() ==
          InputShareGateReason::ConsentDeniedOrTimedOut);
    CHECK(usb.transfer_count == 0);
  }

  // GrantAlways rejected on weak identity, GrantOnce still permitted
  {
    FakeUsbControlTransport usb;
    AoaHidController hid(usb);
    InputShareEngine engine(hid);
    auto cfg = verified_config();
    cfg.identity_verified_stable = false;
    CHECK(engine.begin_request(cfg, 0) == InputShareGateReason::Ok);
    CHECK(engine.apply_consent_decision(ConsentChoice::GrantAlways, 10) ==
          InputShareGateReason::WeakIdentityForAlways);
    CHECK(engine.state() == InputShareState::AwaitingConsent);
    CHECK(!hid.is_registered());
    CHECK(usb.transfer_count == 0);
    CHECK(!engine.has_permanent_grant());

    // Downgrade to GrantOnce succeeds.
    CHECK(engine.apply_consent_decision(ConsentChoice::GrantOnce, 20) ==
          InputShareGateReason::Ok);
    CHECK(engine.state() == InputShareState::ReadyStandby);
    CHECK(!engine.has_permanent_grant());
    CHECK(hid.is_registered());

    const auto dir = engine.resource_directive();
    CHECK(dir.stop_video_pipeline);
    CHECK(dir.release_virtual_display);
    CHECK(dir.keep_control_heartbeat);
    CHECK(dir.preserve_independent_capabilities);
    CHECK(!dir.restore_prior_mode_on_rollback);
    CHECK(!dir.enable_clipboard);
    CHECK(!dir.enable_microphone);
  }

  // GrantAlways accepted on verified stable identity and cleared on revoke
  {
    FakeUsbControlTransport usb;
    AoaHidController hid(usb);
    InputShareEngine engine(hid);
    auto cfg = verified_config();
    cfg.identity_verified_stable = true;
    CHECK(enter_active_session(engine, cfg, 0, ConsentChoice::GrantAlways));
    CHECK(engine.has_permanent_grant());
    const std::uint64_t old_gen = engine.auth_generation();

    engine.on_remote_stop_or_revoke();
    CHECK(engine.state() == InputShareState::RevokedOrStopped);
    CHECK(!engine.has_permanent_grant());
    CHECK(engine.auth_generation() > old_gen);
    CHECK(!usb.any_registered());
    CHECK(engine.forward_keyboard_event(KeyboardHidReport{}, old_gen, 10) ==
          InputShareForwardStatus::RejectedNotControlling);
  }
}

void test_hid_register_failure_atomic_rollback() {
  using namespace deskmate::platform;

  FakeUsbControlTransport usb;
  // Fail descriptor upload for mouse (id=2) after keyboard (id=1) succeeded.
  usb.out_interceptor = [](std::uint8_t req, std::uint16_t val,
                           std::uint16_t /*idx*/,
                           std::span<const std::uint8_t> /*data*/) {
    if (req == kAoaSetHidReportDesc && val == kAoaHidMouseId) {
      return kUsbErrIo;
    }
    return 0;
  };

  AoaHidController hid(usb);
  InputShareEngine engine(hid);
  CHECK(engine.begin_request(verified_config(), 0) == InputShareGateReason::Ok);
  CHECK(engine.apply_consent_decision(ConsentChoice::GrantOnce, 10) ==
        InputShareGateReason::HidRegisterFailed);
  CHECK(engine.state() == InputShareState::ErrorRollback);
  CHECK(engine.gate_reason() == InputShareGateReason::HidRegisterFailed);
  CHECK(engine.resource_directive().restore_prior_mode_on_rollback);
  CHECK(!engine.resource_directive().stop_video_pipeline);
  CHECK(!engine.resource_directive().release_virtual_display);
  CHECK(!engine.resource_directive().enable_clipboard);
  CHECK(!engine.resource_directive().enable_microphone);
  CHECK(!hid.is_registered());
  CHECK(!usb.any_registered());
  CHECK(!engine.is_forwarding_allowed());
}

void test_control_lease_watchdog_stops_forwarding_even_if_hid_writable() {
  using namespace deskmate::platform;

  FakeUsbControlTransport usb;
  AoaHidController hid(usb);
  InputShareEngine engine(hid);
  auto cfg = verified_config();
  cfg.lease_ttl_ms = 3000;

  CHECK(enter_active_session(engine, cfg, 1000));
  const std::uint64_t gen = engine.auth_generation();

  // Send held modifier + key and mouse button press.
  KeyboardHidReport kb{};
  kb.modifiers = kHidModLeftShift;
  kb.keys[0] = kHidKeyA;
  CHECK(engine.forward_keyboard_event(kb, gen, 1500) ==
        InputShareForwardStatus::Forwarded);
  MouseHidReport mouse{};
  mouse.buttons = 0x01;
  mouse.dx = 10;
  CHECK(engine.forward_mouse_event(mouse, gen, 1600) ==
        InputShareForwardStatus::Forwarded);

  // Stale generation heartbeat rejected.
  CHECK(!engine.on_control_heartbeat(2000, gen + 99));
  // Valid heartbeat extends lease to 2000 + 3000 = 5000.
  CHECK(engine.on_control_heartbeat(2000, gen));
  CHECK(engine.tick(4999) == InputShareState::Controlling);
  CHECK(engine.is_forwarding_allowed());

  // At t=5000, lease expires even though FakeUsbControlTransport is writable.
  CHECK(engine.tick(5000) == InputShareState::RevokedOrStopped);
  CHECK(engine.gate_reason() == InputShareGateReason::ControlLeaseExpired);
  CHECK(!engine.is_forwarding_allowed());
  CHECK(engine.auth_generation() > gen);
  CHECK(!usb.any_registered());

  // Release-all zeroed reports were delivered to clear held key/button.
  CHECK((usb.last_event_for(kAoaHidKeyboardId) ==
         std::vector<std::uint8_t>(8, 0)));
  CHECK(
      (usb.last_event_for(kAoaHidMouseId) == std::vector<std::uint8_t>(5, 0)));

  // Late heartbeat & forwarded events are rejected.
  CHECK(!engine.on_control_heartbeat(5100, gen));
  CHECK(engine.forward_keyboard_event(kb, gen, 5100) ==
        InputShareForwardStatus::RejectedNotControlling);
  CHECK(engine.forward_mouse_event(mouse, gen, 5100) ==
        InputShareForwardStatus::RejectedNotControlling);
}

void test_emergency_reclaim_succeeds_locally_on_transport_error() {
  using namespace deskmate::platform;

  FakeUsbControlTransport usb;
  AoaHidController hid(usb);
  InputShareEngine engine(hid);
  CHECK(enter_active_session(engine, verified_config(), 0));
  const std::uint64_t gen = engine.auth_generation();

  KeyboardHidReport kb{};
  kb.modifiers = kHidModLeftCtrl;
  kb.keys[0] = kHidKeyA;
  CHECK(engine.forward_keyboard_event(kb, gen, 10) ==
        InputShareForwardStatus::Forwarded);

  // Inject transport timeout on all HID send events.
  int release_attempts = 0;
  usb.out_interceptor = [&](std::uint8_t req, std::uint16_t /*val*/,
                            std::uint16_t /*idx*/,
                            std::span<const std::uint8_t> /*data*/) {
    if (req == kAoaSendHidEvent) {
      ++release_attempts;
      return kUsbErrTimeout;
    }
    return 0;
  };

  // Local emergency reclaim flips immediately to ReadyStandby even on timeout.
  CHECK(engine.emergency_reclaim_local(InputShareGateReason::Ok) ==
        InputShareState::ReadyStandby);
  CHECK(!engine.is_forwarding_allowed());
  CHECK(release_attempts >= 1);
  CHECK(engine.diagnostic_snapshot().reclaim_count == 1U);

  // Re-enter and reclaim on disconnect -> RevokedOrStopped.
  usb.out_interceptor = nullptr;
  CHECK(engine.enter_controlling(100, gen) == InputShareGateReason::Ok);
  usb.out_interceptor = [](std::uint8_t req, std::uint16_t /*val*/,
                           std::uint16_t /*idx*/,
                           std::span<const std::uint8_t> /*data*/) {
    return req == kAoaSendHidEvent ? kUsbErrNoDevice : 0;
  };
  CHECK(engine.emergency_reclaim_local(InputShareGateReason::Ok) ==
        InputShareState::RevokedOrStopped);
  CHECK(engine.gate_reason() == InputShareGateReason::TransportDisconnected);
  CHECK(engine.auth_generation() > gen);
  CHECK(engine.diagnostic_snapshot().reclaim_count == 2U);
}

void test_held_inputs_released_on_lock_and_disconnect() {
  using namespace deskmate::platform;

  // Host lock/sleep releases held inputs and unregisters HID.
  {
    FakeUsbControlTransport usb;
    AoaHidController hid(usb);
    InputShareEngine engine(hid);
    CHECK(enter_active_session(engine, verified_config(), 0));
    const std::uint64_t gen = engine.auth_generation();

    KeyboardHidReport kb{};
    kb.modifiers = kHidModLeftAlt;
    kb.keys[0] = kHidKeyC;
    CHECK(engine.forward_keyboard_event(kb, gen, 10) ==
          InputShareForwardStatus::Forwarded);
    MouseHidReport mouse{};
    mouse.buttons = 0x02;
    CHECK(engine.forward_mouse_event(mouse, gen, 10) ==
          InputShareForwardStatus::Forwarded);

    engine.on_host_lock_or_sleep();
    CHECK(engine.state() == InputShareState::RevokedOrStopped);
    CHECK(engine.auth_generation() > gen);
    CHECK(!usb.any_registered());
    CHECK((usb.last_event_for(kAoaHidKeyboardId) ==
           std::vector<std::uint8_t>(8, 0)));
    CHECK((usb.last_event_for(kAoaHidMouseId) ==
           std::vector<std::uint8_t>(5, 0)));
  }

  // Transport disconnect emits zero USB traffic and blocks late events.
  {
    FakeUsbControlTransport usb;
    AoaHidController hid(usb);
    InputShareEngine engine(hid);
    CHECK(enter_active_session(engine, verified_config(), 0));
    const std::uint64_t gen = engine.auth_generation();
    const int transfers_before = usb.transfer_count;

    engine.on_transport_disconnected();
    CHECK(engine.state() == InputShareState::RevokedOrStopped);
    CHECK(engine.gate_reason() == InputShareGateReason::TransportDisconnected);
    CHECK(engine.auth_generation() > gen);
    CHECK(usb.transfer_count == transfers_before);
    CHECK(engine.forward_keyboard_event(KeyboardHidReport{}, gen, 20) ==
          InputShareForwardStatus::RejectedNotControlling);
  }
}

void test_preexisting_host_key_suppression() {
  using namespace deskmate::platform;

  FakeUsbControlTransport usb;
  AoaHidController hid(usb);
  InputShareEngine engine(hid);

  const std::array<std::uint8_t, 1> held{kHidKeyA};
  engine.seed_preexisting_host_keys(kHidModLeftShift, held);
  CHECK(enter_active_session(engine, verified_config(), 0));
  const std::uint64_t gen = engine.auth_generation();

  // Held Shift+A suppressed.
  KeyboardHidReport r1{};
  r1.modifiers = kHidModLeftShift;
  r1.keys[0] = kHidKeyA;
  CHECK(engine.forward_keyboard_event(r1, gen, 10) ==
        InputShareForwardStatus::SuppressedPreexisting);
  CHECK(usb.keyboard_event_count() == 0U);

  // Releasing Shift+A emits no orphan release.
  CHECK(engine.forward_keyboard_event(KeyboardHidReport{}, gen, 20) ==
        InputShareForwardStatus::SuppressedPreexisting);
  CHECK(usb.keyboard_event_count() == 0U);

  // Fresh press of A after release forwards normally.
  KeyboardHidReport r2{};
  r2.keys[0] = kHidKeyA;
  CHECK(engine.forward_keyboard_event(r2, gen, 30) ==
        InputShareForwardStatus::Forwarded);
  CHECK(usb.keyboard_event_count() == 1U);
  CHECK((usb.last_event_for(kAoaHidKeyboardId) ==
         std::vector<std::uint8_t>{0x00, 0x00, kHidKeyA, 0, 0, 0, 0, 0}));
}

void test_macos_edit_shortcut_translation_and_raw_passthrough() {
  using namespace deskmate::platform;

  // macOS StandardEditTranslation: all 6 shortcuts (C/V/X/A/Z/F) with LeftGui
  // and RightGui translate to LeftCtrl without double-firing.
  {
    FakeUsbControlTransport usb;
    AoaHidController hid(usb);
    InputShareEngine engine(hid);
    CHECK(enter_active_session(engine, verified_config(InputShareHostOs::MacOS),
                               0));
    const std::uint64_t gen = engine.auth_generation();

    const std::array<std::uint8_t, 6> edit_keys{
        kHidKeyC, kHidKeyV, kHidKeyX, kHidKeyA, kHidKeyZ, kHidKeyF};
    std::uint64_t t = 10;
    for (std::size_t i = 0; i < edit_keys.size(); ++i) {
      const std::uint8_t key = edit_keys[i];
      const std::uint8_t gui = (i % 2 == 0) ? kHidModLeftGui : kHidModRightGui;

      KeyboardHidReport down{};
      down.modifiers = gui;
      down.keys[0] = key;
      CHECK(engine.forward_keyboard_event(down, gen, t++) ==
            InputShareForwardStatus::Forwarded);
      CHECK((usb.last_event_for(kAoaHidKeyboardId) ==
             std::vector<std::uint8_t>{kHidModLeftCtrl, 0, key, 0, 0, 0, 0, 0}));

      // Duplicate report does not double-fire.
      CHECK(engine.forward_keyboard_event(down, gen, t++) ==
            InputShareForwardStatus::SuppressedDuplicate);

      // Releasing key while holding Gui keeps LeftCtrl (no bare Gui leak).
      KeyboardHidReport key_up{};
      key_up.modifiers = gui;
      CHECK(engine.forward_keyboard_event(key_up, gen, t++) ==
            InputShareForwardStatus::Forwarded);
      CHECK((usb.last_event_for(kAoaHidKeyboardId) ==
             std::vector<std::uint8_t>{kHidModLeftCtrl, 0, 0, 0, 0, 0, 0, 0}));

      // Releasing Gui sends clean zero report.
      CHECK(engine.forward_keyboard_event(KeyboardHidReport{}, gen, t++) ==
            InputShareForwardStatus::Forwarded);
      CHECK((usb.last_event_for(kAoaHidKeyboardId) ==
             std::vector<std::uint8_t>(8, 0)));
    }

    // Cmd+Shift+Z -> Ctrl+Shift+Z.
    KeyboardHidReport redo{};
    redo.modifiers = kHidModLeftGui | kHidModLeftShift;
    redo.keys[0] = kHidKeyZ;
    CHECK(engine.forward_keyboard_event(redo, gen, t++) ==
          InputShareForwardStatus::Forwarded);
    CHECK((usb.last_event_for(kAoaHidKeyboardId) ==
           std::vector<std::uint8_t>{
               static_cast<std::uint8_t>(kHidModLeftCtrl | kHidModLeftShift), 0,
               kHidKeyZ, 0, 0, 0, 0, 0}));

    // Gui+Ctrl+C is NOT translated.
    KeyboardHidReport gui_ctrl_c{};
    gui_ctrl_c.modifiers = kHidModLeftGui | kHidModLeftCtrl;
    gui_ctrl_c.keys[0] = kHidKeyC;
    CHECK(engine.forward_keyboard_event(gui_ctrl_c, gen, t++) ==
          InputShareForwardStatus::Forwarded);
    CHECK((usb.last_event_for(kAoaHidKeyboardId) ==
           std::vector<std::uint8_t>{
               static_cast<std::uint8_t>(kHidModLeftGui | kHidModLeftCtrl), 0,
               kHidKeyC, 0, 0, 0, 0, 0}));
  }

  // RawKeyPassThrough sends Gui+C verbatim.
  {
    FakeUsbControlTransport usb;
    AoaHidController hid(usb);
    InputShareEngine engine(hid);
    auto cfg = verified_config(InputShareHostOs::MacOS);
    cfg.shortcut_mode = InputShareShortcutMode::RawKeyPassThrough;
    CHECK(enter_active_session(engine, cfg, 0));
    const std::uint64_t gen = engine.auth_generation();

    KeyboardHidReport cmd_c{};
    cmd_c.modifiers = kHidModLeftGui;
    cmd_c.keys[0] = kHidKeyC;
    CHECK(engine.forward_keyboard_event(cmd_c, gen, 10) ==
          InputShareForwardStatus::Forwarded);
    CHECK((usb.last_event_for(kAoaHidKeyboardId) ==
           std::vector<std::uint8_t>{kHidModLeftGui, 0, kHidKeyC, 0, 0, 0, 0,
                                     0}));
  }

  // Windows host sends raw modifiers/keycodes untouched.
  {
    FakeUsbControlTransport usb;
    AoaHidController hid(usb);
    InputShareEngine engine(hid);
    CHECK(enter_active_session(
        engine, verified_config(InputShareHostOs::Windows), 0));
    const std::uint64_t gen = engine.auth_generation();

    KeyboardHidReport win_c{};
    win_c.modifiers = kHidModLeftGui;
    win_c.keys[0] = kHidKeyC;
    CHECK(engine.forward_keyboard_event(win_c, gen, 10) ==
          InputShareForwardStatus::Forwarded);
    CHECK((usb.last_event_for(kAoaHidKeyboardId) ==
           std::vector<std::uint8_t>{kHidModLeftGui, 0, kHidKeyC, 0, 0, 0, 0,
                                     0}));
  }
}

void test_reserved_local_shortcuts_blocked_and_diagnostics_privacy() {
  using namespace deskmate::platform;

  // DiagnosticSnapshot contains only aggregate state and counters.
  static_assert(std::is_trivially_copyable_v<DiagnosticSnapshot>);

  // macOS reserved shortcuts: Cmd+Ctrl+Q, Cmd+Option+Esc, custom reclaim hotkey.
  {
    FakeUsbControlTransport usb;
    AoaHidController hid(usb);
    InputShareEngine engine(hid);
    auto cfg = verified_config(InputShareHostOs::MacOS);
    cfg.reclaim_hotkey = InputShareHotkey{kHidModLeftCtrl | kHidModLeftAlt,
                                          kHidKeyEscape};
    CHECK(enter_active_session(engine, cfg, 0));
    const std::uint64_t gen = engine.auth_generation();

    KeyboardHidReport mac_lock{};
    mac_lock.modifiers = kHidModLeftGui | kHidModLeftCtrl;
    mac_lock.keys[0] = kHidKeyQ;
    CHECK(engine.forward_keyboard_event(mac_lock, gen, 10) ==
          InputShareForwardStatus::BlockedReservedShortcut);

    KeyboardHidReport mac_force_quit{};
    mac_force_quit.modifiers = kHidModLeftGui | kHidModLeftAlt;
    mac_force_quit.keys[0] = kHidKeyEscape;
    CHECK(engine.forward_keyboard_event(mac_force_quit, gen, 20) ==
          InputShareForwardStatus::BlockedReservedShortcut);

    KeyboardHidReport reclaim{};
    reclaim.modifiers = kHidModRightCtrl | kHidModLeftAlt;
    reclaim.keys[0] = kHidKeyEscape;
    CHECK(engine.forward_keyboard_event(reclaim, gen, 30) ==
          InputShareForwardStatus::BlockedReservedShortcut);

    CHECK(usb.keyboard_event_count() == 0U);
    CHECK(engine.diagnostic_snapshot().forwarded_key_events_count == 0U);

    // Normal key still forwarded and counted.
    KeyboardHidReport normal{};
    normal.keys[0] = kHidKeyA;
    CHECK(engine.forward_keyboard_event(normal, gen, 40) ==
          InputShareForwardStatus::Forwarded);
    CHECK(engine.diagnostic_snapshot().forwarded_key_events_count == 1U);
  }

  // Windows reserved shortcuts: Win+L, Ctrl+Alt+Del.
  {
    FakeUsbControlTransport usb;
    AoaHidController hid(usb);
    InputShareEngine engine(hid);
    CHECK(enter_active_session(
        engine, verified_config(InputShareHostOs::Windows), 0));
    const std::uint64_t gen = engine.auth_generation();

    KeyboardHidReport win_lock{};
    win_lock.modifiers = kHidModLeftGui;
    win_lock.keys[0] = kHidKeyL;
    CHECK(engine.forward_keyboard_event(win_lock, gen, 10) ==
          InputShareForwardStatus::BlockedReservedShortcut);

    KeyboardHidReport cad{};
    cad.modifiers = kHidModLeftCtrl | kHidModLeftAlt;
    cad.keys[0] = kHidKeyDeleteForward;
    CHECK(engine.forward_keyboard_event(cad, gen, 20) ==
          InputShareForwardStatus::BlockedReservedShortcut);

    CHECK(usb.keyboard_event_count() == 0U);
    const auto snap = engine.diagnostic_snapshot();
    CHECK(snap.state == InputShareState::Controlling);
    CHECK(snap.gate_reason == InputShareGateReason::Ok);
    CHECK(snap.auth_generation == gen);
    CHECK(snap.forwarded_key_events_count == 0U);
    CHECK(snap.forwarded_mouse_events_count == 0U);
    CHECK(snap.reclaim_count == 0U);
  }
}

void test_name_helpers() {
  using namespace deskmate::platform;
  CHECK(input_share_state_name(InputShareState::Idle) != nullptr);
  CHECK(input_share_state_name(InputShareState::AwaitingConsent) != nullptr);
  CHECK(input_share_state_name(InputShareState::ReadyStandby) != nullptr);
  CHECK(input_share_state_name(InputShareState::Controlling) != nullptr);
  CHECK(input_share_state_name(InputShareState::RevokedOrStopped) != nullptr);
  CHECK(input_share_state_name(InputShareState::ErrorRollback) != nullptr);

  CHECK(input_share_gate_reason_name(InputShareGateReason::Ok) != nullptr);
  CHECK(input_share_gate_reason_name(
            InputShareGateReason::UnverifiedPlatformCombination) != nullptr);
  CHECK(input_share_gate_reason_name(InputShareGateReason::ControlLeaseExpired) !=
        nullptr);
  CHECK(input_share_gate_reason_name(
            InputShareGateReason::WeakIdentityForAlways) != nullptr);
}

}  // namespace

int main() {
  test_entry_gates_and_default_unverified_blocked();
  test_consent_deny_timeout_cancel_and_weak_identity();
  test_hid_register_failure_atomic_rollback();
  test_control_lease_watchdog_stops_forwarding_even_if_hid_writable();
  test_emergency_reclaim_succeeds_locally_on_transport_error();
  test_held_inputs_released_on_lock_and_disconnect();
  test_preexisting_host_key_suppression();
  test_macos_edit_shortcut_translation_and_raw_passthrough();
  test_reserved_local_shortcuts_blocked_and_diagnostics_privacy();
  test_name_helpers();

  if (failures != 0) {
    std::fprintf(stderr, "input_share_tests: %d failure(s)\n", failures);
    return 1;
  }
  std::printf("input_share_tests passed\n");
  return 0;
}
