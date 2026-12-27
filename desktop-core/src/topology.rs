use crate::slice_from_raw;

pub const DM_TOPO_GHOST_DISPLAY_ID: u32 = 0xFFFF_FFFE;

pub const DM_TOPO_CARDINAL_RIGHT: i32 = 0;
pub const DM_TOPO_CARDINAL_LEFT: i32 = 1;
pub const DM_TOPO_CARDINAL_TOP: i32 = 2;
pub const DM_TOPO_CARDINAL_BOTTOM: i32 = 3;

pub const DM_TOPO_ANCHOR_KEY_MAX: usize = 256;

#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct DmTopologyItem {
    pub id: u32,
    pub x: f64,
    pub y: f64,
    pub width: f64,
    pub height: f64,
    pub is_primary: u8,
    pub is_virtual: u8,
    pub is_deskmate_virtual: u8,
    pub is_ghost_preview: u8,
    pub anchor_key_ptr: *const u8,
    pub anchor_key_len: usize,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct DmTopologyPos {
    pub id: u32,
    pub x: f64,
    pub y: f64,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct DmTopologyGuideLine {
    pub is_horizontal: u8,
    pub pos: f64,
    pub start: f64,
    pub end: f64,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct DmTopologyViewport {
    pub scale: f64,
    pub origin_x: f64,
    pub origin_y: f64,
    pub offset_x: f64,
    pub offset_y: f64,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct DmSavedPlacement {
    pub anchor_key: [u8; DM_TOPO_ANCHOR_KEY_MAX],
    pub anchor_key_len: usize,
    pub offset_x: f64,
    pub offset_y: f64,
    pub anchor_width: f64,
    pub anchor_height: f64,
    pub target_width: f64,
    pub target_height: f64,
    pub cardinal_fallback: i32,
}

#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct DmPlacementRequest {
    pub id: u32,
    pub width: f64,
    pub height: f64,
    pub fallback_cardinal: i32,
    pub has_saved_placement: u8,
    pub saved_placement: DmSavedPlacement,
}

#[derive(Clone, Debug)]
struct Item {
    id: u32,
    x: f64,
    y: f64,
    width: f64,
    height: f64,
    is_primary: bool,
    is_deskmate_virtual: bool,
    is_ghost_preview: bool,
    anchor_key: Vec<u8>,
}

impl Item {
    fn mid_x(&self) -> f64 {
        self.x + self.width * 0.5
    }
    fn mid_y(&self) -> f64 {
        self.y + self.height * 0.5
    }
    fn max_x(&self) -> f64 {
        self.x + self.width
    }
    fn max_y(&self) -> f64 {
        self.y + self.height
    }

    unsafe fn from_ffi(raw: &DmTopologyItem) -> Self {
        let key = slice_from_raw(raw.anchor_key_ptr, raw.anchor_key_len).to_vec();
        Self {
            id: raw.id,
            x: raw.x,
            y: raw.y,
            width: raw.width,
            height: raw.height,
            is_primary: raw.is_primary != 0,
            is_deskmate_virtual: raw.is_deskmate_virtual != 0,
            is_ghost_preview: raw.is_ghost_preview != 0,
            anchor_key: key,
        }
    }
}

fn clamp_val(v: f64, lo: f64, hi: f64) -> f64 {
    if hi < lo {
        (lo + hi) * 0.5
    } else {
        v.max(lo).min(hi)
    }
}

fn overlaps_any(x: f64, y: f64, w: f64, h: f64, others: &[Item]) -> bool {
    others.iter().any(|o| {
        let ix = (x + w).min(o.max_x()) - x.max(o.x);
        let iy = (y + h).min(o.max_y()) - y.max(o.y);
        ix > 0.5 && iy > 0.5
    })
}

fn touches_any_edge(x: f64, y: f64, w: f64, h: f64, others: &[Item]) -> bool {
    let eps = 2.0;
    others.iter().any(|o| {
        let horiz_touch = (x - o.max_x()).abs() <= eps || ((x + w) - o.x).abs() <= eps;
        let vert_overlap = (y + h).min(o.max_y()) - y.max(o.y);
        if horiz_touch && vert_overlap >= 1.0 {
            return true;
        }
        let vert_touch = (y - o.max_y()).abs() <= eps || ((y + h) - o.y).abs() <= eps;
        let horiz_overlap = (x + w).min(o.max_x()) - x.max(o.x);
        vert_touch && horiz_overlap >= 1.0
    })
}

fn alignment_guides(item: &Item, others: &[Item]) -> Vec<DmTopologyGuideLine> {
    let mut guides = Vec::new();
    let eps = 2.0;
    for o in others {
        let min_x = item.x.min(o.x);
        let max_x = item.max_x().max(o.max_x());
        let min_y = item.y.min(o.y);
        let max_y = item.max_y().max(o.max_y());
        if (item.y - o.y).abs() <= eps {
            guides.push(DmTopologyGuideLine {
                is_horizontal: 1,
                pos: o.y,
                start: min_x,
                end: max_x,
            });
        }
        if (item.max_y() - o.max_y()).abs() <= eps {
            guides.push(DmTopologyGuideLine {
                is_horizontal: 1,
                pos: o.max_y(),
                start: min_x,
                end: max_x,
            });
        }
        if (item.mid_y() - o.mid_y()).abs() <= eps {
            guides.push(DmTopologyGuideLine {
                is_horizontal: 1,
                pos: o.mid_y(),
                start: min_x,
                end: max_x,
            });
        }
        if (item.x - o.x).abs() <= eps {
            guides.push(DmTopologyGuideLine {
                is_horizontal: 0,
                pos: o.x,
                start: min_y,
                end: max_y,
            });
        }
        if (item.max_x() - o.max_x()).abs() <= eps {
            guides.push(DmTopologyGuideLine {
                is_horizontal: 0,
                pos: o.max_x(),
                start: min_y,
                end: max_y,
            });
        }
        if (item.mid_x() - o.mid_x()).abs() <= eps {
            guides.push(DmTopologyGuideLine {
                is_horizontal: 0,
                pos: o.mid_x(),
                start: min_y,
                end: max_y,
            });
        }
    }
    guides
}

fn others_except(list: &[Item], skip: usize) -> Vec<Item> {
    list.iter()
        .enumerate()
        .filter(|&(i, _)| i != skip)
        .map(|(_, item)| item.clone())
        .collect()
}

fn snap_to_nearest_free_edge(
    candidate_x: f64,
    candidate_y: f64,
    dw: f64,
    dh: f64,
    others: &[Item],
    snap_tolerance: f64,
) -> (f64, f64) {
    if others.is_empty() {
        return (candidate_x.round(), candidate_y.round());
    }

    let mut candidates = Vec::with_capacity(others.len() * 12);
    for other in others {
        let min_touch_y = 80.0_f64.min(dh.min(other.height) / 3.0);
        let y_lo = other.y - dh + min_touch_y;
        let y_hi = other.y + other.height - min_touch_y;
        let base_y = clamp_val(candidate_y, y_lo, y_hi);
        let y_edges = [
            other.y,
            other.y + other.height - dh,
            other.y + (other.height - dh) * 0.5,
        ];
        let mut snapped_y = base_y;
        let mut best_y_diff = snap_tolerance + 1.0;
        for edge_y in y_edges {
            let diff = (candidate_y - edge_y).abs();
            if diff <= snap_tolerance && diff < best_y_diff {
                best_y_diff = diff;
                snapped_y = clamp_val(edge_y, y_lo, y_hi);
            }
        }
        for side_x in [other.x + other.width, other.x - dw] {
            if !overlaps_any(side_x, snapped_y, dw, dh, others) {
                candidates.push((side_x, snapped_y));
            } else {
                candidates.push((side_x, base_y));
                for edge_y in y_edges {
                    candidates.push((side_x, clamp_val(edge_y, y_lo, y_hi)));
                }
            }
        }

        let min_touch_x = 80.0_f64.min(dw.min(other.width) / 3.0);
        let x_lo = other.x - dw + min_touch_x;
        let x_hi = other.x + other.width - min_touch_x;
        let base_x = clamp_val(candidate_x, x_lo, x_hi);
        let x_edges = [
            other.x,
            other.x + other.width - dw,
            other.x + (other.width - dw) * 0.5,
        ];
        let mut snapped_x = base_x;
        let mut best_x_diff = snap_tolerance + 1.0;
        for edge_x in x_edges {
            let diff = (candidate_x - edge_x).abs();
            if diff <= snap_tolerance && diff < best_x_diff {
                best_x_diff = diff;
                snapped_x = clamp_val(edge_x, x_lo, x_hi);
            }
        }
        for side_y in [other.y + other.height, other.y - dh] {
            if !overlaps_any(snapped_x, side_y, dw, dh, others) {
                candidates.push((snapped_x, side_y));
            } else {
                candidates.push((base_x, side_y));
                for edge_x in x_edges {
                    candidates.push((clamp_val(edge_x, x_lo, x_hi), side_y));
                }
            }
        }
    }

    let mut best: Option<(f64, f64)> = None;
    let mut best_dist = f64::INFINITY;
    for (cx, cy) in candidates {
        if !overlaps_any(cx, cy, dw, dh, others) {
            let d2 =
                (cx - candidate_x) * (cx - candidate_x) + (cy - candidate_y) * (cy - candidate_y);
            if d2 < best_dist {
                best_dist = d2;
                best = Some((cx, cy));
            }
        }
    }

    if best.is_none() {
        let mut bb_min_x = f64::INFINITY;
        let mut bb_min_y = f64::INFINITY;
        let mut bb_max_x = f64::NEG_INFINITY;
        let mut bb_max_y = f64::NEG_INFINITY;
        for o in others {
            bb_min_x = bb_min_x.min(o.x);
            bb_min_y = bb_min_y.min(o.y);
            bb_max_x = bb_max_x.max(o.max_x());
            bb_max_y = bb_max_y.max(o.max_y());
        }
        let fallbacks = [
            (
                bb_max_x,
                clamp_val(candidate_y, bb_min_y - dh + 40.0, bb_max_y - 40.0),
            ),
            (
                bb_min_x - dw,
                clamp_val(candidate_y, bb_min_y - dh + 40.0, bb_max_y - 40.0),
            ),
            (
                clamp_val(candidate_x, bb_min_x - dw + 40.0, bb_max_x - 40.0),
                bb_max_y,
            ),
            (
                clamp_val(candidate_x, bb_min_x - dw + 40.0, bb_max_x - 40.0),
                bb_min_y - dh,
            ),
        ];
        for (cx, cy) in fallbacks {
            let d2 =
                (cx - candidate_x) * (cx - candidate_x) + (cy - candidate_y) * (cy - candidate_y);
            if d2 < best_dist {
                best_dist = d2;
                best = Some((cx, cy));
            }
        }
    }

    match best {
        Some((bx, by)) => (bx.round(), by.round()),
        None => (candidate_x.round(), candidate_y.round()),
    }
}

fn resolve_any_overlaps(
    mut working: Vec<Item>,
    anchor_indices: &[usize],
    snap_tolerance: f64,
) -> Vec<Item> {
    for &anchor in anchor_indices {
        if anchor >= working.len() {
            continue;
        }
        let fixed = others_except(&working, anchor);
        if let Some(cur) = working.get(anchor) {
            if overlaps_any(cur.x, cur.y, cur.width, cur.height, &fixed) {
                let (nx, ny) = snap_to_nearest_free_edge(
                    cur.x,
                    cur.y,
                    cur.width,
                    cur.height,
                    &fixed,
                    snap_tolerance,
                );
                if let Some(slot) = working.get_mut(anchor) {
                    slot.x = nx;
                    slot.y = ny;
                }
            }
        }
    }
    for idx in 0..working.len() {
        if anchor_indices.contains(&idx) {
            continue;
        }
        let fixed = others_except(&working, idx);
        if let Some(cur) = working.get(idx) {
            if overlaps_any(cur.x, cur.y, cur.width, cur.height, &fixed) {
                let (nx, ny) = snap_to_nearest_free_edge(
                    cur.x,
                    cur.y,
                    cur.width,
                    cur.height,
                    &fixed,
                    snap_tolerance,
                );
                if let Some(slot) = working.get_mut(idx) {
                    slot.x = nx;
                    slot.y = ny;
                }
            }
        }
    }
    working
}

fn infer_cardinal(primary: &Item, target: &Item) -> i32 {
    if target.x >= primary.max_x() - 4.0 {
        return DM_TOPO_CARDINAL_RIGHT;
    }
    if target.max_x() <= primary.x + 4.0 {
        return DM_TOPO_CARDINAL_LEFT;
    }
    if target.y >= primary.max_y() - 4.0 {
        return DM_TOPO_CARDINAL_BOTTOM;
    }
    if target.max_y() <= primary.y + 4.0 {
        return DM_TOPO_CARDINAL_TOP;
    }
    let dx = (target.mid_x() - primary.mid_x()) / ((primary.width + target.width) * 0.5).max(1.0);
    let dy = (target.mid_y() - primary.mid_y()) / ((primary.height + target.height) * 0.5).max(1.0);
    if dx.abs() >= dy.abs() {
        if dx >= 0.0 {
            DM_TOPO_CARDINAL_RIGHT
        } else {
            DM_TOPO_CARDINAL_LEFT
        }
    } else if dy >= 0.0 {
        DM_TOPO_CARDINAL_BOTTOM
    } else {
        DM_TOPO_CARDINAL_TOP
    }
}

fn snap_dragged_internal(
    displays: &[Item],
    dragged_id: u32,
    candidate_x: f64,
    candidate_y: f64,
    snap_tolerance: f64,
) -> (Vec<Item>, Vec<DmTopologyGuideLine>, bool) {
    let Some(dragged_idx) = displays.iter().position(|d| d.id == dragged_id) else {
        return (displays.to_vec(), Vec::new(), false);
    };
    let mut result = displays.to_vec();
    let Some(dragged) = displays.get(dragged_idx) else {
        return (result, Vec::new(), false);
    };
    let dw = dragged.width;
    let dh = dragged.height;
    let dcx = candidate_x + dw * 0.5;
    let dcy = candidate_y + dh * 0.5;

    // 1. Swap / reorder when dragged center enters central 60% of another display.
    let target_idx = displays.iter().enumerate().find_map(|(idx, o)| {
        if idx == dragged_idx {
            return None;
        }
        let x0 = o.x + o.width * 0.2;
        let x1 = o.x + o.width * 0.8;
        let y0 = o.y + o.height * 0.2;
        let y1 = o.y + o.height * 0.8;
        (dcx >= x0 && dcx <= x1 && dcy >= y0 && dcy <= y1).then_some(idx)
    });

    if let (Some(t_idx), Some(target)) = (target_idx, target_idx.and_then(|i| displays.get(i))) {
        let dx = dragged.mid_x() - target.mid_x();
        let dy = dragged.mid_y() - target.mid_y();
        let (new_dx, new_dy, new_tx, new_ty) = if dx.abs() >= dy.abs() {
            if dx < 0.0 {
                let tx = dragged.x;
                let ty = dragged.y + (dh - target.height) * 0.5;
                (
                    tx + target.width,
                    target.y + (target.height - dh) * 0.5,
                    tx,
                    ty,
                )
            } else {
                let dx_pos = target.x;
                let dy_pos = target.y + (target.height - dh) * 0.5;
                (
                    dx_pos,
                    dy_pos,
                    dx_pos + dw,
                    dragged.y + (dh - target.height) * 0.5,
                )
            }
        } else if dy < 0.0 {
            let tx = dragged.x + (dw - target.width) * 0.5;
            let ty = dragged.y;
            (
                target.x + (target.width - dw) * 0.5,
                ty + target.height,
                tx,
                ty,
            )
        } else {
            let dx_pos = target.x + (target.width - dw) * 0.5;
            let dy_pos = target.y;
            (
                dx_pos,
                dy_pos,
                dragged.x + (dw - target.width) * 0.5,
                dy_pos + dh,
            )
        };

        if let Some(d_slot) = result.get_mut(dragged_idx) {
            d_slot.x = new_dx.round();
            d_slot.y = new_dy.round();
        }
        if let Some(t_slot) = result.get_mut(t_idx) {
            t_slot.x = new_tx.round();
            t_slot.y = new_ty.round();
        }

        result = resolve_any_overlaps(result, &[dragged_idx, t_idx], snap_tolerance);
        let guides = match result.get(dragged_idx) {
            Some(item) => alignment_guides(item, &others_except(&result, dragged_idx)),
            None => Vec::new(),
        };
        return (result, guides, true);
    }

    // 2. Magnetic edge snapping around all other displays.
    let others = others_except(displays, dragged_idx);
    if others.is_empty() {
        if let Some(d_slot) = result.get_mut(dragged_idx) {
            d_slot.x = candidate_x.round();
            d_slot.y = candidate_y.round();
        }
        return (result, Vec::new(), false);
    }

    let (nx, ny) =
        snap_to_nearest_free_edge(candidate_x, candidate_y, dw, dh, &others, snap_tolerance);
    if let Some(d_slot) = result.get_mut(dragged_idx) {
        d_slot.x = nx;
        d_slot.y = ny;
    }
    let guides = match result.get(dragged_idx) {
        Some(item) => alignment_guides(item, &others),
        None => Vec::new(),
    };
    (result, guides, false)
}

fn snap_group_internal(
    displays: &[Item],
    dragged_ids: &[u32],
    delta_x: f64,
    delta_y: f64,
    snap_tolerance: f64,
) -> (Vec<Item>, Vec<DmTopologyGuideLine>, bool) {
    if dragged_ids.is_empty() {
        return (displays.to_vec(), Vec::new(), false);
    }
    if dragged_ids.len() == 1 {
        if let Some(&only_id) = dragged_ids.first() {
            if let Some(item) = displays.iter().find(|d| d.id == only_id) {
                return snap_dragged_internal(
                    displays,
                    only_id,
                    item.x + delta_x,
                    item.y + delta_y,
                    snap_tolerance,
                );
            }
        }
        return (displays.to_vec(), Vec::new(), false);
    }

    let is_dragged = |id: u32| dragged_ids.contains(&id);
    let mut group = Vec::new();
    let mut others = Vec::new();
    for d in displays {
        if is_dragged(d.id) {
            group.push(d.clone());
        } else {
            others.push(d.clone());
        }
    }
    if group.is_empty() {
        return (displays.to_vec(), Vec::new(), false);
    }

    let apply_shift = |sx: f64, sy: f64| -> Vec<Item> {
        let rx = sx.round();
        let ry = sy.round();
        displays
            .iter()
            .map(|d| {
                let mut copy = d.clone();
                if is_dragged(copy.id) {
                    copy.x += rx;
                    copy.y += ry;
                }
                copy
            })
            .collect()
    };

    if others.is_empty() {
        return (apply_shift(delta_x, delta_y), Vec::new(), false);
    }

    let mut g_min_x = f64::INFINITY;
    let mut g_min_y = f64::INFINITY;
    let mut g_max_x = f64::NEG_INFINITY;
    let mut g_max_y = f64::NEG_INFINITY;
    for d in &group {
        g_min_x = g_min_x.min(d.x);
        g_min_y = g_min_y.min(d.y);
        g_max_x = g_max_x.max(d.max_x());
        g_max_y = g_max_y.max(d.max_y());
    }
    let gw = g_max_x - g_min_x;
    let gh = g_max_y - g_min_y;
    let cand_min_x = g_min_x + delta_x;
    let cand_min_y = g_min_y + delta_y;

    let group_overlaps = |sx: f64, sy: f64| -> bool {
        group
            .iter()
            .any(|g| overlaps_any(g.x + sx, g.y + sy, g.width, g.height, &others))
    };

    let mut shift_candidates = Vec::with_capacity(others.len() * 12 + 4);
    for other in &others {
        let min_touch_y = 80.0_f64.min(gh.min(other.height) / 3.0);
        let y_lo = other.y - gh + min_touch_y;
        let y_hi = other.y + other.height - min_touch_y;
        let base_y = clamp_val(cand_min_y, y_lo, y_hi);
        let y_edges = [
            other.y,
            other.y + other.height - gh,
            other.y + (other.height - gh) * 0.5,
        ];
        let mut snapped_y = base_y;
        let mut best_y_diff = snap_tolerance + 1.0;
        for edge_y in y_edges {
            let diff = (cand_min_y - edge_y).abs();
            if diff <= snap_tolerance && diff < best_y_diff {
                best_y_diff = diff;
                snapped_y = clamp_val(edge_y, y_lo, y_hi);
            }
        }
        for side_x in [other.x + other.width, other.x - gw] {
            let sx = side_x - g_min_x;
            let sy_snapped = snapped_y - g_min_y;
            if !group_overlaps(sx, sy_snapped) {
                shift_candidates.push((sx, sy_snapped));
            } else {
                shift_candidates.push((sx, base_y - g_min_y));
                for edge_y in y_edges {
                    shift_candidates.push((sx, clamp_val(edge_y, y_lo, y_hi) - g_min_y));
                }
            }
        }

        let min_touch_x = 80.0_f64.min(gw.min(other.width) / 3.0);
        let x_lo = other.x - gw + min_touch_x;
        let x_hi = other.x + other.width - min_touch_x;
        let base_x = clamp_val(cand_min_x, x_lo, x_hi);
        let x_edges = [
            other.x,
            other.x + other.width - gw,
            other.x + (other.width - gw) * 0.5,
        ];
        let mut snapped_x = base_x;
        let mut best_x_diff = snap_tolerance + 1.0;
        for edge_x in x_edges {
            let diff = (cand_min_x - edge_x).abs();
            if diff <= snap_tolerance && diff < best_x_diff {
                best_x_diff = diff;
                snapped_x = clamp_val(edge_x, x_lo, x_hi);
            }
        }
        for side_y in [other.y + other.height, other.y - gh] {
            let sx_snapped = snapped_x - g_min_x;
            let sy = side_y - g_min_y;
            if !group_overlaps(sx_snapped, sy) {
                shift_candidates.push((sx_snapped, sy));
            } else {
                shift_candidates.push((base_x - g_min_x, sy));
                for edge_x in x_edges {
                    shift_candidates.push((clamp_val(edge_x, x_lo, x_hi) - g_min_x, sy));
                }
            }
        }
    }

    let mut best: Option<(f64, f64)> = None;
    let mut best_dist = f64::INFINITY;
    for (sx, sy) in shift_candidates {
        if !group_overlaps(sx, sy) {
            let d2 = (sx - delta_x) * (sx - delta_x) + (sy - delta_y) * (sy - delta_y);
            if d2 < best_dist {
                best_dist = d2;
                best = Some((sx, sy));
            }
        }
    }
    let (chosen_sx, chosen_sy) = match best {
        Some(pair) => pair,
        None if !group_overlaps(delta_x, delta_y) => (delta_x, delta_y),
        None => (0.0, 0.0),
    };

    let out = apply_shift(chosen_sx, chosen_sy);
    let group_box = Item {
        id: 0,
        x: g_min_x + chosen_sx.round(),
        y: g_min_y + chosen_sy.round(),
        width: gw,
        height: gh,
        is_primary: false,
        is_deskmate_virtual: false,
        is_ghost_preview: false,
        anchor_key: Vec::new(),
    };
    let guides = alignment_guides(&group_box, &others);
    (out, guides, false)
}

fn saved_key_slice(saved: &DmSavedPlacement) -> &[u8] {
    let clamped_len = saved.anchor_key_len.min(DM_TOPO_ANCHOR_KEY_MAX);
    match saved.anchor_key.get(..clamped_len) {
        Some(slice) => slice,
        None => &[],
    }
}

fn parse_u32_ascii(bytes: &[u8]) -> Option<u32> {
    if bytes.is_empty() {
        return None;
    }
    let mut acc = 0u32;
    for &b in bytes {
        if !b.is_ascii_digit() {
            return None;
        }
        acc = acc.checked_mul(10)?.checked_add(u32::from(b - b'0'))?;
    }
    Some(acc)
}

fn find_anchor<'a>(fixed: &'a [Item], key: &[u8]) -> Option<&'a Item> {
    if key == b"primary" {
        return fixed
            .iter()
            .find(|d| d.is_primary)
            .or_else(|| fixed.first());
    }
    if !key.is_empty() {
        if let Some(exact) = fixed
            .iter()
            .find(|d| !d.anchor_key.is_empty() && d.anchor_key == key)
        {
            return Some(exact);
        }
    }
    if let Some(rest) = key.strip_prefix(b"cg:id:") {
        if let Some(raw_id) = parse_u32_ascii(rest) {
            return fixed.iter().find(|d| d.id == raw_id);
        }
    }
    if let Some(rest) = key.strip_prefix(b"id:") {
        if let Some(raw_id) = parse_u32_ascii(rest) {
            return fixed.iter().find(|d| d.id == raw_id);
        }
    }
    None
}

