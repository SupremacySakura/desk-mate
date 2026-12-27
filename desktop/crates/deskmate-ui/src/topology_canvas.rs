use deskmate_app::{
    active_first_extension_hint, compute_onboarding_mode, is_video_work_mode, work_mode_label,
    AddDeviceTab, AppState, DeviceCard, DevicePriorityTier, DisplayNode, DisplayPosition,
    DisplayScalePreset, OnboardingMode, TopologyState, ViewportTransform,
};
use deskmate_ui_kit::{
    flat_action_button, glyph, mono_font_family, plus_icon, primary_button, scope_icon,
    secondary_button, Palette, Radii,
};
use gpui::{
    canvas, div, fill, linear_color_stop, linear_gradient, point, prelude::*, px, quad, rgba,
    size, App, BorderStyle, Bounds, FontWeight, Hsla, MouseButton, MouseDownEvent, MouseMoveEvent,
    MouseUpEvent, Pixels, SharedString, Window,
};
use std::cell::RefCell;
use std::rc::Rc;

#[derive(Debug, Clone, Copy)]
pub struct DragSession {
    pub display_id: u32,
    pub grab_offset_world: (f64, f64),
    pub is_ghost: bool,
    /// Viewport frozen on pointer down so dragging never causes a rescale feedback flicker loop.
    pub frozen_viewport: ViewportTransform,
}

pub const GHOST_DISPLAY_ID: u32 = 0xFFFF_FFFE;
/// Below this stage width (px), secondary quick-bar controls collapse into the "更多" menu.
pub const NARROW_QUICK_BAR_WIDTH: f32 = 780.0;

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct MirrorAssociationBadge {
    pub device_id: String,
    pub device_name: String,
    pub source_name: String,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct InputShareBoundaryBadge {
    pub device_id: String,
    pub device_name: String,
    pub label: String,
}

/// Computes mirror-source association badges for online Mirror (`3`) devices without creating
/// extra extended desktop display tiles (T18 / PRD 6.2).
pub fn mirror_associations(state: &AppState) -> Vec<MirrorAssociationBadge> {
    let default_primary = state
        .topology
        .displays()
        .iter()
        .find(|d| d.is_primary)
        .map(|d| d.name.as_str())
        .or_else(|| state.physical_displays.first().map(|d| d.name.as_str()))
        .unwrap_or("主屏");

    state
        .devices
        .iter()
        .filter(|d| d.is_online() && d.work_mode == 3)
        .map(|d| {
            let source_name = d
                .mirror_source_display_id
                .and_then(|sid| {
                    state
                        .physical_displays
                        .iter()
                        .find(|pd| pd.id == sid)
                        .map(|pd| pd.name.as_str())
                        .or_else(|| {
                            state
                                .topology
                                .displays()
                                .iter()
                                .find(|nd| nd.id == sid)
                                .map(|nd| nd.name.as_str())
                        })
                })
                .unwrap_or(default_primary)
                .to_string();
            MirrorAssociationBadge {
                device_id: d.id.clone(),
                device_name: d.name.clone(),
                source_name,
            }
        })
        .collect()
}

/// Computes logical crossing-zone badges for verified online InputShare (`5`) devices.
/// Unverified devices, KeyboardTrackpad (`2`), and DrawingTablet (`4`) stay in sidebar only!
pub fn input_share_boundary_badges(state: &AppState) -> Vec<InputShareBoundaryBadge> {
    state
        .devices
        .iter()
        .filter(|d| d.is_online() && d.work_mode == 5 && d.aoa_hid_verified)
        .map(|d| InputShareBoundaryBadge {
            device_id: d.id.clone(),
            device_name: d.name.clone(),
            label: "键鼠穿屏区 · 不建虚拟屏".to_string(),
        })
        .collect()
}

fn resolve_mirror_source_name(state: &AppState, dev: &DeviceCard) -> String {
    let default_primary = state
        .topology
        .displays()
        .iter()
        .find(|d| d.is_primary)
        .map(|d| d.name.as_str())
        .or_else(|| state.physical_displays.first().map(|d| d.name.as_str()))
        .unwrap_or("主屏");
    dev.mirror_source_display_id
        .and_then(|sid| {
            state
                .physical_displays
                .iter()
                .find(|pd| pd.id == sid)
                .map(|pd| pd.name.as_str())
                .or_else(|| {
                    state
                        .topology
                        .displays()
                        .iter()
                        .find(|nd| nd.id == sid)
                        .map(|nd| nd.name.as_str())
                })
        })
        .unwrap_or(default_primary)
        .to_string()
}

fn next_position(pos: DisplayPosition) -> DisplayPosition {
    match pos {
        DisplayPosition::Right => DisplayPosition::Bottom,
        DisplayPosition::Bottom => DisplayPosition::Left,
        DisplayPosition::Left => DisplayPosition::Top,
        DisplayPosition::Top => DisplayPosition::Right,
    }
}

/// Builds the real OS display tiles shown on the canvas:
/// - Physical displays and Extended virtual displays (`work_mode == 1`).
/// - Dashed "副屏预览" ghost tile when no DeskMate virtual display is active and
///   `auto_virtual_display` is enabled.
/// - Mirror (`3`), KeyboardTrackpad (`2`), DrawingTablet (`4`), and InputShare (`5`)
///   devices NEVER create fake display tiles.
pub fn build_display_items(state: &AppState) -> Vec<DisplayNode> {
    let mut list = state.topology.displays().to_vec();
    if list.is_empty() {
        list.push(DisplayNode {
            id: 1,
            name: "主屏".to_string(),
            x: 0.0,
            y: 0.0,
            width: 1728.0,
            height: 1117.0,
            scale: 2.0,
            is_primary: true,
            is_virtual: false,
            is_deskmate_virtual: false,
            anchor_key: "primary".to_string(),
        });
    }

    let has_virtual = list.iter().any(|d| d.is_deskmate_virtual);
    if !has_virtual && state.auto_virtual_display {
        let primary = list
            .iter()
            .find(|d| d.is_primary)
            .cloned()
            .unwrap_or_else(|| list[0].clone());
        let (mut min_x, mut min_y, mut max_x, mut max_y) = (
            primary.x,
            primary.y,
            primary.x + primary.width,
            primary.y + primary.height,
        );
        for d in &list {
            min_x = min_x.min(d.x);
            min_y = min_y.min(d.y);
            max_x = max_x.max(d.x + d.width);
            max_y = max_y.max(d.y + d.height);
        }
        let gw = (primary.width * 0.72).round().max(900.0);
        let gh = (primary.height * 0.72).round().max(600.0);
        let (gx, gy) = match state.default_position {
            DisplayPosition::Right => (max_x, primary.y + (primary.height - gh) * 0.5),
            DisplayPosition::Left => (min_x - gw, primary.y + (primary.height - gh) * 0.5),
            DisplayPosition::Top => (primary.x + (primary.width - gw) * 0.5, min_y - gh),
            DisplayPosition::Bottom => (primary.x + (primary.width - gw) * 0.5, max_y),
        };
        list.push(DisplayNode {
            id: GHOST_DISPLAY_ID,
            name: "副屏预览".to_string(),
            x: gx,
            y: gy,
            width: gw,
            height: gh,
            scale: 2.0,
            is_primary: false,
            is_virtual: true,
            is_deskmate_virtual: true,
            anchor_key: "ghost".to_string(),
        });
    }
    list
}

/// 3-stop gradient color stops matching `SpatialDisplayArrangerView.swift:529-605`.
fn tile_stops(item: &DisplayNode, index: usize, p: &Palette) -> (Hsla, Hsla, Hsla, Hsla) {
    if item.id == GHOST_DISPLAY_ID {
        let mut c1 = p.card;
        c1.a = 0.55;
        let mut c2 = p.well_hi;
        c2.a = 0.65;
        return (c1, c2, c2, gpui::transparent_black());
    }
    if item.is_deskmate_virtual {
        if index.is_multiple_of(2) {
            return (
                rgba(0x3B2F63FF).into(),
                rgba(0xC05C7EFF).into(),
                rgba(0xF3826FFF).into(),
                rgba(0xFFD7AA47).into(),
            );
        }
        return (
            rgba(0x1E3A5FFF).into(),
            rgba(0x2C5E8AFF).into(),
            rgba(0xD97757FF).into(),
            rgba(0xFFD7AA42).into(),
        );
    }
    if item.is_primary {
        return (
            rgba(0x1E293BFF).into(),
            rgba(0x334155FF).into(),
            rgba(0x0F172AFF).into(),
            rgba(0x67E8F947).into(),
        );
    }
    (
        rgba(0x172554FF).into(),
        rgba(0x312E81FF).into(),
        rgba(0x0F172AFF).into(),
        rgba(0x67E8F940).into(),
    )
}

pub type DragDownCallback = Rc<dyn Fn(u32, (f64, f64), bool, ViewportTransform, &mut Window, &mut App)>;
pub type DragMoveCallback = Rc<dyn Fn((f64, f64), &mut Window, &mut App)>;
pub type TopoActionCallback = Rc<dyn Fn(&mut Window, &mut App)>;
pub type ScaleSelectCallback = Rc<dyn Fn(DisplayScalePreset, &mut Window, &mut App)>;
pub type TransportSwitchCallback = Rc<dyn Fn(u64, String, &mut Window, &mut App)>;
pub type AddTabCallback = Rc<dyn Fn(AddDeviceTab, &mut Window, &mut App)>;
pub type PositionSelectCallback = Rc<dyn Fn(DisplayPosition, &mut Window, &mut App)>;
pub type PrioritySelectCallback = Rc<dyn Fn(DevicePriorityTier, &mut Window, &mut App)>;
pub type MoreMenuCallback = Rc<dyn Fn(String, Pixels, Pixels, &mut Window, &mut App)>;

pub struct TopologyCallbacks {
    pub on_down: DragDownCallback,
    pub on_move: DragMoveCallback,
    pub on_up: TopoActionCallback,
    pub on_open_add: TopoActionCallback,
    pub on_open_add_tab: AddTabCallback,
    pub on_usb_hint: TopoActionCallback,
    pub on_dismiss_ext_hint: TopoActionCallback,
    pub on_toggle_mirror: TopoActionCallback,
    pub on_refresh: TopoActionCallback,
    pub on_select_scale: ScaleSelectCallback,
    pub on_switch_transport: TransportSwitchCallback,
    pub on_toggle_audio: TopoActionCallback,
    pub on_set_position: PositionSelectCallback,
    pub on_set_priority: PrioritySelectCallback,
    pub on_open_input_settings: TopoActionCallback,
    pub on_emergency_stop_share: TopoActionCallback,
    pub on_open_more_menu: MoreMenuCallback,
}

/// Computes screen-space tile rectangles `(id, name, x, y, w, h)` for a given canvas size.
/// Shared by both `render_topology_stage` and `--smoke-test` viewport verification.
pub fn compute_tile_rects(
    state: &AppState,
    canvas_w: f64,
    canvas_h: f64,
) -> Vec<(u32, String, f32, f32, f32, f32)> {
    let items = build_display_items(state);
    let vp = TopologyState::new(items.clone()).compute_viewport(canvas_w, canvas_h, 46.0);
    items
        .into_iter()
        .map(|item| {
            let (rx, ry) = vp.world_to_canvas(item.x, item.y);
            let tw = ((item.width * vp.scale) as f32).max(56.0);
            let th = ((item.height * vp.scale) as f32).max(40.0);
            (item.id, item.name, rx as f32, ry as f32, tw, th)
        })
        .collect()
}

/// Returns the non-blocking bottom quick bar mode profile for layout verification & rendering.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct QuickBarPlan {
    pub device_id: String,
    pub work_mode: i32,
    pub show_scale: bool,
    pub show_position: bool,
    pub show_audio: bool,
    pub show_priority: bool,
    pub show_mirror_hint: bool,
    pub show_input_shortcut: bool,
    pub show_tablet_hint: bool,
    pub show_emergency_stop: bool,
    pub collapsed_secondary: bool,
}

