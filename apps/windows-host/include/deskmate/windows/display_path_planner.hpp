#pragma once

#include <cstdint>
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
};

struct DisplayPathPlan {
  bool changed{};
  std::vector<DisplayPathState> paths;
  std::vector<std::string> log;
};

// Plans an incremental DisplayConfig path activation:
//  * every currently active path stays active (and keeps its source id);
//  * inactive physical panels are never touched, so a laptop lid panel that the
//    user disabled via "Second screen only" stays disabled;
//  * inactive *virtual* targets are activated only when
//    `activate_inactive_virtuals` is set and the target is available;
//  * cloned active paths (two paths sharing adapter + source id) are split by
//    handing the secondary/virtual path a free source id on the same adapter.
// Newly activated or re-assigned paths get invalid mode indices so the caller
// can let Windows pick a mode, then apply the exact mode afterwards.
DisplayPathPlan plan_display_path_activation(
    const std::vector<DisplayPathState>& paths,
    bool activate_inactive_virtuals);

}  // namespace deskmate::windows
