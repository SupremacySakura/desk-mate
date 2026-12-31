#pragma once

#include "deskmate/windows/capture_encoder.hpp"
#include "deskmate/windows/display_path_planner.hpp"

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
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

enum class VirtualDisplayFailureCategory {
  None = 0,
  DriverMissing,
  TopologyConflict,
  ResolutionConflict,
  CaptureFailure,
  DriverOperationFailed,
};

struct VirtualDisplayFailureInfo {
  VirtualDisplayFailureCategory category{VirtualDisplayFailureCategory::None};
  std::string code;
  std::string detail;
  std::string user_message;
};

[[nodiscard]] const char* virtual_display_failure_category_name(
    VirtualDisplayFailureCategory category) noexcept;
[[nodiscard]] VirtualDisplayFailureCategory
classify_virtual_display_failure(bool driver_installed,
                                 std::string_view stage,
                                 std::string_view reason) noexcept;
[[nodiscard]] std::string format_virtual_display_user_error(
    VirtualDisplayFailureCategory category,
    std::string_view fallback_detail = {});

// Exponential backoff for consecutive virtual display creation failures,
// preventing a broken attach from re-issuing VDD_IOCTL_ADD on every
// retry/reconnect. Deterministic configuration failures pause only the matching
// (physical topology fingerprint, request scope, stage, error code) after
// `kDeterministicPauseThreshold` consecutive failures so one failing link
// never stalls unrelated sessions.
struct VirtualDisplayCreateBackoff {
  static constexpr int kDeterministicPauseThreshold = 2;

  struct ScopedFailureEntry {
    int consecutive_failures{0};
    int transient_failures{0};
    std::int64_t retry_after_ms{0};
    std::string topology_fingerprint;
    std::string stage;
    std::uint32_t error_code{0};
    bool paused{false};
    VirtualDisplayFailureInfo last_failure;
  };

  int consecutive_failures{0};
  std::int64_t retry_after_ms{0};
  bool last_driver_installed{false};
  bool topology_paused{false};
  std::string paused_topology_fingerprint;
  std::unordered_map<std::string, ScopedFailureEntry> scoped_failures;
  VirtualDisplayFailureInfo last_global_failure;
  bool manual_retry_all_once{false};
  std::unordered_set<std::string> manual_retry_device_scopes;

  [[nodiscard]] bool allows(std::int64_t now_ms) const noexcept;
  [[nodiscard]] bool allows(std::int64_t now_ms,
                            const std::string& topology_fingerprint) noexcept;
  [[nodiscard]] bool allows_scoped(std::int64_t now_ms,
                                   const std::string& topology_fingerprint,
                                   const std::string& request_scope) noexcept;
  void record_success() noexcept;
  void record_success_scoped(const std::string& topology_fingerprint,
                             const std::string& request_scope);
  // Global failure (e.g. missing driver, VDD IOCTL/pipe failure, or pre-ADD
  // snapshot query failure) throttles all requests uniformly.
  void record_failure(std::int64_t now_ms, bool driver_installed) noexcept;
  // Request-scoped transient failure breaks any consecutive deterministic
  // failure streak for `request_scope` and applies finite backoff to this
  // scope only, leaving other devices/specs unaffected.
  void record_transient_failure_scoped(
      std::int64_t now_ms, bool driver_installed,
      const std::string& topology_fingerprint,
      const std::string& request_scope);
  void record_deterministic_failure(std::int64_t now_ms, bool driver_installed,
                                    const std::string& topology_fingerprint);
  void record_deterministic_failure_scoped(
      std::int64_t now_ms, bool driver_installed,
      const std::string& topology_fingerprint,
      const std::string& request_scope, const std::string& stage,
      std::uint32_t error_code);
  void grant_manual_retry_once(std::string_view device_scope = {});
  [[nodiscard]] bool consume_manual_retry_once(std::string_view request_scope);
  void set_last_failure(const std::string& topology_fingerprint,
                        const std::string& request_scope,
                        const VirtualDisplayFailureInfo& info);
  void set_last_global_failure(const VirtualDisplayFailureInfo& info);
  [[nodiscard]] VirtualDisplayFailureInfo last_failure_for(
      const std::string& topology_fingerprint,
      const std::string& request_scope) const;
};

