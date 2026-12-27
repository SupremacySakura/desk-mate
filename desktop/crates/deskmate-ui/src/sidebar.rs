use crate::main_window::BackendCommandCallback;
use crate::text_input::StudioTextInput;
use deskmate_app::{
    is_video_work_mode, work_mode_status_label, AppState, ClientPlatform, DeviceCard, NavMode,
    SettingsSection,
};
use deskmate_ui_kit::{
    glyph, mic_icon, mono_font_family, oink_signal_bars, platform_glyph, plus_icon,
    primary_button, search_icon, secondary_button, Palette, Radii,
};
use gpui::{
    div, prelude::*, px, AnimationExt, App, Entity, FontWeight, MouseButton, Pixels, Point,
    SharedString, SpringAnimation, SpringConfig, Window,
};
use std::cell::RefCell;
use std::rc::Rc;

pub type SectionSelectCallback = Rc<dyn Fn(SettingsSection, &mut Window, &mut App)>;

/// 3-state left sidebar (`226px` expanded / `62px` collapsed) + fixed footer (`+ / ⚙ / ⏻ + version`).
/// Width smoothly springs between `226px` and `62px` unless `reduced_motion` is active.
#[allow(clippy::too_many_arguments)]
pub fn render_sidebar(
    p: &Palette,
    state: &AppState,
    state_entity: Entity<AppState>,
    search_input: Entity<StudioTextInput>,
    rename_input: Entity<StudioTextInput>,
    collapsed: bool,
    on_exec_command: BackendCommandCallback,
    on_select_section: SectionSelectCallback,
    ctx_menu_pos: Rc<RefCell<Option<Point<Pixels>>>>,
) -> impl IntoElement {
    let target_w = if collapsed { 62.0_f32 } else { 226.0_f32 };

    let content = div()
        .size_full()
        .bg(p.surface)
        .flex()
        .flex_col()
        .overflow_hidden()
        .child(
            div()
                .id("oink-sidebar-scroll")
                .flex_1()
                .w_full()
                .overflow_y_scroll()
                .child(match state.nav_mode {
                    NavMode::Devices => render_home_sidebar(
                        p,
                        state,
                        state_entity.clone(),
                        rename_input,
                        collapsed,
                        Rc::clone(&on_exec_command),
                        ctx_menu_pos,
                    )
                    .into_any_element(),
                    NavMode::Add => {
                        render_add_sidebar(p, state, state_entity.clone(), Rc::clone(&on_exec_command))
                            .into_any_element()
                    }
                    NavMode::Settings => render_settings_sidebar(
                        p,
                        state,
                        state_entity.clone(),
                        search_input,
                        on_select_section,
                    )
                    .into_any_element(),
                }),
        )
        .child(render_sidebar_footer(p, state, state_entity, collapsed, on_exec_command));

    let shell = div().h_full().flex_none().overflow_hidden().child(content);
    if state.reduced_motion {
        shell.w(px(target_w)).into_any_element()
    } else {
        let anim = SpringAnimation::new(SpringConfig::new(360.0, 36.0, 1.0))
            .to(target_w)
            .with_epsilon(0.25);
        shell
            .with_spring("oink-sidebar-width", anim, |el, w| el.w(px(w)))
            .into_any_element()
    }
}

fn section_header_label(p: &Palette, title: &'static str, count: Option<usize>) -> impl IntoElement {
    div()
        .flex()
        .items_center()
        .gap(px(5.0))
        .px(px(10.0))
        .child(
            div()
                .text_size(px(11.0))
                .font_weight(FontWeight::MEDIUM)
                .text_color(p.text3)
                .child(title),
        )
        .when_some(count, |d, c| {
            d.child(
                div()
                    .font_family(mono_font_family())
                    .text_size(px(10.5))
                    .font_weight(FontWeight::MEDIUM)
                    .text_color(p.text3)
                    .child(format!("{c}")),
            )
        })
}

fn render_home_sidebar(
    p: &Palette,
    state: &AppState,
    state_entity: Entity<AppState>,
    rename_input: Entity<StudioTextInput>,
    collapsed: bool,
    on_exec_command: BackendCommandCallback,
    ctx_menu_pos: Rc<RefCell<Option<Point<Pixels>>>>,
) -> impl IntoElement {
    let online = state.online_devices();
    let pending = state.pending_devices();
    let offline = state.offline_devices();

    let mut container = div()
        .w_full()
        .px(px(if collapsed { 6.0 } else { 8.0 }))
        .pt(px(4.0))
        .pb(px(12.0))
        .flex()
        .flex_col()
        .gap(px(14.0));
    if collapsed {
        container = container.items_center();
    }

    // 1. 本机
    container = container.child(
        div()
            .flex()
            .flex_col()
            .gap(px(4.0))
            .when(collapsed, |d| d.items_center())
            .when(!collapsed, |d| d.child(section_header_label(p, "本机", None)))
            .child(render_local_host_row(
                p,
                state,
                state_entity.clone(),
                collapsed,
                Rc::clone(&on_exec_command),
            )),
    );

    // 2. 在线 N
    if !online.is_empty() {
        container = container.child(
            div()
                .flex()
                .flex_col()
                .gap(px(4.0))
                .when(collapsed, |d| d.items_center())
                .when(!collapsed, |d| {
                    d.child(section_header_label(p, "在线", Some(online.len())))
                })
                .child(
                    div()
                        .flex()
                        .flex_col()
                        .gap(px(3.0))
                        .children(online.into_iter().map(|dev| {
                            render_online_row(
                                p,
                                state,
                                state_entity.clone(),
                                rename_input.clone(),
                                dev,
                                collapsed,
                                Rc::clone(&on_exec_command),
                                Rc::clone(&ctx_menu_pos),
                            )
                        })),
                ),
        );
    }

    // 3. 待连接 N
    if !pending.is_empty() {
        container = container.child(
            div()
                .flex()
                .flex_col()
                .gap(px(4.0))
                .when(collapsed, |d| d.items_center())
                .when(!collapsed, |d| {
                    d.child(section_header_label(p, "待连接", Some(pending.len())))
                })
                .child(
                    div()
                        .flex()
                        .flex_col()
                        .gap(px(3.0))
                        .children(pending.into_iter().map(|dev| {
                            render_pending_row(
                                p,
                                state,
                                state_entity.clone(),
                                dev,
                                collapsed,
                                Rc::clone(&on_exec_command),
                            )
                        })),
                ),
        );
    }

    // 4. 离线 N
    if !offline.is_empty() {
        container = container.child(
            div()
                .flex()
                .flex_col()
                .gap(px(4.0))
                .when(collapsed, |d| d.items_center())
                .when(!collapsed, |d| {
                    d.child(section_header_label(p, "离线", Some(offline.len())))
                })
                .child(
                    div()
                        .flex()
                        .flex_col()
                        .gap(px(3.0))
                        .children(offline.into_iter().map(|dev| {
                            render_offline_row(
                                p,
                                state,
                                state_entity.clone(),
                                rename_input.clone(),
                                dev,
                                collapsed,
                                Rc::clone(&on_exec_command),
                                Rc::clone(&ctx_menu_pos),
                            )
                        })),
                ),
        );
    }

    // Empty hint
    if !collapsed && state.devices.is_empty() {
        container = container.child(
            div()
                .px(px(10.0))
                .pt(px(4.0))
                .flex()
                .flex_col()
                .gap(px(4.0))
                .child(
                    div()
                        .text_size(px(12.0))
                        .font_weight(FontWeight::MEDIUM)
                        .text_color(p.text2)
                        .child("等待设备连接"),
                )
                .child(
                    div()
                        .text_size(px(11.0))
                        .text_color(p.text3)
                        .child("插入 USB 或点击左下角「+」扫码配对"),
                ),
        );
    }

    container
}