/// Computes which quick-bar controls appear for the strictly selected device at `stage_width`.
/// `show_emergency_stop` is ALWAYS true for InputShare (`5`) even on narrow viewports.
pub fn plan_quick_bar(state: &AppState, stage_width: f32) -> Option<QuickBarPlan> {
    let dev = state.selected_device()?;
    if !dev.is_online() {
        return None;
    }
    let narrow = stage_width < NARROW_QUICK_BAR_WIDTH;
    let is_input_share_active =
        state.input_focus.active_remote_device() == Some(dev.id.as_str());
    Some(QuickBarPlan {
        device_id: dev.id.clone(),
        work_mode: dev.work_mode,
        show_scale: !narrow && dev.work_mode == 1 && dev.hi_dpi_capable,
        show_position: !narrow && dev.work_mode == 1,
        show_audio: !narrow && is_video_work_mode(dev.work_mode),
        show_priority: !narrow,
        show_mirror_hint: dev.work_mode == 3,
        show_input_shortcut: dev.work_mode == 2,
        show_tablet_hint: dev.work_mode == 4,
        show_emergency_stop: dev.work_mode == 5 || is_input_share_active,
        collapsed_secondary: narrow,
    })
}

/// Renders the proportional multi-display topology stage (T18) plus a dedicated non-blocking
/// bottom quick control bar strictly targeting `state.selected_device()` (T19).
pub fn render_topology_stage(
    p: &Palette,
    state: &AppState,
    drag_state: &Option<DragSession>,
    last_bounds: Rc<RefCell<Option<Bounds<Pixels>>>>,
    callbacks: TopologyCallbacks,
) -> impl IntoElement {
    let items = build_display_items(state);
    let guides = state.topology.guides().to_vec();
    let is_swap = state.topology.last_swapped();
    let dragged_id = drag_state.map(|d| d.display_id);
    let selected_id = state
        .selected_display_id
        .or_else(|| items.first().map(|d| d.id));
    let selected_item = items
        .iter()
        .find(|d| Some(d.id) == selected_id)
        .cloned()
        .or_else(|| items.first().cloned());

    let palette = *p;
    let accent = palette.accent;
    let guide_color: Hsla = if is_swap { palette.warning } else { accent };
    let bounds_for_paint = Rc::clone(&last_bounds);
    let bounds_for_down = Rc::clone(&last_bounds);
    let bounds_for_move = Rc::clone(&last_bounds);
    let items_for_hit = items.clone();
    let items_for_canvas = items.clone();
    let on_down = callbacks.on_down;
    let on_move = callbacks.on_move;
    let on_up_a = Rc::clone(&callbacks.on_up);
    let on_up_b = callbacks.on_up;

    let drag_frozen_vp = drag_state.map(|d| d.frozen_viewport);
    let onboarding_mode = compute_onboarding_mode(state);
    let first_ext_hint = active_first_extension_hint(state);
    let mirror_badges = mirror_associations(state);
    let crossing_badges = input_share_boundary_badges(state);

    // Strictly target selected_device() — NEVER active_perf_device()!
    let selected_online = state.selected_device().filter(|d| d.is_online());
    let supports_video_toggle = selected_online.is_some_and(|d| is_video_work_mode(d.work_mode));
    let is_mirroring = selected_online.is_some_and(|d| d.work_mode == 3);
    let selected_mode_label = selected_online
        .map(|d| work_mode_label(d.work_mode))
        .unwrap_or("扩展副屏");

    let stage_width = (*last_bounds.borrow())
        .map(|b| f32::from(b.size.width))
        .unwrap_or(820.0);
    let quick_plan = plan_quick_bar(state, stage_width);

    let on_open_add_for_returning = Rc::clone(&callbacks.on_open_add);
    let on_open_add_tab_pair = Rc::clone(&callbacks.on_open_add_tab);
    let on_open_add_tab_dl = Rc::clone(&callbacks.on_open_add_tab);
    let on_usb_hint = Rc::clone(&callbacks.on_usb_hint);
    let on_dismiss_ext_hint = Rc::clone(&callbacks.on_dismiss_ext_hint);

    // Outer stage shell holds: (1) interactive display canvas (`flex_1`, never blocked!)
    // and (2) dedicated bottom quick control strip (`flex_none`).
    div()
        .id("oink-topology-stage")
        .size_full()
        .min_h(px(280.0))
        .rounded(Radii::STAGE)
        .bg(palette.well)
        .overflow_hidden()
        .flex()
        .flex_col()
        // 1. Upper interactive display canvas
        .child(
            div()
                .id("oink-topology-canvas-area")
                .flex_1()
                .min_h(px(200.0))
                .w_full()
                .relative()
                .overflow_hidden()
                .on_mouse_down(MouseButton::Left, move |ev: &MouseDownEvent, window, cx| {
                    let Some(bounds) = *bounds_for_down.borrow() else {
                        return;
                    };
                    let local_x = f32::from(ev.position.x - bounds.origin.x) as f64;
                    let local_y = f32::from(ev.position.y - bounds.origin.y) as f64;
                    let w = f32::from(bounds.size.width) as f64;
                    let h = f32::from(bounds.size.height) as f64;
                    let vp = TopologyState::new(items_for_hit.clone()).compute_viewport(w, h, 46.0);
                    let (wx, wy) = vp.canvas_to_world(local_x, local_y);

                    for d in items_for_hit.iter().rev() {
                        if wx >= d.x && wx <= d.x + d.width && wy >= d.y && wy <= d.y + d.height {
                            on_down(
                                d.id,
                                (wx - d.x, wy - d.y),
                                d.id == GHOST_DISPLAY_ID,
                                vp,
                                window,
                                cx,
                            );
                            break;
                        }
                    }
                })
                .on_mouse_move(move |ev: &MouseMoveEvent, window, cx| {
                    let Some(bounds) = *bounds_for_move.borrow() else {
                        return;
                    };
                    let local_x = f32::from(ev.position.x - bounds.origin.x) as f64;
                    let local_y = f32::from(ev.position.y - bounds.origin.y) as f64;
                    on_move((local_x, local_y), window, cx);
                })
                .on_mouse_up(MouseButton::Left, move |_: &MouseUpEvent, window, cx| {
                    on_up_a(window, cx);
                })
                .on_mouse_up_out(MouseButton::Left, move |_: &MouseUpEvent, window, cx| {
                    on_up_b(window, cx);
                })
                // Canvas guide layer
                .child(
                    canvas(
                        move |bounds, window, _| {
                            let prev = *bounds_for_paint.borrow();
                            let size_changed = prev.is_none_or(|pb| {
                                (f32::from(pb.size.width) - f32::from(bounds.size.width)).abs() > 1.5
                                    || (f32::from(pb.size.height) - f32::from(bounds.size.height))
                                        .abs()
                                        > 1.5
                            });
                            *bounds_for_paint.borrow_mut() = Some(bounds);
                            if size_changed
                                && drag_frozen_vp.is_none()
                                && f32::from(bounds.size.width) > 10.0
                            {
                                window.request_animation_frame();
                            }
                            bounds
                        },
                        move |bounds, _, window, _| {
                            if guides.is_empty() {
                                return;
                            }
                            let w = f32::from(bounds.size.width) as f64;
                            let h = f32::from(bounds.size.height) as f64;
                            let vp = drag_frozen_vp.unwrap_or_else(|| {
                                TopologyState::new(items_for_canvas.clone())
                                    .compute_viewport(w, h, 46.0)
                            });
                            for g in &guides {
                                if g.is_horizontal {
                                    let (x1, y) = vp.world_to_canvas(g.start, g.pos);
                                    let (x2, _) = vp.world_to_canvas(g.end, g.pos);
                                    let mut sx = x1.min(x2) as f32;
                                    let end = x1.max(x2) as f32;
                                    while sx < end {
                                        let seg = (end - sx).min(4.0);
                                        window.paint_quad(fill(
                                            Bounds::new(
                                                point(
                                                    bounds.origin.x + px(sx),
                                                    bounds.origin.y + px(y as f32),
                                                ),
                                                size(px(seg), px(1.3)),
                                            ),
                                            guide_color,
                                        ));
                                        sx += 8.0;
                                    }
                                } else {
                                    let (x, y1) = vp.world_to_canvas(g.pos, g.start);
                                    let (_, y2) = vp.world_to_canvas(g.pos, g.end);
                                    let mut sy = y1.min(y2) as f32;
                                    let end = y1.max(y2) as f32;
                                    while sy < end {
                                        let seg = (end - sy).min(4.0);
                                        window.paint_quad(fill(
                                            Bounds::new(
                                                point(
                                                    bounds.origin.x + px(x as f32),
                                                    bounds.origin.y + px(sy),
                                                ),
                                                size(px(1.3), px(seg)),
                                            ),
                                            guide_color,
                                        ));
                                        sy += 8.0;
                                    }
                                }
                            }
                        },
                    )
                    .absolute()
                    .inset_0(),
                )
                // Proportional Display Tiles (physical + Extended virtual only)
                .children({
                    let last_b = *last_bounds.borrow();
                    let (w, h) = last_b
                        .map(|b| {
                            (
                                f32::from(b.size.width) as f64,
                                f32::from(b.size.height) as f64,
                            )
                        })
                        .unwrap_or((760.0, 480.0));
                    let vp = drag_frozen_vp.unwrap_or_else(|| {
                        TopologyState::new(items.clone()).compute_viewport(w, h, 46.0)
                    });

                    items.into_iter().enumerate().map(move |(idx, item)| {
                        let (rx, ry) = vp.world_to_canvas(item.x, item.y);
                        let tw = ((item.width * vp.scale) as f32).max(56.0);
                        let th = ((item.height * vp.scale) as f32).max(40.0);
                        let is_ghost = item.id == GHOST_DISPLAY_ID;
                        let is_virtual = item.is_deskmate_virtual;
                        let is_dragged = dragged_id == Some(item.id);
                        let is_focused = selected_id == Some(item.id);
                        let show_accent_ring = (is_virtual && !is_ghost && is_focused)
                            || is_dragged
                            || (!is_ghost && is_focused);

                        let (c_start, c_mid, c_end, glow_color) = tile_stops(&item, idx, &palette);
                        let mut mid_overlay = c_mid;
                        mid_overlay.a = if is_ghost { 0.0 } else { 0.48 };

                        let border_color = if is_ghost {
                            palette.line2
                        } else if show_accent_ring {
                            palette.accent
                        } else {
                            rgba(0xFFFFFF1A).into()
                        };
                        let target_border_w = if is_dragged {
                            2.8_f32
                        } else if show_accent_ring {
                            2.2_f32
                        } else {
                            1.0_f32
                        };

                        let sub_label = if is_ghost {
                            "拖动设定方位".to_string()
                        } else {
                            format!(
                                "{} × {}",
                                (item.width * item.scale).round() as i32,
                                (item.height * item.scale).round() as i32
                            )
                        };

                        let label_bg: Hsla = if is_ghost {
                            rgba(0xFFFFFFD1).into()
                        } else {
                            rgba(0xFFFFFFED).into()
                        };

                        let inner_content = div()
                            .size_full()
                            .relative()
                            .flex()
                            .items_center()
                            .justify_center()
                            .when(!is_ghost, |d| {
                                let glow_r = tw.max(th) * 0.62;
                                let glow_x = if is_virtual {
                                    -glow_r * 0.25
                                } else {
                                    tw - glow_r * 0.75
                                };
                                let glow_y = -glow_r * 0.42;
                                let mut soft_glow_outer = glow_color;
                                soft_glow_outer.a *= 0.45;
                                d.child(
                                    div()
                                        .absolute()
                                        .inset_0()
                                        .bg(linear_gradient(
                                            180.0,
                                            linear_color_stop(gpui::transparent_black(), 0.0),
                                            linear_color_stop(mid_overlay, 0.50),
                                        )),
                                )
                                .child(
                                    div()
                                        .absolute()
                                        .left(px(glow_x))
                                        .top(px(glow_y))
                                        .size(px(glow_r))
                                        .rounded(Radii::PILL)
                                        .bg(soft_glow_outer),
                                )
                            })
                            .when(tw >= 72.0 && th >= 44.0, |d| {
                                d.child(
                                    div()
                                        .relative()
                                        .px(px(12.0))
                                        .py(px(5.5))
                                        .rounded(px(9.0))
                                        .bg(label_bg)
                                        .shadow_md()
                                        .flex()
                                        .flex_col()
                                        .items_center()
                                        .gap(px(1.5))
                                        .max_w(px((tw - 16.0).max(40.0)))
                                        .overflow_hidden()
                                        .child(
                                            div()
                                                .max_w_full()
                                                .truncate()
                                                .text_size(px(11.0))
                                                .font_weight(FontWeight::BOLD)
                                                .text_color(rgba(0x1B1C22FF))
                                                .child(item.name.clone()),
                                        )
                                        .child(
                                            div()
                                                .font_family(mono_font_family())
                                                .text_size(px(9.5))
                                                .font_weight(FontWeight::MEDIUM)
                                                .text_color(rgba(0x5F606AFF))
                                                .whitespace_nowrap()
                                                .child(sub_label),
                                        ),
                                )
                            });

                        div()
                            .absolute()
                            .left(px(rx as f32))
                            .top(px(ry as f32))
                            .w(px(tw))
                            .h(px(th))
                            .rounded(Radii::TILE)
                            .bg(linear_gradient(
                                135.0,
                                linear_color_stop(c_start, 0.0),
                                linear_color_stop(c_end, 1.0),
                            ))
                            .border(px(target_border_w))
                            .border_color(border_color)
                            .when(is_ghost, |d| d.border_dashed())
                            .when(is_dragged, |d| d.shadow_lg())
                            .overflow_hidden()
                            .cursor_pointer()
                            .child(inner_content)
                            .into_any_element()
                    })
                })
                // T18: Logical mirror-source association pills & verified InputShare crossing zones
                .when(
                    !mirror_badges.is_empty() || !crossing_badges.is_empty(),
                    |stage| {
                        stage.child(
                            div()
                                .id("topo-logical-role-badges")
                                .absolute()
                                .bottom(px(12.0))
                                .right(px(14.0))
                                .max_w(px((stage_width - 28.0).max(200.0)))
                                .flex()
                                .flex_col()
                                .items_end()
                                .gap(px(6.0))
                                .on_mouse_down(MouseButton::Left, |_, _, cx| cx.stop_propagation())
                                .children(mirror_badges.into_iter().map(|mb| {
                                    div()
                                        .max_w_full()
                                        .px(px(10.0))
                                        .py(px(5.0))
                                        .rounded(Radii::PILL)
                                        .bg(palette.card)
                                        .border_1()
                                        .border_color(palette.accent_border)
                                        .flex()
                                        .items_center()
                                        .gap(px(6.0))
                                        .child(glyph("video", px(12.0), palette.accent_deep))
                                        .child(
                                            div()
                                                .min_w_0()
                                                .truncate()
                                                .text_size(px(11.0))
                                                .font_weight(FontWeight::MEDIUM)
                                                .text_color(palette.text)
                                                .child(format!(
                                                    "{} · 镜像自 {}",
                                                    mb.device_name, mb.source_name
                                                )),
                                        )
                                }))
                                .children(crossing_badges.into_iter().map(|cb| {
                                    div()
                                        .max_w_full()
                                        .px(px(10.0))
                                        .py(px(5.0))
                                        .rounded(Radii::TILE)
                                        .bg(palette.card)
                                        .border_1()
                                        .border_dashed()
                                        .border_color(palette.accent)
                                        .flex()
                                        .items_center()
                                        .gap(px(6.0))
                                        .child(glyph("keyboard", px(12.0), palette.accent_deep))
                                        .child(
                                            div()
                                                .min_w_0()
                                                .truncate()
                                                .text_size(px(11.0))
                                                .font_weight(FontWeight::MEDIUM)
                                                .text_color(palette.text)
                                                .child(format!("{} · {}", cb.device_name, cb.label)),
                                        )
                                })),
                        )
                    },
                )
                // Top-left dismissible first-extension directional hint banner (T32)
                .when_some(first_ext_hint, |stage, hint_text| {
                    let dismiss = Rc::clone(&on_dismiss_ext_hint);
                    stage.child(
                        div()
                            .id("topo-first-ext-hint")
                            .absolute()
                            .top(px(14.0))
                            .left(px(14.0))
                            .max_w(px(460.0))
                            .flex()
                            .items_center()
                            .gap(px(8.0))
                            .px(px(12.0))
                            .py(px(7.0))
                            .rounded(Radii::PILL)
                            .bg(palette.card)
                            .border_1()
                            .border_color(palette.accent_border)
                            .shadow_md()
                            .on_mouse_down(MouseButton::Left, |_, _, cx| cx.stop_propagation())
                            .child(glyph("info", px(13.0), palette.accent_deep))
                            .child(
                                div()
                                    .flex_1()
                                    .min_w_0()
                                    .text_size(px(12.0))
                                    .font_weight(FontWeight::MEDIUM)
                                    .text_color(palette.text)
                                    .child(hint_text),
                            )
                            .child(
                                flat_action_button("topo-dismiss-ext-hint", &palette, "知道了")
                                    .on_click(move |_, w, cx| dismiss(w, cx)),
                            ),
                    )
                })
                // Returning user light empty hint (T13)
                .when(onboarding_mode == OnboardingMode::ReturningNoOnline, |stage| {
                    let open_add = Rc::clone(&on_open_add_for_returning);
                    stage.child(
                        div()
                            .id("topo-returning-hint")
                            .absolute()
                            .top(px(14.0))
                            .left(px(14.0))
                            .flex()
                            .items_center()
                            .gap(px(8.0))
                            .px(px(12.0))
                            .py(px(6.0))
                            .rounded(Radii::PILL)
                            .bg(palette.card)
                            .border_1()
                            .border_color(palette.line)
                            .on_mouse_down(MouseButton::Left, |_, _, cx| cx.stop_propagation())
                            .child(glyph("link", px(12.5), palette.text2))
                            .child(
                                div()
                                    .text_size(px(12.0))
                                    .font_weight(FontWeight::MEDIUM)
                                    .text_color(palette.text2)
                                    .child("当前无在线设备"),
                            )
                            .child(
                                secondary_button(
                                    "topo-returning-add",
                                    &palette,
                                    "添加设备",
                                    state.reduced_motion,
                                )
                                .on_click(move |_, w, cx| open_add(w, cx)),
                            ),
                    )
                })
                // Embedded non-blocking first-time onboarding card inside the topology stage (T13)
                .when(onboarding_mode == OnboardingMode::FirstTimeEmbedded, |stage| {
                    let usb_cb = Rc::clone(&on_usb_hint);
                    let pair_cb = Rc::clone(&on_open_add_tab_pair);
                    let dl_cb = Rc::clone(&on_open_add_tab_dl);
                    stage.child(
                        div()
                            .id("topo-onboarding-overlay")
                            .absolute()
                            .inset_0()
                            .flex()
                            .items_center()
                            .justify_center()
                            .p(px(24.0))
                            .child(
                                div()
                                    .w_full()
                                    .max_w(px(460.0))
                                    .p(px(24.0))
                                    .rounded(Radii::CARD)
                                    .bg(palette.card)
                                    .border_1()
                                    .border_color(palette.line)
                                    .shadow_md()
                                    .flex()
                                    .flex_col()
                                    .items_center()
                                    .gap(px(14.0))
                                    .on_mouse_down(MouseButton::Left, |_, _, cx| {
                                        cx.stop_propagation();
                                    })
                                    .child(
                                        div()
                                            .size(px(40.0))
                                            .rounded(px(12.0))
                                            .bg(palette.accent_soft)
                                            .flex()
                                            .items_center()
                                            .justify_center()
                                            .child(glyph("usb", px(19.0), palette.accent_deep)),
                                    )
                                    .child(
                                        div()
                                            .flex()
                                            .flex_col()
                                            .items_center()
                                            .gap(px(4.0))
                                            .child(
                                                div()
                                                    .text_size(px(16.0))
                                                    .font_weight(FontWeight::SEMIBOLD)
                                                    .text_color(palette.text)
                                                    .child("连接你的第一台设备"),
                                            )
                                            .child(
                                                div()
                                                    .text_size(px(12.0))
                                                    .text_color(palette.text2)
                                                    .text_center()
                                                    .child("插入数据线即可开始，也可以通过无线配对或先下载移动端客户端。"),
                                            ),
                                    )
                                    .child(
                                        div()
                                            .flex()
                                            .items_center()
                                            .justify_center()
                                            .flex_wrap()
                                            .gap(px(8.0))
                                            .child(
                                                primary_button(
                                                    "onboard-usb",
                                                    &palette,
                                                    "插入数据线",
                                                    state.reduced_motion,
                                                )
                                                .on_click(move |_, w, cx| usb_cb(w, cx)),
                                            )
                                            .child(
                                                secondary_button(
                                                    "onboard-wifi",
                                                    &palette,
                                                    "无线配对",
                                                    state.reduced_motion,
                                                )
                                                .on_click(move |_, w, cx| {
                                                    pair_cb(AddDeviceTab::Pairing, w, cx);
                                                }),
                                            )
                                            .child(
                                                secondary_button(
                                                    "onboard-download",
                                                    &palette,
                                                    "下载手机或平板客户端",
                                                    state.reduced_motion,
                                                )
                                                .on_click(move |_, w, cx| {
                                                    dl_cb(AddDeviceTab::Download, w, cx);
                                                }),
                                            ),
                                    ),
                            ),
                    )
                })
                // Top-right floating capsule toolbar
                .child({
                    let on_open_add = callbacks.on_open_add;
                    let on_toggle_mirror = callbacks.on_toggle_mirror;
                    let on_refresh = callbacks.on_refresh;
                    let hover_bg = palette.hover;
                    div()
                        .absolute()
                        .top(px(14.0))
                        .right(px(14.0))
                        .flex()
                        .items_center()
                        .gap(px(2.0))
                        .px(px(6.0))
                        .py(px(4.0))
                        .rounded(Radii::PILL)
                        .bg(palette.card)
                        .border_1()
                        .border_color(palette.line)
                        .on_mouse_down(MouseButton::Left, |_, _, cx| cx.stop_propagation())
                        .child(
                            div()
                                .id("topo-add-device")
                                .w(px(28.0))
                                .h(px(26.0))
                                .rounded(Radii::PILL)
                                .flex()
                                .items_center()
                                .justify_center()
                                .cursor_pointer()
                                .hover(move |s| s.bg(hover_bg))
                                .on_mouse_down(MouseButton::Left, move |_, w, cx| {
                                    cx.stop_propagation();
                                    on_open_add(w, cx);
                                })
                                .child(plus_icon(12.0, palette.text)),
                        )
                        .when(supports_video_toggle, |bar| {
                            bar.child(div().w(px(1.0)).h(px(14.0)).mx(px(2.0)).bg(palette.line2))
                                .child(
                                    div()
                                        .id("topo-toggle-mirror")
                                        .px(px(9.0))
                                        .py(px(4.5))
                                        .rounded(Radii::PILL)
                                        .bg(if is_mirroring {
                                            palette.accent_soft
                                        } else {
                                            gpui::transparent_black()
                                        })
                                        .text_size(px(12.0))
                                        .font_weight(if is_mirroring {
                                            FontWeight::SEMIBOLD
                                        } else {
                                            FontWeight::MEDIUM
                                        })
                                        .text_color(if is_mirroring {
                                            palette.accent_deep
                                        } else {
                                            palette.text
                                        })
                                        .cursor_pointer()
                                        .whitespace_nowrap()
                                        .hover(move |s| s.bg(hover_bg))
                                        .on_mouse_down(MouseButton::Left, move |_, w, cx| {
                                            cx.stop_propagation();
                                            on_toggle_mirror(w, cx);
                                        })
                                        .child(selected_mode_label),
                                )
                        })
                        .child(
                            div()
                                .id("topo-refresh-displays")
                                .w(px(28.0))
                                .h(px(26.0))
                                .rounded(Radii::PILL)
                                .flex()
                                .items_center()
                                .justify_center()
                                .cursor_pointer()
                                .hover(move |s| s.bg(hover_bg))
                                .on_mouse_down(MouseButton::Left, move |_, w, cx| {
                                    cx.stop_propagation();
                                    on_refresh(w, cx);
                                })
                                .child(scope_icon(13.0, palette.text2)),
                        )
                }),
        )
        // 2. Non-blocking bottom quick control strip (never overlaps tile dragging!)
        .child(render_bottom_bar(
            &palette,
            state,
            selected_item.as_ref(),
            is_swap,
            quick_plan.as_ref(),
            callbacks.on_select_scale,
            callbacks.on_switch_transport,
            callbacks.on_toggle_audio,
            callbacks.on_set_position,
            callbacks.on_set_priority,
            callbacks.on_open_input_settings,
            callbacks.on_emergency_stop_share,
            callbacks.on_open_more_menu,
        ))
}

