#pragma once

#include "deskmate/windows/capture_encoder.hpp"

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace deskmate::windows {

enum class VirtualDisplayBackend {
  None = 0,
  ParsecVdd,
  MttVdd,
  ExistingExtended,
};

struct VirtualDisplayStatus {
  VirtualDisplayBackend backend{VirtualDisplayBackend::None};
  bool driver_installed{false};
  bool active_virtual_display{false};
  std::string backend_name;
  std::string detail;
};

// Encodes a Parsec VDD instance index for VDD_IOCTL_REMOVE. The driver expects
// the 16-bit index in big-endian byte order.
[[nodiscard]] std::uint16_t parsec_vdd_index_wire(std::uint16_t index) noexcept;

// Pure failure-attribution text shared by VirtualDisplayManager logs and
// HostController capture_error messages. Never blames a missing driver when
// the driver is installed but display-path activation / exposure failed.
[[nodiscard]] std::string virtual_display_create_failure_text(
    bool driver_installed);

// Exponential backoff for consecutive virtual display creation failures on one
// link, preventing a broken attach from re-issuing VDD_IOCTL_ADD on every
// retry/reconnect.
struct VirtualDisplayCreateBackoff {
  int consecutive_failures{0};
  std::int64_t retry_after_ms{0};
  bool last_driver_installed{false};

  [[nodiscard]] bool allows(std::int64_t now_ms) const noexcept;
  void record_success() noexcept;
  void record_failure(std::int64_t now_ms, bool driver_installed) noexcept;
};

[[nodiscard]] std::int64_t virtual_display_create_backoff_ms(
    int consecutive_failures) noexcept;

// Validates the reply received after a successful MttVDD pipe write.
// Empty replies and ERR-prefixed replies are rejected by production and tests.
[[nodiscard]] bool mtt_vdd_response_succeeded(const std::string& response,
                                               std::uint32_t& error_code,
                                               bool read_succeeded = true);
struct MttVddCommandResult { bool succeeded{false}; std::uint32_t error_code{0}; };
[[nodiscard]] MttVddCommandResult evaluate_mtt_vdd_command_result(
    bool write_succeeded, std::size_t expected_bytes, std::size_t written_bytes,
    bool read_succeeded, const std::string& response);
[[nodiscard]] bool virtual_display_retry_blocked(bool managed_entry_exists,
                                                 std::uintptr_t monitor_handle) noexcept;

// Pure decision result for rolling back a virtual-display instance that was
// created but never exposed a usable monitor. The Windows backend feeds the
// actual IOCTL/pipe results into this helper; tests exercise the same
// production helper without requiring Win32 or a display driver.
struct VirtualDisplayRollbackInput {
  VirtualDisplayBackend backend{VirtualDisplayBackend::None};
  bool instance_tracked{false};
  bool handle_available{false};
  bool remove_ok{false};
  bool update_ok{false};
  bool mtt_command_ok{false};
  int parsec_index{-1};
  int mtt_count_before{0};
  std::uint32_t remove_error_code{0};
  std::uint32_t update_error_code{0};
  std::uint32_t mtt_error_code{0};
  std::string mtt_response;
};

struct VirtualDisplayRollbackDecision {
  bool attempted{false};
  bool erase_managed{false};
  bool keep_managed{false};
  bool decrement_mtt_count{false};
  bool rolled_back{false};
  int mtt_count_after{0};
  std::string log_suffix;
};

[[nodiscard]] VirtualDisplayRollbackDecision decide_virtual_display_rollback(
    const VirtualDisplayRollbackInput& input, bool rolling_back = true);

enum class VirtualDisplayDestroyResult {
  NotManaged,
  Removed,
  Retained,
};

struct DisplayModeCandidate {
  int width{};
  int height{};
  int refresh_hz{};
};

enum class DisplayScalePreset {
  LargerText = 0,
  Standard = 1,
  MoreSpace = 2,
};

struct MonitorDpiScaleInfo {
  int current_percent{100};
  int recommended_percent{100};
  int min_percent{100};
  int max_percent{100};
  std::vector<int> available_percents;
};

[[nodiscard]] const char* display_scale_preset_id(
    DisplayScalePreset preset) noexcept;
[[nodiscard]] std::optional<DisplayScalePreset> display_scale_preset_from_id(
    const std::string& id) noexcept;
[[nodiscard]] std::string display_scale_preset_label(DisplayScalePreset preset);
[[nodiscard]] int compute_dpi_relative_step(DisplayScalePreset preset,
                                            int min_relative,
                                            int max_relative) noexcept;
[[nodiscard]] int normalize_dpi_scale_percent(int percent) noexcept;
[[nodiscard]] MonitorDpiScaleInfo build_monitor_dpi_scale_info(
    int min_relative, int current_relative, int max_relative);
[[nodiscard]] int compute_dpi_relative_for_percent(int target_percent,
                                                   int min_relative,
                                                   int max_relative) noexcept;

// Case-insensitive match for common Windows virtual display adapter/driver names
// (Parsec VDD, MttVDD / Virtual Display Driver, IddSampleDriver, SudoMaker, etc.).
[[nodiscard]] bool is_virtual_display_adapter_name(
    const std::string& friendly_name);

// Fills MonitorInfo::adapter_low/adapter_high/target_id from the active
// DisplayConfig paths. Those ids stay stable across HMONITOR and
// \\.\DISPLAYn re-assignment, which is what breaks capture right after a
// topology/mode transition.
void annotate_monitors_with_display_config(std::vector<MonitorInfo>& monitors);

// Resolves a monitor by stable DisplayConfig identity first, then by the
// refreshed GDI device name, then by the (possibly stale) HMONITOR.
// Returns nullptr when nothing matches.
[[nodiscard]] const MonitorInfo* find_monitor_by_identity(
    const std::vector<MonitorInfo>& monitors, std::uint32_t adapter_low,
    std::int32_t adapter_high, std::uint32_t target_id,
    const std::string& device_name, std::uintptr_t handle);

// Clears cached DisplayConfig / HMONITOR identifiers before resolving a newly
// selected mirror or drawing-tablet target monitor so `target_id` priority in
// `find_monitor_by_identity` cannot stick to the previous display.
void clear_mirror_source_identity_cache(std::uintptr_t& monitor_handle,
                                        std::uint32_t& monitor_adapter_low,
                                        std::int32_t& monitor_adapter_high,
                                        std::uint32_t& monitor_target_id) noexcept;

// Resolves the physical monitor for MirrorDisplay / DrawingTablet from the
// preferred device name (or falls back to the primary physical display).
[[nodiscard]] const MonitorInfo* select_physical_mirror_monitor(
    const std::vector<MonitorInfo>& monitors,
    const std::string& mirror_source_device_name,
    std::uint32_t cached_adapter_low, std::int32_t cached_adapter_high,
    std::uint32_t cached_target_id, std::uintptr_t cached_handle);

// Identifies a newly attached virtual display after VDD_IOCTL_ADD / MttVDD
// creation by diffing device names (\\.\DISPLAYn) rather than volatile HMONITOR
// handles and requiring `is_virtual == true`. Allows `primary == true` so
// headless hosts (or setups where the virtual display is promoted to primary)
// still work without ever touching physical displays.
[[nodiscard]] std::optional<MonitorInfo> find_newly_created_virtual_monitor(
    const std::vector<MonitorInfo>& current_monitors,
    const std::unordered_set<std::string>& before_device_names);

// Picks an unused virtual monitor for auto-virtual-display sessions, preferring
// non-primary virtual displays first and falling back to a primary virtual
// display when it is the only available virtual display (e.g., headless hosts).
// Never returns a physical monitor.
[[nodiscard]] const MonitorInfo* pick_unused_virtual_monitor(
    const std::vector<MonitorInfo>& monitors,
    const std::unordered_set<std::uintptr_t>& used_handles);

// Returns true only when an existing virtual monitor needs a mode/refresh
// update (resolution or refresh rate mismatch/change). Always returns false
// for physical monitors so DeskMate never alters a physical screen's
// resolution or aspect ratio.
[[nodiscard]] bool should_apply_virtual_display_mode(
    bool monitor_is_virtual, bool newly_created, int current_w, int current_h,
    int target_w, int target_h, int current_hz, int target_hz, double prev_hz,
    double target_hz_exact) noexcept;

// Selects the closest display mode supported by a monitor for a desired
// (width, height, refresh_hz), preferring exact match, then matching dimensions
// with closest refresh rate, then closest aspect ratio and pixel count.
[[nodiscard]] std::optional<DisplayModeCandidate> pick_best_display_mode(
    const std::vector<DisplayModeCandidate>& modes, int target_w, int target_h,
    int target_hz);

// Writes a custom Parsec VDD mode slot directly to HKLM\SOFTWARE\Parsec\vdd\<slot>
// (slots 0..4). Used both in-process (when elevated) and by `--register-parsec-mode`.
bool write_parsec_custom_mode_direct(int width, int height, int refresh_hz,
                                     std::string& error, int slot = 0);

// Manages programmatic virtual extended monitors on Windows using installed IddCx
// user-mode bridges (Parsec Virtual Display Driver via IOCTLs and MttVDD /
// Virtual-Display-Driver via MTTVirtualDisplayPipe), plus DisplayConfig extend
// topology enforcement.
class VirtualDisplayManager {
 public:
  VirtualDisplayManager() = default;
  ~VirtualDisplayManager();

  VirtualDisplayManager(const VirtualDisplayManager&) = delete;
  VirtualDisplayManager& operator=(const VirtualDisplayManager&) = delete;

  [[nodiscard]] VirtualDisplayStatus probe_status() const;

  // Detects Windows Duplicate/Clone display topology (or inactive secondary
  // paths when `activate_inactive_targets` is true) and applies
  // SDC_TOPOLOGY_EXTEND so secondary monitors expose an independent desktop.
  bool ensure_extended_topology(std::string& log_out,
                                bool activate_inactive_targets = false);

  // Attempts to plug in a new virtual monitor for `link_id` and apply its best
  // matching mode. Returns the new HMONITOR handle (as uintptr_t) or 0 if no
  // virtual display driver is available or creation failed.
  [[nodiscard]] std::uintptr_t create_display(std::uint64_t link_id, int width,
                                              int height, int refresh_hz,
                                              std::string& log_out);
  bool apply_display_mode(std::uintptr_t monitor_handle, int width, int height,
                          int refresh_hz, std::string& log_out);
  [[nodiscard]] std::optional<MonitorDpiScaleInfo> query_dpi_scale(
      std::uintptr_t monitor_handle) const;
  bool apply_dpi_scale_preset(std::uintptr_t monitor_handle,
                              DisplayScalePreset preset, std::string& log_out);
  bool apply_dpi_scale_percent(std::uintptr_t monitor_handle,
                               int target_percent, std::string& log_out);

  [[nodiscard]] VirtualDisplayDestroyResult destroy_display(
      std::uint64_t link_id, std::string& log_out);
  void destroy_all(std::string& log_out);
  // Clears the consecutive-creation-failure backoff after an explicit user
  // retry. Normal reconnect/retry loops stay throttled until it expires.
  void reset_create_backoff();

  [[nodiscard]] std::uintptr_t monitor_for_link(std::uint64_t link_id) const;
  [[nodiscard]] bool has_created_display(std::uint64_t link_id) const;
  [[nodiscard]] bool has_managed_display(std::uint64_t link_id) const;

  // Re-resolves the HMONITOR and GDI name of a managed virtual display from
  // stable DisplayConfig identity, so a topology or mode change cannot leave
  // the link pointing at a dead HMONITOR. Returns the refreshed handle (0 if
  // the display is gone). `out_device_name` receives the refreshed name.
  [[nodiscard]] std::uintptr_t refresh_link_monitor(
      std::uint64_t link_id, const std::vector<MonitorInfo>& monitors,
      std::string* out_device_name = nullptr) const;
  std::vector<std::uint64_t> verify_and_recover_after_resume(
      const std::vector<MonitorInfo>& monitors, std::string& log_out);

 private:
  friend struct VirtualDisplayManagerTestAccess;

  // Overrides only the driver and monitor operations in the lifecycle tests.
  struct DriverHooks {
    // No value means the driver is unavailable. A negative index means ADD failed.
    std::function<std::optional<int>()> add_parsec;
    std::function<bool(std::uint16_t, std::uint32_t&)> remove_parsec;
    std::function<bool(std::uint32_t&)> update_parsec;
    std::function<bool()> mtt_available;
    std::function<bool(int, std::string&, std::uint32_t&)> set_mtt_count;
    std::function<MonitorInfo()> expose_monitor;
  };

  struct ManagedDisplay {
    VirtualDisplayBackend backend{VirtualDisplayBackend::None};
    int parsec_index{-1};
    int parsec_mode_slot{-1};
    bool cleanup_pending{false};
    bool parsec_remove_confirmed{false};
    // The cached identity is refreshed lazily by const lookups; the map
    // itself stays guarded by mutex_.
    mutable std::uintptr_t monitor_handle{0};
    // Stable DisplayConfig identity + last known GDI name of the virtual
    // display this link owns, refreshed whenever the monitor list changes.
    mutable std::uint32_t adapter_low{0};
    mutable std::int32_t adapter_high{0};
    mutable std::uint32_t target_id{0};
    mutable std::string device_name;
  };

  using ManagedDisplays = std::unordered_map<std::uint64_t, ManagedDisplay>;
  VirtualDisplayDestroyResult cleanup_display_locked(
      ManagedDisplays::iterator it, std::string& log_out, bool rolling_back);
  std::optional<int> add_parsec_display_locked(int width, int height,
                                               int refresh_hz, int& mode_slot,
                                               std::string& log_out);
  bool set_mtt_display_count(int count, std::string& response,
                             std::uint32_t& error);
  bool update_parsec_locked(std::uint32_t& error);
  [[nodiscard]] bool has_parsec_displays_locked() const;
  void close_parsec_handle_locked();

  mutable std::mutex mutex_;
  ManagedDisplays managed_;
  int mtt_managed_count_{0};
  VirtualDisplayCreateBackoff create_backoff_;
  const DriverHooks* driver_hooks_{nullptr};

  void ensure_keepalive_started_locked();
  void stop_keepalive();
  void keepalive_loop();

#ifdef _WIN32
  void* parsec_handle_{nullptr};
#endif
  std::atomic<bool> keepalive_stop_{false};
  std::thread keepalive_thread_;
};

}  // namespace deskmate::windows