fn render_local_host_row(
    p: &Palette,
    state: &AppState,
    state_entity: Entity<AppState>,
    collapsed: bool,
    on_exec_command: BackendCommandCallback,
) -> impl IntoElement {
    let is_selected = state.local_host_selected;
    let hover_bg = if is_selected { p.well } else { p.hover };
    let st_sel = state_entity.clone();
    let st_video = state_entity.clone();
    let st_input = state_entity.clone();
    let st_audio = state_entity;
    let cmd_video = Rc::clone(&on_exec_command);
    let cmd_input = Rc::clone(&on_exec_command);
    let cmd_audio = on_exec_command;
    let host_platform = if cfg!(target_os = "macos") {
        ClientPlatform::MacOS
    } else {
        ClientPlatform::Windows
    };

    if collapsed {
        return div()
            .id("sidebar-local-host")
            .w(px(40.0))
            .h(px(38.0))
            .rounded(px(11.0))
            .bg(if is_selected {
                p.well
            } else {
                gpui::transparent_black()
            })
            .flex()
            .items_center()
            .justify_center()
            .cursor_pointer()
            .hover(move |s| s.bg(hover_bg))
            .on_click(move |_, _w, cx| {
                st_sel.update(cx, |s, cx| {
                    s.local_host_selected = true;
                    s.selected_device_id = None;
                    s.selected_display_id = s
                        .topology
                        .displays()
                        .iter()
                        .find(|d| d.is_primary)
                        .map(|d| d.id);
                    cx.notify();
                });
            })
            .child(platform_glyph(
                host_platform,
                true,
                false,
                20.0,
                p,
                p.surface,
            ))
            .into_any_element();
    }

    div()
        .id("sidebar-local-host")
        .w_full()
        .px(px(10.0))
        .py(px(8.5))
        .rounded(Radii::TILE)
        .bg(if is_selected {
            p.well
        } else {
            gpui::transparent_black()
        })
        .flex()
        .items_center()
        .gap(px(9.0))
        .cursor_pointer()
        .hover(move |s| s.bg(hover_bg))
        .on_click(move |_, _w, cx| {
            st_sel.update(cx, |s, cx| {
                s.local_host_selected = true;
                s.selected_device_id = None;
                s.selected_display_id = s
                    .topology
                    .displays()
                    .iter()
                    .find(|d| d.is_primary)
                    .map(|d| d.id);
                cx.notify();
            });
        })
        .child(platform_glyph(
            host_platform,
            true,
            false,
            20.0,
            p,
            p.surface,
        ))
        .child(
            div()
                .flex_1()
                .min_w_0()
                .flex()
                .flex_col()
                .gap(px(4.0))
                .overflow_hidden()
                .child(
                    div()
                        .min_w_0()
                        .text_size(px(13.0))
                        .font_weight(FontWeight::SEMIBOLD)
                        .text_color(p.text)
                        .truncate()
                        .child(state.host_name.clone()),
                )
                .child(
                    div()
                        .flex()
                        .items_center()
                        .gap(px(5.0))
                        .child(cap_micro_btn(
                            p,
                            "host-cap-video",
                            "display",
                            state.video_enabled,
                            p.cap_display,
                            move |_, cx| {
                                let c = Rc::clone(&cmd_video);
                                st_video.update(cx, |s, cx| {
                                    s.video_enabled = !s.video_enabled;
                                    c(
                                        "capture.set_video_enabled",
                                        if s.video_enabled {
                                            r#"{"enabled":true}"#
                                        } else {
                                            r#"{"enabled":false}"#
                                        },
                                    );
                                    cx.notify();
                                });
                            },
                        ))
                        .child(cap_micro_btn(
                            p,
                            "host-cap-touch",
                            "touch",
                            state.input_enabled,
                            p.cap_touch,
                            move |_, cx| {
                                let c = Rc::clone(&cmd_input);
                                st_input.update(cx, |s, cx| {
                                    s.input_enabled = !s.input_enabled;
                                    c(
                                        "capture.set_input_enabled",
                                        if s.input_enabled {
                                            r#"{"enabled":true}"#
                                        } else {
                                            r#"{"enabled":false}"#
                                        },
                                    );
                                    cx.notify();
                                });
                            },
                        ))
                        .child(cap_micro_btn(
                            p,
                            "host-cap-audio",
                            if state.audio_mute_host {
                                "audio-off"
                            } else {
                                "audio"
                            },
                            !state.audio_mute_host,
                            if state.audio_mute_host {
                                p.warning
                            } else {
                                p.cap_audio
                            },
                            move |_, cx| {
                                let c = Rc::clone(&cmd_audio);
                                st_audio.update(cx, |s, cx| {
                                    s.audio_mute_host = !s.audio_mute_host;
                                    c(
                                        "audio.set_mute_host",
                                        if s.audio_mute_host {
                                            r#"{"muted":true}"#
                                        } else {
                                            r#"{"muted":false}"#
                                        },
                                    );
                                    cx.notify();
                                });
                            },
                        )),
                ),
        )
        .child(
            div()
                .flex_shrink_0()
                .text_size(px(10.5))
                .font_weight(FontWeight::MEDIUM)
                .text_color(p.text3)
                .whitespace_nowrap()
                .child("本机"),
        )
        .into_any_element()
}

