use deskmate_app::{
    AppState, DisplayNode, DisplayPosition, DisplayScalePreset, TopologyState, ViewportTransform,
};
use deskmate_ui_kit::{mono_font_family, plus_icon, scope_icon, Palette, Radii};
use gpui::{
    canvas, div, fill, linear_color_stop, linear_gradient, point, prelude::*, px, quad, rgba,
    size, App, BorderStyle, Bounds, FontWeight, Hsla, MouseButton, MouseDownEvent, MouseMoveEvent,
    MouseUpEvent, Pixels, Window,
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

/// Builds the display list matching `SpatialDisplayArrangerView.baseItems`,
/// including the dashed "副屏预览" ghost tile when no DeskMate virtual display
/// is active and `auto_virtual_display` is enabled.
pub fn build_display_items(state: &AppState) -> Vec<DisplayNode> {
    let mut list = state.topology.displays().to_vec();
    if list.is_empty() {
        list.push(DisplayNode {
            id: 1,
            name: "Mac 主屏".to_string(),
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
    // (start, mid, end, radial_glow)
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
                rgba(0xFFD7AA47).into(), // warm 0.28 glow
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
            rgba(0x67E8F947).into(), // cyan 0.28 glow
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

pub struct TopologyCallbacks {
    pub on_down: DragDownCallback,
    pub on_move: DragMoveCallback,
    pub on_up: TopoActionCallback,
    pub on_open_add: TopoActionCallback,
    pub on_toggle_mirror: TopoActionCallback,
    pub on_refresh: TopoActionCallback,
    pub on_select_scale: ScaleSelectCallback,
    pub on_switch_transport: TransportSwitchCallback,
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

/// 1:1 `SpatialDisplayArrangerView` inside Oink `well` stage (radius 20).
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
    let active_online = state.active_perf_device();
    let has_active_session = active_online.is_some();
    let is_mirroring = active_online.is_some_and(|d| d.work_mode == 3);
    let show_scale_controls = active_online.is_some_and(|d| d.work_mode == 1 && d.hi_dpi_capable);
    let current_scale_preset = active_online
        .map(|d| d.scale_preset)
        .unwrap_or(DisplayScalePreset::Default);
    let active_link_id = active_online.and_then(|d| d.link_id);
    let available_transports = active_online
        .map(|d| d.available_transports.clone())
        .unwrap_or_default();

    div()
        .id("oink-topology-stage")
        .size_full()
        .min_h(px(280.0))
        .rounded(Radii::STAGE)
        .bg(palette.well)
        .overflow_hidden()
        .relative()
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
        // Canvas layer MUST be positioned `.absolute().inset_0()` so it does NOT occupy normal
        // flex flow and push display tiles outside `overflow_hidden()`.
        .child(
            canvas(
                move |bounds, window, _| {
                    let prev = *bounds_for_paint.borrow();
                    let size_changed = prev.is_none_or(|pb| {
                        (f32::from(pb.size.width) - f32::from(bounds.size.width)).abs() > 1.5
                            || (f32::from(pb.size.height) - f32::from(bounds.size.height)).abs()
                                > 1.5
                    });
                    *bounds_for_paint.borrow_mut() = Some(bounds);
                    if size_changed && drag_frozen_vp.is_none() && f32::from(bounds.size.width) > 10.0 {
                        // Trigger one immediate follow-up frame so tiles match exact measured bounds.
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
                        TopologyState::new(items_for_canvas.clone()).compute_viewport(w, h, 46.0)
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
        // Proportional Display Tiles (3-stop gradient + soft top glow + white ok-mon-label card)
        .children({
            let last_b = *last_bounds.borrow();
            let (w, h) = last_b
                .map(|b| {
                    (
                        f32::from(b.size.width) as f64,
                        f32::from(b.size.height) as f64,
                    )
                })
                .unwrap_or((760.0, 520.0));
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
                let show_accent_ring =
                    (is_virtual && !is_ghost && is_focused) || is_dragged || (!is_ghost && is_focused);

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

                // Inner content wrapper carries `.relative()` so internal glow/overlays stay scoped
                // inside the tile without overwriting the outer tile's `.absolute()` position!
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
                    // Centered Oink white label card (ok-mon-label: 11px Bold + 9.5px Medium Mono)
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
                                .child(
                                    div()
                                        .text_size(px(11.0))
                                        .font_weight(FontWeight::BOLD)
                                        .text_color(rgba(0x1B1C22FF))
                                        .whitespace_nowrap()
                                        .overflow_hidden()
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
        // Top-right floating white capsule toolbar (ok-float-bar)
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
                .when(has_active_session, |bar| {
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
                                .child(if is_mirroring { "镜像中" } else { "扩展中" }),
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
        })
        // Bottom-left floating stage status pill (+ inline HiDPI scale presets & dual-link transport switcher)
        .child({
            let on_select_scale = callbacks.on_select_scale;
            let on_switch_transport = callbacks.on_switch_transport;
            let dot_color =
                if selected_item.as_ref().is_some_and(|i| i.is_deskmate_virtual) || is_swap {
                    palette.accent
                } else {
                    palette.text3
                };
            let sel_name = selected_item
                .as_ref()
                .map(|i| i.name.clone())
                .unwrap_or_else(|| format!("主屏{}", state.default_position.short_label()));
            let sel_detail = if is_swap {
                "松手将交换两块屏幕顺序".to_string()
            } else if let Some(sel) = &selected_item {
                if sel.id == GHOST_DISPLAY_ID {
                    "按设备比例自动匹配 HiDPI".to_string()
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

            let mut pill_bg = palette.card;
            pill_bg.a = 0.95;

            div()
                .absolute()
                .bottom(px(14.0))
                .left(px(14.0))
                .flex()
                .items_center()
                .gap(px(8.0))
                .px(px(12.0))
                .py(px(5.5))
                .rounded(Radii::PILL)
                .bg(pill_bg)
                .border_1()
                .border_color(palette.line)
                .on_mouse_down(MouseButton::Left, |_, _, cx| cx.stop_propagation())
                .child(div().size(px(6.0)).rounded(Radii::PILL).bg(dot_color))
                .child(
                    div()
                        .text_size(px(11.5))
                        .font_weight(FontWeight::SEMIBOLD)
                        .text_color(palette.text)
                        .whitespace_nowrap()
                        .child(sel_name),
                )
                .child(div().text_size(px(11.0)).text_color(palette.text3).child("·"))
                .child(
                    div()
                        .font_family(mono_font_family())
                        .text_size(px(11.0))
                        .text_color(if is_swap {
                            palette.accent_deep
                        } else {
                            palette.text2
                        })
                        .whitespace_nowrap()
                        .child(sel_detail),
                )
                .when(available_transports.len() > 1, |pill| {
                    let lid_opt = active_link_id;
                    let sw_cb = Rc::clone(&on_switch_transport);
                    pill.child(div().w(px(1.0)).h(px(14.0)).bg(palette.line))
                        .child(
                            div()
                                .flex()
                                .items_center()
                                .gap(px(2.0))
                                .p(px(2.0))
                                .rounded(Radii::PILL)
                                .bg(palette.well)
                                .children(available_transports.iter().map(|opt| {
                                    let active = opt.active;
                                    let kind = opt.kind.clone();
                                    let label = opt.label.clone();
                                    let cb = Rc::clone(&sw_cb);
                                    div()
                                        .id(gpui::SharedString::from(format!("topo-tr-{kind}")))
                                        .px(px(7.0))
                                        .py(px(2.5))
                                        .rounded(Radii::PILL)
                                        .bg(if active {
                                            palette.card
                                        } else {
                                            gpui::transparent_black()
                                        })
                                        .text_size(px(10.5))
                                        .font_weight(if active {
                                            FontWeight::SEMIBOLD
                                        } else {
                                            FontWeight::MEDIUM
                                        })
                                        .text_color(if active {
                                            palette.accent_deep
                                        } else {
                                            palette.text2
                                        })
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
                .when(show_scale_controls, |pill| {
                    pill.child(div().w(px(1.0)).h(px(14.0)).bg(palette.line))
                        .child(
                            div()
                                .flex()
                                .items_center()
                                .gap(px(2.0))
                                .p(px(2.0))
                                .rounded(Radii::PILL)
                                .bg(palette.well)
                                .children(DisplayScalePreset::ALL.into_iter().map(|preset| {
                                    let active = preset == current_scale_preset;
                                    let cb = Rc::clone(&on_select_scale);
                                    div()
                                        .id(gpui::SharedString::from(format!(
                                            "topo-scale-{}",
                                            preset.short_label()
                                        )))
                                        .px(px(7.0))
                                        .py(px(2.5))
                                        .rounded(Radii::PILL)
                                        .bg(if active {
                                            palette.card
                                        } else {
                                            gpui::transparent_black()
                                        })
                                        .text_size(px(10.5))
                                        .font_weight(if active {
                                            FontWeight::SEMIBOLD
                                        } else {
                                            FontWeight::MEDIUM
                                        })
                                        .text_color(if active {
                                            palette.text
                                        } else {
                                            palette.text2
                                        })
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
        })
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

    #[test]
    fn frozen_viewport_does_not_rescale_during_drag() {
        let mut state = AppState::new(Vec::new());
        let vp_before = state.topology.compute_viewport(772.0, 598.0, 46.0);
        let (wx, wy) = vp_before.canvas_to_world(400.0, 300.0);

        // Expand bounding box directly (e.g. stacked/far display); frozen viewport keeps mapping unchanged.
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
}
