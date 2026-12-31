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

std::string target_key_for(const DisplayPathAddress& address) {
  return adapter_text(address) + "|" + std::to_string(address.target_id);
}

std::string source_adapter_text(const DisplayPathState& path) {
  return std::to_string(path.source_adapter_low) + ":" +
         std::to_string(path.source_adapter_high);
}

const char* path_kind_text(DisplayPathKind kind) noexcept {
  switch (kind) {
    case DisplayPathKind::Physical:
      return "physical";
    case DisplayPathKind::Virtual:
      return "virtual";
    case DisplayPathKind::Unknown:
    default:
      return "unknown";
  }
}

int rotation_degrees(CcdRotation rotation) noexcept {
  switch (rotation) {
    case CcdRotation::Rotate90:
      return 90;
    case CcdRotation::Rotate180:
      return 180;
    case CcdRotation::Rotate270:
      return 270;
    case CcdRotation::Identity:
    default:
      return 0;
  }
}

std::uint32_t rounded_refresh_hz(std::uint32_t num,
                                 std::uint32_t den) noexcept {
  const std::uint64_t n = static_cast<std::uint64_t>(num);
  const std::uint64_t d = static_cast<std::uint64_t>(den);
  return static_cast<std::uint32_t>((n * 2ULL + d) / (2ULL * d));
}

void append_resolution_and_refresh(std::string& out,
                                   const DisplaySourceModeSnapshot& mode) {
  out += std::to_string(mode.width) + "x" + std::to_string(mode.height);
  if (mode.refresh_num > 0 && mode.refresh_den > 0) {
    out += "@" +
           std::to_string(
               rounded_refresh_hz(mode.refresh_num, mode.refresh_den)) +
           "Hz";
  }
}

using SourceIdSet = std::unordered_set<std::uint32_t>;

std::uint32_t allocate_source_id(SourceIdSet& used) {
  for (std::uint32_t id = 0;; ++id) {
    if (used.insert(id).second) {
      return id;
    }
  }
}

std::unordered_set<std::string> make_target_key_set(
    const std::vector<DisplayPathAddress>& list) {
  std::unordered_set<std::string> out;
  out.reserve(list.size());
  for (const auto& addr : list) {
    out.insert(target_key_for(addr));
  }
  return out;
}

void push_unique_address(std::vector<DisplayPathAddress>& vec,
                         std::unordered_set<std::string>& seen,
                         const DisplayPathAddress& addr) {
  if (seen.insert(target_key_for(addr)).second) {
    vec.push_back(addr);
  }
}

}  // namespace

DisplayPathSnapshot build_display_path_snapshot(
    const std::vector<DisplayPathState>& paths) {
  DisplayPathSnapshot snap;
  snap.valid = true;
  std::unordered_set<std::string> seen_known;
  std::unordered_set<std::string> seen_avail;
  std::unordered_set<std::string> seen_active;

  for (const auto& path : paths) {
    push_unique_address(snap.known_targets, seen_known, path.address);
    if (path.target_available) {
      push_unique_address(snap.known_available_targets, seen_avail,
                          path.address);
    }
    if (path.active) {
      push_unique_address(snap.active_targets, seen_active, path.address);
      if (path.kind == DisplayPathKind::Physical) {
        snap.active_physical_bindings.push_back(DisplayPathSourceBinding{
            path.address, path.source_adapter_low, path.source_adapter_high,
            path.source_id, path.kind, path.source_mode});
      }
    }
  }

  std::unordered_set<std::string> seen_inactive_phys;
  for (const auto& path : paths) {
    if (path.kind != DisplayPathKind::Physical || !path.target_available) {
      continue;
    }
    const std::string key = target_key_for(path.address);
    if (seen_active.count(key) == 0 && seen_inactive_phys.insert(key).second) {
      snap.inactive_physical_targets.push_back(path.address);
    }
  }
  return snap;
}

std::vector<DisplayPathAddress> find_new_virtual_targets(
    const DisplayPathSnapshot& before,
    const std::vector<DisplayPathState>& after) {
  if (!before.valid) {
    return {};
  }
  const auto before_avail = make_target_key_set(before.known_available_targets);
  std::vector<DisplayPathAddress> added;
  std::unordered_set<std::string> seen;
  for (const auto& path : after) {
    if (path.kind != DisplayPathKind::Virtual || !path.target_available) {
      continue;
    }
    const std::string key = target_key_for(path.address);
    if (before_avail.count(key) == 0 && seen.insert(key).second) {
      added.push_back(path.address);
    }
  }
  return added;
}

DisplayPathTargetResolution resolve_new_virtual_target(
    const DisplayPathSnapshot& before,
    const std::vector<DisplayPathState>& after) {
  DisplayPathTargetResolution result;
  if (!before.valid) {
    result.reason = "snapshot_invalid";
    return result;
  }
  const auto added = find_new_virtual_targets(before, after);
  if (added.empty()) {
    result.reason = "none";
    return result;
  }
  if (added.size() > 1U) {
    result.ambiguous = true;
    result.reason = "ambiguous_new_virtual_targets";
    return result;
  }
  result.target = added.front();
  result.reason = "unique_new_virtual";
  return result;
}