#[allow(clippy::too_many_arguments)]
fn render_online_row(
    p: &Palette,
    state: &AppState,
    state_entity: Entity<AppState>,
    rename_input: Entity<StudioTextInput>,
    dev: &DeviceCard,
    collapsed: bool,
    on_exec_command: BackendCommandCallback,
    ctx_menu_pos: Rc<RefCell<Option<Point<Pixels>>>>,
) -> impl IntoElement {
    let is_selected = state.selected_device_id.as_deref() == Some(dev.id.as_str());
    let hover_bg = if is_selected { p.well } else { p.hover };
    let is_renaming = state.renaming_device_id.as_deref() == Some(dev.id.as_str());
    let id_click = dev.id.clone();
    let id_rclick = dev.id.clone();
    let st_click = state_entity.clone();
    let st_rclick = state_entity.clone();

    if collapsed {
        return div()
            .id(SharedString::from(format!("online-{}", dev.id)))
            .w(px(40.0))
            .h(px(38.0))
            .rounded(px(11.0))
            .bg(if is_selected {
                p.well
            } else {
                gpui::transparent_black()
            })
            .flex()
            .items_center()
            .justify_center()
            .relative()
            .cursor_pointer()
            .hover(move |s| s.bg(hover_bg))
            .on_click(move |_, _w, cx| {
                st_click.update(cx, |s, cx| {
                    s.local_host_selected = false;
                    s.selected_device_id = Some(id_click.clone());
                    cx.notify();
                });
            })
            .on_mouse_down(MouseButton::Right, move |ev, _w, cx| {
                cx.stop_propagation();
                *ctx_menu_pos.borrow_mut() = Some(ev.position);
                st_rclick.update(cx, |s, cx| {
                    s.context_menu_device_id = Some(id_rclick.clone());
                    cx.notify();
                });
            })
            .child(platform_glyph(
                dev.platform,
                true,
                false,
                20.0,
                p,
                p.surface,
            ))
            .child(
                div()
                    .absolute()
                    .right(px(6.0))
                    .bottom(px(6.0))
                    .size(px(6.5))
                    .rounded(Radii::PILL)
                    .bg(p.success),
            )
            .into_any_element();
    }

    let id_vid = dev.id.clone();
    let id_tch = dev.id.clone();
    let id_aud = dev.id.clone();
    let id_mic = dev.id.clone();
    let link_id_vid = dev.link_id;
    let link_id_tch = dev.link_id;
    let link_id_mic = dev.link_id;
    let link_id_sw = dev.link_id;
    let cmd_vid = Rc::clone(&on_exec_command);
    let cmd_tch = Rc::clone(&on_exec_command);
    let cmd_aud = Rc::clone(&on_exec_command);
    let cmd_mic = Rc::clone(&on_exec_command);
    let cmd_sw = Rc::clone(&on_exec_command);
    let cmd_rename = on_exec_command;
    let st_vid = state_entity.clone();
    let st_tch = state_entity.clone();
    let st_aud = state_entity.clone();
    let st_mic = state_entity.clone();
    let st_sw = state_entity.clone();
    let is_video_mode = is_video_work_mode(dev.work_mode);
    let dev_vid_effective = is_video_mode && dev.video_enabled && state.video_enabled;
    let dev_tch_effective = dev.input_enabled && state.input_enabled;
    let mode_label = work_mode_status_label(dev.work_mode, dev.ready, dev.pending_work_mode);
    let trailing_metric = if !is_video_mode {
        "无视频".to_string()
    } else {
        dev.latency_pill_label()
    };
    let multi_transport_next = if dev.available_transports.len() > 1 {
        let cur_idx = dev
            .available_transports
            .iter()
            .position(|t| t.active)
            .unwrap_or(0);
        let next = &dev.available_transports[(cur_idx + 1) % dev.available_transports.len()];
        Some((next.kind.clone(), next.label.clone()))
    } else {
        None
    };
    let signal_color = if dev.signal_bars <= 1 {
        p.warning
    } else {
        p.success
    };

    div()
        .flex()
        .flex_col()
        .gap(px(4.0))
        .child(
            div()
                .id(SharedString::from(format!("online-{}", dev.id)))
                .w_full()
                .px(px(10.0))
                .py(px(8.5))
                .rounded(Radii::TILE)
                .bg(if is_selected {
                    p.well
                } else {
                    gpui::transparent_black()
                })
                .flex()
                .items_center()
                .gap(px(9.0))
                .cursor_pointer()
                .hover(move |s| s.bg(hover_bg))
                .on_click(move |_, _w, cx| {
                    st_click.update(cx, |s, cx| {
                        s.local_host_selected = false;
                        s.selected_device_id = Some(id_click.clone());
                        cx.notify();
                    });
                })
                .on_mouse_down(MouseButton::Right, move |ev, _w, cx| {
                    cx.stop_propagation();
                    *ctx_menu_pos.borrow_mut() = Some(ev.position);
                    st_rclick.update(cx, |s, cx| {
                        s.selected_device_id = Some(id_rclick.clone());
                        s.local_host_selected = false;
                        s.context_menu_device_id = Some(id_rclick.clone());
                        cx.notify();
                    });
                })
                .child(platform_glyph(
                    dev.platform,
                    true,
                    false,
                    20.0,
                    p,
                    p.surface,
                ))
                .child(
                    div()
                        .flex_1()
                        .min_w_0()
                        .flex()
                        .flex_col()
                        .gap(px(3.5))
                        .overflow_hidden()
                        .child(
                            div()
                                .min_w_0()
                                .text_size(px(13.0))
                                .font_weight(if is_selected {
                                    FontWeight::SEMIBOLD
                                } else {
                                    FontWeight::MEDIUM
                                })
                                .text_color(p.text)
                                .truncate()
                                .child(dev.name.clone()),
                        )
                        .child(
                            div()
                                .min_w_0()
                                .flex()
                                .items_center()
                                .gap(px(5.0))
                                .overflow_hidden()
                                .child(
                                    div()
                                        .min_w_0()
                                        .truncate()
                                        .text_size(px(10.5))
                                        .font_weight(FontWeight::MEDIUM)
                                        .text_color(if dev.pending_work_mode.is_some() {
                                            p.accent_deep
                                        } else {
                                            p.text3
                                        })
                                        .child(mode_label),
                                ),
                        )
                        .child(
                            div()
                                .flex()
                                .items_center()
                                .gap(px(4.5))
                                .child(cap_micro_btn(
                                    p,
                                    format!("cap-vid-{id_vid}"),
                                    "display",
                                    dev_vid_effective,
                                    p.cap_display,
                                    move |_, cx| {
                                        let c = Rc::clone(&cmd_vid);
                                        st_vid.update(cx, |s, cx| {
                                            if let Some(d) =
                                                s.devices.iter_mut().find(|d| d.id == id_vid)
                                            {
                                                d.video_enabled = !d.video_enabled;
                                                let enabled = d.video_enabled;
                                                if let Some(lid) = link_id_vid {
                                                    c(
                                                        "session.set_video_enabled",
                                                        &format!(
                                                            r#"{{"link_id":{lid},"enabled":{enabled}}}"#
                                                        ),
                                                    );
                                                }
                                            }
                                            cx.notify();
                                        });
                                    },
                                ))
                                .child(cap_micro_btn(
                                    p,
                                    format!("cap-tch-{id_tch}"),
                                    "touch",
                                    dev_tch_effective,
                                    p.cap_touch,
                                    move |_, cx| {
                                        let c = Rc::clone(&cmd_tch);
                                        st_tch.update(cx, |s, cx| {
                                            if let Some(d) =
                                                s.devices.iter_mut().find(|d| d.id == id_tch)
                                            {
                                                d.input_enabled = !d.input_enabled;
                                                let enabled = d.input_enabled;
                                                if let Some(lid) = link_id_tch {
                                                    c(
                                                        "session.set_input_enabled",
                                                        &format!(
                                                            r#"{{"link_id":{lid},"enabled":{enabled}}}"#
                                                        ),
                                                    );
                                                }
                                            }
                                            cx.notify();
                                        });
                                    },
                                ))
                                .child(cap_micro_btn(
                                    p,
                                    format!("cap-aud-{id_aud}"),
                                    if dev.audio_enabled {
                                        "audio"
                                    } else {
                                        "audio-off"
                                    },
                                    dev.audio_enabled,
                                    p.cap_audio,
                                    move |_, cx| {
                                        let c = Rc::clone(&cmd_aud);
                                        st_aud.update(cx, |s, cx| {
                                            if let Some(d) =
                                                s.devices.iter_mut().find(|d| d.id == id_aud)
                                            {
                                                d.audio_enabled = !d.audio_enabled;
                                                c(
                                                    "audio.set_device_enabled",
                                                    &format!(
                                                        r#"{{"device_id":"{id_aud}","enabled":{}}}"#,
                                                        d.audio_enabled
                                                    ),
                                                );
                                            }
                                            cx.notify();
                                        });
                                    },
                                ))
                                .child(cap_micro_btn_element(
                                    p,
                                    format!("cap-mic-{id_mic}"),
                                    dev.mic_enabled && !dev.mic_muted,
                                    if dev.mic_muted { p.warning } else { p.cap_mic },
                                    {
                                        let mut fg_off = p.text3;
                                        fg_off.a *= 0.55;
                                        let fg = if dev.mic_muted {
                                            p.warning
                                        } else if dev.mic_enabled {
                                            p.cap_mic
                                        } else {
                                            fg_off
                                        };
                                        mic_icon(11.5, fg, dev.mic_muted).into_any_element()
                                    },
                                    move |_, cx| {
                                        if let Some(lid) = link_id_mic {
                                            cmd_mic(
                                                "session.toggle_mic",
                                                &format!(r#"{{"link_id":{lid}}}"#),
                                            );
                                        }
                                        st_mic.update(cx, |s, cx| {
                                            if let Some(d) =
                                                s.devices.iter_mut().find(|d| d.id == id_mic)
                                            {
                                                d.mic_enabled = !d.mic_enabled;
                                            }
                                            cx.notify();
                                        });
                                    },
                                )),
                        ),
                )
                .child(
                    div()
                        .flex_shrink_0()
                        .flex()
                        .flex_col()
                        .items_end()
                        .gap(px(3.0))
                        .child(oink_signal_bars(dev.signal_bars, signal_color, p.line2))
                        .child(if let Some((next_kind, next_label)) = multi_transport_next {
                            let sw_id = dev.id.clone();
                            let sw_pill_hover = p.hover;
                            div()
                                .id(SharedString::from(format!("sw-tr-{}", dev.id)))
                                .px(px(5.5))
                                .py(px(1.5))
                                .rounded(Radii::PILL)
                                .bg(p.accent_soft)
                                .border_1()
                                .border_color(p.accent_border)
                                .font_family(mono_font_family())
                                .text_size(px(9.5))
                                .font_weight(FontWeight::SEMIBOLD)
                                .text_color(p.accent_deep)
                                .cursor_pointer()
                                .whitespace_nowrap()
                                .hover(move |s| s.bg(sw_pill_hover))
                                .on_mouse_down(MouseButton::Left, move |_, _w, cx| {
                                    cx.stop_propagation();
                                    if let Some(lid) = link_id_sw {
                                        cmd_sw(
                                            "session.switch_transport",
                                            &format!(
                                                r#"{{"link_id":{lid},"target_transport":"{next_kind}"}}"#
                                            ),
                                        );
                                    }
                                    st_sw.update(cx, |s, cx| {
                                        if s.is_mock_demo_mode() {
                                            if let Some(d) =
                                                s.devices.iter_mut().find(|d| d.id == sw_id)
                                            {
                                                d.transport_kind = next_kind.clone();
                                                for opt in &mut d.available_transports {
                                                    opt.active = opt.kind == next_kind;
                                                }
                                            }
                                        }
                                        s.toast_message =
                                            Some(format!("正在切换连接方式为「{next_label}」"));
                                        cx.notify();
                                    });
                                })
                                .child(format!("{trailing_metric} · 切链路"))
                                .into_any_element()
                        } else {
                            div()
                                .font_family(mono_font_family())
                                .text_size(px(10.0))
                                .font_weight(FontWeight::MEDIUM)
                                .text_color(p.text3)
                                .whitespace_nowrap()
                                .child(trailing_metric)
                                .into_any_element()
                        }),
                ),
        )
        .when(is_renaming, |col| {
            col.child(render_inline_rename_row(
                p,
                state_entity,
                rename_input,
                &dev.id,
                cmd_rename,
            ))
        })
        .into_any_element()
}

fn render_pending_row(
    p: &Palette,
    state: &AppState,
    state_entity: Entity<AppState>,
    dev: &DeviceCard,
    collapsed: bool,
    on_exec_command: BackendCommandCallback,
) -> impl IntoElement {
    let id_conn = dev.id.clone();
    let st_conn = state_entity;
    let is_connecting = dev.in_flight_attempt_id.is_some();
    let hover_bg = p.hover;
    let mut well_soft = p.well;
    well_soft.a *= 0.55;

    if collapsed {
        return div()
            .id(SharedString::from(format!("pending-{}", dev.id)))
            .w(px(40.0))
            .h(px(38.0))
            .rounded(px(11.0))
            .bg(well_soft)
            .flex()
            .items_center()
            .justify_center()
            .cursor_pointer()
            .hover(move |s| s.bg(hover_bg))
            .on_click(move |_, _w, cx| {
                if is_connecting {
                    return;
                }
                on_exec_command(
                    "device.connect_pending",
                    &format!(r#"{{"device_id":"{id_conn}"}}"#),
                );
                st_conn.update(cx, |s, cx| {
                    let _ = s.begin_connect_attempt(&id_conn);
                    cx.notify();
                });
            })
            .child(platform_glyph(
                dev.platform,
                false,
                false,
                20.0,
                p,
                p.surface,
            ))
            .into_any_element();
    }

    div()
        .w_full()
        .px(px(10.0))
        .py(px(8.0))
        .rounded(Radii::TILE)
        .bg(well_soft)
        .flex()
        .items_center()
        .gap(px(9.0))
        .child(platform_glyph(
            dev.platform,
            false,
            false,
            20.0,
            p,
            p.surface,
        ))
        .child(
            div()
                .flex_1()
                .min_w_0()
                .flex()
                .flex_col()
                .gap(px(2.0))
                .overflow_hidden()
                .child(
                    div()
                        .min_w_0()
                        .text_size(px(12.5))
                        .font_weight(FontWeight::MEDIUM)
                        .text_color(p.text)
                        .truncate()
                        .child(dev.name.clone()),
                )
                .child(
                    div()
                        .min_w_0()
                        .truncate()
                        .text_size(px(10.5))
                        .text_color(if is_connecting { p.accent_deep } else { p.text3 })
                        .child(
                            dev.in_flight_status
                                .clone()
                                .unwrap_or_else(|| dev.last_seen_label.clone()),
                        ),
                ),
        )
        .child(
            primary_button(
                SharedString::from(format!("pending-conn-{}", dev.id)),
                p,
                if is_connecting { "连接中..." } else { "连接" },
                state.reduced_motion,
            )
            .flex_shrink_0()
            .when(is_connecting, |btn| btn.opacity(0.65))
            .on_click(move |_, _w, cx| {
                if is_connecting {
                    return;
                }
                on_exec_command(
                    "device.connect_pending",
                    &format!(r#"{{"device_id":"{id_conn}"}}"#),
                );
                st_conn.update(cx, |s, cx| {
                    let _ = s.begin_connect_attempt(&id_conn);
                    cx.notify();
                });
            }),
        )
        .into_any_element()
}

#[allow(clippy::too_many_arguments)]
fn render_offline_row(
    p: &Palette,
    state: &AppState,
    state_entity: Entity<AppState>,
    rename_input: Entity<StudioTextInput>,
    dev: &DeviceCard,
    collapsed: bool,
    on_exec_command: BackendCommandCallback,
    ctx_menu_pos: Rc<RefCell<Option<Point<Pixels>>>>,
) -> impl IntoElement {
    let hover_bg = p.hover;
    let is_renaming = state.renaming_device_id.as_deref() == Some(dev.id.as_str());
    let id_rclick = dev.id.clone();
    let st_rclick = state_entity.clone();

    if collapsed {
        return div()
            .id(SharedString::from(format!("offline-{}", dev.id)))
            .w(px(40.0))
            .h(px(38.0))
            .rounded(px(11.0))
            .flex()
            .items_center()
            .justify_center()
            .cursor_pointer()
            .hover(move |s| s.bg(hover_bg))
            .on_mouse_down(MouseButton::Right, move |ev, _w, cx| {
                cx.stop_propagation();
                *ctx_menu_pos.borrow_mut() = Some(ev.position);
                st_rclick.update(cx, |s, cx| {
                    s.context_menu_device_id = Some(id_rclick.clone());
                    cx.notify();
                });
            })
            .child(platform_glyph(
                dev.platform,
                false,
                true,
                20.0,
                p,
                p.surface,
            ))
            .into_any_element();
    }

    let subtitle = if !dev.allowed {
        "已屏蔽".to_string()
    } else {
        dev.last_seen_label.clone()
    };

    div()
        .flex()
        .flex_col()
        .gap(px(4.0))
        .child(
            div()
                .id(SharedString::from(format!("offline-{}", dev.id)))
                .w_full()
                .px(px(10.0))
                .py(px(8.0))
                .rounded(Radii::TILE)
                .flex()
                .items_center()
                .gap(px(9.0))
                .cursor_pointer()
                .hover(move |s| s.bg(hover_bg))
                .on_mouse_down(MouseButton::Right, move |ev, _w, cx| {
                    cx.stop_propagation();
                    *ctx_menu_pos.borrow_mut() = Some(ev.position);
                    st_rclick.update(cx, |s, cx| {
                        s.context_menu_device_id = Some(id_rclick.clone());
                        cx.notify();
                    });
                })
                .child(platform_glyph(
                    dev.platform,
                    false,
                    true,
                    20.0,
                    p,
                    p.surface,
                ))
                .child(
                    div()
                        .flex_1()
                        .min_w_0()
                        .flex()
                        .flex_col()
                        .gap(px(2.0))
                        .overflow_hidden()
                        .child(
                            div()
                                .min_w_0()
                                .text_size(px(12.5))
                                .font_weight(FontWeight::MEDIUM)
                                .text_color(p.text2)
                                .truncate()
                                .child(dev.name.clone()),
                        )
                        .child(
                            div()
                                .min_w_0()
                                .truncate()
                                .text_size(px(10.5))
                                .text_color(if !dev.allowed { p.warning } else { p.text3 })
                                .child(subtitle),
                        ),
                )
                .when(!dev.allowed, |row| {
                    row.child(glyph("warning", px(12.0), p.warning))
                }),
        )
        .when(is_renaming, |col| {
            col.child(render_inline_rename_row(
                p,
                state_entity,
                rename_input,
                &dev.id,
                on_exec_command,
            ))
        })
        .into_any_element()
}

fn escape_json_str(s: &str) -> String {
    let mut out = String::with_capacity(s.len() + 2);
    out.push('"');
    for ch in s.chars() {
        match ch {
            '"' => out.push_str("\\\""),
            '\\' => out.push_str("\\\\"),
            '\n' => out.push_str("\\n"),
            '\r' => out.push_str("\\r"),
            '\t' => out.push_str("\\t"),
            c => out.push(c),
        }
    }
    out.push('"');
    out
}

fn render_inline_rename_row(
    p: &Palette,
    state_entity: Entity<AppState>,
    rename_input: Entity<StudioTextInput>,
    dev_id: &str,
    on_exec_command: BackendCommandCallback,
) -> impl IntoElement {
    let st_ok = state_entity.clone();
    let st_cancel = state_entity;
    let id_ok = dev_id.to_string();
    let input_read = rename_input.clone();

    div()
        .px(px(6.0))
        .pb(px(4.0))
        .flex()
        .items_center()
        .gap(px(4.0))
        .child(div().flex_1().child(rename_input))
        .child(
            primary_button("rename-save", p, "保存", true).on_click(move |_, _w, cx| {
                let new_name = input_read.read(cx).content().to_string();
                let trimmed = new_name.trim().to_string();
                if !trimmed.is_empty() {
                    let safe_name = escape_json_str(&trimmed);
                    on_exec_command(
                        "device.rename",
                        &format!(r#"{{"device_id":"{id_ok}","name":{safe_name}}}"#),
                    );
                }
                st_ok.update(cx, |s, cx| {
                    s.rename_device(&id_ok, &new_name);
                    s.renaming_device_id = None;
                    cx.notify();
                });
            }),
        )
        .child(
            secondary_button("rename-cancel", p, "取消", true).on_click(move |_, _w, cx| {
                st_cancel.update(cx, |s, cx| {
                    s.renaming_device_id = None;
                    cx.notify();
                });
            }),
        )
}

fn cap_micro_btn_element(
    _p: &Palette,
    id: impl Into<SharedString>,
    active: bool,
    active_color: gpui::Hsla,
    icon_el: gpui::AnyElement,
    on_press: impl Fn(&mut Window, &mut App) + 'static,
) -> impl IntoElement {
    let mut bg = active_color;
    bg.a = 0.14;

    div()
        .id(id.into())
        .size(px(20.0))
        .rounded(px(5.5))
        .bg(if active { bg } else { gpui::transparent_black() })
        .flex()
        .items_center()
        .justify_center()
        .cursor_pointer()
        // Handle action directly on Left MouseDown with stop_propagation: in GPUI 0.3.0,
        // calling stop_propagation() in on_mouse_down cancels a companion on_click handler.
        .on_mouse_down(MouseButton::Left, move |_, w, cx| {
            cx.stop_propagation();
            on_press(w, cx);
        })
        .child(icon_el)
}

fn cap_micro_btn(
    p: &Palette,
    id: impl Into<SharedString>,
    icon_name: &'static str,
    active: bool,
    active_color: gpui::Hsla,
    on_press: impl Fn(&mut Window, &mut App) + 'static,
) -> impl IntoElement {
    let mut fg_inactive = p.text3;
    fg_inactive.a *= 0.55;
    let icon_el = glyph(
        icon_name,
        px(11.0),
        if active { active_color } else { fg_inactive },
    )
    .into_any_element();
    cap_micro_btn_element(p, id, active, active_color, icon_el, on_press)
}

fn render_add_sidebar(
    p: &Palette,
    state: &AppState,
    state_entity: Entity<AppState>,
    on_exec_command: BackendCommandCallback,
) -> impl IntoElement {
    let st_enable = state_entity.clone();
    let st_refresh = state_entity.clone();
    let cmd_enable = Rc::clone(&on_exec_command);
    let cmd_select_ip = Rc::clone(&on_exec_command);
    let cmd_refresh = on_exec_command;
    let ips = state.lan_local_ips.clone();

    div()
        .px(px(12.0))
        .pt(px(8.0))
        .pb(px(16.0))
        .flex()
        .flex_col()
        .gap(px(14.0))
        .child(
            div()
                .flex()
                .flex_col()
                .gap(px(4.0))
                .child(
                    div()
                        .text_size(px(12.5))
                        .font_weight(FontWeight::SEMIBOLD)
                        .text_color(p.text)
                        .child("局域网无线配对"),
                )
                .child(
                    div()
                        .text_size(px(11.0))
                        .text_color(p.text3)
                        .child("同一 Wi-Fi 下扫码或输入配对码即可连接"),
                ),
        )
        .child(if !state.lan_enabled {
            div()
                .p(px(12.0))
                .rounded(Radii::TILE)
                .bg(p.warning_soft)
                .flex()
                .flex_col()
                .gap(px(10.0))
                .child(
                    div()
                        .text_xs()
                        .text_color(p.warning)
                        .child("局域网无线连接未开启"),
                )
                .child(
                    primary_button("add-enable-lan", p, "开启无线连接", state.reduced_motion)
                        .on_click(move |_, _w, cx| {
                            cmd_enable("lan.set_enabled", r#"{"enabled":true}"#);
                            st_enable.update(cx, |s, cx| {
                                if s.is_mock_demo_mode() {
                                    s.lan_enabled = true;
                                    s.lan_running = true;
                                } else {
                                    s.toast_message = Some("正在开启无线连接...".to_string());
                                }
                                cx.notify();
                            });
                        }),
                )
                .into_any_element()
        } else {
            div()
                .flex()
                .flex_col()
                .gap(px(12.0))
                .child(
                    div()
                        .p(px(12.0))
                        .rounded(Radii::TILE)
                        .bg(p.well)
                        .flex()
                        .flex_col()
                        .gap(px(8.0))
                        .child(info_row(p, "局域网 IP", state.lan_local_ip.clone()))
                        .children(ips.into_iter().map(|ip| {
                            let selected = ip == state.lan_local_ip;
                            let tag = if ip.starts_with("100.") {
                                "Tailscale"
                            } else {
                                "局域网"
                            };
                            let st_ip = state_entity.clone();
                            let ip_val = ip.clone();
                            let cmd_ip = Rc::clone(&cmd_select_ip);
                            div()
                                .id(SharedString::from(format!("lan-ip-{ip}")))
                                .px(px(8.0))
                                .py(px(5.0))
                                .rounded(px(8.0))
                                .bg(if selected { p.card } else { p.surface })
                                .border_1()
                                .border_color(if selected { p.accent } else { p.line })
                                .flex()
                                .items_center()
                                .gap(px(6.0))
                                .cursor_pointer()
                                .on_click(move |_, _w, cx| {
                                    cmd_ip("lan.select_ip", &format!(r#"{{"ip":"{ip_val}"}}"#));
                                    st_ip.update(cx, |s, cx| {
                                        s.lan_local_ip = ip_val.clone();
                                        cx.notify();
                                    });
                                })
                                .child(
                                    div()
                                        .px(px(5.0))
                                        .py(px(1.5))
                                        .rounded(px(4.0))
                                        .bg(if selected { p.accent_soft } else { p.well })
                                        .text_size(px(9.5))
                                        .font_weight(FontWeight::SEMIBOLD)
                                        .text_color(if selected { p.accent_deep } else { p.text3 })
                                        .child(tag),
                                )
                                .child(
                                    div()
                                        .font_family(mono_font_family())
                                        .text_size(px(10.5))
                                        .text_color(p.text)
                                        .child(ip),
                                )
                        }))
                        .child(info_row(p, "监听端口", format!("{}", state.lan_tcp_port)))
                        .child(info_row(
                            p,
                            "Bonjour",
                            state
                                .lan_bonjour_status
                                .strip_prefix("Bonjour ")
                                .or_else(|| state.lan_bonjour_status.strip_prefix("bonjour "))
                                .unwrap_or(state.lan_bonjour_status.as_str())
                                .trim()
                                .to_string(),
                        )),
                )
                .child(
                    div()
                        .p(px(12.0))
                        .rounded(Radii::TILE)
                        .bg(p.well)
                        .flex()
                        .flex_col()
                        .gap(px(8.0))
                        .child(
                            div()
                                .flex()
                                .items_center()
                                .justify_between()
                                .child(
                                    div()
                                        .text_size(px(11.0))
                                        .font_weight(FontWeight::MEDIUM)
                                        .text_color(p.text3)
                                        .child("6 位配对码"),
                                )
                                .child(
                                    div()
                                        .font_family(mono_font_family())
                                        .text_size(px(10.5))
                                        .text_color(p.text3)
                                        .child(format!("{}s", state.lan_qr_remaining_s)),
                                ),
                        )
                        .child(
                            div()
                                .py(px(10.0))
                                .rounded(Radii::CONTROL)
                                .bg(p.card)
                                .border_1()
                                .border_color(p.line)
                                .flex()
                                .items_center()
                                .justify_center()
                                .font_family(mono_font_family())
                                .text_size(px(24.0))
                                .font_weight(FontWeight::BOLD)
                                .text_color(p.accent_deep)
                                .child(state.lan_pin.clone()),
                        )
                        .child(
                            secondary_button(
                                "add-refresh-pin",
                                p,
                                "刷新配对码",
                                state.reduced_motion,
                            )
                            .w_full()
                            .on_click(move |_, _w, cx| {
                                cmd_refresh("lan.refresh_pairing", "{}");
                                st_refresh.update(cx, |s, cx| {
                                    if s.is_mock_demo_mode() {
                                        let next = (s.lan_qr_remaining_s.wrapping_mul(37) + 123456)
                                            % 900000
                                            + 100000;
                                        let d = format!("{next:06}");
                                        s.lan_pin = format!("{} {}", &d[0..3], &d[3..6]);
                                        s.lan_qr_remaining_s = 120;
                                        s.toast_message = Some("已刷新 6 位配对码".to_string());
                                    } else {
                                        s.toast_message = Some("正在刷新配对码...".to_string());
                                    }
                                    cx.notify();
                                });
                            }),
                        ),
                )
                .into_any_element()
        })
}

fn info_row(p: &Palette, label: &'static str, value: String) -> impl IntoElement {
    div()
        .w_full()
        .min_w_0()
        .overflow_hidden()
        .flex()
        .items_center()
        .justify_between()
        .gap(px(8.0))
        .child(
            div()
                .flex_shrink_0()
                .text_size(px(11.0))
                .font_weight(FontWeight::MEDIUM)
                .text_color(p.text3)
                .whitespace_nowrap()
                .child(label),
        )
        .child(
            div()
                .flex_1()
                .min_w_0()
                .overflow_hidden()
                .text_right()
                .truncate()
                .font_family(mono_font_family())
                .text_size(px(11.0))
                .font_weight(FontWeight::SEMIBOLD)
                .text_color(p.text)
                .whitespace_nowrap()
                .child(value),
        )
}

fn render_settings_sidebar(
    p: &Palette,
    state: &AppState,
    state_entity: Entity<AppState>,
    search_input: Entity<StudioTextInput>,
    on_select_section: SectionSelectCallback,
) -> impl IntoElement {
    let query = state.settings_search_query.clone();
    let clear_input = search_input.clone();
    let st_clear = state_entity.clone();

    div()
        .flex()
        .flex_col()
        .gap(px(10.0))
        .child(
            // Capsule search box matching `settingsSidebarContent`
            div()
                .mx(px(10.0))
                .mt(px(4.0))
                .px(px(10.0))
                .py(px(6.0))
                .rounded(Radii::PILL)
                .bg(p.well)
                .border_1()
                .border_color(p.line)
                .flex()
                .items_center()
                .gap(px(6.0))
                .child(search_icon(12.0, p.text3))
                .child(div().flex_1().child(search_input))
                .when(!query.is_empty(), |box_el| {
                    box_el.child(
                        div()
                            .id("settings-search-clear")
                            .cursor_pointer()
                            .on_click(move |_, _w, cx| {
                                clear_input.update(cx, |i, cx| i.set_content("", cx));
                                st_clear.update(cx, |s, cx| {
                                    s.settings_search_query.clear();
                                    cx.notify();
                                });
                            })
                            .child(glyph("close", px(11.0), p.text3)),
                    )
                }),
        )
        .child(
            div()
                .px(px(8.0))
                .pb(px(12.0))
                .flex()
                .flex_col()
                .gap(px(2.0))
                .children(SettingsSection::ALL.into_iter().map(|section| {
                    let matched = section.matches(&query);
                    let active = state.settings_section == section && matched;
                    let hover_bg = if active { p.well } else { p.hover };
                    let on_sel = Rc::clone(&on_select_section);
                    div()
                        .id(SharedString::from(format!(
                            "settings-nav-{}",
                            section.label()
                        )))
                        .w_full()
                        .px(px(11.0))
                        .py(px(7.5))
                        .rounded(Radii::CONTROL)
                        .bg(if active {
                            p.well
                        } else {
                            gpui::transparent_black()
                        })
                        .opacity(if matched { 1.0 } else { 0.36 })
                        .flex()
                        .items_center()
                        .gap(px(9.0))
                        .cursor_pointer()
                        .hover(move |s| s.bg(hover_bg))
                        .on_click(move |_, w, cx| {
                            on_sel(section, w, cx);
                        })
                        .child(glyph(
                            section.icon_name(),
                            px(14.0),
                            if active { p.accent_deep } else { p.text2 },
                        ))
                        .child(
                            div()
                                .text_size(px(13.0))
                                .font_weight(if active {
                                    FontWeight::SEMIBOLD
                                } else {
                                    FontWeight::NORMAL
                                })
                                .text_color(if active { p.text } else { p.text2 })
                                .child(section.label()),
                        )
                })),
        )
}

fn render_sidebar_footer(
    p: &Palette,
    state: &AppState,
    state_entity: Entity<AppState>,
    collapsed: bool,
    on_exec_command: BackendCommandCallback,
) -> impl IntoElement {
    let in_add = state.nav_mode == NavMode::Add;
    let in_settings = state.nav_mode == NavMode::Settings;
    let running = state.service_running;
    let hover_bg = p.hover;

    let st_add = state_entity.clone();
    let st_set = state_entity.clone();
    let st_pow = state_entity;

    let add_btn = div()
        .id("footer-btn-add")
        .size(px(30.0))
        .rounded(px(9.0))
        .bg(if in_add {
            p.accent_soft
        } else {
            gpui::transparent_black()
        })
        .flex()
        .items_center()
        .justify_center()
        .cursor_pointer()
        .hover(move |s| s.bg(if in_add { p.accent_soft } else { hover_bg }))
        .on_click(move |_, _w, cx| {
            st_add.update(cx, |s, cx| {
                s.nav_mode = if s.nav_mode == NavMode::Add {
                    NavMode::Devices
                } else {
                    NavMode::Add
                };
                cx.notify();
            });
        })
        .child(plus_icon(
            14.0,
            if in_add { p.accent_deep } else { p.text2 },
        ));

    let settings_btn = div()
        .id("footer-btn-settings")
        .size(px(30.0))
        .rounded(px(9.0))
        .bg(if in_settings {
            p.accent_soft
        } else {
            gpui::transparent_black()
        })
        .flex()
        .items_center()
        .justify_center()
        .cursor_pointer()
        .hover(move |s| s.bg(if in_settings { p.accent_soft } else { hover_bg }))
        .on_click(move |_, _w, cx| {
            st_set.update(cx, |s, cx| {
                if s.nav_mode == NavMode::Settings {
                    let _ = s.return_from_settings();
                } else {
                    s.open_settings_from_origin(None, None);
                }
                cx.notify();
            });
        })
        .child(glyph(
            "settings",
            px(15.0),
            if in_settings { p.accent_deep } else { p.text2 },
        ));

    let power_btn = div()
        .id("footer-btn-power")
        .size(px(30.0))
        .rounded(px(9.0))
        .bg(if running {
            p.success_soft
        } else {
            gpui::transparent_black()
        })
        .flex()
        .items_center()
        .justify_center()
        .cursor_pointer()
        .hover(move |s| s.bg(if running { p.success_soft } else { hover_bg }))
        .on_click(move |_, _w, cx| {
            let next = !running;
            on_exec_command(
                "service.set_running",
                if next {
                    r#"{"enabled":true}"#
                } else {
                    r#"{"enabled":false}"#
                },
            );
            st_pow.update(cx, |s, cx| {
                s.service_running = next;
                s.toast_message = Some(if s.service_running {
                    "已启动串流服务".to_string()
                } else {
                    "已停止串流服务".to_string()
                });
                cx.notify();
            });
        })
        .child(glyph(
            "power",
            px(14.5),
            if running { p.success_text } else { p.text3 },
        ));

    if collapsed {
        div()
            .w_full()
            .py(px(10.0))
            .bg(p.surface)
            .flex()
            .flex_col()
            .items_center()
            .gap(px(6.0))
            .child(add_btn)
            .child(settings_btn)
            .child(power_btn)
            .into_any_element()
    } else {
        div()
            .w_full()
            .h(px(44.0))
            .px(px(12.0))
            .bg(p.surface)
            .flex()
            .items_center()
            .gap(px(5.0))
            .child(add_btn)
            .child(settings_btn)
            .child(power_btn)
            .child(div().flex_1())
            .child(
                div()
                    .font_family(mono_font_family())
                    .text_size(px(11.0))
                    .text_color(p.text3)
                    .child(format!("v{}", state.app_version)),
            )
            .into_any_element()
    }
}
