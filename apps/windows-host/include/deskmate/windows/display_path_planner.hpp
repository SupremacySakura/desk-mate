#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace deskmate::windows {

// DisplayConfig uses 0xFFFFFFFF to mean "no mode index supplied"; the driver
// then picks a mode from the database (with SDC_ALLOW_CHANGES).
inline constexpr std::uint32_t kDisplayPathModeIndexInvalid = 0xFFFFFFFFU;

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

struct DisplaySourceModeSnapshot {
  bool valid{false};
  std::uint32_t width{};
  std::uint32_t height{};
  std::int32_t pos_x{};
  std::int32_t pos_y{};
  bool is_primary{false};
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
