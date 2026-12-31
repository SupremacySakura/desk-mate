#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace deskmate::windows {

// DisplayConfig uses 0xFFFFFFFF to mean "no mode index supplied"; the driver
// then picks a mode from the database (with SDC_ALLOW_CHANGES).
inline constexpr std::uint32_t kDisplayPathModeIndexInvalid = 0xFFFFFFFFU;

// Win32-free mirrors of SetDisplayConfig flags (verified via static_assert on
// _WIN32 builds against the Windows SDK).
inline constexpr std::uint32_t kSdcTopologyInternal = 0x00000001U;
inline constexpr std::uint32_t kSdcTopologyClone = 0x00000002U;
inline constexpr std::uint32_t kSdcTopologyExtend = 0x00000004U;
inline constexpr std::uint32_t kSdcTopologyExternal = 0x00000008U;
inline constexpr std::uint32_t kSdcTopologySupplied = 0x00000010U;
inline constexpr std::uint32_t kSdcTopologyMask = 0x0000001FU;
inline constexpr std::uint32_t kSdcUseSuppliedDisplayConfig = 0x00000020U;
inline constexpr std::uint32_t kSdcValidate = 0x00000040U;
inline constexpr std::uint32_t kSdcApply = 0x00000080U;
inline constexpr std::uint32_t kSdcSaveToDatabase = 0x00000200U;
inline constexpr std::uint32_t kSdcAllowChanges = 0x00000400U;

// Validation never writes to the CCD database; apply persists the supplied
// explicit topology/layout/mode without using any SDC_TOPOLOGY_* preset.
inline constexpr std::uint32_t kSdcValidateFlags =
    kSdcValidate | kSdcUseSuppliedDisplayConfig | kSdcAllowChanges;
inline constexpr std::uint32_t kSdcApplyPersistFlags =
    kSdcApply | kSdcUseSuppliedDisplayConfig | kSdcAllowChanges |
    kSdcSaveToDatabase;

// Strict-first variants avoid SDC_ALLOW_CHANGES so drivers keep supplied
// modes/layouts untouched unless the strict attempt fails and compat fallback
// is permitted.
inline constexpr std::uint32_t kSdcStrictValidateFlags =
    kSdcValidate | kSdcUseSuppliedDisplayConfig;
inline constexpr std::uint32_t kSdcStrictApplyFlags =
    kSdcApply | kSdcUseSuppliedDisplayConfig;
inline constexpr std::uint32_t kSdcStrictApplyPersistFlags =
    kSdcApply | kSdcUseSuppliedDisplayConfig | kSdcSaveToDatabase;
inline constexpr std::uint32_t kSdcApplyCompatFlags =
    kSdcApply | kSdcUseSuppliedDisplayConfig | kSdcAllowChanges;

// Injectable seam around SetDisplayConfig so P1/P2/P3 flag invariants can be
// verified identically in macOS/Linux/Windows contract tests.
struct DisplayConfigApi {
  std::function<std::int32_t(std::uint32_t flags)> set_display_config;
};

struct DisplayConfigTransactionResult {
  bool ok{false};
  std::string stage;  // "" | "validate" | "apply"
  std::uint32_t win32_error{0};
  std::uint32_t validate_flags{0};
  std::uint32_t apply_flags{0};
  bool used_allow_changes{false};
  bool persisted{false};
  std::uint32_t strict_validate_error{0};
  std::uint32_t strict_apply_error{0};
};

// Executes SDC_VALIDATE (never saving) followed by SDC_APPLY (with
// SDC_SAVE_TO_DATABASE when `persist` is true). Rejects missing callbacks.
[[nodiscard]] DisplayConfigTransactionResult run_display_config_transaction(
    const DisplayConfigApi& api, bool persist = true);

// Attempts a strict validate+apply transaction without SDC_ALLOW_CHANGES first;
// when `allow_changes_fallback` is true and strict fails, falls back to the
// compat transaction with SDC_ALLOW_CHANGES. Never sets any SDC_TOPOLOGY_* bit.
[[nodiscard]] DisplayConfigTransactionResult
run_display_config_transaction_strict_first(
    const DisplayConfigApi& api, bool persist = false,
    bool allow_changes_fallback = true);

enum class DisplayPathKind {
  Unknown = 0,
  Physical,
  Virtual,
};