std::optional<DisplayPathAddress> resolve_migrated_virtual_target_after_apply(
    const DisplayPathSnapshot& before,
    const std::vector<DisplayPathState>& pre_apply,
    const std::vector<DisplayPathState>& after,
    const DisplayPathAddress& previous_target) {
  if (!before.valid || previous_target.target_id == 0) {
    return std::nullopt;
  }
  const std::string prev_key = target_key_for(previous_target);
  bool prev_existed_pre_apply = false;
  std::unordered_set<std::string> pre_existing_active =
      make_target_key_set(before.active_targets);
  for (const auto& path : pre_apply) {
    const std::string tkey = target_key_for(path.address);
    if (tkey == prev_key && path.kind == DisplayPathKind::Virtual &&
        (path.active || path.target_available)) {
      prev_existed_pre_apply = true;
    } else if (path.active) {
      pre_existing_active.insert(tkey);
    }
  }
  if (!prev_existed_pre_apply) {
    return std::nullopt;
  }

  std::unordered_map<std::string, std::size_t> source_group_counts;
  std::unordered_map<std::string, std::size_t> active_target_counts;
  for (const auto& path : after) {
    if (!path.active) {
      continue;
    }
    const std::string tkey = target_key_for(path.address);
    if (tkey == prev_key) {
      // Previous target is still active; no migration occurred.
      return std::nullopt;
    }
    ++active_target_counts[tkey];
    ++source_group_counts[source_adapter_text(path) + "|" +
                          std::to_string(path.source_id)];
  }

  std::optional<DisplayPathAddress> migrated;
  std::unordered_set<std::string> seen_candidates;
  for (const auto& path : after) {
    if (!path.active || path.kind != DisplayPathKind::Virtual) {
      continue;
    }
    const std::string tkey = target_key_for(path.address);
    if (pre_existing_active.count(tkey) != 0) {
      continue;
    }
    if (!seen_candidates.insert(tkey).second) {
      continue;
    }
    if (active_target_counts[tkey] != 1U) {
      return std::nullopt;
    }
    const std::string src_key =
        source_adapter_text(path) + "|" + std::to_string(path.source_id);
    if (source_group_counts[src_key] != 1U) {
      continue;
    }
    if (migrated.has_value()) {
      // Ambiguous: more than one newly active independent virtual target.
      return std::nullopt;
    }
    migrated = path.address;
  }
  return migrated;
}

DisplayTopologyVerification verify_extended_topology_result(
    const DisplayPathSnapshot& before,
    const std::vector<DisplayPathState>& after,
    const DisplayPathAddress& target) {
  DisplayTopologyVerification result;
  if (!before.valid) {
    result.reason = "snapshot_invalid";
    return result;
  }
  if (target.target_id == 0) {
    result.reason = "target_invalid";
    return result;
  }
  const std::string wanted_key = target_key_for(target);
  const DisplayPathState* found_target = nullptr;
  std::size_t active_matches = 0;
  std::unordered_map<std::string, std::size_t> source_group_counts;
  std::unordered_map<std::string, const DisplayPathState*> after_active_phys;

  for (const auto& path : after) {
    if (!path.active) {
      continue;
    }
    const std::string tkey = target_key_for(path.address);
    ++source_group_counts[source_adapter_text(path) + "|" +
                          std::to_string(path.source_id)];
    if (path.kind == DisplayPathKind::Physical) {
      if (after_active_phys.count(tkey) != 0) {
        result.reason = "physical_target_duplicated:" + tkey;
        return result;
      }
      after_active_phys.emplace(tkey, &path);
    }
    if (tkey == wanted_key) {
      found_target = &path;
      ++active_matches;
    }
  }

  if (active_matches == 0 || found_target == nullptr) {
    result.reason = "target_not_active";
    return result;
  }
  if (active_matches > 1U) {
    result.reason = "target_duplicated";
    return result;
  }
  if (found_target->kind != DisplayPathKind::Virtual) {
    result.reason = "target_not_virtual";
    return result;
  }
  const std::string target_src_key =
      source_adapter_text(*found_target) + "|" +
      std::to_string(found_target->source_id);
  if (source_group_counts[target_src_key] > 1U) {
    result.reason = "target_still_cloned";
    return result;
  }

  // 1. Active physical target set must match pre-ADD exactly: no protected
  //    physical display may vanish, and no previously inactive/unknown physical
  //    display (e.g. a closed laptop panel) may unexpectedly wake up.
  std::unordered_map<std::string, const DisplayPathSourceBinding*>
      before_active_phys;
  before_active_phys.reserve(before.active_physical_bindings.size());
  for (const auto& binding : before.active_physical_bindings) {
    const std::string bkey = target_key_for(binding.address);
    before_active_phys.emplace(bkey, &binding);
    if (after_active_phys.count(bkey) == 0) {
      result.reason = "protected_physical_missing:" + bkey;
      return result;
    }
  }
  const auto before_inactive_phys =
      make_target_key_set(before.inactive_physical_targets);
  for (const auto& [akey, astate] : after_active_phys) {
    (void)astate;
    if (before_active_phys.count(akey) == 0) {
      result.reason =
          before_inactive_phys.count(akey) != 0
              ? ("unexpected_physical_activated(was_inactive):" + akey)
              : ("unexpected_physical_activated:" + akey);
      return result;
    }
  }

  // 2. Compare physical clone-group equivalence classes rather than raw source
  //    IDs, so source renumbering does not cause false positives while split or
  //    merged physical clone groups are always detected.
  auto same_source_binding = [](const DisplayPathSourceBinding& a,
                                const DisplayPathSourceBinding& b) {
    return a.source_adapter_low == b.source_adapter_low &&
           a.source_adapter_high == b.source_adapter_high &&
           a.source_id == b.source_id;
  };
  auto same_source_state = [](const DisplayPathState& a,
                              const DisplayPathState& b) {
    return a.source_adapter_low == b.source_adapter_low &&
           a.source_adapter_high == b.source_adapter_high &&
           a.source_id == b.source_id;
  };
  for (std::size_t i = 0; i < before.active_physical_bindings.size(); ++i) {
    const auto& bi = before.active_physical_bindings[i];
    const std::string ki = target_key_for(bi.address);
    const auto* ai = after_active_phys.at(ki);
    for (std::size_t j = i + 1; j < before.active_physical_bindings.size();
         ++j) {
      const auto& bj = before.active_physical_bindings[j];
      const std::string kj = target_key_for(bj.address);
      const auto* aj = after_active_phys.at(kj);
      const bool shared_before = same_source_binding(bi, bj);
      const bool shared_after = same_source_state(*ai, *aj);
      if (shared_before && !shared_after) {
        result.reason = "physical_clone_group_split:" + ki + "," + kj;
        return result;
      }
      if (!shared_before && shared_after) {
        result.reason = "physical_clone_group_merged:" + ki + "," + kj;
        return result;
      }
    }
  }

  // 3. Verify physical primary designation, desktop coordinates, and actual
  //    source mode dimensions when resolved mode snapshots are available.
  //    Mode table indices are never compared across queries. Check primary and
  //    position across all physical displays before flagging mode-only changes
  //    so `only_physical_mode_changed` guarantees layout integrity.
  for (const auto& binding : before.active_physical_bindings) {
    const std::string bkey = target_key_for(binding.address);
    const auto& bm = binding.source_mode;
    const auto& am = after_active_phys.at(bkey)->source_mode;
    if (!bm.valid || !am.valid) {
      continue;
    }
    if (bm.is_primary != am.is_primary) {
      result.reason = "physical_primary_changed:" + bkey;
      return result;
    }
  }
  for (const auto& binding : before.active_physical_bindings) {
    const std::string bkey = target_key_for(binding.address);
    const auto& bm = binding.source_mode;
    const auto& am = after_active_phys.at(bkey)->source_mode;
    if (!bm.valid || !am.valid) {
      continue;
    }
    if (bm.pos_x != am.pos_x || bm.pos_y != am.pos_y) {
      result.reason = "physical_position_changed:" + bkey;
      return result;
    }
  }
  for (const auto& binding : before.active_physical_bindings) {
    const std::string bkey = target_key_for(binding.address);
    const auto& bm = binding.source_mode;
    const auto& am = after_active_phys.at(bkey)->source_mode;
    if (!bm.valid || !am.valid) {
      continue;
    }
    if (bm.width != am.width || bm.height != am.height) {
      result.changed_physical_targets.push_back(binding.address);
    }
  }
  if (!result.changed_physical_targets.empty()) {
    result.only_physical_mode_changed = true;
    result.reason = "physical_mode_changed:" +
                    target_key_for(result.changed_physical_targets.front());
    return result;
  }

  result.ok = true;
  result.reason = "ok";
  return result;
}

