#include "deskmate/platform/aoa_hid.hpp"

#include "deskmate/platform/aoa.hpp"

#include <algorithm>
#include <array>

namespace deskmate::platform {
namespace {

// Standard USB HID 1.11 Boot Keyboard report descriptor (63 bytes).
// Input report (8 bytes): [modifiers, reserved, key1..key6]
// Output report (1 byte): [LEDs (5 bits), padding (3 bits)]
inline constexpr std::array<std::uint8_t, 63> kKeyboardReportDescriptor{
    0x05, 0x01,  // Usage Page (Generic Desktop)
    0x09, 0x06,  // Usage (Keyboard)
    0xA1, 0x01,  // Collection (Application)
    0x05, 0x07,  //   Usage Page (Keyboard/Keypad)
    0x19, 0xE0,  //   Usage Minimum (Left Control)
    0x29, 0xE7,  //   Usage Maximum (Right GUI)
    0x15, 0x00,  //   Logical Minimum (0)
    0x25, 0x01,  //   Logical Maximum (1)
    0x75, 0x01,  //   Report Size (1)
    0x95, 0x08,  //   Report Count (8)
    0x81, 0x02,  //   Input (Data, Variable, Absolute) - modifiers
    0x95, 0x01,  //   Report Count (1)
    0x75, 0x08,  //   Report Size (8)
    0x81, 0x01,  //   Input (Constant, Array, Absolute) - reserved
    0x95, 0x05,  //   Report Count (5)
    0x75, 0x01,  //   Report Size (1)
    0x05, 0x08,  //   Usage Page (LEDs)
    0x19, 0x01,  //   Usage Minimum (Num Lock)
    0x29, 0x05,  //   Usage Maximum (Kana)
    0x91, 0x02,  //   Output (Data, Variable, Absolute) - LEDs
    0x95, 0x01,  //   Report Count (1)
    0x75, 0x03,  //   Report Size (3)
    0x91, 0x01,  //   Output (Constant, Array, Absolute) - LED pad
    0x95, 0x06,  //   Report Count (6)
    0x75, 0x08,  //   Report Size (8)
    0x15, 0x00,  //   Logical Minimum (0)
    0x25, 0x65,  //   Logical Maximum (101)
    0x05, 0x07,  //   Usage Page (Keyboard/Keypad)
    0x19, 0x00,  //   Usage Minimum (0)
    0x29, 0x65,  //   Usage Maximum (101)
    0x81, 0x00,  //   Input (Data, Array, Absolute) - 6 keycodes
    0xC0         // End Collection
};

// Standard USB HID Relative Mouse + Vertical/Horizontal Wheel descriptor (67 bytes).
// Input report (5 bytes): [buttons, dx, dy, wheel_v, wheel_h]
inline constexpr std::array<std::uint8_t, 67> kMouseReportDescriptor{
    0x05, 0x01,        // Usage Page (Generic Desktop)
    0x09, 0x02,        // Usage (Mouse)
    0xA1, 0x01,        // Collection (Application)
    0x09, 0x01,        //   Usage (Pointer)
    0xA1, 0x00,        //   Collection (Physical)
    0x05, 0x09,        //     Usage Page (Button)
    0x19, 0x01,        //     Usage Minimum (Button 1)
    0x29, 0x05,        //     Usage Maximum (Button 5)
    0x15, 0x00,        //     Logical Minimum (0)
    0x25, 0x01,        //     Logical Maximum (1)
    0x95, 0x05,        //     Report Count (5)
    0x75, 0x01,        //     Report Size (1)
    0x81, 0x02,        //     Input (Data, Variable, Absolute) - 5 buttons
    0x95, 0x01,        //     Report Count (1)
    0x75, 0x03,        //     Report Size (3)
    0x81, 0x01,        //     Input (Constant) - 3-bit padding
    0x05, 0x01,        //     Usage Page (Generic Desktop)
    0x09, 0x30,        //     Usage (X)
    0x09, 0x31,        //     Usage (Y)
    0x09, 0x38,        //     Usage (Wheel)
    0x15, 0x81,        //     Logical Minimum (-127)
    0x25, 0x7F,        //     Logical Maximum (127)
    0x75, 0x08,        //     Report Size (8)
    0x95, 0x03,        //     Report Count (3)
    0x81, 0x06,        //     Input (Data, Variable, Relative) - dx, dy, wheel_v
    0x05, 0x0C,        //     Usage Page (Consumer)
    0x0A, 0x38, 0x02,  //     Usage (AC Pan)
    0x15, 0x81,        //     Logical Minimum (-127)
    0x25, 0x7F,        //     Logical Maximum (127)
    0x75, 0x08,        //     Report Size (8)
    0x95, 0x01,        //     Report Count (1)
    0x81, 0x06,        //     Input (Data, Variable, Relative) - wheel_h
    0xC0,              //   End Collection (Physical)
    0xC0               // End Collection (Application)
};

std::uint8_t clamp_rel_axis(std::int8_t value) noexcept {
  const int clamped = std::max(-127, static_cast<int>(value));
  return static_cast<std::uint8_t>(static_cast<std::int8_t>(clamped));
}

}  // namespace

const char* aoa_hid_error_name(AoaHidError error) noexcept {
  switch (error) {
    case AoaHidError::Ok:
      return "ok";
    case AoaHidError::ProtocolUnsupported:
      return "protocol_unsupported";
    case AoaHidError::TransportUnavailable:
      return "transport_unavailable";
    case AoaHidError::DeviceDisconnected:
      return "device_disconnected";
    case AoaHidError::RegisterFailed:
      return "register_failed";
    case AoaHidError::DescriptorFailed:
      return "descriptor_failed";
    case AoaHidError::SendFailed:
      return "send_failed";
    case AoaHidError::NotRegistered:
      return "not_registered";
    case AoaHidError::AlreadyTornDown:
      return "already_torn_down";
    case AoaHidError::InvalidArgument:
      return "invalid_argument";
  }
  return "unknown";
}

std::array<std::uint8_t, 8> encode_keyboard_hid_report(
    const KeyboardHidReport& report) noexcept {
  return {
      report.modifiers,
      0x00,
      report.keys[0],
      report.keys[1],
      report.keys[2],
      report.keys[3],
      report.keys[4],
      report.keys[5],
  };
}

std::array<std::uint8_t, 5> encode_mouse_hid_report(
    const MouseHidReport& report) noexcept {
  return {
      static_cast<std::uint8_t>(report.buttons & 0x1FU),
      clamp_rel_axis(report.dx),
      clamp_rel_axis(report.dy),
      clamp_rel_axis(report.wheel_v),
      clamp_rel_axis(report.wheel_h),
  };
}

std::span<const std::uint8_t> aoa_hid_keyboard_report_descriptor() noexcept {
  return kKeyboardReportDescriptor;
}

std::span<const std::uint8_t> aoa_hid_mouse_report_descriptor() noexcept {
  return kMouseReportDescriptor;
}

AoaHidController::AoaHidController(UsbControlTransport& transport,
                                   std::size_t max_chunk_size) noexcept
    : transport_(&transport), max_chunk_size_(max_chunk_size) {}

std::optional<std::uint16_t> AoaHidController::probe_protocol_version(
    UsbControlTransport& transport) {
  std::array<std::uint8_t, 2> buffer{};
  const int rc = transport.control_in(kAoaGetProtocol, 0, 0, buffer);
  if (rc < 2) {
    return std::nullopt;
  }
  return static_cast<std::uint16_t>(buffer[0]) |
         (static_cast<std::uint16_t>(buffer[1]) << 8U);
}

void AoaHidController::transition_to_torn_down_locked(
    bool disconnected) noexcept {
  state_ = State::TornDown;
  if (disconnected) {
    disconnected_ = true;
  }
  transport_ = nullptr;
  registered_ids_.clear();
  active_keyboard_ = {};
  active_mouse_buttons_ = 0;
}

void AoaHidController::rollback_ids(UsbControlTransport* transport,
                                    std::span<const std::uint16_t> ids) {
  if (transport == nullptr) {
    return;
  }
  for (auto it = ids.rbegin(); it != ids.rend(); ++it) {
    const int rc = transport->control_out(kAoaUnregisterHid, *it, 0, {});
    if (rc == kUsbErrNoDevice) {
      std::lock_guard lock(mutex_);
      transition_to_torn_down_locked(true);
      return;
    }
  }
}

AoaHidError AoaHidController::upload_descriptor(
    UsbControlTransport* transport, std::uint16_t hid_id,
    std::span<const std::uint8_t> desc, bool& disconnected_out) {
  disconnected_out = false;
  std::size_t offset = 0;
  while (offset < desc.size()) {
    {
      std::lock_guard lock(mutex_);
      if (state_ == State::TornDown) {
        disconnected_out = disconnected_;
        return disconnected_ ? AoaHidError::DeviceDisconnected
                             : AoaHidError::AlreadyTornDown;
      }
    }
    const std::size_t chunk_len = std::min(max_chunk_size_, desc.size() - offset);
    const int rc = transport->control_out(
        kAoaSetHidReportDesc, hid_id, static_cast<std::uint16_t>(offset),
        desc.subspan(offset, chunk_len));
    if (rc < 0) {
      if (rc == kUsbErrNoDevice) {
        disconnected_out = true;
        return AoaHidError::DeviceDisconnected;
      }
      return AoaHidError::DescriptorFailed;
    }
    offset += chunk_len;
  }
  return AoaHidError::Ok;
}

AoaHidError AoaHidController::register_devices(std::uint16_t protocol_version) {
  if (!is_aoa_hid_protocol_supported(protocol_version)) {
    return AoaHidError::ProtocolUnsupported;
  }
  if (max_chunk_size_ == 0 || max_chunk_size_ > 65535U) {
    return AoaHidError::InvalidArgument;
  }

  UsbControlTransport* transport = nullptr;
  {
    std::lock_guard lock(mutex_);
    if (state_ == State::TornDown) {
      return disconnected_ ? AoaHidError::DeviceDisconnected
                           : AoaHidError::AlreadyTornDown;
    }
    if (state_ == State::Registered) {
      return AoaHidError::Ok;
    }
    if (state_ == State::Registering) {
      return AoaHidError::InvalidArgument;
    }
    if (transport_ == nullptr) {
      return AoaHidError::TransportUnavailable;
    }
    state_ = State::Registering;
    transport = transport_;
  }

  std::vector<std::uint16_t> created_ids;
  const auto finish_failure = [&](AoaHidError err, bool disconnected) {
    std::vector<std::uint16_t> to_rollback;
    {
      std::lock_guard lock(mutex_);
      if (disconnected) {
        transition_to_torn_down_locked(true);
      } else if (state_ == State::TornDown) {
        // unregister_all() or on_transport_disconnected() already took
        // ownership of registered_ids_; do not double-unregister.
        to_rollback.clear();
      } else {
        to_rollback = std::move(registered_ids_);
        registered_ids_.clear();
        state_ = State::Idle;
      }
    }
    if (!disconnected && !to_rollback.empty()) {
      rollback_ids(transport, to_rollback);
    }
    return err;
  };

  struct DeviceSpec {
    std::uint16_t id;
    std::span<const std::uint8_t> descriptor;
  };
  const std::array<DeviceSpec, 2> specs{{
      {kAoaHidKeyboardId, aoa_hid_keyboard_report_descriptor()},
      {kAoaHidMouseId, aoa_hid_mouse_report_descriptor()},
  }};

  for (const auto& spec : specs) {
    {
      std::lock_guard lock(mutex_);
      if (state_ == State::TornDown) {
        return finish_failure(disconnected_ ? AoaHidError::DeviceDisconnected
                                            : AoaHidError::AlreadyTornDown,
                              disconnected_);
      }
    }
    const int reg_rc = transport->control_out(
        kAoaRegisterHid, spec.id,
        static_cast<std::uint16_t>(spec.descriptor.size()), {});
    if (reg_rc < 0) {
      const bool gone = (reg_rc == kUsbErrNoDevice);
      return finish_failure(
          gone ? AoaHidError::DeviceDisconnected : AoaHidError::RegisterFailed,
          gone);
    }
    created_ids.push_back(spec.id);
    bool race_torn_down = false;
    bool race_disconnected = false;
    {
      std::lock_guard lock(mutex_);
      if (state_ == State::TornDown) {
        race_torn_down = true;
        race_disconnected = disconnected_;
      } else {
        registered_ids_ = created_ids;
      }
    }
    if (race_torn_down) {
      // `spec.id` succeeded after teardown ran and was never in registered_ids_,
      // so roll back only this newly created ID (unless disconnected).
      if (!race_disconnected) {
        const std::array<std::uint16_t, 1> single{spec.id};
        rollback_ids(transport, single);
      }
      return race_disconnected ? AoaHidError::DeviceDisconnected
                               : AoaHidError::AlreadyTornDown;
    }

    bool disconnected = false;
    const AoaHidError desc_err =
        upload_descriptor(transport, spec.id, spec.descriptor, disconnected);
    if (desc_err != AoaHidError::Ok) {
      return finish_failure(desc_err, disconnected);
    }
  }

  {
    std::lock_guard lock(mutex_);
    if (state_ == State::TornDown) {
      return disconnected_ ? AoaHidError::DeviceDisconnected
                           : AoaHidError::AlreadyTornDown;
    }
    state_ = State::Registered;
    registered_ids_ = std::move(created_ids);
    return AoaHidError::Ok;
  }
}

AoaHidError AoaHidController::send_keyboard_report(
    const KeyboardHidReport& report) {
  UsbControlTransport* transport = nullptr;
  {
    std::lock_guard lock(mutex_);
    if (state_ == State::TornDown) {
      return AoaHidError::AlreadyTornDown;
    }
    if (state_ != State::Registered) {
      return AoaHidError::NotRegistered;
    }
    if (transport_ == nullptr) {
      return AoaHidError::TransportUnavailable;
    }
    transport = transport_;
  }

  const auto bytes = encode_keyboard_hid_report(report);
  const int rc =
      transport->control_out(kAoaSendHidEvent, kAoaHidKeyboardId, 0, bytes);
  if (rc < 0) {
    if (rc == kUsbErrNoDevice) {
      std::lock_guard lock(mutex_);
      transition_to_torn_down_locked(true);
      return AoaHidError::DeviceDisconnected;
    }
    return AoaHidError::SendFailed;
  }

  std::lock_guard lock(mutex_);
  if (state_ == State::Registered) {
    active_keyboard_ = report;
  }
  return AoaHidError::Ok;
}

AoaHidError AoaHidController::send_mouse_report(const MouseHidReport& report) {
  UsbControlTransport* transport = nullptr;
  {
    std::lock_guard lock(mutex_);
    if (state_ == State::TornDown) {
      return AoaHidError::AlreadyTornDown;
    }
    if (state_ != State::Registered) {
      return AoaHidError::NotRegistered;
    }
    if (transport_ == nullptr) {
      return AoaHidError::TransportUnavailable;
    }
    transport = transport_;
  }

  const auto bytes = encode_mouse_hid_report(report);
  const int rc =
      transport->control_out(kAoaSendHidEvent, kAoaHidMouseId, 0, bytes);
  if (rc < 0) {
    if (rc == kUsbErrNoDevice) {
      std::lock_guard lock(mutex_);
      transition_to_torn_down_locked(true);
      return AoaHidError::DeviceDisconnected;
    }
    return AoaHidError::SendFailed;
  }

  std::lock_guard lock(mutex_);
  if (state_ == State::Registered) {
    active_mouse_buttons_ = static_cast<std::uint8_t>(report.buttons & 0x1FU);
  }
  return AoaHidError::Ok;
}

AoaHidError AoaHidController::release_all() {
  const AoaHidError kb_err = send_keyboard_report(KeyboardHidReport{});
  if (kb_err == AoaHidError::DeviceDisconnected ||
      kb_err == AoaHidError::AlreadyTornDown ||
      kb_err == AoaHidError::NotRegistered) {
    return kb_err;
  }
  const AoaHidError mouse_err = send_mouse_report(MouseHidReport{});
  return kb_err != AoaHidError::Ok ? kb_err : mouse_err;
}

AoaHidError AoaHidController::unregister_all() {
  UsbControlTransport* transport = nullptr;
  std::vector<std::uint16_t> ids_to_unregister;
  {
    std::lock_guard lock(mutex_);
    if (state_ == State::TornDown) {
      return AoaHidError::Ok;
    }
    transport = transport_;
    ids_to_unregister = std::move(registered_ids_);
    transition_to_torn_down_locked(false);
  }

  if (transport == nullptr || ids_to_unregister.empty()) {
    return AoaHidError::Ok;
  }

  AoaHidError first_error = AoaHidError::Ok;
  for (auto it = ids_to_unregister.rbegin(); it != ids_to_unregister.rend();
       ++it) {
    const int rc = transport->control_out(kAoaUnregisterHid, *it, 0, {});
    if (rc < 0) {
      if (rc == kUsbErrNoDevice) {
        std::lock_guard lock(mutex_);
        disconnected_ = true;
        return AoaHidError::DeviceDisconnected;
      }
      if (first_error == AoaHidError::Ok) {
        first_error = AoaHidError::SendFailed;
      }
    }
  }
  return first_error;
}

void AoaHidController::on_transport_disconnected() noexcept {
  std::lock_guard lock(mutex_);
  transition_to_torn_down_locked(true);
}

bool AoaHidController::is_registered() const noexcept {
  std::lock_guard lock(mutex_);
  return state_ == State::Registered;
}

bool AoaHidController::is_torn_down() const noexcept {
  std::lock_guard lock(mutex_);
  return state_ == State::TornDown;
}

bool AoaHidController::is_disconnected() const noexcept {
  std::lock_guard lock(mutex_);
  return disconnected_;
}

KeyboardHidReport AoaHidController::active_keyboard_state() const noexcept {
  std::lock_guard lock(mutex_);
  return active_keyboard_;
}

std::uint8_t AoaHidController::active_mouse_buttons() const noexcept {
  std::lock_guard lock(mutex_);
  return active_mouse_buttons_;
}

}  // namespace deskmate::platform