// Builds a request scope combining stable device identity (independent of
// transient link_id) with requested mode (WxH@Hz) so identical-spec tablets
// never share pause state and reconnecting the same device keeps its scope.
[[nodiscard]] std::string make_virtual_display_request_scope(
    std::string_view device_scope, int width, int height, int refresh_hz);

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
// Used for manual display selection, physical mirror, and drawing-tablet modes.
// Returns nullptr when nothing matches.
[[nodiscard]] const MonitorInfo* find_monitor_by_identity(
    const std::vector<MonitorInfo>& monitors, std::uint32_t adapter_low,
    std::int32_t adapter_high, std::uint32_t target_id,
    const std::string& device_name, std::uintptr_t handle);

// Strictly resolves a virtual monitor by its verified DisplayConfig target
// address (adapter_low, adapter_high, target_id). Requires a unique match with
// `is_virtual == true` and `handle != 0`. Never falls back to GDI device name
// or stale HMONITOR so auto-virtual-display mode cannot silently rebind to a
// physical monitor or sibling virtual display when the original target vanishes.
[[nodiscard]] const MonitorInfo* find_virtual_monitor_by_target(
    const std::vector<MonitorInfo>& monitors,
    const DisplayPathAddress& target);

// Shared post-ADD polling activation decision used by both Win32 and simulated
// driver loops. Only triggers once a unique target identity has been resolved,
// after the initial OS settle window, and at most once per create attempt.
inline constexpr int kMinPollStepBeforeActivate = 2;
[[nodiscard]] bool should_attempt_virtual_target_activation(
    int step, bool already_attempted,
    const std::optional<DisplayPathAddress>& resolved_target,
    bool monitor_exposed) noexcept;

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
    const std::unordered_set<std::string>& before_device_names,
    std::optional<DisplayPathAddress> expected_target = std::nullopt);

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

// Returns a concise summary of currently active DisplayConfig paths
// (QDC_ONLY_ACTIVE_PATHS) for diagnostics; empty on non-Windows hosts.
[[nodiscard]] std::string summarize_current_active_display_paths();

// Writes a custom Parsec VDD mode slot directly to HKLM\SOFTWARE\Parsec\vdd\<slot>
// (slots 0..4). Used both in-process (when elevated) and by `--register-parsec-mode`.
bool write_parsec_custom_mode_direct(int width, int height, int refresh_hz,
                                     std::string& error, int slot = 0);

// Tracks Parsec VDD elevated mode-registration attempts so rapid automatic
// retries do not spam UAC prompts, while failed or cancelled attempts expire
// after a short cooldown and explicit retries can proceed immediately.
class ParsecElevationRetryGuard {
 public:
  static constexpr std::int64_t kFailureCooldownMs = 30000;
  static constexpr std::size_t kMaxTrackedEntries = 32;

  [[nodiscard]] bool try_begin_attempt(int width, int height, int refresh_hz,
                                       int slot, std::int64_t now_ms,
                                       bool explicit_retry = false);
  void record_result(int width, int height, int refresh_hz, int slot,
                     bool succeeded, std::int64_t now_ms);
  void reset();

 private:
  struct Entry {
    bool succeeded{false};
    bool in_flight{false};
    std::int64_t last_failure_ms{0};
  };