fn adjusted_candidate_origin(
    anchor: &Item,
    saved: &DmSavedPlacement,
    target_w: f64,
    target_h: f64,
) -> (f64, f64) {
    let mut cand_x = anchor.x + saved.offset_x;
    let mut cand_y = anchor.y + saved.offset_y;
    let eps = 4.0;

    let saved_aw = if saved.anchor_width > 0.0 {
        saved.anchor_width
    } else {
        anchor.width
    };
    let saved_ah = if saved.anchor_height > 0.0 {
        saved.anchor_height
    } else {
        anchor.height
    };
    let saved_tw = if saved.target_width > 0.0 {
        saved.target_width
    } else {
        target_w
    };
    let saved_th = if saved.target_height > 0.0 {
        saved.target_height
    } else {
        target_h
    };

    if (saved.offset_x - saved_aw).abs() <= eps {
        cand_x = anchor.max_x();
    } else if (saved.offset_x + saved_tw).abs() <= eps {
        cand_x = anchor.x - target_w;
    } else if saved.anchor_width > 0.0
        && saved.target_width > 0.0
        && ((saved.offset_x + saved_tw) - saved_aw).abs() <= eps
    {
        cand_x = anchor.max_x() - target_w;
    }

    if (saved.offset_y - saved_ah).abs() <= eps {
        cand_y = anchor.max_y();
    } else if (saved.offset_y + saved_th).abs() <= eps {
        cand_y = anchor.y - target_h;
    } else if saved.anchor_height > 0.0
        && saved.target_height > 0.0
        && ((saved.offset_y + saved_th) - saved_ah).abs() <= eps
    {
        cand_y = anchor.max_y() - target_h;
    }

    (cand_x.round(), cand_y.round())
}