struct DisplayPathAddress {
  std::uint32_t adapter_low{};
  std::int32_t adapter_high{};
  std::uint32_t target_id{};

  friend bool operator==(const DisplayPathAddress&,
                         const DisplayPathAddress&) = default;
};

struct CcdSourceIdentity {
  std::uint32_t adapter_low{};
  std::int32_t adapter_high{};
  std::uint32_t source_id{};

  friend bool operator==(const CcdSourceIdentity&,
                         const CcdSourceIdentity&) = default;
};

struct CcdLayoutPathEntry {
  DisplayPathAddress target;
  CcdSourceIdentity source;
  std::string source_device_name;
  bool active{false};
  DisplayPathKind kind{DisplayPathKind::Unknown};
  std::uint32_t source_mode_index{kDisplayPathModeIndexInvalid};
  bool has_source_mode{false};
  std::int32_t pos_x{};
  std::int32_t pos_y{};
  std::uint32_t width{};
  std::uint32_t height{};
};

struct CcdLayoutRequest {
  bool has_strict_virtual_target{false};
  DisplayPathAddress strict_virtual_target;
  std::string device_name;
  std::uintptr_t handle{};
  std::int32_t left{};
  std::int32_t top{};
  bool primary{false};
};

enum class CcdLayoutItemStatus {
  Unchanged = 0,
  Staged = 1,
  ResolveFailed = 2,
  ModeMissing = 3,
  Conflict = 4,
};

struct CcdLayoutItemResult {
  std::string device_name;
  std::uintptr_t handle{};
  std::int32_t left{};
  std::int32_t top{};
  CcdLayoutItemStatus status{CcdLayoutItemStatus::Unchanged};
  std::string reason;
};

struct CcdLayoutSourceUpdate {
  CcdSourceIdentity source;
  std::uint32_t source_mode_index{kDisplayPathModeIndexInvalid};
  std::int32_t pos_x{};
  std::int32_t pos_y{};
};

struct CcdLayoutPlan {
  bool ok{false};
  bool changed{false};
  std::vector<CcdLayoutItemResult> item_results;
  std::vector<CcdLayoutSourceUpdate> source_updates;
};

// Pure planner for P2 CCD monitor layout. Resolves strict virtual targets by
// (adapterId, targetId) and physical/non-strict displays by source GDI name.
// Clone groups sharing the same source mode are rewritten at most once;
// conflicting positions targeting the same shared source fail deterministically.
[[nodiscard]] CcdLayoutPlan plan_ccd_monitor_layout(
    const std::vector<CcdLayoutPathEntry>& active_paths,
    const std::vector<CcdLayoutRequest>& requests);

enum class CcdRotation : std::uint32_t {
  Identity = 1,
  Rotate90 = 2,
  Rotate180 = 3,
  Rotate270 = 4,
};

struct CcdModePathInfo {
  DisplayPathAddress target;
  bool active{false};
  DisplayPathKind kind{DisplayPathKind::Unknown};
  std::uint32_t source_mode_index{kDisplayPathModeIndexInvalid};
  std::uint32_t target_mode_index{kDisplayPathModeIndexInvalid};
  bool has_source_mode{false};
  std::uint32_t cur_width{};
  std::uint32_t cur_height{};
  std::uint32_t cur_refresh_num{};
  std::uint32_t cur_refresh_den{1};
  CcdRotation cur_rotation{CcdRotation::Identity};
  CcdSourceIdentity source{};
  bool has_source_identity{false};
};

struct CcdModeChangePlan {
  bool ok{false};
  bool changed{false};
  bool rejected_physical{false};
  std::string reason;
  std::size_t path_index{};
  std::uint32_t source_mode_index{kDisplayPathModeIndexInvalid};
  std::uint32_t width{};
  std::uint32_t height{};
  std::uint32_t refresh_hz{};
  CcdRotation rotation{CcdRotation::Identity};
  std::uint32_t new_target_mode_index{kDisplayPathModeIndexInvalid};
  bool rejected_shared_source{false};
  bool rejected_shared_mode_index{false};
};

// Pure planner for P3 CCD virtual display mode changes (resolution, refresh
// rate, and rotation). Always rejects physical targets and clears target
// modeInfoIdx to INVALID so SetDisplayConfig(SDC_ALLOW_CHANGES) re-selects a
// matching target mode cleanly.
[[nodiscard]] CcdModeChangePlan plan_ccd_virtual_display_mode(
    const std::vector<CcdModePathInfo>& active_paths,
    const DisplayPathAddress& target, int chosen_w, int chosen_h, int chosen_hz,
    bool want_portrait);

