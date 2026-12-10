#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace deskmate::platform {

enum class DiagnosticHostPlatform : std::uint8_t {
  MacOS = 0,
  Windows = 1,
};

enum class ConnectionFaultKind : std::uint8_t {
  None = 0,
  ChargingOnlyCable = 1,
  DeviceAuthPending = 2,
  PortOccupied = 3,
  WindowsMissingWinUsb = 4,
  SuspectedNonAoa = 5,
};

enum class ConnectionFaultAction : std::uint8_t {
  None = 0,
  RetryReconnect = 1,
  CopyStopCommand = 2,
  KillOccupiedProcess = 3,
  BindWinUsb = 4,
  CopyDiagnostic = 5,
};

struct ConnectionDiagnosticSignals {
  DiagnosticHostPlatform platform{DiagnosticHostPlatform::MacOS};
  bool service_running{false};
  bool dry_run{false};
  bool system_sleeping{false};

  bool has_active_streaming_session{false};
  bool has_healthy_active_session{false};
  bool has_blocked_device{false};
  bool has_manually_disconnected_device{false};

  bool in_awaiting_client_hello{false};
  std::int64_t awaiting_client_hello_ms{0};
  std::int64_t waiting_elapsed_ms{0};

  bool has_enumerated_mobile_or_accessory{false};
  bool has_pnp_aoa_node{false};
  bool windows_missing_winusb{false};
  bool port_busy_error{false};
  std::vector<std::string> occupying_processes{};

  std::uint32_t consecutive_aoa_protocol_failures{0};
  std::string suspected_device_label{};
  std::string active_device_label{};
  std::string last_usb_error{};
  std::string host_os_version{};
  std::string app_version{};
};

struct ConnectionFaultAttribution {
  ConnectionFaultKind kind{ConnectionFaultKind::None};
  ConnectionFaultAction action{ConnectionFaultAction::None};
  bool is_warning{false};
  std::string kind_id{"none"};
  std::string title{};
  std::string message{};
  std::string action_label{};
  std::string stop_command{};
  std::string diagnostic_summary{};
};

[[nodiscard]] const char* connection_fault_kind_id(ConnectionFaultKind kind) noexcept;

[[nodiscard]] std::string format_connection_diagnostic_summary(
    const ConnectionDiagnosticSignals& signals,
    const ConnectionFaultAttribution& attribution);

[[nodiscard]] ConnectionFaultAttribution classify_connection_fault(
    const ConnectionDiagnosticSignals& signals);

}  // namespace deskmate::platform
