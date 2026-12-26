#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace deskmate::windows {

struct TopologyDisplayItem {
  std::uint32_t id{};
  std::uintptr_t handle{};
  std::string device_name;
  std::string anchor_key;
  int index_number{1};
  std::string name;
  double x{0.0};
  double y{0.0};
  double width{0.0};
  double height{0.0};
  int pixel_width{0};
  int pixel_height{0};
  int refresh_hz{60};
  bool is_primary{false};
  bool is_virtual{false};
  bool is_deskmate_virtual{false};
  bool is_ghost_preview{false};
  std::uint64_t link_id{0};
  bool streaming{false};
  int live_fps{0};

  [[nodiscard]] double mid_x() const noexcept { return x + width * 0.5; }
  [[nodiscard]] double mid_y() const noexcept { return y + height * 0.5; }
  [[nodiscard]] double max_x() const noexcept { return x + width; }
  [[nodiscard]] double max_y() const noexcept { return y + height; }
};

struct SavedDisplayPlacement {
  std::string anchor_key{"primary"};
  double offset_x{0.0};
  double offset_y{0.0};
  double anchor_width{0.0};
  double anchor_height{0.0};
  double target_width{0.0};
  double target_height{0.0};
  // 0=Right, 1=Left, 2=Top, 3=Bottom
  int cardinal_fallback{0};

  [[nodiscard]] bool operator==(const SavedDisplayPlacement&) const = default;
};

struct VirtualPlacementRequest {
  std::uint32_t display_id{};
  std::uintptr_t handle{};
  std::string device_name;
  double width{0.0};
  double height{0.0};
  int cardinal_position{0};
  std::optional<SavedDisplayPlacement> saved_placement;
};

struct ResolvedVirtualPlacement {
  std::uint32_t display_id{};
  std::uintptr_t handle{};
  std::string device_name;
  double x{0.0};
  double y{0.0};
  double width{0.0};
  double height{0.0};
};

struct TopologyGuideLine {
  bool is_horizontal{false};
  double pos{0.0};
  double start{0.0};
  double end{0.0};
};

struct TopologySnapResult {
  std::vector<TopologyDisplayItem> items;
  std::vector<TopologyGuideLine> guides;
  bool is_swap{false};
};

struct TopologyViewport {
  double scale{0.05};
  double origin_x{0.0};
  double origin_y{0.0};
  double offset_x{0.0};
  double offset_y{0.0};

  [[nodiscard]] double to_canvas_x(double dx) const noexcept {
    return offset_x + (dx - origin_x) * scale;
  }
  [[nodiscard]] double to_canvas_y(double dy) const noexcept {
    return offset_y + (dy - origin_y) * scale;
  }
  [[nodiscard]] double to_desktop_x(double cx) const noexcept {
    const double s = scale > 1e-6 ? scale : 1e-6;
    return origin_x + (cx - offset_x) / s;
  }
  [[nodiscard]] double to_desktop_y(double cy) const noexcept {
    const double s = scale > 1e-6 ? scale : 1e-6;
    return origin_y + (cy - offset_y) / s;
  }
};

inline constexpr std::uint32_t kGhostPreviewDisplayId = 0xFFFFFFFEu;

enum class TopologyCommitKind {
  None = 0,
  SetDefaultPosition = 1,
  ApplyLayout = 2,
};

struct TopologyDragCommitSnapshot {
  TopologyCommitKind kind{TopologyCommitKind::None};
  // 0=Right, 1=Left, 2=Top, 3=Bottom when kind == SetDefaultPosition.
  int default_position_code{-1};
  std::vector<TopologyDisplayItem> layout_items;
};

struct TopologyInteractionState {
  bool dragging{false};
  bool dragging_group{false};
  bool swap_preview{false};
  std::uint32_t drag_candidate_id{0};
  std::vector<std::uint32_t> drag_group_ids;
  std::vector<TopologyDisplayItem> drag_start;
  std::vector<TopologyDisplayItem> preview;
  std::vector<TopologyGuideLine> guides;