fn cardinal_fallback_origin(
    placed: &[Item],
    primary: &Item,
    cardinal: i32,
    target_w: f64,
    target_h: f64,
) -> (f64, f64) {
    let mut min_x = primary.x;
    let mut min_y = primary.y;
    let mut max_x = primary.max_x();
    let mut max_y = primary.max_y();
    for item in placed {
        min_x = min_x.min(item.x);
        min_y = min_y.min(item.y);
        max_x = max_x.max(item.max_x());
        max_y = max_y.max(item.max_y());
    }
    match cardinal {
        DM_TOPO_CARDINAL_LEFT => (
            (min_x - target_w).round(),
            (primary.y + (primary.height - target_h) * 0.5).round(),
        ),
        DM_TOPO_CARDINAL_TOP => (
            ((min_x + max_x - target_w) * 0.5).round(),
            (min_y - target_h).round(),
        ),
        DM_TOPO_CARDINAL_BOTTOM => (((min_x + max_x - target_w) * 0.5).round(), max_y.round()),
        _ => (
            max_x.round(),
            (primary.y + (primary.height - target_h) * 0.5).round(),
        ),
    }
}

/// Computes the fit-to-canvas viewport transform for a display topology.
///
/// # Safety
/// If `items` is non-null and `len > 0`, it must point to `len` valid `DmTopologyItem`s.
#[no_mangle]
pub unsafe extern "C" fn dm_topology_compute_viewport(
    items: *const DmTopologyItem,
    len: usize,
    canvas_w: f64,
    canvas_h: f64,
    padding: f64,
) -> DmTopologyViewport {
    let raw = slice_from_raw(items, len);
    if raw.is_empty() || canvas_w <= 20.0 || canvas_h <= 20.0 {
        return DmTopologyViewport {
            scale: 0.05,
            origin_x: 0.0,
            origin_y: 0.0,
            offset_x: padding,
            offset_y: padding,
        };
    }
    let mut min_x = f64::INFINITY;
    let mut min_y = f64::INFINITY;
    let mut max_x = f64::NEG_INFINITY;
    let mut max_y = f64::NEG_INFINITY;
    for d in raw {
        min_x = min_x.min(d.x);
        min_y = min_y.min(d.y);
        max_x = max_x.max(d.x + d.width);
        max_y = max_y.max(d.y + d.height);
    }
    let span_w = (max_x - min_x).max(1.0);
    let span_h = (max_y - min_y).max(1.0);
    let avail_w = (canvas_w - padding * 2.0).max(20.0);
    let avail_h = (canvas_h - padding * 2.0).max(20.0);
    let scale = (avail_w / span_w).min(avail_h / span_h);
    let drawn_w = span_w * scale;
    let drawn_h = span_h * scale;
    DmTopologyViewport {
        scale,
        origin_x: min_x,
        origin_y: min_y,
        offset_x: (canvas_w - drawn_w) * 0.5,
        offset_y: (canvas_h - drawn_h) * 0.5,
    }
}