  static std::string make_key(int width, int height, int refresh_hz, int slot);
  std::mutex mutex_;
  std::unordered_map<std::string, Entry> entries_;
};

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
  // paths when `activate_inactive_targets` is true) and applies an explicit
  // DisplayConfig update. When `target_filter` is provided, only that target
  // is detached/activated so physical-physical clones and other sessions'
  // virtual targets remain intact.
  bool ensure_extended_topology(
      std::string& log_out, bool activate_inactive_targets = false,
      std::optional<DisplayPathAddress> target_filter = std::nullopt);

  // Checked variant returning the explicit TopologyEnsureOutcome so callers
  // (e.g. virtual-display reuse) distinguish NoChange/Applied from failures.
  [[nodiscard]] TopologyEnsureOutcome ensure_extended_topology_checked(
      std::string& log_out, bool activate_inactive_targets = false,
      std::optional<DisplayPathAddress> target_filter = std::nullopt,
      std::optional<DisplayPathAddress>* updated_target_out = nullptr);

  // Attempts to plug in a new virtual monitor for `link_id` and apply its best
  // matching mode. Returns the new HMONITOR handle (as uintptr_t) or 0 if no
  // virtual display driver is available or creation failed.
  [[nodiscard]] std::uintptr_t create_display(
      std::uint64_t link_id, int width, int height, int refresh_hz,
      std::string& log_out, std::string_view device_scope = {});
  bool apply_display_mode(
      std::uintptr_t monitor_handle, int width, int height, int refresh_hz,
      std::string& log_out,
      std::optional<DisplayPathAddress> target_override = std::nullopt);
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
  void grant_manual_retry_once(std::string_view device_scope = {});
  [[nodiscard]] VirtualDisplayFailureInfo last_create_failure(
      std::string_view device_scope = {}) const;

  [[nodiscard]] std::uintptr_t monitor_for_link(std::uint64_t link_id) const;
  [[nodiscard]] std::optional<DisplayPathAddress> target_for_link(
      std::uint64_t link_id) const;
  [[nodiscard]] std::optional<DisplayPathAddress> capture_target_for_link(
      std::uint64_t link_id) const;
  [[nodiscard]] bool update_link_target(std::uint64_t link_id,
                                        const DisplayPathAddress& target);
  [[nodiscard]] std::optional<DisplayPathAddress> reserve_existing_target(
      std::uint64_t link_id, const std::vector<MonitorInfo>& monitors);
  void retry_pending_cleanup(std::string& log_out);
  void release_borrowed_target(std::uint64_t link_id);
  [[nodiscard]] bool has_created_display(std::uint64_t link_id) const;
  [[nodiscard]] bool has_managed_display(std::uint64_t link_id) const;
  [[nodiscard]] bool is_cleanup_pending(std::uint64_t link_id) const;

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
    // Optional hooks for testing snapshot failures, ambiguous targets,
    // post-exposure validation failures, and final verification without Win32.
    std::function<DisplayPathSnapshot()> capture_snapshot;
    std::function<TopologyEnsureOutcome(
        const DisplayPathSnapshot& before, bool activate_inactive,
        std::optional<DisplayPathAddress>& resolved_target,
        std::string& log_out, std::uint32_t& win32_error)>
        ensure_topology;
    std::function<bool(const DisplayPathSnapshot& before,
                       std::optional<DisplayPathAddress> resolved_target,
                       std::string& reason_out)>
        verify_topology;
    // Optional injectable monotonic clock (milliseconds) and full polling /
    // mode-apply / reuse hooks for exercising the production create/reuse
    // pipelines deterministically without Win32.
    std::function<std::int64_t()> now_ms;
    std::function<std::vector<DisplayPathState>()> query_paths;
    std::function<std::vector<MonitorInfo>()> enumerate_monitors;
    std::function<int(std::uintptr_t handle, int width, int height,
                      int refresh_hz, std::string& log_out)>
        apply_mode;
    std::function<int()> max_poll_steps;
    std::function<TopologyEnsureOutcome(
        std::string& log_out, bool activate_inactive,
        std::optional<DisplayPathAddress> target_filter)>
        ensure_reuse_topology;
    std::function<bool(const PhysicalModeRecoveryPlan& plan,
                       std::string& detail_out)>
        apply_physical_recovery;
    std::function<void(int ms)> settle_sleep_ms;
    std::optional<TopologySettleRecoveryPolicy> settle_policy;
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

  [[nodiscard]] bool target_owned_by_other_locked(
      std::uint64_t link_id, const DisplayPathAddress& target) const;

  mutable std::mutex mutex_;
  ManagedDisplays managed_;
  std::unordered_map<std::uint64_t, DisplayPathAddress> borrowed_targets_;
  int mtt_managed_count_{0};
  VirtualDisplayCreateBackoff create_backoff_;
  std::optional<DriverHooks> owned_driver_hooks_;
  const DriverHooks* driver_hooks_{nullptr};
  VirtualDisplayFailureInfo last_failure_;
  std::unordered_map<std::string, VirtualDisplayFailureInfo>
      last_failures_by_scope_;

  void ensure_keepalive_started_locked();
  void stop_keepalive();
  void keepalive_loop(std::uint64_t generation);

