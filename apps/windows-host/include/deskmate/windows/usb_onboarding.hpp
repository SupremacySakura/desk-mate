#pragma once

#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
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

struct UsbInterfaceDescriptorSummary {
  std::uint8_t interface_class{};
  std::uint8_t interface_subclass{};
  std::uint8_t interface_protocol{};
};

struct AoaCandidateDescriptor {
  std::uint16_t vendor_id{};
  std::uint16_t product_id{};
  std::uint8_t device_class{};
  std::uint8_t device_subclass{};
  std::uint8_t device_protocol{};
  bool config_descriptor_available{};
  bool has_aoa_bulk_interface{};
  std::vector<UsbInterfaceDescriptorSummary> interfaces;
};

struct AoaCandidateDecision {
  bool allow_probe{false};
  bool allow_usbdk_takeover{false};
  bool is_wireless_or_bt{false};
  bool is_usb_tether{false};
  bool is_known_mobile_vid{false};
  bool has_adb_or_hdc{false};
  bool is_hid_or_hub_only{false};
  std::string reason;
};

struct AoaTargetMatchCandidate {
  std::uint16_t vendor_id{};
  std::uint16_t product_id{};
  std::uint8_t bus{};
  std::uint8_t address{};
  std::string port_path;
};

struct AoaTargetMatchResult {
  std::optional<std::size_t> index;
  bool ambiguous{false};
  std::string reason;
};

// Pure cross-platform classifiers (unit-tested on macOS & Windows).
[[nodiscard]] bool is_usb_network_triplet(
    const UsbInterfaceDescriptorSummary& iface) noexcept;
[[nodiscard]] AoaCandidateDecision evaluate_aoa_switch_candidate(
    const AoaCandidateDescriptor& descriptor);
[[nodiscard]] AoaTargetMatchResult select_aoa_switch_target_index(
    const std::vector<AoaTargetMatchCandidate>& candidates,
    std::uint16_t expected_vid, std::uint16_t expected_pid,
    std::uint8_t expected_bus, std::uint8_t expected_address,
    std::string_view expected_port_path, bool allow_vidpid_fallback);

// Executes target matching + candidate re-evaluation before calling `open_fn`.
// Ensures ambiguous matches, RZ616/Bluetooth controllers, and devices without
// UsbDk takeover permission never invoke the UsbDk open path.
[[nodiscard]] bool try_open_aoa_switch_target(
    const std::vector<AoaTargetMatchCandidate>& candidates,
    const std::vector<AoaCandidateDescriptor>& descriptors,
    std::uint16_t expected_vid, std::uint16_t expected_pid,
    std::uint8_t expected_bus, std::uint8_t expected_address,
    std::string_view expected_port_path, bool candidate_allow_usbdk,
    bool is_usbdk_backend, bool allow_vidpid_fallback,
    const std::function<bool(std::size_t index)>& open_fn,
    std::string& reason_out);

// Builds a device-scoped cooldown key that survives bus/address changes for
// the same device while separating different devices plugged into the same
// physical port (different VID:PID or different reliable serial).
[[nodiscard]] std::string make_aoa_cooldown_key(std::uint16_t vendor_id,
                                                std::uint16_t product_id,
                                                std::string_view serial,
                                                std::string_view port_path,
                                                std::uint8_t bus,
                                                std::uint8_t address);

// Tracks per-device AOA switch cooldowns and protocol-unsupported backoffs
// with an injectable millisecond clock for deterministic testing and bounded
// cache eviction.
class AoaCooldownTracker {
 public:
  static constexpr std::int64_t kSwitchSuccessCooldownMs = 8000;
  static constexpr std::int64_t kTransientAbsenceGraceMs = 5000;
  static constexpr std::int64_t kFirstUnsupportedBackoffMs = 1500;
  static constexpr std::int64_t kRepeatedUnsupportedBackoffMs = 30000;

  [[nodiscard]] bool is_in_cooldown(const std::string& key,
                                    std::int64_t now_ms) const;
  void record_switch_cooldown(const std::string& key, std::int64_t now_ms,
                              std::int64_t duration_ms);
  std::uint32_t record_protocol_failure(const std::string& key,
                                        const std::string& label,
                                        std::int64_t now_ms,
                                        std::int64_t& backoff_ms_out);
  // Clears protocol-failure counts, labels, and unsupported backoffs without
  // erasing active post-START switch protection.
  void clear_protocol_failure(const std::string& key);
  void record_success(const std::string& key);
  // Explicitly clears post-START switch protection for a key.
  void clear_switch_cooldown(const std::string& key);
  // Atomically records a successful AOA START: clears prior protocol-failure
  // hints and establishes the post-START switch cooldown on both the pre-open
  // key and (when serial became readable during open) the enriched key.
  void record_switch_started(const std::string& key, std::int64_t now_ms,
                             std::int64_t duration_ms = kSwitchSuccessCooldownMs,
                             const std::string& secondary_key = {});
  void prune(const std::unordered_set<std::string>& active_keys,
             std::int64_t now_ms);
  [[nodiscard]] std::pair<std::uint32_t, std::string>
  max_protocol_failure_info() const;
  void clear();

  [[nodiscard]] std::size_t tracked_last_seen_count() const {
    return last_seen_ms_.size();
  }
  [[nodiscard]] std::size_t tracked_label_count() const {
    return suspected_labels_.size();
  }
  [[nodiscard]] std::size_t tracked_switch_cooldown_count() const {
    return switch_cooldown_until_ms_.size();
  }

 private:
  std::unordered_map<std::string, std::int64_t> switch_cooldown_until_ms_;
  std::unordered_map<std::string, std::int64_t> unsupported_until_ms_;
  std::unordered_map<std::string, std::uint32_t> protocol_failure_counts_;
  std::unordered_map<std::string, std::string> suspected_labels_;
  std::unordered_map<std::string, std::int64_t> last_seen_ms_;
};

