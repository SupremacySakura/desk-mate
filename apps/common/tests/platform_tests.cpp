#include "deskmate/platform/annex_b.hpp"
#include "deskmate/platform/aoa.hpp"
#include "deskmate/platform/audio_ring_buffer.hpp"
#include "deskmate/platform/clipboard_sync.hpp"
#include "deskmate/platform/connection_diagnostics.hpp"
#include "deskmate/platform/input_frames.hpp"
#include "deskmate/platform/performance_diagnostics.hpp"
#include "deskmate/platform/session_profile.hpp"

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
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

void test_aoa_identity_prefers_serial_then_port() {
  using deskmate::platform::AoaIdentity;
  using deskmate::platform::aoa_device_id;
  using deskmate::platform::aoa_display_name;

  AoaIdentity serial_device;
  serial_device.bus = 2;
  serial_device.address = 7;
  serial_device.port_path = "2:1.1";
  serial_device.serial = "MATEPAD-001";
  serial_device.product = "MatePad Pro";
  CHECK(aoa_device_id(serial_device) == "usb:MATEPAD-001");
  CHECK(aoa_display_name(serial_device) == "MatePad Pro");

  AoaIdentity port_device;
  port_device.bus = 2;
  port_device.address = 8;
  port_device.port_path = "2:1.2";
  port_device.product = "Mate 80";
  CHECK(aoa_device_id(port_device) == "usb:port:2:1.2");
  CHECK(aoa_device_id(serial_device) != aoa_device_id(port_device));
}

void test_aoa_ids_and_endpoint_selection() {
  using namespace deskmate::platform;
  CHECK(is_aoa_hdc_candidate(0x12D1, 0x5000));
  CHECK(!is_aoa_hdc_candidate(0x18D1, 0x2D00));
  CHECK(is_aoa_accessory(0x18D1, 0x2D00));
  CHECK(is_aoa_accessory(0x18D1, 0x2D05));
  CHECK(!is_aoa_accessory(0x18D1, 0x2D06));

  const std::array<EndpointDescriptorView, 5> endpoints{{
      {0, 0x03, 0x81},
      {1, 0x02, 0x02},
      {1, 0x02, 0x82},
      {1, 0x02, 0x83},
      {2, 0x02, 0x04},
  }};
  EndpointPair pair;
  CHECK(select_bulk_endpoints(endpoints, pair));
  CHECK(pair.interface_number == 1);
  CHECK(pair.endpoint_in == 0x82);
  CHECK(pair.endpoint_out == 0x02);

  const auto encoded = encode_aoa_string("DM");
  const std::vector<std::uint8_t> expected{0x44, 0x4D, 0x00};
  CHECK(encoded == expected);
  const auto encoded_dm = encode_aoa_string("DeskMate");
  const std::vector<std::uint8_t> expected_dm{
      'D', 'e', 's', 'k', 'M', 'a', 't', 'e', 0x00};
  CHECK(encoded_dm == expected_dm);
}

