use deskmate_desktop_core::topology::{
    dm_topology_compute_viewport, dm_topology_normalize_primary_origin, dm_topology_snap_dragged,
    DmTopologyGuideLine, DmTopologyItem, DmTopologyPos,
};
use serde::{Deserialize, Serialize};

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
pub struct DisplayNode {
    pub id: u32,
    pub name: String,
    pub x: f64,
    pub y: f64,
    pub width: f64,
    pub height: f64,
    pub scale: f64,
    pub is_primary: bool,
    pub is_virtual: bool,
    pub is_deskmate_virtual: bool,
    pub anchor_key: String,
}

impl DisplayNode {
    fn to_ffi(&self) -> DmTopologyItem {
        DmTopologyItem {
            id: self.id,
            x: self.x,
            y: self.y,
            width: self.width,
            height: self.height,
            is_primary: u8::from(self.is_primary),
            is_virtual: u8::from(self.is_virtual),
            is_deskmate_virtual: u8::from(self.is_deskmate_virtual),
            is_ghost_preview: 0,
            anchor_key_ptr: self.anchor_key.as_ptr(),
            anchor_key_len: self.anchor_key.len(),
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq)]
pub struct GuideLine {
    pub is_horizontal: bool,
    pub pos: f64,
    pub start: f64,
    pub end: f64,
}

#[derive(Debug, Clone, Copy, PartialEq)]
pub struct ViewportTransform {
    pub scale: f64,
    pub origin_x: f64,
    pub origin_y: f64,
    pub offset_x: f64,
    pub offset_y: f64,
}

impl ViewportTransform {
    pub fn world_to_canvas(&self, x: f64, y: f64) -> (f64, f64) {
        (
            self.offset_x + (x - self.origin_x) * self.scale,
            self.offset_y + (y - self.origin_y) * self.scale,
        )
    }

    pub fn canvas_to_world(&self, cx: f64, cy: f64) -> (f64, f64) {
        let inv = if self.scale.abs() > 1e-9 {
            1.0 / self.scale
        } else {
            1.0
        };
        (
            self.origin_x + (cx - self.offset_x) * inv,
            self.origin_y + (cy - self.offset_y) * inv,
        )
    }
}

#[derive(Debug, Clone)]
pub struct TopologyState {
    displays: Vec<DisplayNode>,
    guides: Vec<GuideLine>,
    last_swapped: bool,
    snap_tolerance: f64,
}

impl TopologyState {
    pub fn new(displays: Vec<DisplayNode>) -> Self {
        let mut state = Self {
            displays,
            guides: Vec::new(),
            last_swapped: false,
            snap_tolerance: 180.0,
        };
        state.normalize_primary_origin();
        state
    }

    pub fn default_demo() -> Self {
        Self::new(vec![
            DisplayNode {
                id: 1,
                name: "内建视网膜显示器".to_string(),
                x: 0.0,
                y: 0.0,
                width: 1728.0,
                height: 1117.0,
                scale: 2.0,
                is_primary: true,
                is_virtual: false,
                is_deskmate_virtual: false,
                anchor_key: "primary".to_string(),
            },
            DisplayNode {
                id: 1001,
                name: "MatePad Pro (DeskMate)".to_string(),
                x: 1728.0,
                y: 80.0,
                width: 1400.0,
                height: 960.0,
                scale: 2.0,
                is_primary: false,
                is_virtual: true,
                is_deskmate_virtual: true,
                anchor_key: "dm:matepad-pro".to_string(),
            },
            DisplayNode {
                id: 1002,
                name: "Android 平板副屏".to_string(),
                x: -1280.0,
                y: 120.0,
                width: 1280.0,
                height: 800.0,
                scale: 2.0,
                is_primary: false,
                is_virtual: true,
                is_deskmate_virtual: true,
                anchor_key: "dm:android-tab".to_string(),
            },
        ])
    }

    pub fn displays(&self) -> &[DisplayNode] {
        &self.displays
    }

    pub fn guides(&self) -> &[GuideLine] {
        &self.guides
    }

    pub fn last_swapped(&self) -> bool {
        self.last_swapped
    }

    pub fn set_displays(&mut self, displays: Vec<DisplayNode>) {
        self.displays = displays;
        self.guides.clear();
        self.last_swapped = false;
        self.normalize_primary_origin();
    }

    pub fn clear_guides(&mut self) {
        self.guides.clear();
    }

    pub fn reset_demo(&mut self) {
        *self = Self::default_demo();
    }

    pub fn compute_viewport(
        &self,
        canvas_w: f64,
        canvas_h: f64,
        padding: f64,
    ) -> ViewportTransform {
        let ffi_items: Vec<DmTopologyItem> = self.displays.iter().map(DisplayNode::to_ffi).collect();
        // SAFETY: `ffi_items` lives for the duration of the call and holds valid
        // `anchor_key` pointers referencing `self.displays`.
        let vp = unsafe {
            dm_topology_compute_viewport(
                ffi_items.as_ptr(),
                ffi_items.len(),
                canvas_w.max(1.0),
                canvas_h.max(1.0),
                padding.max(0.0),
            )
        };
        ViewportTransform {
            scale: vp.scale,
            origin_x: vp.origin_x,
            origin_y: vp.origin_y,
            offset_x: vp.offset_x,
            offset_y: vp.offset_y,
        }
    }

