#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace deskmate::platform {

// Platform-neutral USB control transfer error codes (aligned with libusb).
inline constexpr int kUsbErrIo = -1;
inline constexpr int kUsbErrNoDevice = -4;
inline constexpr int kUsbErrTimeout = -7;
inline constexpr int kUsbErrPipe = -9;

inline constexpr std::uint16_t kAoaHidKeyboardId = 1;
inline constexpr std::uint16_t kAoaHidMouseId = 2;
inline constexpr std::size_t kAoaHidDefaultMaxChunkSize = 64;

enum class AoaHidError : std::uint8_t {
  Ok = 0,
  ProtocolUnsupported,
  TransportUnavailable,
  DeviceDisconnected,
  RegisterFailed,
  DescriptorFailed,
  SendFailed,
  NotRegistered,
  AlreadyTornDown,
  InvalidArgument,
};

[[nodiscard]] const char* aoa_hid_error_name(AoaHidError error) noexcept;

// Standard 8-byte USB HID Boot Keyboard report:
//   [modifiers, reserved, key1, key2, key3, key4, key5, key6]
struct KeyboardHidReport {
  std::uint8_t modifiers{};
  std::array<std::uint8_t, 6> keys{};

  [[nodiscard]] bool operator==(const KeyboardHidReport&) const noexcept =
      default;
};

// Standard 5-byte USB HID Relative Mouse + Vertical/Horizontal Wheel report:
//   [buttons, dx, dy, wheel_v, wheel_h]
struct MouseHidReport {
  std::uint8_t buttons{};
  std::int8_t dx{};
  std::int8_t dy{};
  std::int8_t wheel_v{};
  std::int8_t wheel_h{};

  [[nodiscard]] bool operator==(const MouseHidReport&) const noexcept = default;
};

[[nodiscard]] std::array<std::uint8_t, 8> encode_keyboard_hid_report(
    const KeyboardHidReport& report) noexcept;
[[nodiscard]] std::array<std::uint8_t, 5> encode_mouse_hid_report(
    const MouseHidReport& report) noexcept;

[[nodiscard]] std::span<const std::uint8_t> aoa_hid_keyboard_report_descriptor() noexcept;
[[nodiscard]] std::span<const std::uint8_t> aoa_hid_mouse_report_descriptor() noexcept;

// Evidence summary matching DeskMate v2.5.0 PRD Section 5.1 (H0-H4).
struct AoaHidProbeSummary {
  std::uint16_t vid{};
  std::uint16_t pid{};
  std::uint16_t protocol_version{};
  std::string usb_mode;
  bool register_ok{false};
  bool descriptor_ok{false};
  bool event_ok{false};
  bool unregister_ok{false};
  bool coexistence_ok{false};
  std::string failure_reason;
};

// Abstract USB control endpoint interface used by AoaHidController so unit tests
// and platform backends (libusb, IOKit, WinUSB) share the exact same logic.
// Return value: number of bytes transferred (>= 0), or negative error code
// (such as kUsbErrNoDevice, kUsbErrPipe, kUsbErrTimeout, kUsbErrIo).
class UsbControlTransport {
 public:
  virtual ~UsbControlTransport() = default;

  [[nodiscard]] virtual int control_in(std::uint8_t request,
                                       std::uint16_t value,
                                       std::uint16_t index,
                                       std::span<std::uint8_t> data) = 0;

  [[nodiscard]] virtual int control_out(
      std::uint8_t request, std::uint16_t value, std::uint16_t index,
      std::span<const std::uint8_t> data) = 0;
};

// Manages the AOA 2.0 HID lifecycle (register, chunked descriptor upload,
// atomic rollback, event forwarding, release_all, and idempotent teardown).
//
// Lifetime: `transport` is non-owning. Callers must call `unregister_all()` or
// `on_transport_disconnected()` before destroying the transport.
class AoaHidController {
 public:
  explicit AoaHidController(
      UsbControlTransport& transport,
      std::size_t max_chunk_size = kAoaHidDefaultMaxChunkSize) noexcept;
  ~AoaHidController() = default;

  AoaHidController(const AoaHidController&) = delete;
  AoaHidController& operator=(const AoaHidController&) = delete;
  AoaHidController(AoaHidController&&) = delete;
  AoaHidController& operator=(AoaHidController&&) = delete;

  // Non-destructive H0 query: sends only AOA_GET_PROTOCOL (51). Does NOT
  // register HID devices or emit input events.
  [[nodiscard]] static std::optional<std::uint16_t> probe_protocol_version(
      UsbControlTransport& transport);

  // Registers boot keyboard (id=1) and relative mouse+wheel (id=2) and uploads
  // their report descriptors in chunks. If any step fails after a device ID is
  // registered, already-registered IDs are rolled back via AOA_UNREGISTER_HID
  // (unless the device already disconnected with kUsbErrNoDevice).
  [[nodiscard]] AoaHidError register_devices(std::uint16_t protocol_version);

  [[nodiscard]] AoaHidError send_keyboard_report(
      const KeyboardHidReport& report);
  [[nodiscard]] AoaHidError send_mouse_report(const MouseHidReport& report);

  // Sends zeroed keyboard and mouse reports to clear any held modifiers, keys,
  // or mouse buttons.
  [[nodiscard]] AoaHidError release_all();

  // Re-entrant safe and idempotent. Unregisters each active HID ID at most
  // once and transitions the controller permanently to the torn-down state.
  AoaHidError unregister_all();

  // Re-entrant safe and idempotent notification that the underlying transport
  // is gone. Emits no USB traffic, clears active state, detaches transport,
  // and marks the controller torn down so late callbacks are dropped cleanly.
  void on_transport_disconnected() noexcept;

  [[nodiscard]] bool is_registered() const noexcept;
  [[nodiscard]] bool is_torn_down() const noexcept;
  [[nodiscard]] bool is_disconnected() const noexcept;
  [[nodiscard]] KeyboardHidReport active_keyboard_state() const noexcept;
  [[nodiscard]] std::uint8_t active_mouse_buttons() const noexcept;

 private:
  enum class State : std::uint8_t {
    Idle = 0,
    Registering,
    Registered,
    TornDown,
  };

  void transition_to_torn_down_locked(bool disconnected) noexcept;
  [[nodiscard]] AoaHidError upload_descriptor(UsbControlTransport* transport,
                                              std::uint16_t hid_id,
                                              std::span<const std::uint8_t> desc,
                                              bool& disconnected_out);
  void rollback_ids(UsbControlTransport* transport,
                    std::span<const std::uint16_t> ids);

  mutable std::mutex mutex_;
  UsbControlTransport* transport_{nullptr};
  std::size_t max_chunk_size_{kAoaHidDefaultMaxChunkSize};
  State state_{State::Idle};
  bool disconnected_{false};
  std::vector<std::uint16_t> registered_ids_;
  KeyboardHidReport active_keyboard_{};
  std::uint8_t active_mouse_buttons_{0};
};

}  // namespace deskmate::platform