struct AoaSwitchCandidateMeta {
  std::uint16_t vendor_id{};
  std::uint16_t product_id{};
  std::uint8_t bus{};
  std::uint8_t address{};
  std::string serial;
  std::string port_path;
  std::string display_label;
  bool in_accessory_mode{false};
  bool allow_usbdk_takeover{false};
};

struct AoaSwitchBackendAttempt {
  bool switched{false};
  bool found{false};
  bool driver_open_error{false};
  bool unsupported{false};
  bool busy{false};
  int open_rc{0};
  std::string error;
  std::string enriched_serial;
};

struct AoaSwitchOutcome {
  bool switched{false};
  bool skipped_cooldown{false};
  bool driver_missing{false};
  bool protocol_unsupported{false};
  bool port_busy{false};
  bool used_usbdk{false};
  int final_open_rc{0};
  std::string pre_key;
  std::string final_key;
  std::string error;
  std::string backoff_branch;
  std::int64_t backoff_ms{0};
  std::uint32_t protocol_failures{0};
};

// Injectable repeatable monotonic clock (milliseconds) so cooldown checks
// sample entry time while post-START protection and failure backoffs sample
// completion time after synchronous USB I/O returns.
using MonotonicClockMsFn = std::function<std::int64_t()>;

// Production AOA switch state machine shared by LibusbAoaDiscovery and unit
// tests. Keeps WinUSB and UsbDk success handling unified so post-START 8 s
// switch protection is computed from START completion time and never cleared
// by protocol-failure cleanup, and ensures AOA accessories are never blocked.
[[nodiscard]] AoaSwitchOutcome execute_aoa_switch_flow(
    const AoaSwitchCandidateMeta& candidate, AoaCooldownTracker& tracker,
    const MonotonicClockMsFn& now_ms_fn, bool usbdk_available,
    const std::function<AoaSwitchBackendAttempt()>& try_winusb,
    const std::function<AoaSwitchBackendAttempt()>& try_usbdk = {},
    std::mutex* tracker_mutex = nullptr);

[[nodiscard]] AoaSwitchOutcome execute_aoa_switch_flow(
    const AoaSwitchCandidateMeta& candidate, AoaCooldownTracker& tracker,
    std::int64_t now_ms, bool usbdk_available,
    const std::function<AoaSwitchBackendAttempt()>& try_winusb,
    const std::function<AoaSwitchBackendAttempt()>& try_usbdk = {},
    std::mutex* tracker_mutex = nullptr);
[[nodiscard]] std::optional<UsbConflictInfo> classify_usb_conflict_process(
    std::string_view process_name);
[[nodiscard]] std::optional<UsbConflictInfo> classify_usb_conflict_service(
    std::string_view service_name, std::string_view display_name);
[[nodiscard]] bool is_whitelisted_aoa_hardware_id(
    std::string_view hardware_or_instance_id) noexcept;
[[nodiscard]] std::string format_usb_conflict_names(
    const std::vector<UsbConflictInfo>& conflicts);
[[nodiscard]] std::vector<UsbConflictInfo> filter_usb_conflicts_for_busy_devices(
    const std::vector<UsbConflictInfo>& conflicts,
    const std::vector<std::uint16_t>& busy_vendor_ids);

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

struct LanFirewallPublicCoverage {
  bool tcp_19820{false};
  bool udp_19821{false};
  bool udp_19822{false};

  [[nodiscard]] bool all_covered() const noexcept {
    return tcp_19820 && udp_19821 && udp_19822;
  }
};

// Pure cross-platform Windows Firewall rule evaluator for the locale-independent
// ASCII '|'-delimited REG_SZ format stored under:
// HKLM\SYSTEM\CurrentControlSet\Services\SharedAccess\Parameters\FirewallPolicy\FirewallRules
[[nodiscard]] LanFirewallPublicCoverage evaluate_public_lan_firewall_rules(
    const std::vector<std::string>& raw_rule_values,
    std::string_view current_exe_path,
    std::uint16_t tcp_port = 19820,
    std::uint16_t udp_video_port = 19821,
    std::uint16_t udp_discovery_port = 19822);

// Read-only registry check (works without elevation). Returns all_covered()
// when Public profile firewall is disabled or on non-Windows platforms.
[[nodiscard]] LanFirewallPublicCoverage query_public_lan_firewall_coverage(
    std::uint16_t tcp_port = 19820,
    std::uint16_t udp_video_port = 19821,
    std::uint16_t udp_discovery_port = 19822);

// Idempotent Windows Firewall setup matching DeskMate.iss rule names with
// profile=any and scoped to the current executable path.
[[nodiscard]] bool apply_lan_firewall_rules_direct(
    std::uint16_t tcp_port, std::uint16_t udp_video_port,
    std::uint16_t udp_discovery_port, std::string& message_out);
[[nodiscard]] bool ensure_lan_firewall_rules_elevated(
    std::uint16_t tcp_port, std::uint16_t udp_video_port,
    std::uint16_t udp_discovery_port, std::string& message_out);

// Properly quotes a single argument according to Windows CommandLineToArgvW
// rules (doubling backslashes before embedded quotes and at the trailing end).
[[nodiscard]] std::wstring quote_windows_cli_arg(std::wstring_view arg);

// Elevated CLI subcommand: --ensure-lan-firewall [--tcp-port N]
// [--udp-video-port N] [--udp-discovery-port N]
[[nodiscard]] int run_elevated_ensure_lan_firewall_cli(int argc, char** argv);

}  // namespace deskmate::windows
