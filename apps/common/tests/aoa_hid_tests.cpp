#include "deskmate/platform/aoa.hpp"
#include "deskmate/platform/aoa_hid.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <map>
#include <span>
#include <vector>

namespace {

int failures = 0;
inline constexpr int kUsbErrInvalidParam = -2;

#define CHECK(condition)                                                       \
  do {                                                                         \
    if (!(condition)) {                                                        \
      std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__,    \
                   #condition);                                                \
      ++failures;                                                              \
      return;                                                                  \
    }                                                                          \
  } while (false)

struct RecordedTransfer {
  bool is_in{};
  std::uint8_t request{};
  std::uint16_t value{};
  std::uint16_t index{};
  std::vector<std::uint8_t> data;
};

class FakeUsbControlTransport final
    : public deskmate::platform::UsbControlTransport {
 public:
  std::uint16_t protocol_version{2};
  int protocol_error{0};
  std::vector<RecordedTransfer> transfers;

  std::function<int(std::uint8_t, std::uint16_t, std::uint16_t,
                    std::span<const std::uint8_t>)>
      out_interceptor;

  std::map<std::uint16_t, std::size_t> expected_desc_size;
  std::map<std::uint16_t, std::vector<std::uint8_t>> received_desc;
  std::map<std::uint16_t, int> register_count;
  std::map<std::uint16_t, int> unregister_count;
  std::map<std::uint16_t, bool> currently_registered;
  std::vector<std::pair<std::uint16_t, std::vector<std::uint8_t>>> events;

  int control_in(std::uint8_t request, std::uint16_t value, std::uint16_t index,
                 std::span<std::uint8_t> data) override {
    transfers.push_back(RecordedTransfer{true, request, value, index, {}});
    if (request == deskmate::platform::kAoaGetProtocol) {
      if (protocol_error != 0) {
        return protocol_error;
      }
      if (data.size() < 2) {
        return kUsbErrInvalidParam;
      }
      data[0] = static_cast<std::uint8_t>(protocol_version & 0xFFU);
      data[1] = static_cast<std::uint8_t>((protocol_version >> 8U) & 0xFFU);
      return 2;
    }
    return deskmate::platform::kUsbErrPipe;
  }

  int control_out(std::uint8_t request, std::uint16_t value,
                  std::uint16_t index,
                  std::span<const std::uint8_t> data) override {
    std::vector<std::uint8_t> copy(data.begin(), data.end());
    transfers.push_back(RecordedTransfer{false, request, value, index, copy});

    if (out_interceptor) {
      const int rc = out_interceptor(request, value, index, data);
      if (rc != 0) {
        return rc;
      }
    }

    switch (request) {
      case deskmate::platform::kAoaRegisterHid:
        expected_desc_size[value] = index;
        received_desc[value].assign(index, 0);
        register_count[value] += 1;
        currently_registered[value] = true;
        return 0;

      case deskmate::platform::kAoaSetHidReportDesc: {
        auto it = received_desc.find(value);
        if (it == received_desc.end()) {
          return deskmate::platform::kUsbErrPipe;
        }
        if (index + data.size() > it->second.size()) {
          return deskmate::platform::kUsbErrIo;
        }
        std::copy(data.begin(), data.end(), it->second.begin() + index);
        return static_cast<int>(data.size());
      }

      case deskmate::platform::kAoaSendHidEvent:
        if (!currently_registered[value]) {
          return deskmate::platform::kUsbErrPipe;
        }
        events.emplace_back(value, copy);
        return static_cast<int>(data.size());

      case deskmate::platform::kAoaUnregisterHid:
        unregister_count[value] += 1;
        currently_registered[value] = false;
        return 0;

      default:
        return deskmate::platform::kUsbErrPipe;
    }
  }
};

void test_protocol_v1_rejected_and_probe_is_non_destructive() {
  using namespace deskmate::platform;
  FakeUsbControlTransport usb;
  usb.protocol_version = 1;

  const auto probed = AoaHidController::probe_protocol_version(usb);
  CHECK(probed.has_value());
  CHECK(*probed == 1U);
  CHECK(usb.transfers.size() == 1U);
  CHECK(usb.transfers[0].is_in);
  CHECK(usb.transfers[0].request == kAoaGetProtocol);

  AoaHidController controller(usb);
  CHECK(controller.register_devices(*probed) ==
        AoaHidError::ProtocolUnsupported);
  CHECK(!controller.is_registered());
  CHECK(!controller.is_torn_down());
  // Zero HID control packets sent after GET_PROTOCOL.
  CHECK(usb.transfers.size() == 1U);

  // Calling send before register fails cleanly without touching transport.
  CHECK(controller.send_keyboard_report({}) == AoaHidError::NotRegistered);
  CHECK(controller.send_mouse_report({}) == AoaHidError::NotRegistered);
  CHECK(usb.transfers.size() == 1U);

  // Failed protocol probe returns nullopt.
  usb.protocol_error = kUsbErrPipe;
  CHECK(!AoaHidController::probe_protocol_version(usb).has_value());
}

void test_descriptors_and_report_encoding() {
  using namespace deskmate::platform;
  const auto kb_desc = aoa_hid_keyboard_report_descriptor();
  const auto mouse_desc = aoa_hid_mouse_report_descriptor();
  CHECK(!kb_desc.empty());
  CHECK(kb_desc.size() == 63U);
  CHECK(kb_desc.front() == 0x05U && kb_desc[1] == 0x01U &&
        kb_desc[2] == 0x09U && kb_desc[3] == 0x06U && kb_desc.back() == 0xC0U);
  CHECK(!mouse_desc.empty());
  CHECK(mouse_desc.size() == 67U);
  CHECK(mouse_desc.front() == 0x05U && mouse_desc[1] == 0x01U &&
        mouse_desc[2] == 0x09U && mouse_desc[3] == 0x02U &&
        mouse_desc.back() == 0xC0U);

  KeyboardHidReport kb{};
  kb.modifiers = 0x03;  // LCtrl + LShift
  kb.keys = {0x04, 0x05, 0, 0, 0, 0};
  const auto kb_bytes = encode_keyboard_hid_report(kb);
  CHECK((kb_bytes == std::array<std::uint8_t, 8>{0x03, 0x00, 0x04, 0x05, 0, 0,
                                                 0, 0}));

  MouseHidReport mouse{};
  mouse.buttons = 0xFF;  // masked to 5 buttons (0x1F)
  mouse.dx = -128;       // clamped to -127
  mouse.dy = 42;
  mouse.wheel_v = -3;
  mouse.wheel_h = 5;
  const auto mouse_bytes = encode_mouse_hid_report(mouse);
  CHECK((mouse_bytes == std::array<std::uint8_t, 5>{
                            0x1F, static_cast<std::uint8_t>(-127), 42,
                            static_cast<std::uint8_t>(-3), 5}));
}

void test_protocol_v2_full_lifecycle_and_chunked_descriptors() {
  using namespace deskmate::platform;
  FakeUsbControlTransport usb;
  usb.protocol_version = 2;

  const auto probed = AoaHidController::probe_protocol_version(usb);
  CHECK(probed.has_value() && *probed == 2U);

  // Use 20-byte chunk size to verify multi-chunk upload for both descriptors.
  AoaHidController controller(usb, 20);
  CHECK(controller.register_devices(*probed) == AoaHidError::Ok);
  CHECK(controller.is_registered());
  CHECK(!controller.is_torn_down());

  // Verify descriptors reconstructed byte-for-byte.
  const auto kb_expected = aoa_hid_keyboard_report_descriptor();
  const auto mouse_expected = aoa_hid_mouse_report_descriptor();
  CHECK(usb.received_desc[kAoaHidKeyboardId].size() == kb_expected.size());
  CHECK(std::equal(kb_expected.begin(), kb_expected.end(),
                   usb.received_desc[kAoaHidKeyboardId].begin()));
  CHECK(usb.received_desc[kAoaHidMouseId].size() == mouse_expected.size());
  CHECK(std::equal(mouse_expected.begin(), mouse_expected.end(),
                   usb.received_desc[kAoaHidMouseId].begin()));

  // Verify chunking respected max_chunk_size=20 and offsets were contiguous.
  int kb_chunks = 0;
  int mouse_chunks = 0;
  for (const auto& t : usb.transfers) {
    if (t.request == kAoaSetHidReportDesc) {
      CHECK(t.data.size() <= 20U);
      if (t.value == kAoaHidKeyboardId) {
        ++kb_chunks;
      } else if (t.value == kAoaHidMouseId) {
        ++mouse_chunks;
      }
    }
  }
  CHECK(kb_chunks == 4);     // 63 bytes / 20 -> 20+20+20+3
  CHECK(mouse_chunks == 4);  // 67 bytes / 20 -> 20+20+20+7

  // Send keyboard press + mouse move/wheel + buttons.
  KeyboardHidReport kb{};
  kb.modifiers = 0x08;  // LGui
  kb.keys[0] = 0x06;    // 'c'
  CHECK(controller.send_keyboard_report(kb) == AoaHidError::Ok);
  CHECK(controller.active_keyboard_state() == kb);

  MouseHidReport mouse{};
  mouse.buttons = 0x01;
  mouse.dx = 12;
  mouse.dy = -8;
  mouse.wheel_v = 1;
  mouse.wheel_h = -2;
  CHECK(controller.send_mouse_report(mouse) == AoaHidError::Ok);
  CHECK(controller.active_mouse_buttons() == 0x01);

  // release_all sends zeroed keyboard and mouse reports.
  CHECK(controller.release_all() == AoaHidError::Ok);
  CHECK(controller.active_keyboard_state() == KeyboardHidReport{});
  CHECK(controller.active_mouse_buttons() == 0U);
  CHECK(usb.events.size() == 4U);
  CHECK(usb.events[2].first == kAoaHidKeyboardId);
  CHECK((usb.events[2].second == std::vector<std::uint8_t>(8, 0)));
  CHECK(usb.events[3].first == kAoaHidMouseId);
  CHECK((usb.events[3].second == std::vector<std::uint8_t>(5, 0)));

  // Clean unregister_all unregisters both IDs once.
  CHECK(controller.unregister_all() == AoaHidError::Ok);
  CHECK(!controller.is_registered());
  CHECK(controller.is_torn_down());
  CHECK(usb.unregister_count[kAoaHidKeyboardId] == 1);
  CHECK(usb.unregister_count[kAoaHidMouseId] == 1);
  CHECK(!usb.currently_registered[kAoaHidKeyboardId]);
  CHECK(!usb.currently_registered[kAoaHidMouseId]);
}

void test_partial_failure_atomic_rollback() {
  using namespace deskmate::platform;

  // Case 1: keyboard registers OK, mouse REGISTER_HID fails -> keyboard rolled back.
  {
    FakeUsbControlTransport usb;
    usb.out_interceptor = [](std::uint8_t req, std::uint16_t val,
                             std::uint16_t, std::span<const std::uint8_t>) {
      if (req == kAoaRegisterHid && val == kAoaHidMouseId) {
        return kUsbErrIo;
      }
      return 0;
    };
    AoaHidController controller(usb);
    CHECK(controller.register_devices(2) == AoaHidError::RegisterFailed);
    CHECK(!controller.is_registered());
    CHECK(!controller.is_torn_down());
    CHECK(usb.register_count[kAoaHidKeyboardId] == 1);
    CHECK(usb.unregister_count[kAoaHidKeyboardId] == 1);
    CHECK(usb.unregister_count[kAoaHidMouseId] == 0);
    CHECK(!usb.currently_registered[kAoaHidKeyboardId]);
  }

  // Case 2: keyboard OK, mouse registered OK, mouse descriptor 2nd chunk fails
  // -> BOTH mouse and keyboard are rolled back!
  {
    FakeUsbControlTransport usb;
    usb.out_interceptor = [](std::uint8_t req, std::uint16_t val,
                             std::uint16_t idx, std::span<const std::uint8_t>) {
      if (req == kAoaSetHidReportDesc && val == kAoaHidMouseId && idx > 0) {
        return kUsbErrTimeout;
      }
      return 0;
    };
    AoaHidController controller(usb, 64);
    CHECK(controller.register_devices(2) == AoaHidError::DescriptorFailed);
    CHECK(!controller.is_registered());
    CHECK(usb.unregister_count[kAoaHidMouseId] == 1);
    CHECK(usb.unregister_count[kAoaHidKeyboardId] == 1);
    CHECK(!usb.currently_registered[kAoaHidMouseId]);
    CHECK(!usb.currently_registered[kAoaHidKeyboardId]);
  }
}

void test_disconnect_mid_send_and_no_double_release() {
  using namespace deskmate::platform;
  FakeUsbControlTransport usb;
  AoaHidController controller(usb);
  CHECK(controller.register_devices(2) == AoaHidError::Ok);

  KeyboardHidReport kb{};
  kb.keys[0] = 0x04;
  CHECK(controller.send_keyboard_report(kb) == AoaHidError::Ok);

  // Inject unplug (kUsbErrNoDevice) on next send.
  usb.out_interceptor = [](std::uint8_t req, std::uint16_t, std::uint16_t,
                           std::span<const std::uint8_t>) {
    if (req == kAoaSendHidEvent) {
      return kUsbErrNoDevice;
    }
    return 0;
  };
  const std::size_t transfers_before = usb.transfers.size();
  CHECK(controller.send_keyboard_report(kb) == AoaHidError::DeviceDisconnected);
  CHECK(controller.is_torn_down());
  CHECK(controller.is_disconnected());
  CHECK(!controller.is_registered());
  CHECK(controller.active_keyboard_state() == KeyboardHidReport{});
  CHECK(usb.transfers.size() == transfers_before + 1U);

  // Subsequent sends must fail cleanly without calling transport.
  CHECK(controller.send_keyboard_report(kb) == AoaHidError::AlreadyTornDown);
  CHECK(controller.send_mouse_report({}) == AoaHidError::AlreadyTornDown);
  CHECK(controller.release_all() == AoaHidError::AlreadyTornDown);
  // unregister_all must be idempotent and not issue transfers after disconnect.
  CHECK(controller.unregister_all() == AoaHidError::Ok);
  CHECK(usb.transfers.size() == transfers_before + 1U);
  CHECK(usb.unregister_count[kAoaHidKeyboardId] == 0);
  CHECK(usb.unregister_count[kAoaHidMouseId] == 0);
}

void test_reentrant_unregister_and_late_callbacks() {
  using namespace deskmate::platform;
  FakeUsbControlTransport usb;
  AoaHidController controller(usb);
  CHECK(controller.register_devices(2) == AoaHidError::Ok);

  // Trigger re-entrant unregister_all() inside the first AOA_UNREGISTER_HID call.
  bool reentered = false;
  AoaHidError reentrant_err = AoaHidError::SendFailed;
  usb.out_interceptor = [&](std::uint8_t req, std::uint16_t, std::uint16_t,
                            std::span<const std::uint8_t>) -> int {
    if (req == kAoaUnregisterHid && !reentered) {
      reentered = true;
      reentrant_err = controller.unregister_all();
    }
    return 0;
  };

  CHECK(controller.unregister_all() == AoaHidError::Ok);
  CHECK(reentered);
  CHECK(reentrant_err == AoaHidError::Ok);
  CHECK(usb.unregister_count[kAoaHidKeyboardId] == 1);
  CHECK(usb.unregister_count[kAoaHidMouseId] == 1);

  // Repeat unregister_all() and on_transport_disconnected() -> still single-release.
  CHECK(controller.unregister_all() == AoaHidError::Ok);
  controller.on_transport_disconnected();
  CHECK(usb.unregister_count[kAoaHidKeyboardId] == 1);
  CHECK(usb.unregister_count[kAoaHidMouseId] == 1);

  // Late callback/event after teardown is cleanly dropped.
  const std::size_t after_teardown = usb.transfers.size();
  CHECK(controller.send_keyboard_report({}) == AoaHidError::AlreadyTornDown);
  CHECK(controller.send_mouse_report({}) == AoaHidError::AlreadyTornDown);
  CHECK(controller.register_devices(2) == AoaHidError::DeviceDisconnected);
  CHECK(usb.transfers.size() == after_teardown);
}

}  // namespace

int main() {
  test_protocol_v1_rejected_and_probe_is_non_destructive();
  test_descriptors_and_report_encoding();
  test_protocol_v2_full_lifecycle_and_chunked_descriptors();
  test_partial_failure_atomic_rollback();
  test_disconnect_mid_send_and_no_double_release();
  test_reentrant_unregister_and_late_callbacks();

  if (failures != 0) {
    std::fprintf(stderr, "aoa-hid-tests: %d failure(s)\n", failures);
    return 1;
  }
  std::printf("aoa-hid-tests: all tests passed\n");
  return 0;
}
