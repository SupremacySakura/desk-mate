#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace deskmate::windows {

enum class UsbConflictKind {
  Adb = 0,
  Hdc = 1,
  HuaweiAssistant = 2,
  VendorAssistant = 3,
};

struct UsbConflictInfo {
  std::string process_name;
  std::string display_name;
  std::string executable_path;
  std::string service_name;
  UsbConflictKind kind{UsbConflictKind::VendorAssistant};
  bool is_service{false};
  std::vector<std::uint32_t> pids;
};

struct ConflictResolveResult {
  bool ok{false};
  bool cancelled{false};
  bool respawned_by_ide{false};
  std::vector<std::string> closed_names;
  std::vector<std::string> remaining_names;
  std::string message;
};

struct WinUsbBindResult {
  bool ok{false};
  bool cancelled{false};
  bool helper_missing{false};
  bool no_device_found{false};
  std::string message;
};

// Pure cross-platform classifiers (unit-tested on macOS & Windows).
[[nodiscard]] std::optional<UsbConflictInfo> classify_usb_conflict_process(
    std::string_view process_name);
[[nodiscard]] std::optional<UsbConflictInfo> classify_usb_conflict_service(
    std::string_view service_name, std::string_view display_name);
[[nodiscard]] bool is_whitelisted_aoa_hardware_id(
    std::string_view hardware_or_instance_id) noexcept;
[[nodiscard]] std::string format_usb_conflict_names(
    const std::vector<UsbConflictInfo>& conflicts);

// Windows USB conflict scanning & graceful stopping.
[[nodiscard]] std::vector<UsbConflictInfo> scan_usb_conflicts();
[[nodiscard]] ConflictResolveResult resolve_usb_conflicts(
    const std::vector<UsbConflictInfo>& conflicts);

// Elevated CLI subcommand: --stop-usb-conflicts [--service <name>] [--pid <n>]
[[nodiscard]] int run_elevated_stop_conflicts_cli(int argc, char** argv);

// Standalone LGPL-3.0 libwdi helper (drivers/wdi-bind.exe) discovery & launch.
[[nodiscard]] std::string find_wdi_bind_helper_path();
[[nodiscard]] bool has_wdi_bind_helper();
[[nodiscard]] WinUsbBindResult run_wdi_bind_helper();

struct UsbDkInstallResult {
  bool ok{false};
  bool cancelled{false};
  bool installer_missing{false};
  bool reboot_required{false};
  std::string message;
};

// UsbDk (Apache-2.0) runtime detection & one-click MSI installer.
[[nodiscard]] bool is_usbdk_installed();
[[nodiscard]] std::string find_bundled_usbdk_installer_path();
[[nodiscard]] bool has_bundled_usbdk_installer();
[[nodiscard]] UsbDkInstallResult run_usbdk_installer();

}  // namespace deskmate::windows