/// Translates all items so the first primary display (or first item) sits at (0, 0).
///
/// # Safety
/// - If `items` is non-null and `len > 0`, it must point to `len` valid `DmTopologyItem`s.
/// - If `out_pos` is non-null and `out_cap > 0`, it must be valid for `out_cap` writable items.
#[no_mangle]
pub unsafe extern "C" fn dm_topology_normalize_primary_origin(
    items: *const DmTopologyItem,
    len: usize,
    out_pos: *mut DmTopologyPos,
    out_cap: usize,
) -> usize {
    let raw = slice_from_raw(items, len);
    if raw.is_empty() {
        return 0;
    }
    let anchor = raw
        .iter()
        .find(|d| d.is_primary != 0)
        .or_else(|| raw.first());
    let (dx, dy) = match anchor {
        Some(p) => (p.x, p.y),
        None => (0.0, 0.0),
    };
    if !out_pos.is_null() && out_cap > 0 {
        let to_copy = raw.len().min(out_cap);
        for (i, d) in raw.iter().take(to_copy).enumerate() {
            *out_pos.add(i) = DmTopologyPos {
                id: d.id,
                x: (d.x - dx).round(),
                y: (d.y - dy).round(),
            };
        }
    }
    raw.len()
}

/// Returns the cardinal position code (`DM_TOPO_CARDINAL_*`) of `target` relative to `primary`.
#[no_mangle]
pub extern "C" fn dm_topology_infer_cardinal(
    primary: DmTopologyItem,
    target: DmTopologyItem,
) -> i32 {
    let p = Item {
        id: primary.id,
        x: primary.x,
        y: primary.y,
        width: primary.width,
        height: primary.height,
        is_primary: primary.is_primary != 0,
        is_deskmate_virtual: primary.is_deskmate_virtual != 0,
        is_ghost_preview: primary.is_ghost_preview != 0,
        anchor_key: Vec::new(),
    };
    let t = Item {
        id: target.id,
        x: target.x,
        y: target.y,
        width: target.width,
        height: target.height,
        is_primary: target.is_primary != 0,
        is_deskmate_virtual: target.is_deskmate_virtual != 0,
        is_ghost_preview: target.is_ghost_preview != 0,
        anchor_key: Vec::new(),
    };
    infer_cardinal(&p, &t)
}