std::string format_display_config_snapshot(
    std::string_view stage, const std::vector<DisplayPathState>& paths) {
  std::size_t active_count = 0;
  for (const auto& path : paths) {
    if (path.active) {
      ++active_count;
    }
  }
  std::string out = "[display] stage=";
  out.append(stage);
  out += " active=" + std::to_string(active_count);
  for (const auto& path : paths) {
    if (!path.active) {
      continue;
    }
    out += " | ";
    out += path_kind_text(path.kind);
    out += " " + std::to_string(path.address.adapter_low) + ":" +
           std::to_string(path.address.adapter_high) + "/" +
           std::to_string(path.address.target_id);
    out += " src=" + std::to_string(path.source_adapter_low) + ":" +
           std::to_string(path.source_adapter_high) + "/s" +
           std::to_string(path.source_id);
    out += " sm=" + std::to_string(path.source_mode_index) +
           " tm=" + std::to_string(path.target_mode_index);
    if (path.source_mode.valid) {
      out += " ";
      append_resolution_and_refresh(out, path.source_mode);
      out += " pos=(" + std::to_string(path.source_mode.pos_x) + "," +
             std::to_string(path.source_mode.pos_y) + ")";
      out += " rot=" +
             std::to_string(rotation_degrees(path.source_mode.rotation));
      out += path.source_mode.is_primary ? " primary=1" : " primary=0";
    }
  }
  return out;
}

std::string format_physical_mode_change_detail(
    const DisplayPathSnapshot& before,
    const std::vector<DisplayPathState>& after) {
  if (!before.valid) {
    return {};
  }
  std::unordered_map<std::string, const DisplayPathState*> after_active_phys;
  std::unordered_map<std::string, std::size_t> after_phys_counts;
  for (const auto& path : after) {
    if (!path.active || path.kind != DisplayPathKind::Physical) {
      continue;
    }
    const std::string key = target_key_for(path.address);
    ++after_phys_counts[key];
    after_active_phys[key] = &path;
  }

  std::string out;
  for (const auto& binding : before.active_physical_bindings) {
    if (!binding.source_mode.valid) {
      continue;
    }
    const std::string key = target_key_for(binding.address);
    if (after_phys_counts[key] != 1U) {
      continue;
    }
    const auto* after_path = after_active_phys.at(key);
    if (!after_path->source_mode.valid) {
      continue;
    }
    const auto& bm = binding.source_mode;
    const auto& am = after_path->source_mode;
    if (bm.width == am.width && bm.height == am.height) {
      continue;
    }
    if (!out.empty()) {
      out.push_back('\n');
    }
    out += "[display] physical_mode_changed target=" + key + " before=";
    append_resolution_and_refresh(out, bm);
    out += " pos=(" + std::to_string(bm.pos_x) + "," +
           std::to_string(bm.pos_y) + ") after=";
    append_resolution_and_refresh(out, am);
    out += " pos=(" + std::to_string(am.pos_x) + "," +
           std::to_string(am.pos_y) + ")";
  }
  return out;
}