struct DisplaySourceModeSnapshot {
  bool valid{false};
  std::uint32_t width{};
  std::uint32_t height{};
  std::int32_t pos_x{};
  std::int32_t pos_y{};
  bool is_primary{false};
  std::uint32_t refresh_num{0};
  std::uint32_t refresh_den{1};
  CcdRotation rotation{CcdRotation::Identity};
};

// Mirror of DISPLAYCONFIG_PATH_INFO restricted to the fields the planner needs.
// Keeping this Win32-free makes the activation/clone-split policy unit-testable
// on macOS and Linux.
struct DisplayPathState {
  DisplayPathAddress address;
  // Adapter that owns the source (desktop) side of the path. Usually equals the
  // target adapter, but multi-GPU laptops can source a target from another
  // adapter; clone detection and source-id allocation must use this pair.
  std::uint32_t source_adapter_low{};
  std::int32_t source_adapter_high{};
  std::uint32_t source_id{};
  bool active{};
  bool target_available{};
  DisplayPathKind kind{DisplayPathKind::Unknown};
  std::uint32_t source_mode_index{kDisplayPathModeIndexInvalid};
  std::uint32_t target_mode_index{kDisplayPathModeIndexInvalid};
  // Resolved source-mode metadata captured alongside the path query. Mode table
  // indices are never compared across separate queries.
  DisplaySourceModeSnapshot source_mode;
};

struct DisplayPathSourceBinding {
  DisplayPathAddress address;
  std::uint32_t source_adapter_low{};
  std::int32_t source_adapter_high{};
  std::uint32_t source_id{};
  DisplayPathKind kind{DisplayPathKind::Unknown};
  DisplaySourceModeSnapshot source_mode;
};

struct DisplayPathSnapshot {
  bool valid{false};
  std::vector<DisplayPathAddress> known_targets;
  std::vector<DisplayPathAddress> known_available_targets;
  std::vector<DisplayPathAddress> active_targets;
  std::vector<DisplayPathAddress> inactive_physical_targets;
  std::vector<DisplayPathSourceBinding> active_physical_bindings;
};

struct DisplayPathTargetResolution {
  std::optional<DisplayPathAddress> target;
  bool ambiguous{false};
  std::string reason;
};

struct DisplayTopologyVerification {
  bool ok{false};
  std::string reason;
  bool only_physical_mode_changed{false};
  std::vector<DisplayPathAddress> changed_physical_targets;
};

struct PhysicalModeRecoveryItem {
  DisplayPathAddress target;
  std::uint32_t source_mode_index{kDisplayPathModeIndexInvalid};
  std::uint32_t target_mode_index{kDisplayPathModeIndexInvalid};
  std::uint32_t restore_width{0};
  std::uint32_t restore_height{0};
  std::int32_t restore_pos_x{0};
  std::int32_t restore_pos_y{0};
  std::uint32_t restore_refresh_num{0};
  std::uint32_t restore_refresh_den{1};
  CcdRotation restore_rotation{CcdRotation::Identity};
};

struct PhysicalModeRecoveryPlan {
  bool eligible{false};
  std::string reason;
  std::vector<PhysicalModeRecoveryItem> items;
};

struct TopologySettleRecoveryPolicy {
  int poll_interval_ms{100};
  int max_settle_wait_ms{800};
  int max_recovery_attempts{1};
};

enum class TopologySettleRecoveryStatus {
  VerifiedImmediate = 0,
  RecoveredBySettle = 1,
  RecoveredBySafeRestore = 2,
  ConcurrentTopologyChange = 3,
  RejectedNonModeChange = 4,
  VerifyQueryFailed = 5,
  RecoveryNotEligible = 6,
  RecoveryApplyFailed = 7,
  RecoveryVerifyFailed = 8,
};

struct TopologySettleRecoveryResult {
  bool ok{false};
  TopologySettleRecoveryStatus status{
      TopologySettleRecoveryStatus::RejectedNonModeChange};
  std::string reason;
  std::string detail;
  int polls{0};
  int waited_ms{0};
  int recovery_attempts{0};
  std::vector<DisplayPathState> final_states;
};