unsafe fn write_snap_outputs(
    result: &[Item],
    guides: &[DmTopologyGuideLine],
    out_pos: *mut DmTopologyPos,
    pos_cap: usize,
    out_guides: *mut DmTopologyGuideLine,
    guides_cap: usize,
    out_guides_len: *mut usize,
) {
    if !out_pos.is_null() && pos_cap > 0 {
        let to_copy = result.len().min(pos_cap);
        for (i, d) in result.iter().take(to_copy).enumerate() {
            *out_pos.add(i) = DmTopologyPos {
                id: d.id,
                x: d.x,
                y: d.y,
            };
        }
    }
    if !out_guides.is_null() && guides_cap > 0 {
        let to_copy = guides.len().min(guides_cap);
        if to_copy > 0 {
            std::ptr::copy_nonoverlapping(guides.as_ptr(), out_guides, to_copy);
        }
    }
    if !out_guides_len.is_null() {
        *out_guides_len = guides.len();
    }
}

/// Snaps a dragged display to adjacent edges or swaps it with another display.
///
/// Returns `1` if a swap occurred, `0` otherwise.
///
/// # Safety
/// Pointer/length pairs must be valid for reads/writes as documented in `deskmate_desktop_core.h`.
#[no_mangle]
#[allow(clippy::too_many_arguments)]
pub unsafe extern "C" fn dm_topology_snap_dragged(
    items: *const DmTopologyItem,
    len: usize,
    dragged_id: u32,
    cand_x: f64,
    cand_y: f64,
    snap_tol: f64,
    out_pos: *mut DmTopologyPos,
    pos_cap: usize,
    out_guides: *mut DmTopologyGuideLine,
    guides_cap: usize,
    out_guides_len: *mut usize,
) -> u8 {
    let raw = slice_from_raw(items, len);
    let displays: Vec<Item> = raw.iter().map(|r| Item::from_ffi(r)).collect();
    let (result, guides, is_swap) =
        snap_dragged_internal(&displays, dragged_id, cand_x, cand_y, snap_tol);
    write_snap_outputs(
        &result,
        &guides,
        out_pos,
        pos_cap,
        out_guides,
        guides_cap,
        out_guides_len,
    );
    u8::from(is_swap)
}

/// Snaps a rigid group of displays by `(delta_x, delta_y)`.
///
/// Returns `1` if a swap occurred, `0` otherwise.
///
/// # Safety
/// Pointer/length pairs must be valid for reads/writes as documented in `deskmate_desktop_core.h`.
#[no_mangle]
#[allow(clippy::too_many_arguments)]
pub unsafe extern "C" fn dm_topology_snap_group(
    items: *const DmTopologyItem,
    len: usize,
    dragged_ids: *const u32,
    dragged_len: usize,
    delta_x: f64,
    delta_y: f64,
    snap_tol: f64,
    out_pos: *mut DmTopologyPos,
    pos_cap: usize,
    out_guides: *mut DmTopologyGuideLine,
    guides_cap: usize,
    out_guides_len: *mut usize,
) -> u8 {
    let raw = slice_from_raw(items, len);
    let ids = slice_from_raw(dragged_ids, dragged_len);
    let displays: Vec<Item> = raw.iter().map(|r| Item::from_ffi(r)).collect();
    let (result, guides, is_swap) = snap_group_internal(&displays, ids, delta_x, delta_y, snap_tol);
    write_snap_outputs(
        &result,
        &guides,
        out_pos,
        pos_cap,
        out_guides,
        guides_cap,
        out_guides_len,
    );
    u8::from(is_swap)
}

/// Captures `target_id`'s anchor-relative placement into `*out_placement`.
///
/// Returns `1` if captured, `0` otherwise.
///
/// # Safety
/// - If `items` is non-null and `len > 0`, it must point to `len` valid `DmTopologyItem`s.
/// - `out_placement` may be null; if non-null, it must be writable.
#[no_mangle]
pub unsafe extern "C" fn dm_topology_capture_placement(
    items: *const DmTopologyItem,
    len: usize,
    target_id: u32,
    out_placement: *mut DmSavedPlacement,
) -> u8 {
    if out_placement.is_null() {
        return 0;
    }
    let raw = slice_from_raw(items, len);
    let displays: Vec<Item> = raw.iter().map(|r| Item::from_ffi(r)).collect();
    let Some(target) = displays.iter().find(|d| d.id == target_id) else {
        return 0;
    };
    let primary = displays
        .iter()
        .find(|d| d.is_primary)
        .or_else(|| displays.first());

    let preferred: Vec<&Item> = displays
        .iter()
        .filter(|d| d.id != target_id && !d.is_deskmate_virtual && !d.is_ghost_preview)
        .collect();
    let pool: Vec<&Item> = if preferred.is_empty() {
        displays
            .iter()
            .filter(|d| d.id != target_id && !d.is_ghost_preview)
            .collect()
    } else {
        preferred
    };
    if pool.is_empty() {
        return 0;
    }

    let mut best_anchor: Option<&Item> = None;
    let mut best_edge_score = -1.0_f64;
    for &cand in &pool {
        let touch_right = (target.x - cand.max_x()).abs() <= 4.0;
        let touch_left = (target.max_x() - cand.x).abs() <= 4.0;
        let touch_bottom = (target.y - cand.max_y()).abs() <= 4.0;
        let touch_top = (target.max_y() - cand.y).abs() <= 4.0;
        let shared_len = if touch_right || touch_left {
            (target.max_y().min(cand.max_y()) - target.y.max(cand.y)).max(0.0)
        } else if touch_bottom || touch_top {
            (target.max_x().min(cand.max_x()) - target.x.max(cand.x)).max(0.0)
        } else {
            0.0
        };
        if shared_len > 0.5 {
            let score = shared_len + if cand.is_primary { 10_000.0 } else { 0.0 };
            if score > best_edge_score {
                best_edge_score = score;
                best_anchor = Some(cand);
            }
        }
    }

    if best_anchor.is_none() {
        best_anchor = pool.iter().copied().min_by(|lhs, rhs| {
            let dl = (target.mid_x() - lhs.mid_x()).hypot(target.mid_y() - lhs.mid_y());
            let dr = (target.mid_x() - rhs.mid_x()).hypot(target.mid_y() - rhs.mid_y());
            dl.total_cmp(&dr)
        });
    }

    let Some(anchor) = best_anchor else {
        return 0;
    };

    let key_owned: Vec<u8> = if anchor.is_primary {
        b"primary".to_vec()
    } else if !anchor.anchor_key.is_empty() {
        anchor.anchor_key.clone()
    } else {
        format!("id:{}", anchor.id).into_bytes()
    };

    let mut key_buf = [0u8; DM_TOPO_ANCHOR_KEY_MAX];
    let key_len = key_owned.len().min(DM_TOPO_ANCHOR_KEY_MAX);
    if let (Some(dst), Some(src)) = (key_buf.get_mut(..key_len), key_owned.get(..key_len)) {
        dst.copy_from_slice(src);
    }

    let cardinal_fallback = primary.map_or(DM_TOPO_CARDINAL_RIGHT, |p| infer_cardinal(p, target));

    *out_placement = DmSavedPlacement {
        anchor_key: key_buf,
        anchor_key_len: key_len,
        offset_x: (target.x - anchor.x).round(),
        offset_y: (target.y - anchor.y).round(),
        anchor_width: anchor.width.round(),
        anchor_height: anchor.height.round(),
        target_width: target.width.round(),
        target_height: target.height.round(),
        cardinal_fallback,
    };
    1
}