PhysicalModeRecoveryPlan plan_physical_mode_safe_recovery(
    const DisplayPathSnapshot& before,
    const std::vector<DisplayPathState>& current,
    const DisplayPathAddress& virtual_target) {
  PhysicalModeRecoveryPlan plan;
  if (!before.valid) {
    plan.reason = "snapshot_invalid";
    return plan;
  }
  if (virtual_target.target_id == 0) {
    plan.reason = "target_invalid";
    return plan;
  }
  if (has_concurrent_physical_topology_change(before, current)) {
    plan.reason = "concurrent_physical_topology_change";
    return plan;
  }
  const auto verify =
      verify_extended_topology_result(before, current, virtual_target);
  if (verify.ok) {
    plan.reason = "already_ok";
    return plan;
  }
  if (!verify.only_physical_mode_changed) {
    plan.reason = verify.reason;
    return plan;
  }

  std::unordered_map<std::string, const DisplayPathSourceBinding*>
      before_bindings;
  before_bindings.reserve(before.active_physical_bindings.size());
  for (const auto& binding : before.active_physical_bindings) {
    before_bindings[target_key_for(binding.address)] = &binding;
  }

  std::unordered_set<std::uint32_t> virtual_source_mode_indices;
  std::unordered_set<std::string> virtual_source_keys;
  for (const auto& path : current) {
    if (!path.active || path.kind != DisplayPathKind::Virtual) {
      continue;
    }
    if (path.source_mode_index != kDisplayPathModeIndexInvalid) {
      virtual_source_mode_indices.insert(path.source_mode_index);
    }
    virtual_source_keys.insert(source_adapter_text(path) + "|" +
                               std::to_string(path.source_id));
  }

  std::unordered_map<std::uint32_t, std::size_t> planned_by_source_mode;
  for (const auto& addr : verify.changed_physical_targets) {
    const std::string key = target_key_for(addr);
    auto bit = before_bindings.find(key);
    if (bit == before_bindings.end() || !bit->second->source_mode.valid ||
        bit->second->source_mode.width == 0 ||
        bit->second->source_mode.height == 0) {
      plan.items.clear();
      plan.reason = "missing_before_physical_mode";
      return plan;
    }
    const auto& bm = bit->second->source_mode;

    const DisplayPathState* matched = nullptr;
    std::size_t match_count = 0;
    for (const auto& path : current) {
      if (!path.active || path.kind != DisplayPathKind::Physical) {
        continue;
      }
      if (path.address == addr) {
        matched = &path;
        ++match_count;
      }
    }
    if (match_count != 1U || matched == nullptr) {
      plan.items.clear();
      plan.reason = match_count == 0 ? "physical_target_not_active"
                                     : "physical_target_duplicated";
      return plan;
    }
    if (matched->source_mode_index == kDisplayPathModeIndexInvalid) {
      plan.items.clear();
      plan.reason = "missing_physical_source_mode_index";
      return plan;
    }

    const std::string phys_src_key =
        source_adapter_text(*matched) + "|" +
        std::to_string(matched->source_id);
    if (virtual_source_mode_indices.count(matched->source_mode_index) != 0 ||
        virtual_source_keys.count(phys_src_key) != 0) {
      plan.items.clear();
      plan.reason = "physical_mode_shared_with_virtual";
      return plan;
    }

    auto sit = planned_by_source_mode.find(matched->source_mode_index);
    if (sit != planned_by_source_mode.end()) {
      const auto& existing = plan.items[sit->second];
      if (existing.restore_width != bm.width ||
          existing.restore_height != bm.height ||
          existing.restore_pos_x != bm.pos_x ||
          existing.restore_pos_y != bm.pos_y) {
        plan.items.clear();
        plan.reason = "inconsistent_cloned_physical_mode";
        return plan;
      }
    } else {
      planned_by_source_mode.emplace(matched->source_mode_index,
                                     plan.items.size());
    }

    PhysicalModeRecoveryItem item;
    item.target = addr;
    item.source_mode_index = matched->source_mode_index;
    item.target_mode_index = matched->target_mode_index;
    item.restore_width = bm.width;
    item.restore_height = bm.height;
    item.restore_pos_x = bm.pos_x;
    item.restore_pos_y = bm.pos_y;
    item.restore_refresh_num = bm.refresh_num;
    item.restore_refresh_den = bm.refresh_den;
    item.restore_rotation = bm.rotation;
    plan.items.push_back(item);
  }

  plan.eligible = true;
  plan.reason = "safe_recovery_planned";
  return plan;
}

TopologySettleRecoveryResult run_topology_settle_and_recovery(
    const DisplayPathSnapshot& before,
    const std::vector<DisplayPathState>& initial_states,
    const DisplayPathAddress& virtual_target,
    const TopologySettleRecoveryOps& ops,
    const TopologySettleRecoveryPolicy& policy) {
  TopologySettleRecoveryResult result;
  auto last_verify =
      verify_extended_topology_result(before, initial_states, virtual_target);
  if (last_verify.ok) {
    result.ok = true;
    result.status = TopologySettleRecoveryStatus::VerifiedImmediate;
    result.reason = "ok";
    result.final_states = initial_states;
    return result;
  }
  if (has_concurrent_physical_topology_change(before, initial_states)) {
    result.status = TopologySettleRecoveryStatus::ConcurrentTopologyChange;
    result.reason = "concurrent_physical_topology_change";
    result.final_states = initial_states;
    return result;
  }
  if (!last_verify.only_physical_mode_changed) {
    result.status = TopologySettleRecoveryStatus::RejectedNonModeChange;
    result.reason = last_verify.reason;
    result.final_states = initial_states;
    return result;
  }

  std::vector<DisplayPathState> cur = initial_states;
  while (result.waited_ms < policy.max_settle_wait_ms && ops.query_paths) {
    const int step_ms = std::min(std::max(1, policy.poll_interval_ms),
                                 policy.max_settle_wait_ms - result.waited_ms);
    if (ops.sleep_ms) {
      ops.sleep_ms(step_ms);
    }
    result.waited_ms += step_ms;
    ++result.polls;
    cur = ops.query_paths();
    if (cur.empty()) {
      result.status = TopologySettleRecoveryStatus::VerifyQueryFailed;
      result.reason = "verify_query_empty";
      return result;
    }
    if (has_concurrent_physical_topology_change(before, cur)) {
      result.status = TopologySettleRecoveryStatus::ConcurrentTopologyChange;
      result.reason = "concurrent_physical_topology_change";
      result.final_states = std::move(cur);
      return result;
    }
    last_verify = verify_extended_topology_result(before, cur, virtual_target);
    if (last_verify.ok) {
      result.ok = true;
      result.status = TopologySettleRecoveryStatus::RecoveredBySettle;
      result.reason = "recovered_by_settle";
      result.final_states = std::move(cur);
      return result;
    }
    if (!last_verify.only_physical_mode_changed) {
      result.status = TopologySettleRecoveryStatus::RejectedNonModeChange;
      result.reason = last_verify.reason;
      result.final_states = std::move(cur);
      return result;
    }
  }

  if (policy.max_recovery_attempts <= 0 || !ops.apply_physical_recovery) {
    result.status = TopologySettleRecoveryStatus::RecoveryNotEligible;
    result.reason = last_verify.reason;
    result.detail = format_physical_mode_change_detail(before, cur);
    result.final_states = std::move(cur);
    return result;
  }

  const auto recovery_plan =
      plan_physical_mode_safe_recovery(before, cur, virtual_target);
  if (!recovery_plan.eligible) {
    result.status = TopologySettleRecoveryStatus::RecoveryNotEligible;
    result.reason = recovery_plan.reason;
    result.final_states = std::move(cur);
    return result;
  }

  std::string apply_detail;
  ++result.recovery_attempts;
  const bool apply_ok =
      ops.apply_physical_recovery(recovery_plan, apply_detail);
  if (!apply_ok) {
    result.status = TopologySettleRecoveryStatus::RecoveryApplyFailed;
    result.reason = "recovery_apply_failed";
    result.detail = apply_detail;
    result.final_states = std::move(cur);
    return result;
  }

  std::vector<DisplayPathState> post =
      ops.query_paths ? ops.query_paths() : cur;
  if (post.empty()) {
    result.status = TopologySettleRecoveryStatus::VerifyQueryFailed;
    result.reason = "post_recovery_query_empty";
    return result;
  }
  if (has_concurrent_physical_topology_change(before, post)) {
    result.status = TopologySettleRecoveryStatus::ConcurrentTopologyChange;
    result.reason = "concurrent_physical_topology_change";
    result.final_states = std::move(post);
    return result;
  }
  const auto post_verify =
      verify_extended_topology_result(before, post, virtual_target);
  if (post_verify.ok) {
    result.ok = true;
    result.status = TopologySettleRecoveryStatus::RecoveredBySafeRestore;
    result.reason = "recovered_by_safe_restore";
    result.detail = apply_detail;
    result.final_states = std::move(post);
    return result;
  }

  const std::string mode_detail =
      format_physical_mode_change_detail(before, post);
  result.status = TopologySettleRecoveryStatus::RecoveryVerifyFailed;
  result.reason = post_verify.reason;
  result.detail = apply_detail + (mode_detail.empty() ? "" : " " + mode_detail);
  result.final_states = std::move(post);
  return result;
}