#[allow(clippy::too_many_arguments)]
fn render_bottom_bar(
    p: &Palette,
    state: &AppState,
    selected_item: Option<&DisplayNode>,
    is_swap: bool,
    plan: Option<&QuickBarPlan>,
    on_select_scale: ScaleSelectCallback,
    on_switch_transport: TransportSwitchCallback,
    on_toggle_audio: TopoActionCallback,
    on_set_position: PositionSelectCallback,
    on_set_priority: PrioritySelectCallback,
    on_open_input_settings: TopoActionCallback,
    on_emergency_stop_share: TopoActionCallback,
    on_open_more_menu: MoreMenuCallback,
) -> impl IntoElement {
    let hover_bg = p.hover;
    let Some(plan) = plan else {
        // No online device selected: show selected display tile info cleanly.
        let dot_color =
            if selected_item.is_some_and(|i| i.is_deskmate_virtual) || is_swap {
                p.accent
            } else {
                p.text3
            };
        let sel_name = selected_item
            .map(|i| i.name.clone())
            .unwrap_or_else(|| format!("主屏{}", state.default_position.short_label()));
        let sel_detail = if is_swap {
            "松手将交换两块屏幕顺序".to_string()
        } else if let Some(sel) = selected_item {
            if sel.id == GHOST_DISPLAY_ID {
                "拖动预览框可设定新设备默认方位".to_string()
            } else {
                format!(
                    "{} × {} @{:.0}x",
                    (sel.width * sel.scale).round() as i32,
                    (sel.height * sel.scale).round() as i32,
                    sel.scale
                )
            }
        } else {
            String::new()
        };

        return div()
            .id("topo-quick-bar-display")
            .w_full()
            .flex_none()
            .px(px(14.0))
            .py(px(10.0))
            .border_t_1()
            .border_color(p.line)
            .bg(p.card)
            .flex()
            .items_center()
            .gap(px(8.0))
            .child(div().size(px(6.5)).flex_shrink_0().rounded(Radii::PILL).bg(dot_color))
            .child(
                div()
                    .min_w_0()
                    .truncate()
                    .text_size(px(12.0))
                    .font_weight(FontWeight::SEMIBOLD)
                    .text_color(p.text)
                    .child(sel_name),
            )
            .child(div().flex_shrink_0().text_size(px(11.0)).text_color(p.text3).child("·"))
            .child(
                div()
                    .min_w_0()
                    .truncate()
                    .font_family(mono_font_family())
                    .text_size(px(11.0))
                    .text_color(if is_swap { p.accent_deep } else { p.text2 })
                    .child(sel_detail),
            )
            .into_any_element();
    };

    let Some(dev) = state.devices.iter().find(|d| d.id == plan.device_id) else {
        return div().into_any_element();
    };

    let cur_pos = dev.preferred_position.unwrap_or(state.default_position);
    let mode_label = work_mode_label(dev.work_mode);
    let dev_id_more = dev.id.clone();
    let mirror_src_name = if plan.show_mirror_hint {
        Some(resolve_mirror_source_name(state, dev))
    } else {
        None
    };
    let active_link_id = dev.link_id;
    let available_transports = dev.available_transports.clone();
    let current_scale_preset = dev.scale_preset;
    let current_priority = state.device_priority_tier(&dev.id);
    let audio_enabled = dev.audio_enabled;
    let crossing_state_label = if dev.aoa_hid_verified {
        "穿屏边界已启用"
    } else {
        "穿屏待验证"
    };

    div()
        .id("topo-quick-bar-selected")
        .w_full()
        .flex_none()
        .min_h(px(46.0))
        .px(px(14.0))
        .py(px(8.0))
        .border_t_1()
        .border_color(p.line)
        .bg(p.card)
        .flex()
        .items_center()
        .gap(px(8.0))
        .overflow_hidden()
        // Left: device identity (safely truncated for extreme long CJK/English names — T34!)
        .child(
            div()
                .flex_1()
                .min_w_0()
                .flex()
                .items_center()
                .gap(px(7.0))
                .overflow_hidden()
                .child(div().size(px(7.0)).flex_shrink_0().rounded(Radii::PILL).bg(p.success))
                .child(
                    div()
                        .min_w_0()
                        .truncate()
                        .text_size(px(12.5))
                        .font_weight(FontWeight::SEMIBOLD)
                        .text_color(p.text)
                        .child(dev.name.clone()),
                )
                .child(
                    div()
                        .flex_shrink_0()
                        .px(px(7.0))
                        .py(px(2.0))
                        .rounded(Radii::PILL)
                        .bg(p.well)
                        .text_size(px(10.5))
                        .font_weight(FontWeight::MEDIUM)
                        .text_color(p.text2)
                        .whitespace_nowrap()
                        .child(dev.transport.label()),
                )
                .child(
                    div()
                        .flex_shrink_0()
                        .px(px(7.0))
                        .py(px(2.0))
                        .rounded(Radii::PILL)
                        .bg(p.accent_soft)
                        .text_size(px(10.5))
                        .font_weight(FontWeight::SEMIBOLD)
                        .text_color(p.accent_deep)
                        .whitespace_nowrap()
                        .child(mode_label),
                ),
        )
        // Right: mode-specific priority controls per PRD 6.2
        .child(
            div()
                .flex_shrink_0()
                .flex()
                .items_center()
                .gap(px(6.0))
                // Dual-link transport quick switcher (desktop wide only)
                .when(!plan.collapsed_secondary && available_transports.len() > 1, |row| {
                    let lid_opt = active_link_id;
                    let sw_cb = Rc::clone(&on_switch_transport);
                    row.child(
                        div()
                            .flex()
                            .items_center()
                            .gap(px(2.0))
                            .p(px(2.0))
                            .rounded(Radii::PILL)
                            .bg(p.well)
                            .children(available_transports.iter().map(|opt| {
                                let active = opt.active;
                                let kind = opt.kind.clone();
                                let label = opt.label.clone();
                                let cb = Rc::clone(&sw_cb);
                                div()
                                    .id(SharedString::from(format!("topo-tr-{kind}")))
                                    .px(px(7.0))
                                    .py(px(2.5))
                                    .rounded(Radii::PILL)
                                    .bg(if active {
                                        p.card
                                    } else {
                                        gpui::transparent_black()
                                    })
                                    .text_size(px(10.5))
                                    .font_weight(if active {
                                        FontWeight::SEMIBOLD
                                    } else {
                                        FontWeight::MEDIUM
                                    })
                                    .text_color(if active { p.accent_deep } else { p.text2 })
                                    .cursor_pointer()
                                    .whitespace_nowrap()
                                    .on_mouse_down(MouseButton::Left, move |_, w, cx| {
                                        cx.stop_propagation();
                                        if let Some(lid) = lid_opt {
                                            cb(lid, kind.clone(), w, cx);
                                        }
                                    })
                                    .child(label)
                            })),
                    )
                })
                // T35: Per-device scheduling priority quick switcher
                .when(plan.show_priority, |row| {
                    let prio_cb = Rc::clone(&on_set_priority);
                    row.child(
                        div()
                            .flex()
                            .items_center()
                            .gap(px(2.0))
                            .p(px(2.0))
                            .rounded(Radii::PILL)
                            .bg(p.well)
                            .children(
                                [
                                    (DevicePriorityTier::Auto, "自动"),
                                    (DevicePriorityTier::Prioritized, "优先"),
                                    (DevicePriorityTier::Background, "后台"),
                                ]
                                .into_iter()
                                .map(|(tier, label)| {
                                    let active = tier == current_priority;
                                    let cb = Rc::clone(&prio_cb);
                                    let wire = AppState::priority_tier_wire_id(tier);
                                    div()
                                        .id(SharedString::from(format!("qb-prio-{wire}")))
                                        .px(px(7.0))
                                        .py(px(2.5))
                                        .rounded(Radii::PILL)
                                        .bg(if active {
                                            p.card
                                        } else {
                                            gpui::transparent_black()
                                        })
                                        .text_size(px(10.5))
                                        .font_weight(if active {
                                            FontWeight::SEMIBOLD
                                        } else {
                                            FontWeight::MEDIUM
                                        })
                                        .text_color(if active { p.accent_deep } else { p.text2 })
                                        .cursor_pointer()
                                        .whitespace_nowrap()
                                        .on_mouse_down(MouseButton::Left, move |_, w, cx| {
                                            cx.stop_propagation();
                                            cb(tier, w, cx);
                                        })
                                        .child(label)
                                }),
                            ),
                    )
                })
                // Extended (1): Scale presets
                .when(plan.show_scale, |row| {
                    row.child(
                        div()
                            .flex()
                            .items_center()
                            .gap(px(2.0))
                            .p(px(2.0))
                            .rounded(Radii::PILL)
                            .bg(p.well)
                            .children(DisplayScalePreset::ALL.into_iter().map(|preset| {
                                let active = preset == current_scale_preset;
                                let cb = Rc::clone(&on_select_scale);
                                div()
                                    .id(SharedString::from(format!(
                                        "topo-scale-{}",
                                        preset.short_label()
                                    )))
                                    .px(px(7.0))
                                    .py(px(2.5))
                                    .rounded(Radii::PILL)
                                    .bg(if active {
                                        p.card
                                    } else {
                                        gpui::transparent_black()
                                    })
                                    .text_size(px(10.5))
                                    .font_weight(if active {
                                        FontWeight::SEMIBOLD
                                    } else {
                                        FontWeight::MEDIUM
                                    })
                                    .text_color(if active { p.text } else { p.text2 })
                                    .cursor_pointer()
                                    .whitespace_nowrap()
                                    .on_mouse_down(MouseButton::Left, move |_, w, cx| {
                                        cx.stop_propagation();
                                        cb(preset, w, cx);
                                    })
                                    .child(preset.short_label())
                            })),
                    )
                })
                // Extended (1): Arrangement position quick cycle
                .when(plan.show_position, |row| {
                    let next_pos = next_position(cur_pos);
                    let pos_cb = Rc::clone(&on_set_position);
                    row.child(
                        secondary_button(
                            "qb-position",
                            p,
                            format!("排列: {}", cur_pos.short_label()),
                            state.reduced_motion,
                        )
                        .on_click(move |_, w, cx| pos_cb(next_pos, w, cx)),
                    )
                })
                // Mirror (3): Source display association hint
                .when_some(mirror_src_name, |row, src| {
                    row.child(
                        div()
                            .max_w(px(180.0))
                            .px(px(9.0))
                            .py(px(4.0))
                            .rounded(Radii::PILL)
                            .bg(p.well)
                            .text_size(px(11.0))
                            .text_color(p.text2)
                            .truncate()
                            .child(format!("镜像自 · {src}")),
                    )
                })
                // Video modes (1 | 3): Audio output toggle
                .when(plan.show_audio, |row| {
                    let aud_cb = Rc::clone(&on_toggle_audio);
                    row.child(
                        secondary_button(
                            "qb-audio-toggle",
                            p,
                            if audio_enabled {
                                "音频: 副屏"
                            } else {
                                "音频: 本机"
                            },
                            state.reduced_motion,
                        )
                        .on_click(move |_, w, cx| aud_cb(w, cx)),
                    )
                })
                // KeyboardTrackpad (2): Global touch & gesture shortcut jump
                .when(plan.show_input_shortcut, |row| {
                    let inp_cb = Rc::clone(&on_open_input_settings);
                    row.child(
                        secondary_button(
                            "qb-input-settings",
                            p,
                            if plan.collapsed_secondary {
                                "触控设置"
                            } else {
                                "触控与手势 · 全局"
                            },
                            state.reduced_motion,
                        )
                        .on_click(move |_, w, cx| inp_cb(w, cx)),
                    )
                })
                // DrawingTablet (4): Target screen hint (does not alter OS display arrangement)
                .when(plan.show_tablet_hint && !plan.collapsed_secondary, |row| {
                    row.child(
                        div()
                            .px(px(9.0))
                            .py(px(4.0))
                            .rounded(Radii::PILL)
                            .bg(p.well)
                            .text_size(px(11.0))
                            .text_color(p.text2)
                            .whitespace_nowrap()
                            .child("映射屏 · 不改排列"),
                    )
                })
                // InputShare (5): Crossing status + ALWAYS-reachable emergency stop button!
                .when(plan.show_emergency_stop, |row| {
                    let stop_cb = Rc::clone(&on_emergency_stop_share);
                    row.when(!plan.collapsed_secondary, |r| {
                        r.child(
                            div()
                                .px(px(8.0))
                                .py(px(4.0))
                                .rounded(Radii::PILL)
                                .bg(p.well)
                                .text_size(px(10.5))
                                .text_color(p.text2)
                                .whitespace_nowrap()
                                .child(crossing_state_label),
                        )
                    })
                    .child(
                        div()
                            .id("qb-stop-input-share")
                            .px(px(11.0))
                            .py(px(5.0))
                            .rounded(Radii::PILL)
                            .bg(p.danger_soft)
                            .border_1()
                            .border_color(p.danger_border)
                            .flex()
                            .items_center()
                            .gap(px(5.0))
                            .text_size(px(11.5))
                            .font_weight(FontWeight::SEMIBOLD)
                            .text_color(p.danger)
                            .cursor_pointer()
                            .whitespace_nowrap()
                            .hover(move |s| s.bg(hover_bg))
                            .on_mouse_down(MouseButton::Left, move |_, w, cx| {
                                cx.stop_propagation();
                                stop_cb(w, cx);
                            })
                            .child(glyph("warning", px(12.0), p.danger))
                            .child("停止控制"),
                    )
                })
                // Always-present "更多" button opening context menu for the exact selected device
                .child(
                    div()
                        .id("qb-more-menu")
                        .px(px(10.0))
                        .py(px(5.0))
                        .rounded(Radii::PILL)
                        .bg(p.well)
                        .border_1()
                        .border_color(p.line)
                        .flex()
                        .items_center()
                        .gap(px(4.0))
                        .text_size(px(11.5))
                        .font_weight(FontWeight::MEDIUM)
                        .text_color(p.text)
                        .cursor_pointer()
                        .whitespace_nowrap()
                        .hover(move |s| s.bg(hover_bg))
                        .on_mouse_down(MouseButton::Left, move |ev, w, cx| {
                            cx.stop_propagation();
                            on_open_more_menu(
                                dev_id_more.clone(),
                                ev.position.x,
                                ev.position.y,
                                w,
                                cx,
                            );
                        })
                        .child(glyph("more", px(12.0), p.text2))
                        .child("更多"),
                ),
        )
        .into_any_element()
}