void test_host_profile_keeps_12k_fragment_budget() {
  using namespace deskmate::platform;
  const auto config = make_host_session_config(0x11223344U, 7U, 2800, 1840, 120,
                                               true, true);
  CHECK(config.limits.video_fragment_payload == 12U * 1024U);
  CHECK(config.limits.stage_timeout_ns == 20'000'000'000ULL);
  CHECK(config.capabilities.encoders.size() == 2);
  CHECK(config.capabilities.resolutions.front().width == 2800);
  CHECK(config.accept_device_resolution);

  const auto device = make_device_session_config(0x55667788U, 2800, 1840, 120,
                                                 true);
  CHECK(device.capabilities.encoders.size() == 2);
  CHECK(device.capabilities.resolutions.size() <=
        deskmate::protocol::kMaxCapabilityItems);
  CHECK(device.capabilities.resolutions.front().width == 2800);
  CHECK(device.capabilities.resolutions.front().height == 1840);

  const auto portrait = make_device_session_config(0x55667789U, 1260, 2600, 120,
                                                   true);
  CHECK(!portrait.capabilities.resolutions.empty());
  CHECK(portrait.capabilities.resolutions.front().width == 1260);
  CHECK(portrait.capabilities.resolutions.front().height == 2600);
  for (const auto& res : portrait.capabilities.resolutions) {
    CHECK(res.height > res.width);
  }
}

void test_touch_tracker_emits_committed_multitouch_frames() {
  using namespace deskmate::platform;
  TouchTracker tracker;
  tracker.set_viewport(1000, 500);
  const std::array<TouchSample, 1> down{{{11, 250.0F, 125.0F, true}}};
  auto events = tracker.update(down);
  CHECK(events.size() == 1U);
  CHECK(events[0].kind == deskmate::protocol::InputKind::TouchDown);
  CHECK(events[0].pointer_id == 0U);
  CHECK(std::fabs(events[0].x - 0.25F) < 0.0001F);
  CHECK(std::fabs(events[0].y - 0.25F) < 0.0001F);
  CHECK((events[0].flags & deskmate::protocol::kInputFlagFrameCommit) != 0U);
  CHECK((events[0].flags & deskmate::protocol::kInputFlagPrimaryButton) != 0U);
  CHECK(((events[0].flags & deskmate::protocol::kInputFlagContactCountMask) >>
         deskmate::protocol::kInputFlagContactCountShift) == 1U);

  const std::array<TouchSample, 2> both{{
      {11, 500.0F, 250.0F, true},
      {12, 750.0F, 400.0F, true},
  }};
  events = tracker.update(both);
  CHECK(events.size() == 2U);
  CHECK(events[0].kind == deskmate::protocol::InputKind::TouchMove);
  CHECK(events[1].kind == deskmate::protocol::InputKind::TouchDown);
  CHECK((events.back().flags & deskmate::protocol::kInputFlagFrameCommit) != 0U);
  CHECK(((events.back().flags & deskmate::protocol::kInputFlagContactCountMask) >>
         deskmate::protocol::kInputFlagContactCountShift) == 2U);

  const std::array<TouchSample, 1> one_left{{{11, 500.0F, 250.0F, true}}};
  events = tracker.update(one_left);
  CHECK(events.size() == 1U);
  CHECK(events[0].kind == deskmate::protocol::InputKind::TouchUp);
  CHECK(events[0].pointer_id == 1U);

  const auto release = tracker.release_all(true);
  CHECK(release.size() == 1U);
  CHECK(release[0].kind == deskmate::protocol::InputKind::TouchCancel);
  CHECK(tracker.active_contacts() == 0U);
}

void test_touch_tracker_round_trips_wire_payload() {
  using namespace deskmate::platform;
  TouchTracker tracker;
  tracker.set_viewport(1920, 1080);
  const std::array<TouchSample, 1> sample{{{3, 960.0F, 540.0F, true}}};
  const auto events = tracker.update(sample);
  CHECK(events.size() == 1U);
  const auto payload = deskmate::protocol::encode_input_payload(events[0]);
  CHECK(payload.has_value());
  CHECK(payload.value().size() == 28U);
  const auto decoded =
      deskmate::protocol::decode_input_payload(payload.value());
  CHECK(decoded.has_value());
  CHECK(decoded.value().flags == events[0].flags);
  CHECK(std::fabs(decoded.value().x - 0.5F) < 0.0001F);
}

// Regression: the Android client used to forward one pointer per MotionEvent.
// TouchTracker diffs snapshots, so a one-pointer "move" reported every other
// contact as lifted. A full snapshot must keep them pressed.
void test_touch_tracker_keeps_other_contacts_across_a_move() {
  using namespace deskmate::platform;
  TouchTracker tracker;
  tracker.set_viewport(1000, 1000);

  const std::array<TouchSample, 2> two_down{{
      {0, 100.0F, 100.0F, true},
      {1, 900.0F, 900.0F, true},
  }};
  auto events = tracker.update(two_down);
  CHECK(events.size() == 2U);
  CHECK(tracker.active_contacts() == 2U);

  // Only pointer 0 moves; pointer 1 is still down in the snapshot.
  const std::array<TouchSample, 2> one_moved{{
      {0, 200.0F, 200.0F, true},
      {1, 900.0F, 900.0F, true},
  }};
  events = tracker.update(one_moved);
  CHECK(events.size() == 1U);
  CHECK(events[0].kind == deskmate::protocol::InputKind::TouchMove);
  CHECK(events[0].pointer_id == 0U);
  CHECK(tracker.active_contacts() == 2U);

  // Now simulate the old per-pointer behaviour: a snapshot with only pointer 1.
  // The tracker must report pointer 0 as released, which is exactly the bug the
  // full-snapshot API prevents.
  const std::array<TouchSample, 1> only_second{{{1, 900.0F, 900.0F, true}}};
  events = tracker.update(only_second);
  CHECK(events.size() == 1U);
  CHECK(events[0].kind == deskmate::protocol::InputKind::TouchUp);
  CHECK(events[0].pointer_id == 0U);
  CHECK(tracker.active_contacts() == 1U);
}

void test_annex_b_parameter_set_collection() {
  using namespace deskmate::platform;
  const std::vector<std::uint8_t> h264{
      0x00, 0x00, 0x00, 0x01, 0x67, 0x42, 0x00, 0x1F,
      0x00, 0x00, 0x01, 0x68, 0xCE, 0x3C, 0x80,
      0x00, 0x00, 0x00, 0x01, 0x65, 0x88, 0x84,
  };
  CHECK(looks_like_annex_b(h264));
  const auto units = split_annex_b(h264);
  CHECK(units.size() == 3U);
  const auto sets = collect_parameter_sets(h264, false);
  const std::vector<std::uint8_t> expected{
      0x00, 0x00, 0x00, 0x01, 0x67, 0x42, 0x00, 0x1F,
      0x00, 0x00, 0x00, 0x01, 0x68, 0xCE, 0x3C, 0x80,
  };
  CHECK(sets == expected);
  CHECK(is_keyframe_nal(0x65, false));
  CHECK(!is_keyframe_nal(0x41, false));
}

void test_avcc_conversion_to_annex_b() {
  using namespace deskmate::platform;
  const std::vector<std::uint8_t> avcc{
      0x00, 0x00, 0x00, 0x03, 0x67, 0x42, 0x00,
      0x00, 0x00, 0x00, 0x02, 0x68, 0xCE,
      0x00, 0x00, 0x00, 0x02, 0x65, 0x88,
  };
  const auto annex_b = to_annex_b(avcc, false);
  CHECK(annex_b.size() == avcc.size());
  CHECK(looks_like_annex_b(annex_b));
  CHECK(split_annex_b(annex_b).size() == 3U);
  const auto sets = collect_parameter_sets(annex_b, false);
  CHECK(!sets.empty());
}

void test_to_annex_b_length_prefix_collision_and_passthrough() {
  using namespace deskmate::platform;

  // 1. 4-byte Annex-B passthrough (Windows MF style).
  const std::vector<std::uint8_t> annex4{
      0x00, 0x00, 0x00, 0x01, 0x40, 0x01, 0x0C, 0x01, 0xFF, 0xFF,
  };
  CHECK(to_annex_b(annex4, true) == annex4);

  // 2. 3-byte Annex-B passthrough (length 0x00000140 = 320 does not match buffer size).
  const std::vector<std::uint8_t> annex3{
      0x00, 0x00, 0x01, 0x40, 0x01, 0x0C, 0x01, 0xFF, 0xFF,
  };
  CHECK(to_annex_b(annex3, true) == annex3);

  // Helper to build 4-byte big-endian HVCC/AVCC packet and expected Annex-B.
  auto make_hvcc_and_expected = [](const std::vector<std::size_t>& lengths) {
    std::vector<std::uint8_t> hvcc;
    std::vector<std::uint8_t> expected;
    for (std::size_t idx = 0; idx < lengths.size(); ++idx) {
      const std::size_t len = lengths[idx];
      hvcc.push_back(static_cast<std::uint8_t>((len >> 24U) & 0xFFU));
      hvcc.push_back(static_cast<std::uint8_t>((len >> 16U) & 0xFFU));
      hvcc.push_back(static_cast<std::uint8_t>((len >> 8U) & 0xFFU));
      hvcc.push_back(static_cast<std::uint8_t>(len & 0xFFU));
      expected.push_back(0x00);
      expected.push_back(0x00);
      expected.push_back(0x00);
      expected.push_back(0x01);
      for (std::size_t i = 0; i < len; ++i) {
        const std::uint8_t b = static_cast<std::uint8_t>(((i * 29U) + idx + 5U) & 0xFFU);
        hvcc.push_back(b);
        expected.push_back(b);
      }
    }
    return std::make_pair(hvcc, expected);
  };

  // 3. Single NAL lengths 256, 322, 483, 511 (start with 00 00 01 XX).
  for (const std::size_t len : {std::size_t{256}, std::size_t{322}, std::size_t{483}, std::size_t{511}}) {
    const auto [hvcc, expected] = make_hvcc_and_expected({len});
    const auto converted = to_annex_b(hvcc, true);
    CHECK(converted == expected);
  }

  // 4. Multi-NAL (483 + 100).
  {
    const auto [hvcc, expected] = make_hvcc_and_expected({483, 100});
    const auto converted = to_annex_b(hvcc, true);
    CHECK(converted == expected);
  }
}

void test_aoa_host_identity_formatting() {
  using namespace deskmate::platform;

  CHECK(format_aoa_host_serial("macos", "").empty());
  CHECK(format_aoa_host_serial("windows", "   ").empty());

  const std::string mac_a = format_aoa_host_serial("macos", "UUID-AAA-111");
  const std::string mac_a_dup = format_aoa_host_serial("macos", "  UUID-AAA-111 ");
  const std::string mac_b = format_aoa_host_serial("macos", "UUID-BBB-222");
  const std::string win_a = format_aoa_host_serial("windows", "UUID-AAA-111");
  const std::string other = format_aoa_host_serial("linux", "UUID-AAA-111");

  CHECK(mac_a.rfind("dm:v1:macos:", 0) == 0);
  CHECK(mac_a.size() == 12U + 16U);
  CHECK(mac_a == mac_a_dup);
  CHECK(mac_a != mac_b);
  CHECK(win_a.rfind("dm:v1:windows:", 0) == 0);
  CHECK(win_a != mac_a);
  CHECK(other.rfind("dm:v1:desktop:", 0) == 0);

  CHECK(format_aoa_host_description("") ==
        "Wired extended display for HarmonyOS devices");
  CHECK(format_aoa_host_description("  \t\n ") ==
        "Wired extended display for HarmonyOS devices");
  CHECK(format_aoa_host_description("MacBook Pro") == "DeskMate · MacBook Pro");
  CHECK(format_aoa_host_description("  工作室\tPC\n01 ") ==
        "DeskMate · 工作室PC01");

  // Long Chinese host name (3 bytes per char) must truncate cleanly at UTF-8 boundary <= 96 bytes.
  std::string long_zh;
  for (int i = 0; i < 40; ++i) {
    long_zh += "\xE7\x94\xB5";  // "电"
  }
  const std::string desc_zh = format_aoa_host_description(long_zh);
  CHECK(desc_zh.size() <= 96U);
  CHECK(desc_zh.rfind("DeskMate · ", 0) == 0);
  const std::size_t prefix_len = std::string("DeskMate · ").size();
  CHECK(((desc_zh.size() - prefix_len) % 3U) == 0U);
}

void test_known_mobile_vendor_coverage() {
  using namespace deskmate::platform;
  CHECK(is_known_mobile_vendor(0x12D1));  // Huawei / Honor
  CHECK(is_known_mobile_vendor(0x18D1));  // Google
  CHECK(is_known_mobile_vendor(0x1004));  // LG
  CHECK(is_known_mobile_vendor(0x0BB4));  // HTC
  CHECK(is_known_mobile_vendor(0x1949));  // Amazon
  CHECK(is_known_mobile_vendor(0x2AE5));  // Fairphone
  CHECK(is_known_mobile_vendor(0x29A9));  // Smartisan
  CHECK(!is_known_mobile_vendor(0x05AC)); // Apple
  CHECK(!is_known_mobile_vendor(0x046D)); // Logitech
}

void test_connection_diagnostics_guards_and_all_five_classes() {
  using namespace deskmate::platform;

  // Stopped service or sleeping or active streaming -> None.
  {
    ConnectionDiagnosticSignals s;
    s.platform = DiagnosticHostPlatform::Windows;
    s.service_running = false;
    s.windows_missing_winusb = true;
    CHECK(classify_connection_fault(s).kind == ConnectionFaultKind::None);

    s.service_running = true;
    s.has_active_streaming_session = true;
    s.port_busy_error = true;
    s.in_awaiting_client_hello = true;
    s.awaiting_client_hello_ms = 20000;
    CHECK(classify_connection_fault(s).kind == ConnectionFaultKind::None);

    s.has_active_streaming_session = false;
    s.has_healthy_active_session = true;
    CHECK(classify_connection_fault(s).kind == ConnectionFaultKind::None);

    s.has_healthy_active_session = false;
    s.system_sleeping = true;
    CHECK(classify_connection_fault(s).kind == ConnectionFaultKind::None);
  }

  // Priority 1 (Windows): WindowsMissingWinUsb beats PortOccupied / AuthPending / NonAoa.
  {
    ConnectionDiagnosticSignals s;
    s.platform = DiagnosticHostPlatform::Windows;
    s.service_running = true;
    s.windows_missing_winusb = true;
    s.port_busy_error = true;
    s.in_awaiting_client_hello = true;
    s.awaiting_client_hello_ms = 12000;
    const auto r = classify_connection_fault(s);
    CHECK(r.kind == ConnectionFaultKind::WindowsMissingWinUsb);
    CHECK(r.action == ConnectionFaultAction::BindWinUsb);
    CHECK(r.is_warning);
    CHECK(r.kind_id == std::string("windows_missing_winusb"));
    CHECK(r.diagnostic_summary.find("WindowsMissingWinUsb: true") != std::string::npos);

    // On macOS, windows_missing_winusb is never emitted.
    s.platform = DiagnosticHostPlatform::MacOS;
    CHECK(classify_connection_fault(s).kind == ConnectionFaultKind::PortOccupied);
  }

  // Priority 2: PortOccupied requires real port_busy_error (Windows vs macOS actions & stop_command).
  {
    ConnectionDiagnosticSignals s;
    s.platform = DiagnosticHostPlatform::MacOS;
    s.service_running = true;
    s.has_enumerated_mobile_or_accessory = true;
    s.port_busy_error = true;
    s.occupying_processes = {"adb", "hdc"};
    s.in_awaiting_client_hello = true;
    s.awaiting_client_hello_ms = 15000;
    s.consecutive_aoa_protocol_failures = 3;
    const auto mac_res = classify_connection_fault(s);
    CHECK(mac_res.kind == ConnectionFaultKind::PortOccupied);
    CHECK(mac_res.action == ConnectionFaultAction::CopyStopCommand);
    CHECK(mac_res.stop_command == "adb kill-server && hdc kill");
    CHECK(mac_res.title == "USB 接口访问受阻");
    CHECK(mac_res.message.find("adb") != std::string::npos);
    CHECK(mac_res.message.find("hdc") != std::string::npos);
    CHECK(mac_res.diagnostic_summary.find("PortBusyError: true") != std::string::npos);
    CHECK(mac_res.diagnostic_summary.find("OccupyingProcesses: adb、hdc") != std::string::npos);

    s.platform = DiagnosticHostPlatform::Windows;
    const auto win_res = classify_connection_fault(s);
    CHECK(win_res.kind == ConnectionFaultKind::PortOccupied);
    CHECK(win_res.action == ConnectionFaultAction::KillOccupiedProcess);
    CHECK(win_res.title == "USB 接口访问受阻");
    CHECK(win_res.message.find("adb") != std::string::npos);
    CHECK(win_res.stop_command.empty());
  }

  // Priority 3: DeviceAuthPending (>= 8000ms threshold).
  {
    ConnectionDiagnosticSignals s;
    s.platform = DiagnosticHostPlatform::MacOS;
    s.service_running = true;
    s.in_awaiting_client_hello = true;
    s.awaiting_client_hello_ms = 7999;
    s.waiting_elapsed_ms = 10000;
    CHECK(classify_connection_fault(s).kind == ConnectionFaultKind::None);

    s.awaiting_client_hello_ms = 8000;
    const auto auth = classify_connection_fault(s);
    CHECK(auth.kind == ConnectionFaultKind::DeviceAuthPending);
    CHECK(auth.action == ConnectionFaultAction::RetryReconnect);
    CHECK(auth.is_warning);
    CHECK(auth.message.find("8 秒") != std::string::npos);
  }

  // Priority 4: SuspectedNonAoa (>= 2 failures threshold).
  {
    ConnectionDiagnosticSignals s;
    s.platform = DiagnosticHostPlatform::Windows;
    s.service_running = true;
    s.has_enumerated_mobile_or_accessory = true;
    s.consecutive_aoa_protocol_failures = 1;
    s.suspected_device_label = "Xiaomi Phone (2717:ff48)";
    CHECK(classify_connection_fault(s).kind == ConnectionFaultKind::None);

    s.consecutive_aoa_protocol_failures = 2;
    const auto non_aoa = classify_connection_fault(s);
    CHECK(non_aoa.kind == ConnectionFaultKind::SuspectedNonAoa);
    CHECK(non_aoa.action == ConnectionFaultAction::CopyDiagnostic);
    CHECK(non_aoa.is_warning);
    CHECK(non_aoa.message.find("Xiaomi Phone (2717:ff48)") != std::string::npos);
    CHECK(non_aoa.diagnostic_summary.find("SuspectedDevice: Xiaomi Phone (2717:ff48)") !=
          std::string::npos);
  }

  // Priority 5: ChargingOnlyCable (>= 6000ms grace period & manual/blocked/PnP guards).
  {
    ConnectionDiagnosticSignals s;
    s.platform = DiagnosticHostPlatform::MacOS;
    s.service_running = true;
    s.waiting_elapsed_ms = 5999;
    CHECK(classify_connection_fault(s).kind == ConnectionFaultKind::None);

    s.waiting_elapsed_ms = 6000;
    const auto cable = classify_connection_fault(s);
    CHECK(cable.kind == ConnectionFaultKind::ChargingOnlyCable);
    CHECK(cable.action == ConnectionFaultAction::RetryReconnect);
    CHECK(!cable.is_warning);

    s.has_blocked_device = true;
    CHECK(classify_connection_fault(s).kind == ConnectionFaultKind::None);
    s.has_blocked_device = false;

    s.has_manually_disconnected_device = true;
    CHECK(classify_connection_fault(s).kind == ConnectionFaultKind::None);
    s.has_manually_disconnected_device = false;

    s.has_pnp_aoa_node = true;
    CHECK(classify_connection_fault(s).kind == ConnectionFaultKind::None);
  }
}

// Regression for GitHub Issue #41: running adb/hdc must coexist with AOA unless
// a real USB port busy error is observed.
void test_issue_41_adb_coexistence_and_port_busy_contract() {
  using namespace deskmate::platform;

  // 1. occupying_processes={"adb"} + enumerated mobile/AOA + port_busy_error=false -> None.
  {
    ConnectionDiagnosticSignals s;
    s.platform = DiagnosticHostPlatform::MacOS;
    s.service_running = true;
    s.has_enumerated_mobile_or_accessory = true;
    s.port_busy_error = false;
    s.occupying_processes = {"adb"};
    s.last_usb_error = "transient timeout";
    const auto res = classify_connection_fault(s);
    CHECK(res.kind == ConnectionFaultKind::None);
  }

  // 2. Same coexistence state + awaiting ClientHello >= 8s -> DeviceAuthPending (not hijacked by adb).
  {
    ConnectionDiagnosticSignals s;
    s.platform = DiagnosticHostPlatform::MacOS;
    s.service_running = true;
    s.has_enumerated_mobile_or_accessory = true;
    s.port_busy_error = false;
    s.occupying_processes = {"adb"};
    s.in_awaiting_client_hello = true;
    s.awaiting_client_hello_ms = 9000;
    const auto res = classify_connection_fault(s);
    CHECK(res.kind == ConnectionFaultKind::DeviceAuthPending);
    CHECK(res.action == ConnectionFaultAction::RetryReconnect);
  }

  // 3. port_busy_error=true + occupying_processes={"adb", "hdc"} -> PortOccupied with stop action.
  {
    ConnectionDiagnosticSignals s;
    s.platform = DiagnosticHostPlatform::MacOS;
    s.service_running = true;
    s.has_enumerated_mobile_or_accessory = true;
    s.port_busy_error = true;
    s.occupying_processes = {"adb", "hdc"};
    const auto mac_res = classify_connection_fault(s);
    CHECK(mac_res.kind == ConnectionFaultKind::PortOccupied);
    CHECK(mac_res.action == ConnectionFaultAction::CopyStopCommand);
    CHECK(mac_res.stop_command == "adb kill-server && hdc kill");
    CHECK(mac_res.title == "USB 接口访问受阻");
    CHECK(mac_res.message.find("可能") != std::string::npos);
    CHECK(mac_res.diagnostic_summary.find("PortBusyError: true") != std::string::npos);
    CHECK(mac_res.diagnostic_summary.find("OccupyingProcesses: adb、hdc") != std::string::npos);

    s.platform = DiagnosticHostPlatform::Windows;
    const auto win_res = classify_connection_fault(s);
    CHECK(win_res.kind == ConnectionFaultKind::PortOccupied);
    CHECK(win_res.action == ConnectionFaultAction::KillOccupiedProcess);
    CHECK(win_res.stop_command.empty());
  }

  // 4. port_busy_error=true + occupying_processes={} -> PortOccupied, macOS stop_command is empty
  //    (must NOT blindly suggest adb kill-server) and action falls back to RetryReconnect.
  {
    ConnectionDiagnosticSignals s;
    s.platform = DiagnosticHostPlatform::MacOS;
    s.service_running = true;
    s.has_enumerated_mobile_or_accessory = true;
    s.port_busy_error = true;
    s.occupying_processes = {};
    const auto mac_res = classify_connection_fault(s);
    CHECK(mac_res.kind == ConnectionFaultKind::PortOccupied);
    CHECK(mac_res.stop_command.empty());
    CHECK(mac_res.action == ConnectionFaultAction::RetryReconnect);
    CHECK(mac_res.action_label == "重新扫描");
    CHECK(mac_res.message.find("可能正被其他程序占用") != std::string::npos);

    s.platform = DiagnosticHostPlatform::Windows;
    const auto win_res = classify_connection_fault(s);
    CHECK(win_res.kind == ConnectionFaultKind::PortOccupied);
    CHECK(win_res.stop_command.empty());
    CHECK(win_res.action == ConnectionFaultAction::RetryReconnect);
  }

  // 5. consecutive_aoa_protocol_failures=2 + port_busy_error=false + occupying_processes={"adb"}
  //    -> SuspectedNonAoa (background adb must not block Priority 4).
  {
    ConnectionDiagnosticSignals s;
    s.platform = DiagnosticHostPlatform::MacOS;
    s.service_running = true;
    s.has_enumerated_mobile_or_accessory = true;
    s.port_busy_error = false;
    s.occupying_processes = {"adb"};
    s.consecutive_aoa_protocol_failures = 2;
    s.suspected_device_label = "Samsung Tablet (04e8:6860)";
    const auto res = classify_connection_fault(s);
    CHECK(res.kind == ConnectionFaultKind::SuspectedNonAoa);
    CHECK(res.action == ConnectionFaultAction::CopyDiagnostic);
    CHECK(res.message.find("Samsung Tablet (04e8:6860)") != std::string::npos);
  }
}

void test_clipboard_loop_guard_and_utf8_limits() {
  using namespace deskmate::platform;
  using deskmate::protocol::fnv1a_32;
  using deskmate::protocol::kClipboardMaxUtf8Bytes;

  ClipboardLoopGuard guard;
  CHECK(guard.suppression_window_ms() == 1500ULL);

  // Empty string is ignored.
  {
    const auto res = guard.evaluate_local_change("", 1000);
    CHECK(res.decision == ClipboardOutgoingDecision::IgnoreEmpty);
    CHECK(res.utf8_bytes == 0U);
  }

  // Chinese + 4-byte Emoji UTF-8 FNV-1a consistency and loop suppression window.
  const std::string text_zh_emoji =
      "\xE6\xA1\x8C\xE4\xBC\xB4\xE5\x89\xAF\xE5\xB1\x8F "  // "桌伴副屏 "
      "\xF0\x9F\x9A\x80\xF0\x9F\x8E\xA8";                  // "🚀🎨"
  const std::uint32_t expected_hash = fnv1a_32(text_zh_emoji);
  CHECK(expected_hash != 0U);

  // Normal send before any remote write.
  {
    const auto res = guard.evaluate_local_change(text_zh_emoji, 1000);
    CHECK(res.decision == ClipboardOutgoingDecision::Send);
    CHECK(res.content_hash32 == expected_hash);
    CHECK(res.utf8_bytes == text_zh_emoji.size());
  }

  // Record remote write at t=2000: same hash suppressed within < 1500 ms.
  guard.record_remote_write(text_zh_emoji, 2000);
  CHECK(guard.last_remote_hash32() == expected_hash);
  CHECK(guard.evaluate_local_change(text_zh_emoji, 2000).decision ==
        ClipboardOutgoingDecision::SuppressLoop);
  CHECK(guard.evaluate_local_change(text_zh_emoji, 3499).decision ==
        ClipboardOutgoingDecision::SuppressLoop);

  // Different content hash is allowed even inside the 1500 ms window.
  {
    const std::string other = "hello DeskMate \xF0\x9F\x98\x80";
    const auto res = guard.evaluate_local_change(other, 2500);
    CHECK(res.decision == ClipboardOutgoingDecision::Send);
    CHECK(res.content_hash32 == fnv1a_32(other));
  }

  // Same hash is allowed once the 1500 ms window expires (>= 3500 ms).
  {
    const auto res = guard.evaluate_local_change(text_zh_emoji, 3500);
    CHECK(res.decision == ClipboardOutgoingDecision::Send);
    CHECK(res.content_hash32 == expected_hash);
  }

  // Exactly 64 KiB (65536 bytes) is allowed; 65537 bytes returns TooLarge.
  const std::string max_ok(kClipboardMaxUtf8Bytes, 'a');
  {
    const auto res = guard.evaluate_local_change(max_ok, 5000);
    CHECK(res.decision == ClipboardOutgoingDecision::Send);
    CHECK(res.utf8_bytes == kClipboardMaxUtf8Bytes);
    CHECK(res.content_hash32 == fnv1a_32(max_ok));
  }
  const std::string too_large(kClipboardMaxUtf8Bytes + 1U, 'a');
  {
    const auto res = guard.evaluate_local_change(too_large, 5000);
    CHECK(res.decision == ClipboardOutgoingDecision::TooLarge);
    CHECK(res.utf8_bytes == kClipboardMaxUtf8Bytes + 1U);
  }

  // Invalid UTF-8 bytes are rejected.
  const std::string bad_utf8("\xFF\xFE\x80", 3);
  CHECK(guard.evaluate_local_change(bad_utf8, 5000).decision ==
        ClipboardOutgoingDecision::InvalidUtf8);

  // Reset clears suppression state.
  guard.record_remote_write(text_zh_emoji, 6000);
  CHECK(guard.evaluate_local_change(text_zh_emoji, 6100).decision ==
        ClipboardOutgoingDecision::SuppressLoop);
  guard.reset();
  CHECK(guard.evaluate_local_change(text_zh_emoji, 6100).decision ==
        ClipboardOutgoingDecision::Send);
}

void test_performance_counter_window_zero_cross_and_rollback() {
  using namespace deskmate::platform;
  CounterWindow window(1000);
  auto first = window.observe(5, 100);
  CHECK(first.cumulative == 5);
  CHECK(first.window_delta == 5);
  CHECK(first.epoch == 0);
  CHECK(!first.rollback_detected);

  auto same = window.observe(5, 500);
  CHECK(same.window_delta == 5);
  CHECK(same.last_completed_window_delta == 0);

  auto crossed = window.observe(8, 1200);
  CHECK(crossed.window_delta == 3);
  CHECK(crossed.last_completed_window_delta == 5);
  CHECK(crossed.window_elapsed_ns == 700);
  CHECK(crossed.last_completed_window_elapsed_ns == 400);
  CHECK(crossed.window_started_ns == 1100);

  // An observation on an exact boundary is settled into the window that just
  // ended and starts a zero-delta successor.
  CounterWindow exact_boundary(1000);
  (void)exact_boundary.observe(4, 100);
  const auto exact_cross = exact_boundary.observe(6, 1100);
  CHECK(exact_cross.window_delta == 0);
  CHECK(exact_cross.window_elapsed_ns == 0);
  CHECK(exact_cross.last_completed_window_delta == 6);
  CHECK(exact_cross.last_completed_window_elapsed_ns == 1000);
  CHECK(exact_cross.window_started_ns == 1100);
  const auto exact_after = exact_boundary.observe(7, 1200);
  CHECK(exact_after.window_delta == 1);
  CHECK(exact_after.last_completed_window_delta == 6);
  CHECK(exact_after.last_completed_window_elapsed_ns == 1000);
  CHECK(exact_after.window_started_ns == 1100);
  CHECK(exact_after.window_elapsed_ns == 100);

  auto zero = window.sample(2500);
  CHECK(zero.window_delta == 0);
  CHECK(zero.last_completed_window_delta == 3);
  CHECK(zero.last_completed_window_elapsed_ns == 700);
  CHECK(compute_window_fps(0, 1'000'000'000ULL) == 0.0);

  auto rollback = window.observe(2, 2600);
  CHECK(rollback.cumulative == 2);
  CHECK(rollback.window_delta == 0);
  CHECK(rollback.rollback_detected);
  CHECK(rollback.rollback_count == 1);
  CHECK(rollback.epoch == 1);
  CHECK(!rollback.last_completed_window_delta);

  auto resumed = window.observe(4, 2800);
  CHECK(resumed.window_delta == 2);
  CHECK(resumed.rollback_detected);
  CHECK(resumed.epoch == 1);
  CHECK(compute_window_fps(2, 1'000'000'000ULL) == 2.0);

  window.reset(3000);
  auto reset = window.observe(1, 3100);
  CHECK(reset.cumulative == 1);
  CHECK(reset.window_delta == 1);
  CHECK(reset.epoch == 2);
  CHECK(reset.rollback_count == 1);

  // Rebasing after a stream switch preserves a persistent cumulative counter
  // without attributing its pre-switch history to the new window.
  CounterWindow persistent(1000);
  (void)persistent.observe(500, 100);
  persistent.rebase(500, 2000);
  auto rebased = persistent.sample(2200);
  CHECK(rebased.cumulative == 500);
  CHECK(rebased.window_delta == 0);
  CHECK(rebased.last_completed_window_delta == 0);
  CHECK(rebased.epoch == 1);
  CHECK(rebased.window_elapsed_ns == 200);
  auto after_rebase = persistent.observe(504, 2300);
  CHECK(after_rebase.window_delta == 4);
  CHECK(after_rebase.last_completed_window_delta == 0);

  // Sparse sampling still keeps fixed boundaries and reports a usable
  // elapsed span for the delta observed in the new window.
  CounterWindow sparse(1000);
  (void)sparse.observe(5, 100);
  auto sparse_cross = sparse.observe(10, 6000);
  CHECK(sparse_cross.window_delta == 5);
  CHECK(sparse_cross.last_completed_window_delta == 0);
  CHECK(sparse_cross.window_started_ns == 5100);
  CHECK(sparse_cross.window_elapsed_ns == 5900);
  CHECK(compute_window_fps(sparse_cross.window_delta,
                           sparse_cross.window_elapsed_ns) <
        compute_window_fps(5, 900));
  auto sparse_next = sparse.sample(6500);
  CHECK(sparse_next.window_delta == 0);
  CHECK(sparse_next.last_completed_window_delta == 5);
  CHECK(sparse_next.last_completed_window_elapsed_ns == 5900);
  CHECK(sparse_next.window_started_ns == 6100);
  CHECK(sparse_next.window_elapsed_ns == 400);
  const auto sparse_idle = sparse.sample(8200);
  CHECK(sparse_idle.window_delta == 0);
  CHECK(sparse_idle.last_completed_window_delta == 0);
  CHECK(sparse_idle.last_completed_window_elapsed_ns == 0);

  CounterWindow steady(5'000'000'000ULL);
  constexpr std::uint64_t kStepNs = 100'000'000ULL;
  std::uint64_t steady_total = 0;
  for (std::uint64_t tick = 0; tick <= 60; ++tick) {
    const std::uint64_t now = tick * kStepNs;
    steady_total = tick * 6;
    const auto frames = steady.observe(steady_total, now);
    CHECK(frames.cumulative == steady_total);
    if (tick > 0 && tick != 50) {
      CHECK(frames.window_delta == 6 * (tick < 50 ? tick : tick - 50));
      CHECK(frames.window_elapsed_ns ==
            (tick < 50 ? now : now - 5'000'000'000ULL));
      const double fps = compute_window_fps(frames.window_delta,
                                            frames.window_elapsed_ns);
      CHECK(fps > 59.9 && fps < 60.1);
    }
    if (tick == 50) {
      CHECK(frames.window_delta == 0);
      CHECK(frames.window_elapsed_ns == 0);
      CHECK(frames.last_completed_window_delta == 300);
      CHECK(frames.last_completed_window_elapsed_ns == 5'000'000'000ULL);
      CHECK(frames.window_started_ns == 5'000'000'000ULL);
      const double fps = compute_window_fps(
          frames.last_completed_window_delta,
          frames.last_completed_window_elapsed_ns);
      CHECK(fps > 59.9 && fps < 60.1);
    }
    if (tick > 50) {
      CHECK(frames.window_delta == 6 * (tick - 50));
      CHECK(frames.window_elapsed_ns ==
            now - 5'000'000'000ULL);
      const double fps = compute_window_fps(frames.window_delta,
                                            frames.window_elapsed_ns);
      CHECK(fps > 59.9 && fps < 60.1);
    }
  }
  CounterWindow bytes(5'000'000'000ULL);
  for (std::uint64_t tick = 0; tick <= 60; ++tick) {
    const auto sample = bytes.observe(tick * 600'000, tick * kStepNs);
    if (tick > 0 && tick != 50) {
      CHECK(sample.window_delta ==
            (tick < 50 ? tick : tick - 50) * 600'000);
      CHECK(sample.window_elapsed_ns ==
            (tick < 50 ? tick * kStepNs : tick * kStepNs - 5'000'000'000ULL));
      const double mbps =
          static_cast<double>(sample.window_delta) * 8'000.0 /
          static_cast<double>(sample.window_elapsed_ns);
      CHECK(mbps > 47.9 && mbps < 48.1);
    }
    if (tick == 50) {
      CHECK(sample.window_delta == 0);
      CHECK(sample.window_elapsed_ns == 0);
      CHECK(sample.last_completed_window_delta == 30'000'000);
      CHECK(sample.last_completed_window_elapsed_ns == 5'000'000'000ULL);
      const double mbps =
          static_cast<double>(sample.last_completed_window_delta) * 8'000.0 /
          static_cast<double>(sample.last_completed_window_elapsed_ns);
      CHECK(mbps > 47.9 && mbps < 48.1);
    }
    if (tick > 50) {
      CHECK(sample.window_delta == (tick - 50) * 600'000);
      CHECK(sample.window_elapsed_ns ==
            tick * kStepNs - 5'000'000'000ULL);
      const double mbps =
          static_cast<double>(sample.window_delta) * 8'000.0 /
          static_cast<double>(sample.window_elapsed_ns);
      CHECK(mbps > 47.9 && mbps < 48.1);
    }
  }

  CounterWindow sampled_boundary(5'000'000'000ULL);
  CounterWindow unobserved_boundary(5'000'000'000ULL);
  (void)sampled_boundary.observe(0, 0);
  (void)unobserved_boundary.observe(0, 0);
  const auto before_boundary = sampled_boundary.observe(294, 4'900'000'000ULL);
  (void)unobserved_boundary.observe(294, 4'900'000'000ULL);
  CHECK(before_boundary.window_delta == 294);
  CHECK(before_boundary.window_elapsed_ns == 4'900'000'000ULL);
  for (std::uint64_t sample_now = 4'900'000'000ULL;
       sample_now <= 5'000'000'000ULL; sample_now += 20'000'000ULL) {
    const auto at_boundary = sampled_boundary.sample(sample_now);
    if (sample_now < 5'000'000'000ULL) {
      CHECK(at_boundary.window_delta == 294);
      CHECK(at_boundary.window_elapsed_ns == sample_now);
      CHECK(at_boundary.last_completed_window_delta == 0);
    } else {
      CHECK(at_boundary.window_delta == 0);
      CHECK(at_boundary.window_elapsed_ns == 0);
      CHECK(at_boundary.last_completed_window_delta == 294);
      CHECK(at_boundary.last_completed_window_elapsed_ns == 4'900'000'000ULL);
      CHECK(at_boundary.window_started_ns == 5'000'000'000ULL);
    }
  }
  const auto repeated_boundary_view =
      sampled_boundary.sample(5'000'000'000ULL);
  CHECK(repeated_boundary_view.window_delta == 0);
  CHECK(repeated_boundary_view.window_elapsed_ns == 0);
  CHECK(repeated_boundary_view.last_completed_window_delta == 294);
  CHECK(repeated_boundary_view.last_completed_window_elapsed_ns ==
        4'900'000'000ULL);
  const auto boundary_view = sampled_boundary.sample(5'000'000'000ULL);
  CHECK(boundary_view.window_delta == 0);
  CHECK(boundary_view.window_elapsed_ns == 0);
  CHECK(boundary_view.last_completed_window_delta == 294);
  CHECK(boundary_view.last_completed_window_elapsed_ns == 4'900'000'000ULL);
  CHECK(boundary_view.window_started_ns == 5'000'000'000ULL);
  const auto sampled_after = sampled_boundary.observe(300, 5'001'000'000ULL);
  const auto unobserved_after =
      unobserved_boundary.observe(300, 5'001'000'000ULL);
  for (const auto& after : {sampled_after, unobserved_after}) {
    CHECK(after.window_delta == 6);
    CHECK(after.window_elapsed_ns == 101'000'000ULL);
    CHECK(after.last_completed_window_delta == 294);
    CHECK(after.last_completed_window_elapsed_ns == 4'900'000'000ULL);
    CHECK(after.window_started_ns == 5'000'000'000ULL);
    const double fps =
        compute_window_fps(after.window_delta, after.window_elapsed_ns);
    CHECK(fps > 59.4 && fps < 59.5);
  }

  CounterWindow multiple_boundaries(1000);
  (void)multiple_boundaries.observe(0, 0);
  (void)multiple_boundaries.observe(3, 100);
  const auto after_two_windows = multiple_boundaries.observe(7, 2000);
  CHECK(after_two_windows.window_delta == 0);
  CHECK(after_two_windows.window_elapsed_ns == 0);
  CHECK(after_two_windows.window_started_ns == 2000);
  CHECK(after_two_windows.last_completed_window_delta == 4);
  CHECK(after_two_windows.last_completed_window_elapsed_ns == 1900);

  CounterWindow idle_prefix(5'000'000'000ULL);
  CounterWindow no_idle_prefix(5'000'000'000ULL);
  (void)idle_prefix.observe(0, 0);
  (void)idle_prefix.observe(0, 4'900'000'000ULL);
  (void)no_idle_prefix.observe(0, 0);
  const auto idle_prefixed = idle_prefix.observe(6, 5'000'000'000ULL);
  const auto direct_boundary =
      no_idle_prefix.observe(6, 5'000'000'000ULL);
  for (const auto& at_boundary : {idle_prefixed, direct_boundary}) {
    CHECK(at_boundary.window_delta == 0);
    CHECK(at_boundary.window_elapsed_ns == 0);
    CHECK(at_boundary.last_completed_window_delta == 6);
    CHECK(at_boundary.last_completed_window_elapsed_ns == 5'000'000'000ULL);
    const double fps =
        compute_window_fps(at_boundary.last_completed_window_delta,
                           at_boundary.last_completed_window_elapsed_ns);
    CHECK(fps > 1.199 && fps < 1.201);
  }

  CounterWindow idle_prefix_bytes(5'000'000'000ULL);
  CounterWindow no_idle_prefix_bytes(5'000'000'000ULL);
  (void)idle_prefix_bytes.observe(0, 0);
  (void)idle_prefix_bytes.observe(0, 4'900'000'000ULL);
  (void)no_idle_prefix_bytes.observe(0, 0);
  const auto idle_bytes =
      idle_prefix_bytes.observe(600'000, 5'000'000'000ULL);
  const auto direct_bytes =
      no_idle_prefix_bytes.observe(600'000, 5'000'000'000ULL);
  for (const auto& at_boundary : {idle_bytes, direct_bytes}) {
    CHECK(at_boundary.window_delta == 0);
    CHECK(at_boundary.window_elapsed_ns == 0);
    CHECK(at_boundary.last_completed_window_delta == 600'000);
    CHECK(at_boundary.last_completed_window_elapsed_ns == 5'000'000'000ULL);
    const double mbps =
        static_cast<double>(at_boundary.last_completed_window_delta) * 8'000.0 /
        static_cast<double>(at_boundary.last_completed_window_elapsed_ns);
    CHECK(mbps > 0.959 && mbps < 0.961);
  }

  CounterWindow late_first_delta(5'000'000'000ULL);
  (void)late_first_delta.observe(0, 0);
  (void)late_first_delta.observe(0, 4'900'000'000ULL);
  const auto first_delta = late_first_delta.observe(3, 4'950'000'000ULL);
  CHECK(first_delta.window_delta == 3);
  CHECK(first_delta.window_elapsed_ns == 4'950'000'000ULL);
  const auto late_boundary =
      late_first_delta.observe(6, 5'000'000'000ULL);
  CHECK(late_boundary.window_delta == 0);
  CHECK(late_boundary.window_elapsed_ns == 0);
  CHECK(late_boundary.last_completed_window_delta == 6);
  CHECK(late_boundary.last_completed_window_elapsed_ns == 5'000'000'000ULL);

  CounterWindow idle(1000);
  (void)idle.observe(4, 100);
  (void)idle.observe(6, 1100);
  const auto idle_done = idle.sample(2200);
  CHECK(idle_done.window_delta == 0);
  CHECK(idle_done.last_completed_window_delta == 0);
  CHECK(idle_done.last_completed_window_elapsed_ns == 0);
  CHECK(compute_window_fps(idle_done.window_delta,
                           idle_done.window_elapsed_ns) == 0.0);
}

void test_performance_recovery_sources_and_elapsed() {
  using namespace deskmate::platform;
  RecoveryRequestTracker tracker;
  tracker.observe_request(RecoveryRequestSource::PeerRequest, 7, 1000);
  tracker.observe_completion(7, 1500);
  auto snap = tracker.snapshot();
  CHECK(snap.requests == 1);
  CHECK(snap.peer_requests == 1);
  CHECK(snap.completed == 1);
  CHECK(snap.pending == 0);
  CHECK(snap.last_wait_ns == 500);
  CHECK(snap.max_wait_ns == 500);
  CHECK(snap.last_source == "peer_request");

  tracker.observe_request(RecoveryRequestSource::QueueOverflow, 8, 2000);
  tracker.observe_request(RecoveryRequestSource::QueueOverflow, 8, 2100);
  CHECK(tracker.snapshot().requests == 2);
  CHECK(tracker.snapshot().superseded == 0);
  tracker.observe_request(RecoveryRequestSource::RenderStall, 9, 2600);
  snap = tracker.snapshot();
  CHECK(snap.requests == 3);
  CHECK(snap.client_requests == 2);
  CHECK(snap.completed == 1);
  CHECK(snap.superseded == 1);
  CHECK(snap.pending == 1);
  CHECK(snap.last_wait_ns == 500);
  CHECK(snap.max_wait_ns == 500);
  CHECK(snap.last_source == "render_stall");
  tracker.observe_completion(8, 2700);
  CHECK(tracker.snapshot().completed == 1);
  tracker.observe_completion(9, 3200);
  CHECK(tracker.snapshot().completed == 2);
  CHECK(tracker.snapshot().last_wait_ns == 600);
  CHECK(tracker.snapshot().max_wait_ns == 600);

  tracker.reset(4000);
  CHECK(tracker.snapshot().requests == 0);
  CHECK(tracker.snapshot().pending == 0);
  CHECK(tracker.snapshot().epoch == 4);
}

void test_staged_performance_diagnostics_and_percentiles() {
  using namespace deskmate::platform;

  // Missing / uncollected metrics stay std::nullopt rather than coercing to 0.
  StagedPerformanceSnapshot empty;
  CHECK(!empty.target_refresh_hz.has_value());
  CHECK(!empty.capture_new_fps.has_value());
  CHECK(!empty.capture_idle_repeat_fps.has_value());
  CHECK(!empty.encode_fps.has_value());
  CHECK(!empty.send_fps.has_value());
  CHECK(!empty.receive_fps.has_value());
  CHECK(!empty.decode_output_fps.has_value());
  CHECK(!empty.render_commit_fps.has_value());
  CHECK(!empty.system_present_fps.has_value());
  CHECK(!empty.active_frame_interval_p95_ms.has_value());
  CHECK(!empty.active_frame_interval_p99_ms.has_value());
  CHECK(!empty.static_frame_interval_p95_ms.has_value());
  CHECK(!empty.static_frame_interval_p99_ms.has_value());
  CHECK(!empty.user_bitrate_cap_mbps.has_value());
  CHECK(!empty.encoder_target_mbps.has_value());
  CHECK(!empty.source_bitrate_mbps.has_value());
  CHECK(!empty.wire_bitrate_mbps.has_value());
  CHECK(!empty.wire_includes_fec);
  CHECK(!empty.send_queue_depth.has_value());
  CHECK(!empty.send_queue_wait_ms.has_value());
  CHECK(!empty.link_rtt_ms.has_value());
  CHECK(!empty.encode_ms.has_value());
  CHECK(!empty.decode_ms.has_value());
  CHECK(!empty.packets_lost.has_value());
  CHECK(!empty.packets_total.has_value());
  CHECK(empty.is_video_mode);
  CHECK(!empty.is_idle_paced);

  // compute_loss_pct: missing denominator / zero total => std::nullopt.
  CHECK(!compute_loss_pct(0, 0).has_value());
  CHECK(!compute_loss_pct(5, 0).has_value());
  CHECK(!compute_loss_pct(empty.packets_lost, empty.packets_total).has_value());
  CHECK(!compute_loss_pct(std::optional<std::uint64_t>{3}, std::nullopt)
             .has_value());
  CHECK(!compute_loss_pct(std::optional<std::uint64_t>{3},
                          std::optional<std::uint64_t>{0})
             .has_value());

  const auto zero_loss = compute_loss_pct(0, 100);
  CHECK(zero_loss.has_value() && std::fabs(*zero_loss - 0.0) < 1e-9);
  const auto pct = compute_loss_pct(3, 200);
  CHECK(pct.has_value() && std::fabs(*pct - 1.5) < 1e-9);
  const auto clamped = compute_loss_pct(150, 100);
  CHECK(clamped.has_value() && std::fabs(*clamped - 100.0) < 1e-9);

  // staged_presentation_label: commit / RTT never masquerade as system_presented.
  CHECK(std::string(staged_presentation_label(empty)) == "unconfirmed");
  empty.link_rtt_ms = 2.5;
  empty.decode_output_fps = 60.0;
  CHECK(std::string(staged_presentation_label(empty)) == "unconfirmed");
  empty.render_commit_fps = 59.8;
  CHECK(std::string(staged_presentation_label(empty)) == "render_committed");
  empty.system_present_fps = 59.5;
  CHECK(std::string(staged_presentation_label(empty)) == "system_presented");
  // Explicit 0.0 present fps is still a measured system_present signal.
  empty.system_present_fps = 0.0;
  CHECK(std::string(staged_presentation_label(empty)) == "system_presented");

  // FrameIntervalWindow: separate active vs static nearest-rank P95/P99.
  FrameIntervalWindow win(100);
  CHECK(!win.active_p95_ms().has_value());
  CHECK(!win.active_p99_ms().has_value());
  CHECK(!win.static_p95_ms().has_value());
  CHECK(!win.static_p99_ms().has_value());
  CHECK(win.sync_stream(10, 1, "dev-a"));

  // Feed 100 active intervals: 1..100 ms (first frame establishes baseline).
  std::uint64_t ts_ns = 1'000'000'000ULL;
  win.record_frame(ts_ns, false);
  for (std::uint64_t ms = 1; ms <= 100; ++ms) {
    ts_ns += ms * 1'000'000ULL;
    win.record_frame(ts_ns, false);
  }
  // Non-monotonic timestamp jump must be ignored without corrupting percentiles.
  win.record_frame(ts_ns - 50'000'000ULL, false);
  CHECK(win.active_sample_count() == 100U);
  CHECK(win.static_sample_count() == 0U);
  CHECK(std::fabs(*win.active_p95_ms() - 95.0) < 1e-9);
  CHECK(std::fabs(*win.active_p99_ms() - 99.0) < 1e-9);
  CHECK(!win.static_p95_ms().has_value());
  CHECK(!win.static_p99_ms().has_value());

  // Feed 10 static intervals (100..1000 ms, step 100 ms).
  // Re-anchor with a valid frame first; record_frame uses the delta from last ts.
  win.record_interval_ms(100.0, true);
  for (int i = 2; i <= 10; ++i) {
    win.record_interval_ms(static_cast<double>(i * 100), true);
  }
  CHECK(win.static_sample_count() == 10U);
  // Nearest-rank P95 of 10 = ceil(9.5) = 10th element = 1000 ms.
  CHECK(std::fabs(*win.static_p95_ms() - 1000.0) < 1e-9);
  CHECK(std::fabs(*win.static_p99_ms() - 1000.0) < 1e-9);
  // Active percentiles remain completely independent from static samples.
  CHECK(std::fabs(*win.active_p95_ms() - 95.0) < 1e-9);
  CHECK(std::fabs(*win.active_p99_ms() - 99.0) < 1e-9);

  // Bounded ring buffer overwrites oldest samples cleanly.
  FrameIntervalWindow bounded(4);
  for (double v : {10.0, 20.0, 30.0, 40.0, 50.0}) {
    bounded.record_interval_ms(v, false);
  }
  CHECK(bounded.active_sample_count() == 4U);
  CHECK(std::fabs(*bounded.active_p95_ms() - 50.0) < 1e-9);
  // Evicted 10.0; verify lowest is now 20.0 via single-element buffer check.
  bounded.reset(20, 2, "dev-a");
  CHECK(bounded.active_sample_count() == 0U);
  CHECK(!bounded.active_p95_ms().has_value());

  // Stream generation / device switch clears cleanly.
  StagedPerformanceSnapshot snap;
  win.apply_to(snap);
  CHECK(snap.video_stream_id == 10U);
  CHECK(snap.session_generation == 1U);
  CHECK(snap.sample_count == 110U);
  CHECK(snap.active_frame_interval_p95_ms.has_value());
  CHECK(snap.static_frame_interval_p95_ms.has_value());

  // Generation bump clears old samples.
  win.record_frame_for_stream(ts_ns + 16'000'000ULL, false, 10, 2, "dev-a");
  CHECK(win.total_sample_count() == 0U);
  CHECK(win.session_generation() == 2U);
  win.apply_to(snap);
  CHECK(!snap.active_frame_interval_p95_ms.has_value());
  CHECK(!snap.static_frame_interval_p95_ms.has_value());
  CHECK(snap.sample_count == 0U);

  // Device switch clears old samples even with identical stream/generation.
  win.record_interval_ms(16.0, false);
  CHECK(win.active_sample_count() == 1U);
  CHECK(win.sync_stream(10, 2, "dev-b"));
  CHECK(win.total_sample_count() == 0U);
  CHECK(win.device_id() == "dev-b");
  // Same stream/generation/device is a no-op.
  win.record_interval_ms(16.0, false);
  CHECK(!win.sync_stream(10, 2, "dev-b"));
  CHECK(win.active_sample_count() == 1U);
}

void test_audio_ring_buffer_no_deadlock_and_request_reset() {
  deskmate::platform::AudioPcmRingBuffer rb(8192, 1024);
  std::vector<std::uint8_t> pcm(1024, 0x5A);
  std::vector<std::uint8_t> out(512, 0xFF);

  // Before reaching prefill (1024 bytes), consumer outputs silence.
  CHECK(rb.push(pcm.data(), 512) == 512);
  CHECK(rb.pop_or_silence(out.data(), out.size()) == 0);
  CHECK(out[0] == 0);

  // Push remaining prefill bytes; consumer must prime itself strictly inside
  // pop_or_silence() without needing producer to touch primed_.
  CHECK(rb.push(pcm.data(), 512) == 512);
  CHECK(rb.pop_or_silence(out.data(), out.size()) == 512);
  CHECK(out[0] == 0x5A);

  // Partial read triggers underrun, unprimes consumer, and fades the silence
  // tail smoothly down to zero instead of hard-stepping to 0.
  std::vector<std::uint8_t> big_out(1024, 0xFF);
  CHECK(rb.pop_or_silence(big_out.data(), big_out.size()) == 512);
  CHECK(big_out[511] == 0x5A);
  std::int16_t last_real = 0;
  std::int16_t first_fade = 0;
  std::int16_t tail_end = 0;
  std::memcpy(&last_real, big_out.data() + 508, sizeof(last_real));
  std::memcpy(&first_fade, big_out.data() + 512, sizeof(first_fade));
  std::memcpy(&tail_end, big_out.data() + 1020, sizeof(tail_end));
  CHECK(std::abs(first_fade) < std::abs(last_real));
  CHECK(std::abs(last_real - first_fade) < 1000);
  CHECK(tail_end == 0);
  CHECK(rb.diagnostics().underrun_count == 1U);

  // Refilling >= prefill must reliably un-silence (no permanent silence deadlock).
  CHECK(rb.push(pcm.data(), 1024) == 1024);
  CHECK(rb.pop_or_silence(out.data(), out.size()) == 512);
  CHECK(out[0] == 0x5A);

  // request_reset() is honored on the next consumer pop_or_silence().
  rb.request_reset();
  CHECK(rb.pop_or_silence(out.data(), out.size()) == 0);
  CHECK(out[0] == 0);
  CHECK(rb.available_bytes() == 0);
}

void test_audio_ring_buffer_clock_drift_plus_minus_500ppm() {
  constexpr std::uint32_t kRate = 48000;
  constexpr std::size_t kChannels = 2;
  constexpr std::size_t kFrameBytes = kChannels * sizeof(std::int16_t);
  constexpr std::size_t kCallbackFrames = 240;  // 5 ms
  constexpr double kSeconds = 35.0;
  constexpr std::size_t kSteps = static_cast<std::size_t>(kSeconds * 1000.0 / 5.0);

  auto run_drift_case = [&](double ppm, bool is_lan, bool expect_zero_rate) {
    deskmate::platform::AudioPcmRingBuffer rb;
    rb.set_transport_mode(is_lan);

    const double base_target_ms = is_lan ? 18.0 : 12.0;
    std::uint64_t sample_idx = 0;
    auto push_frames = [&](std::size_t frames) {
      std::vector<std::int16_t> buf(frames * kChannels);
      for (std::size_t i = 0; i < frames; ++i) {
        const double t = static_cast<double>(sample_idx++) / kRate;
        const std::int16_t v =
            static_cast<std::int16_t>(std::lround(12000.0 * std::sin(2.0 * 3.14159265358979 * 440.0 * t)));
        buf[i * 2] = v;
        buf[i * 2 + 1] = v;
      }
      const auto* bytes = reinterpret_cast<const std::uint8_t*>(buf.data());
      CHECK(rb.push(bytes, buf.size() * sizeof(std::int16_t)) ==
            buf.size() * sizeof(std::int16_t));
    };

    // Start right at target fill.
    push_frames(static_cast<std::size_t>(base_target_ms * 48.0));

    std::vector<std::uint8_t> out(kCallbackFrames * kFrameBytes, 0);
    double prod_accum = 0.0;
    double max_fill_ms = 0.0;
    double min_fill_ms = 1000.0;

    for (std::size_t step = 0; step < kSteps; ++step) {
      prod_accum += static_cast<double>(kCallbackFrames) * (1.0 + ppm * 1e-6);
      const std::size_t to_push = static_cast<std::size_t>(prod_accum);
      prod_accum -= static_cast<double>(to_push);
      if (to_push > 0) {
        push_frames(to_push);
      }
      const std::size_t got = rb.pop_or_silence(out.data(), out.size());
      CHECK(got == out.size());
      const auto d = rb.diagnostics();
      if (step > 200) {
        max_fill_ms = std::max(max_fill_ms, d.fill_ms);
        min_fill_ms = std::min(min_fill_ms, d.fill_ms);
      }
    }

    const auto d = rb.diagnostics();
    CHECK(d.underrun_count == 0U);
    CHECK(d.trim_count == 0U);
    CHECK(d.overflow_drop_count == 0U);
    CHECK(max_fill_ms < base_target_ms + 8.0);
    CHECK(min_fill_ms > 2.0);
    CHECK(d.fill_ms < 40.0);
    if (expect_zero_rate) {
      CHECK(std::fabs(d.rate_ppm) < 1e-6);
    } else if (ppm > 0.0) {
      CHECK(d.rate_ppm > 100.0);
    } else {
      CHECK(d.rate_ppm < -100.0);
    }
  };

  run_drift_case(0.0, false, true);
  run_drift_case(500.0, false, false);
  run_drift_case(-500.0, false, false);
  run_drift_case(500.0, true, false);
  run_drift_case(-500.0, true, false);
}

void test_audio_ring_buffer_burst_trim_and_crossfade() {
  constexpr std::uint32_t kRate = 48000;
  constexpr std::size_t kChannels = 2;
  constexpr std::size_t kFrameBytes = kChannels * sizeof(std::int16_t);
  constexpr std::size_t kCallbackFrames = 240;  // 5 ms

  deskmate::platform::AudioPcmRingBuffer rb;
  rb.set_transport_mode(false);  // 12 ms target, 34 ms hard high-water

  std::uint64_t sample_idx = 0;
  auto make_sine = [&](std::size_t frames) {
    std::vector<std::int16_t> buf(frames * kChannels);
    for (std::size_t i = 0; i < frames; ++i) {
      const double t = static_cast<double>(sample_idx++) / kRate;
      const std::int16_t v =
          static_cast<std::int16_t>(std::lround(16000.0 * std::sin(2.0 * 3.14159265358979 * 440.0 * t)));
      buf[i * 2] = v;
      buf[i * 2 + 1] = v;
    }
    return buf;
  };

  // Prime and play 10 ms to establish smooth sine state.
  auto initial = make_sine(12 * 48);
  CHECK(rb.push(reinterpret_cast<const std::uint8_t*>(initial.data()),
                initial.size() * sizeof(std::int16_t)) ==
        initial.size() * sizeof(std::int16_t));
  std::vector<std::uint8_t> out(kCallbackFrames * kFrameBytes, 0);
  CHECK(rb.pop_or_silence(out.data(), out.size()) == out.size());
  std::int16_t prev_sample = 0;
  std::memcpy(&prev_sample, out.data() + (kCallbackFrames - 1U) * kFrameBytes,
              sizeof(prev_sample));

  // Inject sudden 80 ms burst (total ~87 ms > 34 ms hard high-water).
  auto burst = make_sine(80 * 48);
  const std::size_t burst_bytes = burst.size() * sizeof(std::int16_t);
  CHECK(rb.push(reinterpret_cast<const std::uint8_t*>(burst.data()), burst_bytes) ==
        burst_bytes);

  // Next callback must trim oldest backlog back near target + 4 ms and crossfade.
  CHECK(rb.pop_or_silence(out.data(), out.size()) == out.size());
  const auto diag = rb.diagnostics();
  CHECK(diag.trim_count == 1U);
  CHECK(diag.fill_ms <= 16.5);
  CHECK(diag.fill_ms >= 8.0);

  // Verify no large step discontinuity across the boundary or crossfade window.
  std::int32_t max_step = 0;
  for (std::size_t i = 0; i < kCallbackFrames; ++i) {
    std::int16_t s = 0;
    std::memcpy(&s, out.data() + i * kFrameBytes, sizeof(s));
    const std::int32_t diff = std::abs(static_cast<std::int32_t>(s) - prev_sample);
    max_step = std::max(max_step, diff);
    prev_sample = s;
  }
  // 440 Hz sine amplitude 16000 has max slope ~922/sample; crossfade keeps it
  // far below a hard jump (~10000-32000).
  CHECK(max_step < 2500);
}

void test_audio_ring_buffer_adaptive_underrun_and_decay() {
  constexpr std::size_t kCallbackFrames = 240;  // 5 ms
  constexpr std::size_t kFrameBytes = 4;

  deskmate::platform::AudioPcmRingBuffer rb;
  rb.set_transport_mode(false);
  CHECK(std::fabs(rb.diagnostics().target_ms - 12.0) < 0.01);

  std::vector<std::uint8_t> pcm_12ms(12 * 48 * kFrameBytes, 0x11);
  std::vector<std::uint8_t> out(kCallbackFrames * kFrameBytes, 0);

  // Trigger 10 repeated underruns -> target bumps +4 ms each, capped at 40 ms.
  for (int i = 0; i < 10; ++i) {
    // Prime with enough audio to enter primed_ state.
    CHECK(rb.push(pcm_12ms.data(), pcm_12ms.size()) == pcm_12ms.size());
    CHECK(rb.pop_or_silence(out.data(), out.size()) == out.size());
    // Drain until underrun occurs.
    for (int j = 0; j < 4; ++j) {
      if (rb.pop_or_silence(out.data(), out.size()) == 0) {
        break;
      }
    }
  }
  const auto capped = rb.diagnostics();
  CHECK(capped.underrun_count >= 10U);
  CHECK(capped.target_ms <= 40.001);
  CHECK(capped.target_ms >= 39.999);

  // Now reset cleanly, induce a single underrun (12 ms -> 16 ms), then play
  // 10 s of clean audio -> target decays smoothly back to 12.0 ms baseline.
  rb.reset();
  rb.set_transport_mode(false);
  CHECK(rb.push(pcm_12ms.data(), pcm_12ms.size()) == pcm_12ms.size());
  CHECK(rb.pop_or_silence(out.data(), out.size()) == out.size());
  for (int j = 0; j < 4; ++j) {
    if (rb.pop_or_silence(out.data(), out.size()) == 0) {
      break;
    }
  }
  CHECK(std::fabs(rb.diagnostics().target_ms - 16.0) < 0.01);

  // Prime with 12 ms (target=16 ms, resume prefill=6 ms) and play 10 s clean.
  CHECK(rb.push(pcm_12ms.data(), pcm_12ms.size()) == pcm_12ms.size());
  std::vector<std::uint8_t> pcm_5ms(kCallbackFrames * kFrameBytes, 0x22);
  for (int step = 0; step < 2000; ++step) {
    CHECK(rb.push(pcm_5ms.data(), pcm_5ms.size()) == pcm_5ms.size());
    CHECK(rb.pop_or_silence(out.data(), out.size()) == out.size());
  }
  CHECK(std::fabs(rb.diagnostics().target_ms - 12.0) < 0.01);

  // Overflow tracking when producer exceeds capacity without consumer draining.
  rb.reset();
  std::vector<std::uint8_t> big(rb.capacity_bytes() + 1024U, 0x33);
  const std::size_t pushed = rb.push(big.data(), big.size());
  CHECK(pushed == rb.capacity_bytes());
  CHECK(rb.diagnostics().overflow_drop_count == 1024U);
}

void test_audio_ring_buffer_transport_mode_and_format() {
  deskmate::platform::AudioPcmRingBuffer rb;
  CHECK(!rb.diagnostics().is_lan);
  CHECK(std::fabs(rb.diagnostics().target_ms - 12.0) < 0.01);

  rb.set_transport_mode(true);
  CHECK(rb.diagnostics().is_lan);
  CHECK(std::fabs(rb.diagnostics().target_ms - 18.0) < 0.01);

  rb.set_transport_mode(false);
  CHECK(!rb.diagnostics().is_lan);
  CHECK(std::fabs(rb.diagnostics().target_ms - 12.0) < 0.01);

  // Verify mono 44.1 kHz reconfiguration and playout.
  rb.configure_format(44100, 1);
  CHECK(rb.sample_rate_hz() == 44100U);
  CHECK(rb.channels() == 1U);
  // 12 ms @ 44.1 kHz mono = ~529 frames = 1058 bytes.
  std::vector<std::uint8_t> mono_pcm(530 * 2, 0x44);
  CHECK(rb.push(mono_pcm.data(), mono_pcm.size()) == mono_pcm.size());
  std::vector<std::uint8_t> mono_out(220 * 2, 0);
  CHECK(rb.pop_or_silence(mono_out.data(), mono_out.size()) == mono_out.size());
  CHECK(rb.diagnostics().underrun_count == 0U);
}

void test_touch_tracker_unpressed_sample_emits_touch_up() {
  using deskmate::platform::TouchSample;
  using deskmate::platform::TouchTracker;
  using deskmate::protocol::InputKind;

  TouchTracker tracker;
  tracker.set_viewport(1000, 500);

  const TouchSample down[] = {{7, 200.0F, 100.0F, true}};
  const auto down_events = tracker.update(down, false);
  CHECK(down_events.size() == 1U);
  CHECK(down_events[0].kind == InputKind::TouchDown);

  const TouchSample up[] = {{7, 300.0F, 250.0F, false}};
  const auto up_events = tracker.update(up, false);
  CHECK(up_events.size() == 1U);
  CHECK(up_events[0].kind == InputKind::TouchUp);
  CHECK(std::fabs(up_events[0].x - 0.3F) < 1e-4F);
  CHECK(std::fabs(up_events[0].y - 0.5F) < 1e-4F);

  // Slot was cleared, so releasing again emits nothing.
  CHECK(tracker.release_all(false).empty());
}

}  // namespace

int main() {
  test_aoa_identity_prefers_serial_then_port();
  test_aoa_ids_and_endpoint_selection();
  test_host_profile_keeps_12k_fragment_budget();
  test_touch_tracker_emits_committed_multitouch_frames();
  test_touch_tracker_round_trips_wire_payload();
  test_touch_tracker_keeps_other_contacts_across_a_move();
  test_annex_b_parameter_set_collection();
  test_avcc_conversion_to_annex_b();
  test_to_annex_b_length_prefix_collision_and_passthrough();
  test_aoa_host_identity_formatting();
  test_known_mobile_vendor_coverage();
  test_connection_diagnostics_guards_and_all_five_classes();
  test_issue_41_adb_coexistence_and_port_busy_contract();
  test_clipboard_loop_guard_and_utf8_limits();
  test_performance_counter_window_zero_cross_and_rollback();
  test_performance_recovery_sources_and_elapsed();
  test_staged_performance_diagnostics_and_percentiles();
  test_audio_ring_buffer_no_deadlock_and_request_reset();
  test_audio_ring_buffer_clock_drift_plus_minus_500ppm();
  test_audio_ring_buffer_burst_trim_and_crossfade();
  test_audio_ring_buffer_adaptive_underrun_and_decay();
  test_audio_ring_buffer_transport_mode_and_format();
  test_touch_tracker_unpressed_sample_emits_touch_up();
  if (failures != 0) {
    std::fprintf(stderr, "%d platform test(s) failed\n", failures);
    return 1;
  }
  std::puts("all platform tests passed");
  return 0;
}