/// Resolves non-overlapping, edge-snapped origins for virtual displays.
///
/// Returns total resolved count and writes up to `out_cap` positions to `out_pos`.
///
/// # Safety
/// Pointer/length pairs must be valid for reads/writes as documented in `deskmate_desktop_core.h`.
#[no_mangle]
pub unsafe extern "C" fn dm_topology_resolve_virtual_placements(
    fixed: *const DmTopologyItem,
    fixed_len: usize,
    reqs: *const DmPlacementRequest,
    req_len: usize,
    out_pos: *mut DmTopologyPos,
    out_cap: usize,
) -> usize {
    let raw_fixed = slice_from_raw(fixed, fixed_len);
    let raw_reqs = slice_from_raw(reqs, req_len);
    if raw_fixed.is_empty() || raw_reqs.is_empty() {
        return 0;
    }

    let fixed_items: Vec<Item> = raw_fixed.iter().map(|r| Item::from_ffi(r)).collect();
    let Some(primary) = fixed_items
        .iter()
        .find(|d| d.is_primary)
        .or_else(|| fixed_items.first())
        .cloned()
    else {
        return 0;
    };

    let mut placed = fixed_items.clone();
    let mut output = Vec::with_capacity(raw_reqs.len());

    for req in raw_reqs {
        if !req.width.is_finite()
            || !req.height.is_finite()
            || req.width <= 0.0
            || req.height <= 0.0
        {
            continue;
        }
        let (cand_x, cand_y) = if req.has_saved_placement != 0 {
            let key = saved_key_slice(&req.saved_placement);
            if let Some(anchor) = find_anchor(&fixed_items, key) {
                adjusted_candidate_origin(anchor, &req.saved_placement, req.width, req.height)
            } else {
                cardinal_fallback_origin(
                    &placed,
                    &primary,
                    req.saved_placement.cardinal_fallback,
                    req.width,
                    req.height,
                )
            }
        } else {
            cardinal_fallback_origin(
                &placed,
                &primary,
                req.fallback_cardinal,
                req.width,
                req.height,
            )
        };

        let (final_x, final_y) = if !overlaps_any(cand_x, cand_y, req.width, req.height, &placed)
            && touches_any_edge(cand_x, cand_y, req.width, req.height, &placed)
        {
            (cand_x.round(), cand_y.round())
        } else {
            snap_to_nearest_free_edge(cand_x, cand_y, req.width, req.height, &placed, 4.0)
        };

        output.push(DmTopologyPos {
            id: req.id,
            x: final_x,
            y: final_y,
        });
        placed.push(Item {
            id: req.id,
            x: final_x,
            y: final_y,
            width: req.width,
            height: req.height,
            is_primary: false,
            is_deskmate_virtual: true,
            is_ghost_preview: false,
            anchor_key: Vec::new(),
        });
    }

    if !out_pos.is_null() && out_cap > 0 {
        let to_copy = output.len().min(out_cap);
        if to_copy > 0 {
            std::ptr::copy_nonoverlapping(output.as_ptr(), out_pos, to_copy);
        }
    }
    output.len()
}

#[cfg(test)]
mod tests {
    use super::*;

    fn mk_item(
        id: u32,
        rect: (f64, f64, f64, f64),
        is_primary: bool,
        is_deskmate_virtual: bool,
        anchor_key: &'static [u8],
    ) -> DmTopologyItem {
        let (x, y, width, height) = rect;
        DmTopologyItem {
            id,
            x,
            y,
            width,
            height,
            is_primary: u8::from(is_primary),
            is_virtual: u8::from(is_deskmate_virtual),
            is_deskmate_virtual: u8::from(is_deskmate_virtual),
            is_ghost_preview: 0,
            anchor_key_ptr: anchor_key.as_ptr(),
            anchor_key_len: anchor_key.len(),
        }
    }

    fn zero_placement() -> DmSavedPlacement {
        DmSavedPlacement {
            anchor_key: [0u8; DM_TOPO_ANCHOR_KEY_MAX],
            anchor_key_len: 0,
            offset_x: 0.0,
            offset_y: 0.0,
            anchor_width: 0.0,
            anchor_height: 0.0,
            target_width: 0.0,
            target_height: 0.0,
            cardinal_fallback: DM_TOPO_CARDINAL_RIGHT,
        }
    }

    fn assert_no_overlaps(items: &[DmTopologyItem], pos: &[DmTopologyPos]) {
        for i in 0..pos.len() {
            for j in (i + 1)..pos.len() {
                let a = &items[i];
                let b = &items[j];
                let pa = &pos[i];
                let pb = &pos[j];
                let ix = (pa.x + a.width).min(pb.x + b.width) - pa.x.max(pb.x);
                let iy = (pa.y + a.height).min(pb.y + b.height) - pa.y.max(pb.y);
                assert!(
                    !(ix > 0.5 && iy > 0.5),
                    "overlap between {} and {}: ix={ix}, iy={iy}",
                    pa.id,
                    pb.id
                );
            }
        }
    }