#ifdef _WIN32
  void* parsec_handle_{nullptr};
#endif
  std::atomic<bool> keepalive_stop_{false};
  std::atomic<std::uint64_t> keepalive_generation_{0};
  std::thread keepalive_thread_;
};

// State owned by a HostController channel for auto-virtual-display preparation.
// Separates cleanup responsibility (`owns_virtual_display`) from a verified
// capturable handle so failed-rollback cleanup records are never mistaken for
// a usable display.
struct AutoVirtualDisplayChannelState {
  std::uint64_t link_id{0};
  std::string stable_device_scope;
  bool owns_virtual_display{false};
  bool dpi_scale_applied{false};
  std::uintptr_t monitor_handle{0};
  std::string monitor_device_name;
  std::uint32_t monitor_display_id{0};
  std::uint32_t monitor_adapter_low{0};
  std::int32_t monitor_adapter_high{0};
  std::uint32_t monitor_target_id{0};
};

struct AutoVirtualDisplayPrepareParams {
  int width{0};
  int height{0};
  int target_hz_int{60};
  double prev_hz{0.0};
  double target_hz{60.0};
  DisplayScalePreset desired_scale{DisplayScalePreset::Standard};
  int desired_scale_percent{0};
  int max_rebind_attempts{4};
  int rebind_retry_delay_ms{0};
  bool entering_extended_mode{false};
};

struct AutoVirtualDisplayPrepareCallbacks {
  std::function<std::vector<MonitorInfo>()> enumerate_monitors;
  std::function<bool(std::uintptr_t handle, int width, int height,
                     int refresh_hz, std::string& log_out)>
      apply_mode;
  std::function<bool(std::uintptr_t handle, DisplayScalePreset preset,
                     int percent, std::string& log_out)>
      apply_dpi;
  std::function<void(const DisplayPathAddress& verified_target,
                     const MonitorInfo& verified_monitor)>
      rearrange_monitors;
  std::function<void(const MonitorInfo& verified_monitor)> bind_touch_target;
  std::function<void(const std::string& message)> log;
  std::function<void()> on_vdd_mutated;
};

struct AutoVirtualDisplayPrepareResult {
  bool ready{false};
  bool newly_created{false};
  bool mode_applied{false};
  bool dpi_applied{false};
  bool reused_existing_unchanged{false};
  std::string failure_stage;
  std::string error_detail;
  std::optional<DisplayPathAddress> verified_target;
  MonitorInfo resolved_monitor;
  std::uint64_t vdd_topology_ns{0};
  std::uint64_t vdd_create_ns{0};
  VirtualDisplayFailureCategory failure_category{
      VirtualDisplayFailureCategory::None};
  std::string failure_code;
  std::string user_error_message;
};

[[nodiscard]] std::optional<MonitorInfo> prepare_manual_capture_monitor(
    VirtualDisplayManager& vdd, const MonitorInfo& selected,
    bool& dpi_scale_applied, const AutoVirtualDisplayPrepareParams& params,
    const AutoVirtualDisplayPrepareCallbacks& cb);

// Production auto-virtual-display prepare & strict target verification pipeline
// shared by HostController::ensure_capture_for_channel and contract tests.
[[nodiscard]] AutoVirtualDisplayPrepareResult
prepare_auto_virtual_display_for_capture(
    VirtualDisplayManager& vdd, AutoVirtualDisplayChannelState& ch_state,
    const AutoVirtualDisplayPrepareParams& params,
    const AutoVirtualDisplayPrepareCallbacks& cb);

}  // namespace deskmate::windows
