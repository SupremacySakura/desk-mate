#include "deskmate/windows/display_topology.hpp"
#include "deskmate_desktop_core.h"

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

namespace deskmate::windows {
namespace {

std::string effective_anchor_key(const TopologyDisplayItem& item) {
  if (item.is_primary) {
    return "primary";
  }
  if (!item.anchor_key.empty()) {
    return item.anchor_key;
  }
  if (!item.device_name.empty()) {
    return "name:" + item.device_name;
  }
  return "id:" + std::to_string(item.id);
}

struct FfiTopologyItems {
  std::vector<std::string> keys;
  std::vector<DmTopologyItem> items;

  explicit FfiTopologyItems(const std::vector<TopologyDisplayItem>& src) {
    keys.reserve(src.size());
    items.reserve(src.size());
    for (const auto& d : src) {
      keys.push_back(effective_anchor_key(d));
    }
    for (std::size_t i = 0; i < src.size(); ++i) {
      const auto& d = src[i];
      items.push_back(DmTopologyItem{
          d.id,
          d.x,
          d.y,
          d.width,
          d.height,
          static_cast<std::uint8_t>(d.is_primary ? 1 : 0),
          static_cast<std::uint8_t>(d.is_virtual ? 1 : 0),
          static_cast<std::uint8_t>(d.is_deskmate_virtual ? 1 : 0),
          static_cast<std::uint8_t>(d.is_ghost_preview ? 1 : 0),
          reinterpret_cast<const std::uint8_t*>(keys[i].data()),
          keys[i].size(),
      });
    }
  }
};

void apply_positions(std::vector<TopologyDisplayItem>& items,
                     const std::vector<DmTopologyPos>& positions,
                     std::size_t count) {
  const std::size_t limit = std::min(items.size(), count);
  for (std::size_t i = 0; i < limit; ++i) {
    items[i].x = positions[i].x;
    items[i].y = positions[i].y;
  }
}

std::vector<TopologyGuideLine> convert_guides(
    const std::vector<DmTopologyGuideLine>& raw, std::size_t count) {
  std::vector<TopologyGuideLine> out;
  const std::size_t limit = std::min(raw.size(), count);
  out.reserve(limit);
  for (std::size_t i = 0; i < limit; ++i) {
    out.push_back(TopologyGuideLine{
        raw[i].is_horizontal != 0,
        raw[i].pos,
        raw[i].start,
        raw[i].end,
    });
  }
  return out;
}

DmSavedPlacement to_ffi_placement(const SavedDisplayPlacement& p) {
  DmSavedPlacement out{};
  const std::size_t n =
      std::min(p.anchor_key.size(), static_cast<std::size_t>(DM_TOPO_ANCHOR_KEY_MAX));
  if (n > 0) {
    std::memcpy(out.anchor_key, p.anchor_key.data(), n);
  }
  out.anchor_key_len = n;
  out.offset_x = p.offset_x;
  out.offset_y = p.offset_y;
  out.anchor_width = p.anchor_width;
  out.anchor_height = p.anchor_height;
  out.target_width = p.target_width;
  out.target_height = p.target_height;
  out.cardinal_fallback = p.cardinal_fallback;
  return out;
}

}  // namespace

void normalize_topology_primary_origin(
    std::vector<TopologyDisplayItem>& items) {
  const bool has_primary =
      std::any_of(items.begin(), items.end(),
                  [](const TopologyDisplayItem& d) { return d.is_primary; });
  if (!has_primary) {
    return;
  }
  const FfiTopologyItems ffi(items);
  std::vector<DmTopologyPos> pos(items.size());
  const std::size_t n = dm_topology_normalize_primary_origin(
      ffi.items.data(), ffi.items.size(), pos.data(), pos.size());
  apply_positions(items, pos, n);
}

void sort_topology_displays(std::vector<TopologyDisplayItem>& items,
                            double column_tolerance_px) {
  if (items.size() <= 1) {
    return;
  }
  const double tol = std::max(0.0, column_tolerance_px);

  std::vector<TopologyDisplayItem> primaries;
  std::vector<TopologyDisplayItem> secondaries;
  primaries.reserve(items.size());
  secondaries.reserve(items.size());
  for (auto& item : items) {
    if (item.is_primary) {
      primaries.push_back(std::move(item));
    } else {
      secondaries.push_back(std::move(item));
    }
  }

  auto strict_xy_id_less = [](const TopologyDisplayItem& a,
                              const TopologyDisplayItem& b) {
    if (a.x != b.x) return a.x < b.x;
    if (a.y != b.y) return a.y < b.y;
    return a.id < b.id;
  };

  std::sort(primaries.begin(), primaries.end(), strict_xy_id_less);

  std::vector<std::pair<std::size_t, TopologyDisplayItem>> bucketed;
  if (!secondaries.empty()) {
    std::sort(secondaries.begin(), secondaries.end(), strict_xy_id_less);
    bucketed.reserve(secondaries.size());
    std::size_t bucket = 0;
    double anchor_x = secondaries.front().x;
    for (std::size_t i = 0; i < secondaries.size(); ++i) {
      if (i > 0 && (secondaries[i].x - anchor_x) > tol) {
        ++bucket;
        anchor_x = secondaries[i].x;
      }
      bucketed.emplace_back(bucket, std::move(secondaries[i]));
    }
    std::sort(bucketed.begin(), bucketed.end(),
              [](const auto& a, const auto& b) {
                if (a.first != b.first) return a.first < b.first;
                if (a.second.y != b.second.y) return a.second.y < b.second.y;
                if (a.second.x != b.second.x) return a.second.x < b.second.x;
                return a.second.id < b.second.id;
              });
  }

  items.clear();
  for (auto& p : primaries) {
    items.push_back(std::move(p));
  }
  for (auto& [b, s] : bucketed) {
    (void)b;
    items.push_back(std::move(s));
  }
}

TopologyDragCommitSnapshot extract_topology_drag_commit(
    const TopologyInteractionState& state) {
  TopologyDragCommitSnapshot snapshot;
  if (!state.dragging || state.preview.empty()) {
    return snapshot;
  }
  if (!state.dragging_group &&
      state.drag_candidate_id == kGhostPreviewDisplayId) {
    const TopologyDisplayItem* primary = nullptr;
    const TopologyDisplayItem* ghost = nullptr;
    for (const auto& item : state.preview) {
      if (item.is_primary) {
        primary = &item;
      }
      if (item.id == kGhostPreviewDisplayId) {
        ghost = &item;
      }
    }
    if (primary != nullptr && ghost != nullptr) {
      const int code = infer_cardinal_position_code(*primary, *ghost);
      if (code >= 0 && code <= 3) {
        snapshot.kind = TopologyCommitKind::SetDefaultPosition;
        snapshot.default_position_code = code;
      }
    }
    return snapshot;
  }
  snapshot.layout_items.reserve(state.preview.size());
  for (const auto& item : state.preview) {
    if (item.is_ghost_preview) {
      continue;
    }
    snapshot.layout_items.push_back(item);
  }
  if (!snapshot.layout_items.empty()) {
    normalize_topology_primary_origin(snapshot.layout_items);
    snapshot.kind = TopologyCommitKind::ApplyLayout;
  }
  return snapshot;
}

void cancel_topology_interaction(TopologyInteractionState& state) {
  state.reset();
}

TopologyViewport compute_topology_viewport(
    const std::vector<TopologyDisplayItem>& displays, double canvas_width,
    double canvas_height, double padding) {
  const FfiTopologyItems ffi(displays);
  const DmTopologyViewport vp = dm_topology_compute_viewport(
      ffi.items.data(), ffi.items.size(), canvas_width, canvas_height, padding);
  return TopologyViewport{vp.scale, vp.origin_x, vp.origin_y, vp.offset_x,
                          vp.offset_y};
}

TopologySnapResult snap_dragged_display(
    const std::vector<TopologyDisplayItem>& displays, std::uint32_t dragged_id,
    double candidate_x, double candidate_y, double snap_tolerance) {
  std::vector<TopologyDisplayItem> result = displays;
  if (displays.empty()) {
    return {std::move(result), {}, false};
  }
  const FfiTopologyItems ffi(displays);
  std::vector<DmTopologyPos> pos(displays.size());
  std::vector<DmTopologyGuideLine> raw_guides(displays.size() * 6 + 4);
  std::size_t guides_len = 0;

  std::uint8_t is_swap = dm_topology_snap_dragged(
      ffi.items.data(), ffi.items.size(), dragged_id, candidate_x, candidate_y,
      snap_tolerance, pos.data(), pos.size(), raw_guides.data(),
      raw_guides.size(), &guides_len);
  if (guides_len > raw_guides.size()) {
    raw_guides.resize(guides_len);
    is_swap = dm_topology_snap_dragged(
        ffi.items.data(), ffi.items.size(), dragged_id, candidate_x,
        candidate_y, snap_tolerance, pos.data(), pos.size(), raw_guides.data(),
        raw_guides.size(), &guides_len);
  }
  apply_positions(result, pos, displays.size());
  return {std::move(result), convert_guides(raw_guides, guides_len),
          is_swap != 0};
}

TopologySnapResult snap_dragged_group(
    const std::vector<TopologyDisplayItem>& displays,
    const std::vector<std::uint32_t>& dragged_ids, double delta_x,
    double delta_y, double snap_tolerance) {
  std::vector<TopologyDisplayItem> result = displays;
  if (displays.empty() || dragged_ids.empty()) {
    return {std::move(result), {}, false};
  }
  const FfiTopologyItems ffi(displays);
  std::vector<DmTopologyPos> pos(displays.size());
  std::vector<DmTopologyGuideLine> raw_guides(displays.size() * 6 + 4);
  std::size_t guides_len = 0;

  std::uint8_t is_swap = dm_topology_snap_group(
      ffi.items.data(), ffi.items.size(), dragged_ids.data(),
      dragged_ids.size(), delta_x, delta_y, snap_tolerance, pos.data(),
      pos.size(), raw_guides.data(), raw_guides.size(), &guides_len);
  if (guides_len > raw_guides.size()) {
    raw_guides.resize(guides_len);
    is_swap = dm_topology_snap_group(
        ffi.items.data(), ffi.items.size(), dragged_ids.data(),
        dragged_ids.size(), delta_x, delta_y, snap_tolerance, pos.data(),
        pos.size(), raw_guides.data(), raw_guides.size(), &guides_len);
  }
  apply_positions(result, pos, displays.size());
  return {std::move(result), convert_guides(raw_guides, guides_len),
          is_swap != 0};
}

std::vector<TopologyDisplayItem> normalize_to_primary_origin(
    const std::vector<TopologyDisplayItem>& displays) {
  std::vector<TopologyDisplayItem> out = displays;
  if (out.empty()) {
    return out;
  }
  const FfiTopologyItems ffi(out);
  std::vector<DmTopologyPos> pos(out.size());
  const std::size_t n = dm_topology_normalize_primary_origin(
      ffi.items.data(), ffi.items.size(), pos.data(), pos.size());
  apply_positions(out, pos, n);
  return out;
}

int infer_cardinal_position_code(const TopologyDisplayItem& primary,
                                 const TopologyDisplayItem& target) {
  const DmTopologyItem p{
      primary.id,
      primary.x,
      primary.y,
      primary.width,
      primary.height,
      static_cast<std::uint8_t>(primary.is_primary ? 1 : 0),
      static_cast<std::uint8_t>(primary.is_virtual ? 1 : 0),
      static_cast<std::uint8_t>(primary.is_deskmate_virtual ? 1 : 0),
      static_cast<std::uint8_t>(primary.is_ghost_preview ? 1 : 0),
      nullptr,
      0,
  };
  const DmTopologyItem t{
      target.id,
      target.x,
      target.y,
      target.width,
      target.height,
      static_cast<std::uint8_t>(target.is_primary ? 1 : 0),
      static_cast<std::uint8_t>(target.is_virtual ? 1 : 0),
      static_cast<std::uint8_t>(target.is_deskmate_virtual ? 1 : 0),
      static_cast<std::uint8_t>(target.is_ghost_preview ? 1 : 0),
      nullptr,
      0,
  };
  return dm_topology_infer_cardinal(p, t);
}

std::string make_monitor_anchor_key(bool is_primary, std::uint32_t adapter_low,
                                    std::int32_t adapter_high,
                                    std::uint32_t target_id,
                                    const std::string& device_name) {
  if (is_primary) {
    return "primary";
  }
  if (adapter_low != 0 || adapter_high != 0 || target_id != 0) {
    return "ccd:" + std::to_string(adapter_low) + ":" +
           std::to_string(adapter_high) + ":" + std::to_string(target_id);
  }
  return "name:" + device_name;
}

std::optional<SavedDisplayPlacement> capture_display_placement(
    const std::vector<TopologyDisplayItem>& displays, std::uint32_t target_id) {
  if (displays.empty()) {
    return std::nullopt;
  }
  const FfiTopologyItems ffi(displays);
  DmSavedPlacement raw{};
  if (dm_topology_capture_placement(ffi.items.data(), ffi.items.size(),
                                    target_id, &raw) == 0) {
    return std::nullopt;
  }
  SavedDisplayPlacement out;
  const std::size_t key_len = std::min(
      raw.anchor_key_len, static_cast<std::size_t>(DM_TOPO_ANCHOR_KEY_MAX));
  out.anchor_key.assign(reinterpret_cast<const char*>(raw.anchor_key), key_len);
  out.offset_x = raw.offset_x;
  out.offset_y = raw.offset_y;
  out.anchor_width = raw.anchor_width;
  out.anchor_height = raw.anchor_height;
  out.target_width = raw.target_width;
  out.target_height = raw.target_height;
  out.cardinal_fallback = raw.cardinal_fallback;
  return out;
}

std::vector<ResolvedVirtualPlacement> resolve_virtual_placements(
    const std::vector<TopologyDisplayItem>& fixed_displays,
    const std::vector<VirtualPlacementRequest>& requests) {
  std::vector<ResolvedVirtualPlacement> resolved;
  if (requests.empty()) {
    return resolved;
  }
  const FfiTopologyItems ffi_fixed(fixed_displays);
  std::vector<DmPlacementRequest> ffi_reqs;
  ffi_reqs.reserve(requests.size());
  for (const auto& req : requests) {
    DmPlacementRequest r{};
    r.id = req.display_id;
    r.width = req.width;
    r.height = req.height;
    r.fallback_cardinal = req.cardinal_position;
    if (req.saved_placement.has_value()) {
      r.has_saved_placement = 1;
      r.saved_placement = to_ffi_placement(*req.saved_placement);
    }
    ffi_reqs.push_back(r);
  }

  std::vector<DmTopologyPos> pos(requests.size());
  const std::size_t n = dm_topology_resolve_virtual_placements(
      ffi_fixed.items.data(), ffi_fixed.items.size(), ffi_reqs.data(),
      ffi_reqs.size(), pos.data(), pos.size());
  resolved.reserve(n);
  for (std::size_t i = 0; i < n && i < pos.size(); ++i) {
    const VirtualPlacementRequest* matched = nullptr;
    for (const auto& req : requests) {
      if (req.display_id == pos[i].id) {
        matched = &req;
        break;
      }
    }
    if (matched == nullptr) {
      continue;
    }
    resolved.push_back(ResolvedVirtualPlacement{
        matched->display_id, matched->handle, matched->device_name, pos[i].x,
        pos[i].y, matched->width, matched->height});
  }
  return resolved;
}

}  // namespace deskmate::windows