    pub fn normalize_primary_origin(&mut self) {
        if self.displays.is_empty() {
            return;
        }
        let ffi_items: Vec<DmTopologyItem> = self.displays.iter().map(DisplayNode::to_ffi).collect();
        let mut out = vec![
            DmTopologyPos {
                id: 0,
                x: 0.0,
                y: 0.0,
            };
            ffi_items.len()
        ];
        // SAFETY: `ffi_items` and `out` are valid initialized slices for the call.
        let count = unsafe {
            dm_topology_normalize_primary_origin(
                ffi_items.as_ptr(),
                ffi_items.len(),
                out.as_mut_ptr(),
                out.len(),
            )
        };
        for pos in out.iter().take(count) {
            if let Some(d) = self.displays.iter_mut().find(|d| d.id == pos.id) {
                d.x = pos.x;
                d.y = pos.y;
            }
        }
    }

    /// Snaps a dragged display using `desktop-core`'s `dm_topology_snap_dragged`.
    /// Returns `true` if the drag caused a swap with another display.
    pub fn drag_to(&mut self, dragged_id: u32, cand_x: f64, cand_y: f64) -> bool {
        if self.displays.is_empty() {
            return false;
        }
        let ffi_items: Vec<DmTopologyItem> = self.displays.iter().map(DisplayNode::to_ffi).collect();
        let mut out_pos = vec![
            DmTopologyPos {
                id: 0,
                x: 0.0,
                y: 0.0,
            };
            ffi_items.len()
        ];
        let mut out_guides = vec![
            DmTopologyGuideLine {
                is_horizontal: 0,
                pos: 0.0,
                start: 0.0,
                end: 0.0,
            };
            16
        ];
        let mut guides_len: usize = 0;

        // SAFETY: all input/output buffers and `guides_len` are valid for the call.
        let swapped = unsafe {
            dm_topology_snap_dragged(
                ffi_items.as_ptr(),
                ffi_items.len(),
                dragged_id,
                cand_x,
                cand_y,
                self.snap_tolerance,
                out_pos.as_mut_ptr(),
                out_pos.len(),
                out_guides.as_mut_ptr(),
                out_guides.len(),
                &mut guides_len,
            )
        } != 0;

        for pos in &out_pos {
            if let Some(d) = self.displays.iter_mut().find(|d| d.id == pos.id) {
                d.x = pos.x;
                d.y = pos.y;
            }
        }
        self.guides = out_guides
            .into_iter()
            .take(guides_len)
            .map(|g| GuideLine {
                is_horizontal: g.is_horizontal != 0,
                pos: g.pos,
                start: g.start,
                end: g.end,
            })
            .collect();
        self.last_swapped = swapped;
        swapped
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn normalizes_primary_display_to_origin() {
        let topo = TopologyState::new(vec![
            DisplayNode {
                id: 1,
                name: "Main".into(),
                x: 300.0,
                y: 200.0,
                width: 1920.0,
                height: 1080.0,
                scale: 1.0,
                is_primary: true,
                is_virtual: false,
                is_deskmate_virtual: false,
                anchor_key: "primary".into(),
            },
            DisplayNode {
                id: 2,
                name: "Sub".into(),
                x: 2220.0,
                y: 200.0,
                width: 1280.0,
                height: 800.0,
                scale: 2.0,
                is_primary: false,
                is_virtual: true,
                is_deskmate_virtual: true,
                anchor_key: "sub".into(),
            },
        ]);
        assert_eq!(topo.displays()[0].x, 0.0);
        assert_eq!(topo.displays()[0].y, 0.0);
        assert_eq!(topo.displays()[1].x, 1920.0);
        assert_eq!(topo.displays()[1].y, 0.0);
    }

    #[test]
    fn drag_snaps_to_adjacent_edge_without_overlap() {
        let mut topo = TopologyState::new(vec![
            DisplayNode {
                id: 1,
                name: "Primary".into(),
                x: 0.0,
                y: 0.0,
                width: 1920.0,
                height: 1080.0,
                scale: 1.0,
                is_primary: true,
                is_virtual: false,
                is_deskmate_virtual: false,
                anchor_key: "primary".into(),
            },
            DisplayNode {
                id: 2,
                name: "Secondary".into(),
                x: 1920.0,
                y: 0.0,
                width: 1280.0,
                height: 800.0,
                scale: 2.0,
                is_primary: false,
                is_virtual: true,
                is_deskmate_virtual: true,
                anchor_key: "dm:sec".into(),
            },
        ]);

        // Slightly past the right edge and slightly offset from top -> should snap cleanly.
        let swapped = topo.drag_to(2, 1945.0, 22.0);
        assert!(!swapped);
        let sec = topo.displays().iter().find(|d| d.id == 2).unwrap();
        assert!((sec.x - 1920.0).abs() < 1.0, "expected x≈1920, got {}", sec.x);
        assert!(sec.y.abs() < 1.0, "expected y≈0, got {}", sec.y);
    }

    #[test]
    fn viewport_round_trips_coordinates() {
        let topo = TopologyState::default_demo();
        let vp = topo.compute_viewport(640.0, 280.0, 24.0);
        assert!(vp.scale > 0.0);
        let (cx, cy) = vp.world_to_canvas(0.0, 0.0);
        let (wx, wy) = vp.canvas_to_world(cx, cy);
        assert!((wx).abs() < 1e-6);
        assert!((wy).abs() < 1e-6);
    }
}