#[allow(dead_code)]
fn _keep_quad_used() {
    let _ = quad(
        Bounds::default(),
        px(0.0),
        gpui::transparent_black(),
        px(0.0),
        gpui::transparent_black(),
        BorderStyle::Solid,
    );
}

#[cfg(test)]
mod tests {
    use super::*;
    use deskmate_app::{ClientPlatform, DeviceLifecycle, DeviceTransport};

    fn test_device(id: &str, mode: i32, aoa_hid_verified: bool) -> DeviceCard {
        DeviceCard {
            id: id.to_string(),
            link_id: Some(1),
            display_id: (mode == 1).then_some(10),
            mirror_source_display_id: (mode == 3).then_some(1),
            name: id.to_string(),
            platform: ClientPlatform::Android,
            transport: DeviceTransport::UsbAoa,
            transport_kind: "usb_aoa".to_string(),
            available_transports: vec![],
            video_enabled: is_video_work_mode(mode),
            input_enabled: true,
            lifecycle: DeviceLifecycle::Online,
            resolution: String::new(),
            work_mode: mode,
            scale_preset: DisplayScalePreset::Default,
            hi_dpi_capable: mode == 1,
            signal_bars: 3,
            latency_ms: 1.5,
            fps: if is_video_work_mode(mode) { 60.0 } else { 0.0 },
            audio_enabled: false,
            mic_enabled: false,
            mic_muted: false,
            allowed: true,
            manual_connect_only: false,
            preferred_position: Some(DisplayPosition::Right),
            last_seen_label: "在线".to_string(),
            session_gen: 1,
            surface_gen: 1,
            video_stream_id: 1,
            in_flight_attempt_id: None,
            in_flight_status: None,
            pending_work_mode: None,
            last_confirmed_work_mode: mode,
            ready: true,
            peer_protocol_caps: 0,
            peer_is_legacy: false,
            aoa_hid_verified,
        }
    }