struct TopologySettleRecoveryOps {
  std::function<std::vector<DisplayPathState>()> query_paths;
  std::function<void(int ms)> sleep_ms;
  std::function<bool(const PhysicalModeRecoveryPlan& plan,
                     std::string& detail_out)>
      apply_physical_recovery;
};

enum class TopologyEnsureOutcome {
  NoChange = 0,
  Applied = 1,
  SnapshotInvalid = 2,
  QueryFailed = 3,
  AmbiguousTarget = 4,
  ValidateFailed = 5,
  ApplyFailed = 6,
  VerifyFailed = 7,
};

struct DisplayPathPlanOptions {
  bool activate_inactive_virtuals{false};
  // When true, restore physical targets in `inactive_physical_to_restore` that
  // were transiently cloned onto an unchanged protected physical target's
  // source, independently of virtual-target whitelist filtering.
  bool restore_transient_physicals{false};
  // When true, an empty `target_whitelist` forbids modifying any virtual
  // target instead of treating it as "all virtual targets".
  bool strict_target_whitelist{false};
  // When non-empty, only targets in this list may be newly activated or split
  // away from an existing clone group. Pre-existing physical-physical clones
  // and other sessions' virtual targets remain untouched.
  std::vector<DisplayPathAddress> target_whitelist;
  // Targets that were already active before VDD ADD; kept as source owners
  // during clone splitting and never deactivated.
  std::vector<DisplayPathAddress> protected_targets;
  // Source bindings of physical targets that were active before VDD ADD. Used
  // to confirm the user did not concurrently rearrange/unplug physical screens
  // before restoring transiently enabled physical panels.
  std::vector<DisplayPathSourceBinding> protected_physical_bindings;
  // Physical targets explicitly known to be inactive before VDD ADD (e.g. a
  // closed laptop panel).
  std::vector<DisplayPathAddress> inactive_physical_to_restore;
};

struct DisplayPathPlan {
  bool changed{};
  std::vector<DisplayPathState> paths;
  std::vector<std::string> log;
};

// Copies planned path fields back onto a Win32 DISPLAYCONFIG_PATH_INFO (or a
// layout-compatible test double). Intentionally writes the full 32-bit
// sourceInfo.modeInfoIdx without touching sourceInfo.cloneGroupId, because
// Microsoft's DISPLAYCONFIG_PATH_SOURCE_INFO places modeInfoIdx and
// {cloneGroupId:16, sourceModeInfoIdx:16} in the same union.
template <typename Win32PathInfo>
void apply_display_path_state(
    const DisplayPathState& state, Win32PathInfo& path,
    std::uint32_t active_flag = 0x00000001U) noexcept {
  if (state.active) {
    path.flags |= active_flag;
  } else {
    path.flags &= ~active_flag;
  }
  // Newly activated paths point at their target adapter; already-active paths
  // keep their queried source adapter untouched. Inactive paths preserve the
  // adapter reported by the driver.
  if (state.active) {
    path.sourceInfo.adapterId.LowPart = state.source_adapter_low;
    path.sourceInfo.adapterId.HighPart = state.source_adapter_high;
  }
  path.sourceInfo.id = state.source_id;
  path.sourceInfo.modeInfoIdx = state.source_mode_index;
  path.targetInfo.modeInfoIdx = state.target_mode_index;
}

[[nodiscard]] DisplayPathSnapshot build_display_path_snapshot(
    const std::vector<DisplayPathState>& paths);

[[nodiscard]] std::vector<DisplayPathAddress> find_new_virtual_targets(
    const DisplayPathSnapshot& before,
    const std::vector<DisplayPathState>& after);

[[nodiscard]] DisplayPathTargetResolution resolve_new_virtual_target(
    const DisplayPathSnapshot& before,
    const std::vector<DisplayPathState>& after);

[[nodiscard]] DisplayTopologyVerification verify_extended_topology_result(
    const DisplayPathSnapshot& before,
    const std::vector<DisplayPathState>& after,
    const DisplayPathAddress& target);

// Formats a single-line diagnostic snapshot of all active paths for logging.
[[nodiscard]] std::string format_display_config_snapshot(
    std::string_view stage, const std::vector<DisplayPathState>& paths);

// Formats resolution changes on active physical displays relative to `before`.
// Returns an empty string if no physical resolution changed.
[[nodiscard]] std::string format_physical_mode_change_detail(
    const DisplayPathSnapshot& before,
    const std::vector<DisplayPathState>& after);