    #[test]
    fn windows_viewport_snap_swap_and_normalize() {
        let p = mk_item(1, (0.0, 0.0, 1920.0, 1080.0), true, false, b"primary");
        let ext1 = mk_item(2, (1920.0, 0.0, 2560.0, 1440.0), false, false, b"ext1");
        let ext2 = mk_item(3, (4480.0, 100.0, 1400.0, 920.0), false, true, b"");
        let all = [p, ext1, ext2];

        let vp =
            unsafe { dm_topology_compute_viewport(all.as_ptr(), all.len(), 368.0, 248.0, 20.0) };
        assert!(vp.scale > 0.0 && vp.scale < 1.0);
        assert!(vp.offset_x + (0.0 - vp.origin_x) * vp.scale >= 19.0);
        assert!(vp.offset_x + (5880.0 - vp.origin_x) * vp.scale <= 349.0);

        let mut pos = [DmTopologyPos {
            id: 0,
            x: 0.0,
            y: 0.0,
        }; 3];
        let mut guides = [DmTopologyGuideLine {
            is_horizontal: 0,
            pos: 0.0,
            start: 0.0,
            end: 0.0,
        }; 16];
        let mut guides_len = 0usize;

        // Magnetic snapping aligns top edge near primary's left side.
        let swapped = unsafe {
            dm_topology_snap_dragged(
                all.as_ptr(),
                all.len(),
                3,
                -1420.0,
                25.0,
                90.0,
                pos.as_mut_ptr(),
                pos.len(),
                guides.as_mut_ptr(),
                guides.len(),
                &mut guides_len,
            )
        };
        assert_eq!(swapped, 0);
        assert!((pos[2].x - (-1400.0)).abs() < 1.0);
        assert!(pos[2].y.abs() < 1.0);
        assert!(guides_len > 0);

        // Dropping ext2 onto center of ext1 swaps without overlap.
        let swapped2 = unsafe {
            dm_topology_snap_dragged(
                all.as_ptr(),
                all.len(),
                3,
                ext1.x + ext1.width * 0.5 - ext2.width * 0.5,
                ext1.y + ext1.height * 0.5 - ext2.height * 0.5,
                90.0,
                pos.as_mut_ptr(),
                pos.len(),
                guides.as_mut_ptr(),
                guides.len(),
                &mut guides_len,
            )
        };
        assert_eq!(swapped2, 1);
        assert_no_overlaps(&all, &pos);

        // Moving primary and normalizing restores primary to (0, 0).
        let _ = unsafe {
            dm_topology_snap_dragged(
                all.as_ptr(),
                all.len(),
                1,
                2200.0,
                -1080.0,
                90.0,
                pos.as_mut_ptr(),
                pos.len(),
                std::ptr::null_mut(),
                0,
                std::ptr::null_mut(),
            )
        };
        let moved: Vec<DmTopologyItem> = all
            .iter()
            .zip(pos.iter())
            .map(|(it, po)| DmTopologyItem {
                x: po.x,
                y: po.y,
                ..*it
            })
            .collect();
        let mut norm_pos = [DmTopologyPos {
            id: 0,
            x: 0.0,
            y: 0.0,
        }; 3];
        let n = unsafe {
            dm_topology_normalize_primary_origin(
                moved.as_ptr(),
                moved.len(),
                norm_pos.as_mut_ptr(),
                norm_pos.len(),
            )
        };
        assert_eq!(n, 3);
        assert_eq!(norm_pos[0].x, 0.0);
        assert_eq!(norm_pos[0].y, 0.0);
        let card = dm_topology_infer_cardinal(
            DmTopologyItem {
                x: norm_pos[0].x,
                y: norm_pos[0].y,
                ..moved[0]
            },
            DmTopologyItem {
                x: norm_pos[1].x,
                y: norm_pos[1].y,
                ..moved[1]
            },
        );
        assert!((0..=3).contains(&card));
    }

    #[test]
    fn macos_capture_restore_resize_external_anchor_and_dual_virtual() {
        let primary = mk_item(1, (0.0, 0.0, 1728.0, 1117.0), true, false, b"primary");
        let tablet = mk_item(10, (1728.0, 317.0, 1400.0, 800.0), false, true, b"");
        let pair = [primary, tablet];

        let mut captured = zero_placement();
        assert_eq!(
            unsafe { dm_topology_capture_placement(pair.as_ptr(), pair.len(), 10, &mut captured) },
            1
        );
        assert_eq!(&captured.anchor_key[..captured.anchor_key_len], b"primary");
        assert!((captured.offset_x - 1728.0).abs() <= 1.0);
        assert!((captured.offset_y - 317.0).abs() <= 1.0);
        assert_eq!(captured.cardinal_fallback, DM_TOPO_CARDINAL_RIGHT);

        // Exact reconnect restore.
        let fixed = [primary];
        let mut out = [DmTopologyPos {
            id: 0,
            x: 0.0,
            y: 0.0,
        }; 2];
        let req_same = [DmPlacementRequest {
            id: 20,
            width: 1400.0,
            height: 800.0,
            fallback_cardinal: DM_TOPO_CARDINAL_LEFT,
            has_saved_placement: 1,
            saved_placement: captured,
        }];
        let n = unsafe {
            dm_topology_resolve_virtual_placements(
                fixed.as_ptr(),
                fixed.len(),
                req_same.as_ptr(),
                req_same.len(),
                out.as_mut_ptr(),
                out.len(),
            )
        };
        assert_eq!(n, 1);
        assert!((out[0].x - 1728.0).abs() <= 1.0);
        assert!((out[0].y - 317.0).abs() <= 1.0);

        // Resized reconnect preserves flush right edge and bottom alignment (1117 - 640 = 477).
        let req_resized = [DmPlacementRequest {
            id: 21,
            width: 1120.0,
            height: 640.0,
            fallback_cardinal: DM_TOPO_CARDINAL_RIGHT,
            has_saved_placement: 1,
            saved_placement: captured,
        }];
        let n = unsafe {
            dm_topology_resolve_virtual_placements(
                fixed.as_ptr(),
                fixed.len(),
                req_resized.as_ptr(),
                req_resized.len(),
                out.as_mut_ptr(),
                out.len(),
            )
        };
        assert_eq!(n, 1);
        assert!((out[0].x - 1728.0).abs() <= 1.0);
        assert!((out[0].y - 477.0).abs() <= 1.0);

        // Secondary monitor anchor & fallback when unplugged.
        let ext_mon = mk_item(
            2,
            (1728.0, 0.0, 2560.0, 1440.0),
            false,
            false,
            b"cg:100:200:300",
        );
        let below_ext = mk_item(11, (2000.0, 1440.0, 1400.0, 900.0), false, true, b"");
        let triple = [primary, ext_mon, below_ext];
        let mut ext_cap = zero_placement();
        assert_eq!(
            unsafe {
                dm_topology_capture_placement(triple.as_ptr(), triple.len(), 11, &mut ext_cap)
            },
            1
        );
        assert_eq!(
            &ext_cap.anchor_key[..ext_cap.anchor_key_len],
            b"cg:100:200:300"
        );
        assert!((ext_cap.offset_x - 272.0).abs() <= 1.0);
        assert!((ext_cap.offset_y - 1440.0).abs() <= 1.0);

        let with_ext = [primary, ext_mon];
        let ext_req = [DmPlacementRequest {
            id: 22,
            width: 1400.0,
            height: 900.0,
            fallback_cardinal: DM_TOPO_CARDINAL_RIGHT,
            has_saved_placement: 1,
            saved_placement: ext_cap,
        }];
        let n = unsafe {
            dm_topology_resolve_virtual_placements(
                with_ext.as_ptr(),
                with_ext.len(),
                ext_req.as_ptr(),
                ext_req.len(),
                out.as_mut_ptr(),
                out.len(),
            )
        };
        assert_eq!(n, 1);
        assert!((out[0].x - 2000.0).abs() <= 1.0);
        assert!((out[0].y - 1440.0).abs() <= 1.0);

        // Unplugged -> fallback does not overlap primary.
        let n = unsafe {
            dm_topology_resolve_virtual_placements(
                fixed.as_ptr(),
                fixed.len(),
                ext_req.as_ptr(),
                ext_req.len(),
                out.as_mut_ptr(),
                out.len(),
            )
        };
        assert_eq!(n, 1);
        let ix = (out[0].x + 1400.0).min(primary.x + primary.width) - out[0].x.max(primary.x);
        let iy = (out[0].y + 900.0).min(primary.y + primary.height) - out[0].y.max(primary.y);
        assert!(!(ix > 0.5 && iy > 0.5));

        // Dual virtual displays requesting identical spot do not overlap.
        let two_reqs = [
            DmPlacementRequest {
                id: 30,
                width: 1200.0,
                height: 800.0,
                fallback_cardinal: DM_TOPO_CARDINAL_RIGHT,
                has_saved_placement: 1,
                saved_placement: captured,
            },
            DmPlacementRequest {
                id: 31,
                width: 1200.0,
                height: 800.0,
                fallback_cardinal: DM_TOPO_CARDINAL_RIGHT,
                has_saved_placement: 1,
                saved_placement: captured,
            },
        ];
        let n = unsafe {
            dm_topology_resolve_virtual_placements(
                fixed.as_ptr(),
                fixed.len(),
                two_reqs.as_ptr(),
                two_reqs.len(),
                out.as_mut_ptr(),
                out.len(),
            )
        };
        assert_eq!(n, 2);
        let ix = (out[0].x + 1200.0).min(out[1].x + 1200.0) - out[0].x.max(out[1].x);
        let iy = (out[0].y + 800.0).min(out[1].y + 800.0) - out[0].y.max(out[1].y);
        assert!(!(ix > 0.5 && iy > 0.5));
    }

