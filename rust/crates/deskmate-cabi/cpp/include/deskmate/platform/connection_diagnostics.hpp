#pragma once

#include "deskmate/detail/cabi_helpers.hpp"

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

namespace detail {
struct SignalsAdapter {
  std::vector<DmSlice> procs;
  DmConnectionDiagnosticSignals c{};

  explicit SignalsAdapter(const ConnectionDiagnosticSignals& s) {
    procs.reserve(s.occupying_processes.size());
    for (const auto& p : s.occupying_processes) {
      procs.push_back(cabi_detail::to_slice(p));
    }
    c.platform = static_cast<std::uint8_t>(s.platform);
    c.service_running = s.service_running;
    c.dry_run = s.dry_run;
    c.system_sleeping = s.system_sleeping;
    c.has_active_streaming_session = s.has_active_streaming_session;
    c.has_healthy_active_session = s.has_healthy_active_session;
    c.has_blocked_device = s.has_blocked_device;
    c.has_manually_disconnected_device = s.has_manually_disconnected_device;
    c.in_awaiting_client_hello = s.in_awaiting_client_hello;
    c.awaiting_client_hello_ms = s.awaiting_client_hello_ms;
    c.waiting_elapsed_ms = s.waiting_elapsed_ms;
    c.has_enumerated_mobile_or_accessory = s.has_enumerated_mobile_or_accessory;
    c.has_pnp_aoa_node = s.has_pnp_aoa_node;
    c.windows_missing_winusb = s.windows_missing_winusb;
    c.port_busy_error = s.port_busy_error;
    c.occupying_processes = procs.empty() ? nullptr : procs.data();
    c.occupying_processes_len = procs.size();
    c.consecutive_aoa_protocol_failures = s.consecutive_aoa_protocol_failures;
    c.suspected_device_label = cabi_detail::to_slice(s.suspected_device_label);
    c.active_device_label = cabi_detail::to_slice(s.active_device_label);
    c.last_usb_error = cabi_detail::to_slice(s.last_usb_error);
    c.host_os_version = cabi_detail::to_slice(s.host_os_version);
    c.app_version = cabi_detail::to_slice(s.app_version);
  }
};
}  // namespace detail

[[nodiscard]] inline const char* connection_fault_kind_id(
    ConnectionFaultKind kind) noexcept {
  switch (kind) {
    case ConnectionFaultKind::None:
      return "none";
    case ConnectionFaultKind::ChargingOnlyCable:
      return "charging_only_cable";
    case ConnectionFaultKind::DeviceAuthPending:
      return "device_auth_pending";
    case ConnectionFaultKind::PortOccupied:
      return "port_occupied";
    case ConnectionFaultKind::WindowsMissingWinUsb:
      return "windows_missing_winusb";
    case ConnectionFaultKind::SuspectedNonAoa:
      return "suspected_non_aoa";
  }
  return "none";
}

[[nodiscard]] inline std::string format_connection_diagnostic_summary(
    const ConnectionDiagnosticSignals& signals,
    const ConnectionFaultAttribution& attribution) {
  const detail::SignalsAdapter sa(signals);
  const DmConnectionFaultAttribution ca{
      static_cast<std::uint8_t>(attribution.kind),
      static_cast<std::uint8_t>(attribution.action),
      attribution.is_warning,
      cabi_detail::to_slice(attribution.kind_id),
      cabi_detail::to_slice(attribution.title),
      cabi_detail::to_slice(attribution.message),
      cabi_detail::to_slice(attribution.action_label),
      cabi_detail::to_slice(attribution.stop_command),
      cabi_detail::to_slice(attribution.diagnostic_summary)};
  cabi_detail::OwnedBytesGuard out;
  (void)dm_platform_format_connection_diagnostic_summary(&sa.c, &ca, &out.buf);
  return out.to_string();
}

[[nodiscard]] inline ConnectionFaultAttribution classify_connection_fault(
    const ConnectionDiagnosticSignals& signals) {
  const detail::SignalsAdapter sa(signals);
  ConnectionFaultAttribution out{};
  auto cb = [](void* ctx, const DmConnectionFaultAttribution* a) {
    auto* d = static_cast<ConnectionFaultAttribution*>(ctx);
    d->kind = static_cast<ConnectionFaultKind>(a->kind);
    d->action = static_cast<ConnectionFaultAction>(a->action);
    d->is_warning = a->is_warning;
    d->kind_id = cabi_detail::to_string(a->kind_id);
    d->title = cabi_detail::to_string(a->title);
    d->message = cabi_detail::to_string(a->message);
    d->action_label = cabi_detail::to_string(a->action_label);
    d->stop_command = cabi_detail::to_string(a->stop_command);
    d->diagnostic_summary = cabi_detail::to_string(a->diagnostic_summary);
  };
  (void)dm_platform_classify_connection_fault(&sa.c, &out, cb);
  return out;
}

}  // namespace deskmate::platform