    #[test]
    fn frozen_viewport_does_not_rescale_during_drag() {
        let mut state = AppState::new_demo(Vec::new());
        let vp_before = state.topology.compute_viewport(772.0, 598.0, 46.0);
        let (wx, wy) = vp_before.canvas_to_world(400.0, 300.0);

        let mut expanded = state.topology.displays().to_vec();
        expanded[1].x = 4500.0;
        expanded[1].y = -1200.0;
        state.topology.set_displays(expanded);

        let (cx_after, cy_after) = vp_before.world_to_canvas(wx, wy);
        assert!((cx_after - 400.0).abs() < 1e-6);
        assert!((cy_after - 300.0).abs() < 1e-6);

        let vp_recomputed = state.topology.compute_viewport(772.0, 598.0, 46.0);
        assert!(
            (vp_recomputed.scale - vp_before.scale).abs() > 1e-4,
            "recomputed viewport should shrink while frozen viewport stays constant"
        );
    }

    #[test]
    fn topology_distinguishes_mirror_input_share_and_sidebar_only_devices() {
        let mut state = AppState::new(vec![DisplayNode {
            id: 1,
            name: "Studio Display".to_string(),
            x: 0.0,
            y: 0.0,
            width: 1920.0,
            height: 1080.0,
            scale: 2.0,
            is_primary: true,
            is_virtual: false,
            is_deskmate_virtual: false,
            anchor_key: "primary".to_string(),
        }]);
        state.auto_virtual_display = false;
        state.devices = vec![
            test_device("mirror-pad", 3, false),
            test_device("kbd-phone", 2, false),
            test_device("tablet-pen", 4, false),
            test_device("share-unverified", 5, false),
            test_device("share-verified", 5, true),
        ];

        // No fake extended desktop tiles created for mirror / non-video devices!
        let items = build_display_items(&state);
        assert_eq!(items.len(), 1);
        assert_eq!(items[0].id, 1);

        // Mirror produces explicit source association badge.
        let mirrors = mirror_associations(&state);
        assert_eq!(mirrors.len(), 1);
        assert_eq!(mirrors[0].device_id, "mirror-pad");
        assert_eq!(mirrors[0].source_name, "Studio Display");

        // Only VERIFIED InputShare produces logical crossing boundary badge.
        let crossings = input_share_boundary_badges(&state);
        assert_eq!(crossings.len(), 1);
        assert_eq!(crossings[0].device_id, "share-verified");
        assert!(crossings[0].label.contains("不建虚拟屏"));
    }