    #[test]
    fn windows_left_resize_and_ccd_anchor_fallback() {
        let primary = mk_item(1, (0.0, 0.0, 2560.0, 1440.0), true, false, b"primary");
        let tablet = mk_item(2, (-1400.0, 320.0, 1400.0, 920.0), false, true, b"");
        let pair = [primary, tablet];
        let mut captured = zero_placement();
        assert_eq!(
            unsafe { dm_topology_capture_placement(pair.as_ptr(), pair.len(), 2, &mut captured) },
            1
        );
        assert_eq!(&captured.anchor_key[..captured.anchor_key_len], b"primary");
        assert_eq!(captured.cardinal_fallback, DM_TOPO_CARDINAL_LEFT);

        let fixed = [primary];
        let mut out = [DmTopologyPos {
            id: 0,
            x: 0.0,
            y: 0.0,
        }; 1];
        let resized = [DmPlacementRequest {
            id: 2,
            width: 1600.0,
            height: 1000.0,
            fallback_cardinal: DM_TOPO_CARDINAL_RIGHT,
            has_saved_placement: 1,
            saved_placement: captured,
        }];
        let n = unsafe {
            dm_topology_resolve_virtual_placements(
                fixed.as_ptr(),
                fixed.len(),
                resized.as_ptr(),
                resized.len(),
                out.as_mut_ptr(),
                out.len(),
            )
        };
        assert_eq!(n, 1);
        assert!((out[0].x - (-1600.0)).abs() < 1e-6);
        assert!((out[0].y - 320.0).abs() < 1e-6);

        // CCD key fallback when secondary monitor is unplugged.
        let secondary = mk_item(
            3,
            (2560.0, 0.0, 1920.0, 1080.0),
            false,
            false,
            b"ccd:43690:0:202",
        );
        let right_tablet = mk_item(2, (4480.0, 120.0, 1400.0, 920.0), false, true, b"");
        let triple = [primary, secondary, right_tablet];
        let mut sec_cap = zero_placement();
        assert_eq!(
            unsafe {
                dm_topology_capture_placement(triple.as_ptr(), triple.len(), 2, &mut sec_cap)
            },
            1
        );
        assert_eq!(
            &sec_cap.anchor_key[..sec_cap.anchor_key_len],
            b"ccd:43690:0:202"
        );
        let sec_req = [DmPlacementRequest {
            id: 2,
            width: 1400.0,
            height: 920.0,
            fallback_cardinal: DM_TOPO_CARDINAL_LEFT,
            has_saved_placement: 1,
            saved_placement: sec_cap,
        }];
        let n = unsafe {
            dm_topology_resolve_virtual_placements(
                fixed.as_ptr(),
                fixed.len(),
                sec_req.as_ptr(),
                sec_req.len(),
                out.as_mut_ptr(),
                out.len(),
            )
        };
        assert_eq!(n, 1);
        assert!((out[0].x - 2560.0).abs() < 1e-6);
    }

    #[test]
    fn group_snap_and_null_guards() {
        let p = mk_item(1, (0.0, 0.0, 1920.0, 1080.0), true, false, b"primary");
        let a = mk_item(2, (1920.0, 0.0, 1200.0, 800.0), false, false, b"id:2");
        let b = mk_item(3, (3120.0, 0.0, 1200.0, 800.0), false, true, b"");
        let all = [p, a, b];
        let ids = [2u32, 3u32];
        let mut pos = [DmTopologyPos {
            id: 0,
            x: 0.0,
            y: 0.0,
        }; 3];
        // Drag group (2, 3) onto left side of primary near y = 20 -> snaps flush to x = -2400, y = 0.
        let swapped = unsafe {
            dm_topology_snap_group(
                all.as_ptr(),
                all.len(),
                ids.as_ptr(),
                ids.len(),
                -4340.0,
                20.0,
                90.0,
                pos.as_mut_ptr(),
                pos.len(),
                std::ptr::null_mut(),
                0,
                std::ptr::null_mut(),
            )
        };
        assert_eq!(swapped, 0);
        assert!((pos[1].x - (-2400.0)).abs() < 1.0);
        assert!((pos[2].x - (-1200.0)).abs() < 1.0);
        assert!(pos[1].y.abs() < 1.0);
        assert_no_overlaps(&all, &pos);

        // Null-safe empty calls.
        let vp = unsafe { dm_topology_compute_viewport(std::ptr::null(), 0, 0.0, 0.0, 20.0) };
        assert_eq!(vp.scale, 0.05);
        assert_eq!(
            unsafe {
                dm_topology_normalize_primary_origin(std::ptr::null(), 0, std::ptr::null_mut(), 0)
            },
            0
        );
        assert_eq!(
            unsafe { dm_topology_capture_placement(std::ptr::null(), 0, 1, std::ptr::null_mut()) },
            0
        );
        assert_eq!(
            unsafe {
                dm_topology_resolve_virtual_placements(
                    std::ptr::null(),
                    0,
                    std::ptr::null(),
                    0,
                    std::ptr::null_mut(),
                    0,
                )
            },
            0
        );
    }

    #[test]
    fn anchor_key_cg_id_and_id_fallback() {
        let primary = mk_item(1, (0.0, 0.0, 1920.0, 1080.0), true, false, b"primary");
        let ext = mk_item(42, (1920.0, 0.0, 1600.0, 900.0), false, false, b"");
        let fixed = [primary, ext];
        let mut saved = zero_placement();
        let cg_key = b"cg:id:42";
        saved.anchor_key[..cg_key.len()].copy_from_slice(cg_key);
        saved.anchor_key_len = cg_key.len();
        saved.offset_x = 1600.0;
        saved.offset_y = 0.0;
        saved.anchor_width = 1600.0;
        saved.anchor_height = 900.0;
        saved.target_width = 1000.0;
        saved.target_height = 800.0;

        let req = [DmPlacementRequest {
            id: 99,
            width: 1000.0,
            height: 800.0,
            fallback_cardinal: DM_TOPO_CARDINAL_RIGHT,
            has_saved_placement: 1,
            saved_placement: saved,
        }];
        let mut out = [DmTopologyPos {
            id: 0,
            x: 0.0,
            y: 0.0,
        }; 1];
        let n = unsafe {
            dm_topology_resolve_virtual_placements(
                fixed.as_ptr(),
                fixed.len(),
                req.as_ptr(),
                req.len(),
                out.as_mut_ptr(),
                out.len(),
            )
        };
        assert_eq!(n, 1);
        assert_eq!(out[0].x, 3520.0);
        assert_eq!(out[0].y, 0.0);
    }
}