// Plans a conservative mode restoration for physical displays whose resolution
// changed after extending onto `virtual_target` without primary, position, or
// topology changes and without sharing source/mode indices with virtual paths.
[[nodiscard]] PhysicalModeRecoveryPlan plan_physical_mode_safe_recovery(
    const DisplayPathSnapshot& before,
    const std::vector<DisplayPathState>& current,
    const DisplayPathAddress& virtual_target);

// Verifies extended topology immediately, optionally waits for transient
// physical mode changes to settle, and performs at most one bounded safe
// physical mode restoration when eligible.
[[nodiscard]] TopologySettleRecoveryResult run_topology_settle_and_recovery(
    const DisplayPathSnapshot& before,
    const std::vector<DisplayPathState>& initial_states,
    const DisplayPathAddress& virtual_target,
    const TopologySettleRecoveryOps& ops,
    const TopologySettleRecoveryPolicy& policy = {});

// Resolves a migrated active virtual target after SetDisplayConfig when
// Windows detaches an IddCx cross-adapter clone proxy (e.g. physical GPU
// target 0x07000100) into Extend mode and moves the path onto the IddCx
// adapter's native target (e.g. target 256).
// Returns the unique newly-active, non-cloned virtual target in `after` that
// was not active in `before` or `pre_apply` ONLY when `previous_target`
// existed in `pre_apply` and is no longer active in `after`.
[[nodiscard]] std::optional<DisplayPathAddress>
resolve_migrated_virtual_target_after_apply(
    const DisplayPathSnapshot& before,
    const std::vector<DisplayPathState>& pre_apply,
    const std::vector<DisplayPathState>& after,
    const DisplayPathAddress& previous_target);

// Returns true when `outcome` means the target topology is verified ready
// (either no change was needed or explicit changes applied and verified).
[[nodiscard]] bool is_topology_ensure_success(
    TopologyEnsureOutcome outcome) noexcept;

// Returns true only for deterministic SetDisplayConfig configuration-validity
// errors (e.g. ERROR_INVALID_PARAMETER=87, ERROR_NOT_SUPPORTED=50,
// ERROR_BAD_CONFIGURATION=1610), excluding transient access/hardware/busy
// failures.
[[nodiscard]] bool is_deterministic_display_config_error(
    TopologyEnsureOutcome outcome, std::uint32_t win32_error) noexcept;

// Detects genuine external physical monitor hotplug/unplug relative to
// `before` (ignoring Windows' spurious wake-up of an already-available
// inactive panel and ignoring virtual display add/remove).
[[nodiscard]] bool has_concurrent_physical_topology_change(
    const DisplayPathSnapshot& before,
    const std::vector<DisplayPathState>& current);

// Re-samples the physical baseline from `current` while preserving the
// pre-ADD virtual target inventory from `before` so the newly added virtual
// target remains uniquely identifiable without force-overwriting a user's
// concurrent physical hotplug/unplug.
[[nodiscard]] DisplayPathSnapshot resample_physical_snapshot_baseline(
    const DisplayPathSnapshot& before,
    const std::vector<DisplayPathState>& current);

// Deterministic fingerprint of active *physical* display paths only, so a
// session's own VDD ADD/REMOVE never looks like an external topology change.
[[nodiscard]] std::string build_physical_topology_fingerprint(
    const std::vector<DisplayPathState>& paths);

// Plans an incremental DisplayConfig path activation with explicit scoping.
[[nodiscard]] DisplayPathPlan plan_display_path_activation(
    const std::vector<DisplayPathState>& paths,
    const DisplayPathPlanOptions& options);

// Plans an incremental DisplayConfig path activation:
//  * every currently active path stays active (and keeps its source id);
//  * inactive physical panels are never touched, so a laptop lid panel that the
//    user disabled via "Second screen only" stays disabled;
//  * inactive *virtual* targets are activated only when
//    `activate_inactive_virtuals` is set and the target is available;
//  * cloned active paths that involve at least one virtual target are split by
//    handing only the virtual target a free source id on the same adapter.
//    Existing physical-physical clone groups are preserved.
// Newly activated or re-assigned paths get invalid mode indices so the caller
// can let Windows pick a mode, then apply the exact mode afterwards.
DisplayPathPlan plan_display_path_activation(
    const std::vector<DisplayPathState>& paths,
    bool activate_inactive_virtuals);

}  // namespace deskmate::windows