    #[test]
    fn quick_bar_targets_selected_device_not_active_perf_device() {
        let mut state = AppState::new(Vec::new());
        state.devices = vec![
            test_device("dev-perf", 1, false),
            test_device("dev-selected", 2, false),
        ];
        state.set_perf_device(Some("dev-perf"));
        state.selected_device_id = Some("dev-selected".to_string());
        state.local_host_selected = false;

        let plan = plan_quick_bar(&state, 960.0).unwrap();
        assert_eq!(plan.device_id, "dev-selected");
        assert_eq!(plan.work_mode, 2);
        assert!(plan.show_input_shortcut);
        assert!(!plan.show_scale);
        assert!(!plan.show_audio);
    }

    #[test]
    fn narrow_viewport_collapses_secondary_but_keeps_emergency_stop_visible() {
        let mut state = AppState::new(Vec::new());
        state.devices = vec![test_device("share-pad", 5, true)];
        state.selected_device_id = Some("share-pad".to_string());
        state.local_host_selected = false;

        let narrow_plan = plan_quick_bar(&state, 620.0).unwrap();
        assert!(narrow_plan.collapsed_secondary);
        assert!(narrow_plan.show_emergency_stop);
        assert!(!narrow_plan.show_scale);
        assert!(!narrow_plan.show_position);
    }
}