bool is_topology_ensure_success(TopologyEnsureOutcome outcome) noexcept {
  return outcome == TopologyEnsureOutcome::NoChange ||
         outcome == TopologyEnsureOutcome::Applied;
}

bool is_deterministic_display_config_error(
    TopologyEnsureOutcome outcome, std::uint32_t win32_error) noexcept {
  if (outcome != TopologyEnsureOutcome::ValidateFailed &&
      outcome != TopologyEnsureOutcome::ApplyFailed) {
    return false;
  }
  return win32_error == 87U ||   // ERROR_INVALID_PARAMETER
         win32_error == 50U ||   // ERROR_NOT_SUPPORTED
         win32_error == 1610U;   // ERROR_BAD_CONFIGURATION
}

bool has_concurrent_physical_topology_change(
    const DisplayPathSnapshot& before,
    const std::vector<DisplayPathState>& current) {
  if (!before.valid) {
    return false;
  }
  std::unordered_set<std::string> current_available_phys;
  std::unordered_set<std::string> current_active_phys;
  for (const auto& path : current) {
    if (path.kind != DisplayPathKind::Physical) {
      continue;
    }
    const std::string key = target_key_for(path.address);
    if (path.target_available) {
      current_available_phys.insert(key);
    }
    if (path.active) {
      current_active_phys.insert(key);
    }
  }
  // A previously active physical display disappeared from available targets
  // (e.g. user unplugged an external monitor).
  for (const auto& binding : before.active_physical_bindings) {
    if (current_available_phys.count(target_key_for(binding.address)) == 0) {
      return true;
    }
  }
  // A brand-new physical display became active that was not even available
  // before ADD (user plugged in a physical monitor concurrently). Note that an
  // already-available closed laptop panel waking up is in
  // `before.known_available_targets`, so it is NOT treated as a concurrent
  // hotplug.
  const auto before_avail = make_target_key_set(before.known_available_targets);
  for (const auto& key : current_active_phys) {
    if (before_avail.count(key) == 0) {
      return true;
    }
  }
  return false;
}

DisplayPathSnapshot resample_physical_snapshot_baseline(
    const DisplayPathSnapshot& before,
    const std::vector<DisplayPathState>& current) {
  DisplayPathSnapshot resampled = build_display_path_snapshot(current);
  if (!before.valid) {
    return resampled;
  }
  // Keep only the pre-ADD virtual target inventory in known_targets and
  // known_available_targets so find_new_virtual_targets() still identifies
  // virtual targets added after the original pre-ADD snapshot.
  std::unordered_set<std::string> current_virtual_keys;
  for (const auto& p : current) {
    if (p.kind == DisplayPathKind::Virtual) {
      current_virtual_keys.insert(target_key_for(p.address));
    }
  }
  auto erase_current_virtuals = [&](std::vector<DisplayPathAddress>& list) {
    list.erase(std::remove_if(list.begin(), list.end(),
                              [&](const DisplayPathAddress& addr) {
                                return current_virtual_keys.count(
                                           target_key_for(addr)) != 0;
                              }),
               list.end());
  };
  erase_current_virtuals(resampled.known_targets);
  erase_current_virtuals(resampled.known_available_targets);
  auto known_seen = make_target_key_set(resampled.known_targets);
  for (const auto& addr : before.known_targets) {
    push_unique_address(resampled.known_targets, known_seen, addr);
  }
  auto avail_seen = make_target_key_set(resampled.known_available_targets);
  for (const auto& addr : before.known_available_targets) {
    push_unique_address(resampled.known_available_targets, avail_seen, addr);
  }
  return resampled;
}

std::string build_physical_topology_fingerprint(
    const std::vector<DisplayPathState>& paths) {
  std::vector<std::string> entries;
  for (const auto& path : paths) {
    if (!path.active || path.kind != DisplayPathKind::Physical) {
      continue;
    }
    entries.push_back(target_key_for(path.address) + "@" +
                      source_adapter_text(path) + ":" +
                      std::to_string(path.source_id));
  }
  std::sort(entries.begin(), entries.end());
  std::string fp;
  for (const auto& e : entries) {
    if (!fp.empty()) {
      fp.push_back(';');
    }
    fp += e;
  }
  return fp;
}

