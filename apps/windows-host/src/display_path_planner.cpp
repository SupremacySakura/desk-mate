#include "deskmate/windows/display_path_planner.hpp"

#include <algorithm>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace deskmate::windows {
namespace {

std::string adapter_text(const DisplayPathAddress& address) {
  return std::to_string(address.adapter_low) + ":" +
         std::to_string(address.adapter_high);
}

std::string source_adapter_text(const DisplayPathState& path) {
  return std::to_string(path.source_adapter_low) + ":" +
         std::to_string(path.source_adapter_high);
}

using SourceIdSet = std::unordered_set<std::uint32_t>;

std::uint32_t allocate_source_id(SourceIdSet& used) {
  for (std::uint32_t id = 0;; ++id) {
    if (used.insert(id).second) {
      return id;
    }
  }
}

}  // namespace

DisplayPathPlan plan_display_path_activation(
    const std::vector<DisplayPathState>& paths,
    bool activate_inactive_virtuals) {
  DisplayPathPlan plan;
  plan.paths = paths;

  std::size_t active_count = 0;
  for (const auto& path : paths) {
    if (path.active) {
      ++active_count;
    }
  }
  plan.log.push_back("活动显示路径 " + std::to_string(active_count) + " 条");

  // Split clones first: several active paths may share one (adapter, source id)
  // pair after Windows decides to mirror a freshly attached display. Keep the
  // first physical path as the source owner and move every other path onto its
  // own source so the desktop becomes an extension instead of a mirror.
  std::unordered_map<std::string, std::vector<std::size_t>> groups;
  for (std::size_t i = 0; i < plan.paths.size(); ++i) {
    const auto& path = plan.paths[i];
    if (!path.active) {
      continue;
    }
    groups[source_adapter_text(path) + "|" + std::to_string(path.source_id)]
        .push_back(i);
  }

  for (auto& [key, members] : groups) {
    (void)key;
    if (members.size() < 2) {
      continue;
    }
    std::size_t keeper = members.front();
    for (std::size_t member : members) {
      if (plan.paths[member].kind == DisplayPathKind::Physical) {
        keeper = member;
        break;
      }
    }
    SourceIdSet used;
    for (const auto& path : plan.paths) {
      if (path.active && source_adapter_text(path) ==
                            source_adapter_text(plan.paths[keeper])) {
        used.insert(path.source_id);
      }
    }
    for (std::size_t member : members) {
      if (member == keeper) {
        continue;
      }
      auto& path = plan.paths[member];
      const std::uint32_t previous = path.source_id;
      path.source_id = allocate_source_id(used);
      path.source_mode_index = kDisplayPathModeIndexInvalid;
      path.target_mode_index = kDisplayPathModeIndexInvalid;
      plan.changed = true;
      plan.log.push_back(
          "拆分复制路径 target=" + std::to_string(path.address.target_id) +
          " adapter=" + adapter_text(path.address) + " source " +
          std::to_string(previous) + " -> " + std::to_string(path.source_id));
    }
  }

  if (!activate_inactive_virtuals) {
    return plan;
  }

  // QDC_ALL_PATHS returns the Cartesian product of (sourceId x targetId), so a
  // single virtual target appears multiple times (including inactive rows for a
  // target that is already active on another source). Track active targets so
  // each inactive virtual target is activated at most once.
  std::unordered_set<std::string> active_targets;
  for (const auto& path : plan.paths) {
    if (path.active) {
      active_targets.insert(adapter_text(path.address) + "|" +
                            std::to_string(path.address.target_id));
    }
  }

  // Activate only inactive virtual targets. Inactive physical panels (for
  // example the laptop panel the user turned off with "Second screen only")
  // are left exactly as they are.
  for (auto& path : plan.paths) {
    if (path.active || !path.target_available ||
        path.kind != DisplayPathKind::Virtual) {
      continue;
    }
    const std::string target_key = adapter_text(path.address) + "|" +
                                   std::to_string(path.address.target_id);
    if (active_targets.count(target_key) != 0) {
      continue;
    }
    // QDC_ALL_PATHS reports garbage source ids/adapters for inactive paths.
    // The new path must be created on the adapter that owns its target.
    path.source_adapter_low = path.address.adapter_low;
    path.source_adapter_high = path.address.adapter_high;
    SourceIdSet used;
    for (const auto& other : plan.paths) {
      if (other.active &&
          other.source_adapter_low == path.source_adapter_low &&
          other.source_adapter_high == path.source_adapter_high) {
        used.insert(other.source_id);
      }
    }
    if (used.count(path.source_id) != 0) {
      const std::uint32_t previous = path.source_id;
      path.source_id = allocate_source_id(used);
      plan.log.push_back("虚拟屏 source id " + std::to_string(previous) +
                         " 已被占用，改用 " +
                         std::to_string(path.source_id));
    }
    path.active = true;
    path.source_mode_index = kDisplayPathModeIndexInvalid;
    path.target_mode_index = kDisplayPathModeIndexInvalid;
    active_targets.insert(target_key);
    plan.changed = true;
    plan.log.push_back("激活虚拟屏目标 target=" +
                       std::to_string(path.address.target_id) + " adapter=" +
                       adapter_text(path.address) + " source=" +
                       std::to_string(path.source_id));
  }

  return plan;
}

}  // namespace deskmate::windows