  void reset() {
    dragging = false;
    dragging_group = false;
    swap_preview = false;
    drag_candidate_id = 0;
    drag_group_ids.clear();
    drag_start.clear();
    preview.clear();
    guides.clear();
  }
};

// Translates all items so the first primary display sits at (0, 0) while
// preserving relative geometry. No-op when no item has is_primary == true.
void normalize_topology_primary_origin(std::vector<TopologyDisplayItem>& items);

// Sorts displays deterministically with a strictly transitive,
// permutation-invariant ordering: primary displays first (by x, y, id), then
// non-primary displays grouped left-to-right into column buckets anchored at
// each bucket's leftmost X (within column_tolerance_px), ordered by
// (column_bucket, y, x, id).
void sort_topology_displays(std::vector<TopologyDisplayItem>& items,
                            double column_tolerance_px = 8.0);

// Extracts the commit snapshot for a normal pointer-up release.
[[nodiscard]] TopologyDragCommitSnapshot extract_topology_drag_commit(
    const TopologyInteractionState& state);

// Cancels an active topology drag (e.g., external WM_CAPTURECHANGED).
void cancel_topology_interaction(TopologyInteractionState& state);

// Completes a pointer-up interaction safely across synchronous
// ReleaseCapture() -> WM_CAPTURECHANGED re-entrancy:
// 1. Snapshots the pending commit BEFORE releasing capture.
// 2. Resets interaction state so re-entrant cancellation is a clean no-op.
// 3. Calls `release_capture` (must release capture before OS layout changes).
// 4. Calls `on_commit` with the local snapshot only after capture is released.
template <typename ReleaseCaptureFn, typename CommitFn>
TopologyDragCommitSnapshot finish_topology_pointer_up(
    TopologyInteractionState& state, ReleaseCaptureFn&& release_capture,
    CommitFn&& on_commit) {
  TopologyDragCommitSnapshot snapshot = extract_topology_drag_commit(state);
  state.reset();
  release_capture();
  if (snapshot.kind != TopologyCommitKind::None) {
    on_commit(snapshot);
  }
  return snapshot;
}

[[nodiscard]] TopologyViewport compute_topology_viewport(
    const std::vector<TopologyDisplayItem>& displays, double canvas_width,
    double canvas_height, double padding = 22.0);

[[nodiscard]] TopologySnapResult snap_dragged_display(
    const std::vector<TopologyDisplayItem>& displays, std::uint32_t dragged_id,
    double candidate_x, double candidate_y, double snap_tolerance = 90.0);

[[nodiscard]] TopologySnapResult snap_dragged_group(
    const std::vector<TopologyDisplayItem>& displays,
    const std::vector<std::uint32_t>& dragged_ids, double delta_x,
    double delta_y, double snap_tolerance = 90.0);

[[nodiscard]] std::vector<TopologyDisplayItem> normalize_to_primary_origin(
    const std::vector<TopologyDisplayItem>& displays);

// Returns DisplayPosition code: 0=Right, 1=Left, 2=Top, 3=Bottom.
[[nodiscard]] int infer_cardinal_position_code(
    const TopologyDisplayItem& primary, const TopologyDisplayItem& target);

[[nodiscard]] std::string make_monitor_anchor_key(
    bool is_primary, std::uint32_t adapter_low, std::int32_t adapter_high,
    std::uint32_t target_id, const std::string& device_name);

[[nodiscard]] std::optional<SavedDisplayPlacement> capture_display_placement(
    const std::vector<TopologyDisplayItem>& displays, std::uint32_t target_id);

[[nodiscard]] std::vector<ResolvedVirtualPlacement> resolve_virtual_placements(
    const std::vector<TopologyDisplayItem>& fixed_displays,
    const std::vector<VirtualPlacementRequest>& requests);

}  // namespace deskmate::windows