DisplayPathPlan plan_display_path_activation(
    const std::vector<DisplayPathState>& paths,
    const DisplayPathPlanOptions& options) {
  DisplayPathPlan plan;
  plan.paths = paths;

  const bool has_whitelist = !options.target_whitelist.empty();
  const auto whitelist_keys = make_target_key_set(options.target_whitelist);
  const auto protected_keys = make_target_key_set(options.protected_targets);
  const auto restore_inactive_keys =
      make_target_key_set(options.inactive_physical_to_restore);

  std::size_t active_count = 0;
  for (const auto& path : paths) {
    if (path.active) {
      ++active_count;
    }
  }
  plan.log.push_back("活动显示路径 " + std::to_string(active_count) + " 条");

  // Step A: Restore physical panels that were explicitly inactive before VDD
  // ADD and transiently cloned onto an unchanged protected physical display.
  // This runs independently of the virtual-target whitelist so cases where the
  // virtual target is already independent or still inactive still restore the
  // closed laptop panel.
  if (options.restore_transient_physicals && !restore_inactive_keys.empty()) {
    bool protected_phys_intact = false;
    std::unordered_set<std::string> protected_phys_source_keys;

    if (!options.protected_physical_bindings.empty()) {
      protected_phys_intact = true;
      for (const auto& binding : options.protected_physical_bindings) {
        const std::string bkey = target_key_for(binding.address);
        bool matched = false;
        for (const auto& path : plan.paths) {
          if (path.active && path.kind == DisplayPathKind::Physical &&
              target_key_for(path.address) == bkey &&
              path.source_adapter_low == binding.source_adapter_low &&
              path.source_adapter_high == binding.source_adapter_high &&
              path.source_id == binding.source_id) {
            matched = true;
            protected_phys_source_keys.insert(
                source_adapter_text(path) + "|" +
                std::to_string(path.source_id));
            break;
          }
        }
        if (!matched) {
          protected_phys_intact = false;
          break;
        }
      }
    }

    if (protected_phys_intact && !protected_phys_source_keys.empty()) {
      for (auto& path : plan.paths) {
        if (!path.active || path.kind != DisplayPathKind::Physical) {
          continue;
        }
        const std::string tkey = target_key_for(path.address);
        if (restore_inactive_keys.count(tkey) == 0) {
          continue;
        }
        const std::string skey =
            source_adapter_text(path) + "|" + std::to_string(path.source_id);
        if (protected_phys_source_keys.count(skey) == 0) {
          continue;
        }
        path.active = false;
        path.source_mode_index = kDisplayPathModeIndexInvalid;
        path.target_mode_index = kDisplayPathModeIndexInvalid;
        plan.changed = true;
        plan.log.push_back(
            "恢复添加前关闭的物理屏 target=" +
            std::to_string(path.address.target_id) +
            " adapter=" + adapter_text(path.address));
      }
    }
  }

  if (options.strict_target_whitelist && !has_whitelist) {
    plan.log.push_back("目标白名单缺失，已跳过虚拟屏路径修改");
    return plan;
  }

  // Step B: Group remaining active paths sharing (source adapter, source id)
  // and split only the allowed virtual target(s). Pre-existing physical-to-
  // physical clone groups stay completely intact even when reusing a virtual
  // display without a whitelist.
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

    bool group_has_virtual = false;
    bool group_has_whitelisted = false;
    for (std::size_t member : members) {
      const auto& p = plan.paths[member];
      const std::string tkey = target_key_for(p.address);
      if (p.kind == DisplayPathKind::Virtual) {
        group_has_virtual = true;
      }
      if (has_whitelist && whitelist_keys.count(tkey) != 0) {
        group_has_whitelisted = true;
      }
    }

    if (has_whitelist) {
      if (!group_has_whitelisted) {
        continue;
      }
    } else if (!group_has_virtual) {
      continue;
    }

    // Choose the source keeper independently of enumeration order:
    // protected physical > protected non-whitelisted > protected >
    // non-whitelisted physical > non-whitelisted virtual > whitelisted physical
    // > whitelisted virtual, breaking ties deterministically by target address.
    std::size_t keeper = members.front();
    int best_score = -1;
    auto address_less = [](const DisplayPathAddress& a,
                           const DisplayPathAddress& b) {
      if (a.adapter_high != b.adapter_high) {
        return a.adapter_high < b.adapter_high;
      }
      if (a.adapter_low != b.adapter_low) {
        return a.adapter_low < b.adapter_low;
      }
      return a.target_id < b.target_id;
    };
    for (std::size_t member : members) {
      const auto& p = plan.paths[member];
      const std::string tkey = target_key_for(p.address);
      const bool is_prot = protected_keys.count(tkey) != 0;
      const bool is_wl = has_whitelist && whitelist_keys.count(tkey) != 0;
      const bool is_phys = (p.kind == DisplayPathKind::Physical);
      int score = 0;
      if (is_prot && is_phys) {
        score = 6;
      } else if (is_prot && !is_wl) {
        score = 5;
      } else if (is_prot) {
        score = 4;
      } else if (!is_wl && is_phys) {
        score = 3;
      } else if (!is_wl) {
        score = 2;
      } else if (is_phys) {
        score = 1;
      }
      if (score > best_score ||
          (score == best_score &&
           address_less(p.address, plan.paths[keeper].address))) {
        best_score = score;
        keeper = member;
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
      const std::string tkey = target_key_for(path.address);

      if (has_whitelist) {
        if (whitelist_keys.count(tkey) == 0) {
          continue;
        }
      } else {
        // Without a whitelist (e.g. reusing an existing virtual display), only
        // detach virtual targets; never break a physical-physical clone pair.
        if (path.kind != DisplayPathKind::Virtual ||
            protected_keys.count(tkey) != 0) {
          continue;
        }
      }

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

  if (!options.activate_inactive_virtuals) {
    return plan;
  }

  // QDC_ALL_PATHS returns the Cartesian product of (sourceId x targetId), so
  // track targets rather than rows and activate each virtual target at most
  // once.
  std::unordered_set<std::string> active_targets;
  for (const auto& path : plan.paths) {
    if (path.active) {
      active_targets.insert(target_key_for(path.address));
    }
  }

  for (auto& path : plan.paths) {
    if (path.active || !path.target_available ||
        path.kind != DisplayPathKind::Virtual) {
      continue;
    }
    const std::string target_key = target_key_for(path.address);
    if (has_whitelist && whitelist_keys.count(target_key) == 0) {
      continue;
    }
    if (active_targets.count(target_key) != 0) {
      continue;
    }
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

DisplayPathPlan plan_display_path_activation(
    const std::vector<DisplayPathState>& paths,
    bool activate_inactive_virtuals) {
  DisplayPathPlanOptions options;
  options.activate_inactive_virtuals = activate_inactive_virtuals;
  return plan_display_path_activation(paths, options);
}

namespace {

bool ascii_iequals(const std::string& a, const std::string& b) {
  if (a.size() != b.size()) {
    return false;
  }
  for (std::size_t i = 0; i < a.size(); ++i) {
    unsigned char ca = static_cast<unsigned char>(a[i]);
    unsigned char cb = static_cast<unsigned char>(b[i]);
    if (ca >= 'A' && ca <= 'Z') {
      ca = static_cast<unsigned char>(ca - 'A' + 'a');
    }
    if (cb >= 'A' && cb <= 'Z') {
      cb = static_cast<unsigned char>(cb - 'A' + 'a');
    }
    if (ca != cb) {
      return false;
    }
  }
  return true;
}

std::string ccd_source_key(const CcdSourceIdentity& s) {
  return std::to_string(s.adapter_low) + ":" +
         std::to_string(s.adapter_high) + "|" + std::to_string(s.source_id);
}

}  // namespace

DisplayConfigTransactionResult run_display_config_transaction(
    const DisplayConfigApi& api, bool persist) {
  DisplayConfigTransactionResult result;
  if (!api.set_display_config) {
    result.stage = "validate";
    result.win32_error = 87U;  // ERROR_INVALID_PARAMETER
    return result;
  }
  result.validate_flags = kSdcValidateFlags;
  const std::int32_t validate_rc =
      api.set_display_config(result.validate_flags);
  if (validate_rc != 0) {
    result.stage = "validate";
    result.win32_error = static_cast<std::uint32_t>(validate_rc);
    return result;
  }
  result.apply_flags =
      persist ? kSdcApplyPersistFlags
              : (kSdcApply | kSdcUseSuppliedDisplayConfig | kSdcAllowChanges);
  const std::int32_t apply_rc = api.set_display_config(result.apply_flags);
  if (apply_rc != 0) {
    result.stage = "apply";
    result.win32_error = static_cast<std::uint32_t>(apply_rc);
    return result;
  }
  result.ok = true;
  return result;
}

DisplayConfigTransactionResult run_display_config_transaction_strict_first(
    const DisplayConfigApi& api, bool persist, bool allow_changes_fallback) {
  DisplayConfigTransactionResult result;
  if (!api.set_display_config) {
    result.stage = "validate";
    result.win32_error = 87U;  // ERROR_INVALID_PARAMETER
    return result;
  }

  // Step 1: Strict transaction without SDC_ALLOW_CHANGES.
  result.validate_flags = kSdcStrictValidateFlags;
  const std::int32_t strict_validate_rc =
      api.set_display_config(result.validate_flags);
  if (strict_validate_rc == 0) {
    result.apply_flags =
        persist ? kSdcStrictApplyPersistFlags : kSdcStrictApplyFlags;
    const std::int32_t strict_apply_rc =
        api.set_display_config(result.apply_flags);
    if (strict_apply_rc == 0) {
      result.ok = true;
      result.used_allow_changes = false;
      result.persisted = persist;
      return result;
    }
    result.strict_apply_error = static_cast<std::uint32_t>(strict_apply_rc);
  } else {
    result.strict_validate_error =
        static_cast<std::uint32_t>(strict_validate_rc);
  }

  if (!allow_changes_fallback) {
    if (result.strict_validate_error != 0) {
      result.stage = "validate";
      result.win32_error = result.strict_validate_error;
    } else {
      result.stage = "apply";
      result.win32_error = result.strict_apply_error;
    }
    return result;
  }

  // Step 2: Compat fallback allowing driver mode/layout adjustments.
  result.used_allow_changes = true;
  result.validate_flags = kSdcValidateFlags;
  const std::int32_t compat_validate_rc =
      api.set_display_config(result.validate_flags);
  if (compat_validate_rc != 0) {
    result.stage = "validate";
    result.win32_error = static_cast<std::uint32_t>(compat_validate_rc);
    return result;
  }
  result.apply_flags = persist ? kSdcApplyPersistFlags : kSdcApplyCompatFlags;
  const std::int32_t compat_apply_rc =
      api.set_display_config(result.apply_flags);
  if (compat_apply_rc != 0) {
    result.stage = "apply";
    result.win32_error = static_cast<std::uint32_t>(compat_apply_rc);
    return result;
  }
  result.ok = true;
  result.persisted = persist;
  return result;
}

CcdLayoutPlan plan_ccd_monitor_layout(
    const std::vector<CcdLayoutPathEntry>& active_paths,
    const std::vector<CcdLayoutRequest>& requests) {
  CcdLayoutPlan plan;
  plan.item_results.reserve(requests.size());
  if (requests.empty()) {
    plan.ok = true;
    return plan;
  }

  struct DesiredSourceState {
    CcdSourceIdentity source;
    std::uint32_t source_mode_index{kDisplayPathModeIndexInvalid};
    std::int32_t cur_x{};
    std::int32_t cur_y{};
    std::int32_t target_x{};
    std::int32_t target_y{};
  };
  std::unordered_map<std::string, DesiredSourceState> desired_by_source;
  bool any_failed = false;

  for (const auto& req : requests) {
    const CcdLayoutPathEntry* matched = nullptr;
    if (req.has_strict_virtual_target) {
      if (req.strict_virtual_target.target_id == 0) {
        any_failed = true;
        plan.item_results.push_back(CcdLayoutItemResult{
            req.device_name, req.handle, req.left, req.top,
            CcdLayoutItemStatus::ResolveFailed, "invalid_strict_target"});
        continue;
      }
      std::size_t matches = 0;
      for (const auto& entry : active_paths) {
        if (entry.active && entry.kind == DisplayPathKind::Virtual &&
            entry.target == req.strict_virtual_target) {
          matched = &entry;
          ++matches;
        }
      }
      if (matches != 1U || matched == nullptr) {
        any_failed = true;
        plan.item_results.push_back(CcdLayoutItemResult{
            req.device_name, req.handle, req.left, req.top,
            CcdLayoutItemStatus::ResolveFailed,
            matches > 1U ? "ambiguous_strict_target" : "target_not_active"});
        continue;
      }
    } else {
      if (req.device_name.empty()) {
        any_failed = true;
        plan.item_results.push_back(CcdLayoutItemResult{
            req.device_name, req.handle, req.left, req.top,
            CcdLayoutItemStatus::ResolveFailed, "missing_device_name"});
        continue;
      }
      for (const auto& entry : active_paths) {
        if (entry.active &&
            ascii_iequals(entry.source_device_name, req.device_name)) {
          matched = &entry;
          break;
        }
      }
      if (matched == nullptr) {
        any_failed = true;
        plan.item_results.push_back(CcdLayoutItemResult{
            req.device_name, req.handle, req.left, req.top,
            CcdLayoutItemStatus::ResolveFailed, "device_not_active"});
        continue;
      }
    }

    const std::string resolved_name = !req.device_name.empty()
                                          ? req.device_name
                                          : matched->source_device_name;
    if (!matched->has_source_mode ||
        matched->source_mode_index == kDisplayPathModeIndexInvalid) {
      any_failed = true;
      plan.item_results.push_back(CcdLayoutItemResult{
          resolved_name, req.handle, req.left, req.top,
          CcdLayoutItemStatus::ModeMissing, "missing_source_mode"});
      continue;
    }

    const std::string skey = ccd_source_key(matched->source);
    auto it = desired_by_source.find(skey);
    if (it != desired_by_source.end()) {
      if (it->second.target_x != req.left || it->second.target_y != req.top) {
        any_failed = true;
        plan.item_results.push_back(CcdLayoutItemResult{
            resolved_name, req.handle, req.left, req.top,
            CcdLayoutItemStatus::Conflict, "conflicting_shared_source_pos"});
        continue;
      }
      const bool unchanged =
          (it->second.cur_x == req.left && it->second.cur_y == req.top);
      plan.item_results.push_back(CcdLayoutItemResult{
          resolved_name, req.handle, req.left, req.top,
          unchanged ? CcdLayoutItemStatus::Unchanged
                    : CcdLayoutItemStatus::Staged,
          {}});
      continue;
    }

    desired_by_source.emplace(
        skey, DesiredSourceState{matched->source, matched->source_mode_index,
                                 matched->pos_x, matched->pos_y, req.left,
                                 req.top});
    const bool unchanged =
        (matched->pos_x == req.left && matched->pos_y == req.top);
    plan.item_results.push_back(CcdLayoutItemResult{
        resolved_name, req.handle, req.left, req.top,
        unchanged ? CcdLayoutItemStatus::Unchanged
                  : CcdLayoutItemStatus::Staged,
        {}});
    if (!unchanged) {
      plan.source_updates.push_back(CcdLayoutSourceUpdate{
          matched->source, matched->source_mode_index, req.left, req.top});
    }
  }

  if (any_failed) {
    plan.ok = false;
    plan.changed = false;
    plan.source_updates.clear();
    return plan;
  }
  plan.ok = true;
  plan.changed = !plan.source_updates.empty();
  return plan;
}

CcdModeChangePlan plan_ccd_virtual_display_mode(
    const std::vector<CcdModePathInfo>& active_paths,
    const DisplayPathAddress& target, int chosen_w, int chosen_h, int chosen_hz,
    bool want_portrait) {
  CcdModeChangePlan plan;
  if (target.target_id == 0 || chosen_w <= 0 || chosen_h <= 0 ||
      chosen_hz <= 0) {
    plan.reason = "invalid_arguments";
    return plan;
  }

  const CcdModePathInfo* matched = nullptr;
  std::size_t matched_idx = 0;
  std::size_t match_count = 0;
  for (std::size_t i = 0; i < active_paths.size(); ++i) {
    const auto& p = active_paths[i];
    if (!p.active) {
      continue;
    }
    if (p.target == target) {
      matched = &p;
      matched_idx = i;
      ++match_count;
    }
  }
  if (match_count == 0 || matched == nullptr) {
    plan.reason = "target_not_active";
    return plan;
  }
  if (match_count > 1U) {
    plan.reason = "ambiguous_target";
    return plan;
  }
  if (matched->kind == DisplayPathKind::Physical) {
    plan.rejected_physical = true;
    plan.reason = "physical_display_rejected";
    return plan;
  }
  if (matched->kind != DisplayPathKind::Virtual) {
    plan.reason = "target_not_virtual";
    return plan;
  }
  if (!matched->has_source_mode ||
      matched->source_mode_index == kDisplayPathModeIndexInvalid) {
    plan.reason = "missing_source_mode";
    return plan;
  }

  // Reject modifying a virtual path that shares its source mode index or
  // source identity with any other active path so physical/other displays are
  // never altered as a side effect.
  for (std::size_t i = 0; i < active_paths.size(); ++i) {
    if (i == matched_idx) {
      continue;
    }
    const auto& other = active_paths[i];
    if (!other.active) {
      continue;
    }
    if (other.source_mode_index != kDisplayPathModeIndexInvalid &&
        other.source_mode_index == matched->source_mode_index) {
      plan.ok = false;
      plan.rejected_shared_mode_index = true;
      plan.reason = (other.kind == DisplayPathKind::Physical)
                        ? "shared_source_mode_index_with_physical"
                        : "shared_source_mode_index";
      return plan;
    }
    if (matched->has_source_identity && other.has_source_identity &&
        other.source == matched->source) {
      plan.ok = false;
      plan.rejected_shared_source = true;
      plan.reason = (other.kind == DisplayPathKind::Physical)
                        ? "shared_source_with_physical"
                        : "shared_source_with_other_display";
      return plan;
    }
  }

  const std::uint32_t long_side =
      static_cast<std::uint32_t>(std::max(chosen_w, chosen_h));
  const std::uint32_t short_side =
      static_cast<std::uint32_t>(std::min(chosen_w, chosen_h));
  const std::uint32_t target_w = want_portrait ? short_side : long_side;
  const std::uint32_t target_h = want_portrait ? long_side : short_side;
  const CcdRotation target_rot =
      want_portrait ? CcdRotation::Rotate90 : CcdRotation::Identity;
  const std::uint32_t target_hz = static_cast<std::uint32_t>(chosen_hz);

  plan.ok = true;
  plan.path_index = matched_idx;
  plan.source_mode_index = matched->source_mode_index;
  plan.width = target_w;
  plan.height = target_h;
  plan.refresh_hz = target_hz;
  plan.rotation = target_rot;
  plan.new_target_mode_index = kDisplayPathModeIndexInvalid;

  const bool refresh_match =
      matched->cur_refresh_den > 0 &&
      static_cast<std::uint64_t>(matched->cur_refresh_num) ==
          static_cast<std::uint64_t>(target_hz) *
              static_cast<std::uint64_t>(matched->cur_refresh_den);
  if (matched->cur_width == target_w && matched->cur_height == target_h &&
      matched->cur_rotation == target_rot && refresh_match) {
    plan.changed = false;
    plan.reason = "unchanged";
    return plan;
  }
  plan.changed = true;
  plan.reason = "update";
  return plan;
}

}  // namespace deskmate::windows
