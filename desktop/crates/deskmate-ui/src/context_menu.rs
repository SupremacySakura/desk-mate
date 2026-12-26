use crate::main_window::BackendCommandCallback;
use deskmate_app::snapshot::SnapshotPhysicalDisplay;
use deskmate_app::{AppState, DeviceCard, DisplayPosition, DisplayScalePreset};
use deskmate_ui_kit::{glyph, mono_font_family, platform_glyph, Palette, Radii};
use gpui::{div, prelude::*, px, App, Entity, FontWeight, MouseButton, SharedString, Window};
use std::rc::Rc;

fn pos_key(pos: DisplayPosition) -> &'static str {
    match pos {
        DisplayPosition::Right => "right",
        DisplayPosition::Left => "left",
        DisplayPosition::Top => "top",
        DisplayPosition::Bottom => "bottom",
    }
}

fn scale_key(preset: DisplayScalePreset) -> &'static str {
    match preset {
        DisplayScalePreset::LargerText => "largerText",
        DisplayScalePreset::Default => "standard",
        DisplayScalePreset::MoreSpace => "moreSpace",
    }
}

fn display_source_title(device: &DeviceCard) -> Option<&'static str> {
    device.link_id?;
    match device.work_mode {
        3 => Some("镜像源"),
        4 => Some("映射屏"),
        _ => None,
    }
}

/// Estimates rendered popover height (px) for smart viewport collision avoidance.
pub fn estimate_context_menu_height(
    device: &DeviceCard,
    physical_displays: Option<&[SnapshotPhysicalDisplay]>,
) -> f32 {
    let mut h = 14.0; // top/bottom container padding
    h += 32.0; // header row
    h += 6.0; // divider
    if device.is_online() {
        h += 54.0; // 显示模式 segmented
        match (physical_displays, display_source_title(device)) {
            (Some(displays), Some(_)) if !displays.is_empty() => {
                h += 20.0 + 32.0 * (displays.len() + 1) as f32;
            }
            (Some(_), Some(_)) => {}
            _ => h += 54.0, // 方位 segmented
        }
        if device.available_transports.len() > 1 {
            h += 54.0; // 连接方式 segmented
        }
        h += 54.0; // 音频 segmented
        if device.hi_dpi_capable && device.work_mode == 1 {
            h += 54.0; // 画质 segmented
        }
        h += 6.0; // divider
        h += 32.0; // 独立性能监测窗
        h += 6.0; // divider
        h += 32.0 * 4.0; // 重命名 / 手动连接 / 复制ID / 屏蔽
        h += 6.0; // divider
        h += 32.0; // 断开连接
    } else {
        h += 54.0; // 默认方位
        h += 6.0; // divider
        h += 32.0 * 4.0; // 重命名 / 手动连接 / 复制ID / 屏蔽
        h += 6.0; // divider
        h += 32.0; // 移除设备
    }
    h + 16.0 // safety margin
}

/// 1:1 `OinkDeviceContextMenuView` (`224px` segmented right-click popover), fully wired to ABI v2.
pub fn render_device_context_menu(
    p: &Palette,
    state_entity: Entity<AppState>,
    device: &DeviceCard,
    physical_displays: Option<&[SnapshotPhysicalDisplay]>,
    on_open_perf: impl Fn(&mut Window, &mut App) + 'static,
    on_exec_command: BackendCommandCallback,
) -> impl IntoElement {
    let dev_id = device.id.clone();
    let link_id = device.link_id;
    let online = device.is_online();
    let hover_bg = p.hover;

    let close_all = {
        let st = state_entity.clone();
        move |cx: &mut App| {
            st.update(cx, |s, cx| {
                s.context_menu_device_id = None;
                cx.notify();
            });
        }
    };

    let cmd_allowed = Rc::clone(&on_exec_command);
    let cmd_manual = Rc::clone(&on_exec_command);
    let cmd_disc = Rc::clone(&on_exec_command);
    let cmd_reconn = Rc::clone(&on_exec_command);
    let cmd_rm = Rc::clone(&on_exec_command);

    div()
        .id("oink-device-context-menu")
        .w(px(224.0))
        .p(px(7.0))
        .rounded(px(14.0))
        .bg(p.pop)
        .border_1()
        .border_color(p.line2)
        .shadow_lg()
        .flex()
        .flex_col()
        .gap(px(2.0))
        .on_mouse_down(MouseButton::Left, |_, _, cx| cx.stop_propagation())
        // Header
        .child(
            div()
                .flex()
                .items_center()
                .gap(px(8.0))
                .px(px(8.0))
                .py(px(6.0))
                .child(platform_glyph(
                    device.platform,
                    online,
                    !online,
                    17.0,
                    p,
                    p.pop,
                ))
                .child(
                    div()
                        .flex_1()
                        .text_size(px(12.5))
                        .font_weight(FontWeight::SEMIBOLD)
                        .text_color(p.text)
                        .whitespace_nowrap()
                        .overflow_hidden()
                        .child(device.name.clone()),
                )
                .when(online, |h| {
                    h.child(
                        div()
                            .px(px(6.0))
                            .py(px(2.0))
                            .rounded(Radii::PILL)
                            .bg(p.accent_soft)
                            .font_family(mono_font_family())
                            .text_size(px(10.0))
                            .font_weight(FontWeight::SEMIBOLD)
                            .text_color(p.accent_deep)
                            .child(device.latency_pill_label()),
                    )
                }),
        )
        .child(div().w_full().h(px(1.0)).my(px(2.0)).bg(p.line))
        // Online segmented controls
        .when(online, |menu| {
            let st_mode = state_entity.clone();
            let id_mode = dev_id.clone();
            let cmd_mode = Rc::clone(&on_exec_command);
            let st_pos = state_entity.clone();
            let id_pos = dev_id.clone();
            let cmd_pos = Rc::clone(&on_exec_command);
            let st_audio = state_entity.clone();
            let id_audio = dev_id.clone();
            let cmd_audio = Rc::clone(&on_exec_command);
            let st_scale = state_entity.clone();
            let id_scale = dev_id.clone();
            let cmd_scale = Rc::clone(&on_exec_command);
            let cur_mode = device.work_mode;
            let cur_pos = device.preferred_position.unwrap_or(DisplayPosition::Right);
            let cur_audio = device.audio_enabled;
            let cur_scale = device.scale_preset;
            let source_title = physical_displays.and(display_source_title(device));

            menu.child(seg_section(
                p,
                "显示模式",
                [(1, "扩展"), (3, "镜像"), (2, "键鼠"), (4, "数位板")]
                    .into_iter()
                    .filter(|(mode, _)| {
                        !matches!(*mode, 3 | 4)
                            || physical_displays.is_none_or(|displays| !displays.is_empty())
                    })
                    .map(|(m, label)| {
                        let st = st_mode.clone();
                        let id = id_mode.clone();
                        let c = Rc::clone(&cmd_mode);
                        seg_pill(
                            p,
                            format!("ctx-mode-{m}"),
                            label,
                            cur_mode == m,
                            move |_, cx| {
                                if let Some(lid) = link_id {
                                    c(
                                        "session.set_work_mode",
                                        &format!(r#"{{"link_id":{lid},"mode":{m}}}"#),
                                    );
                                }
                                st.update(cx, |s, cx| {
                                    if let Some(d) = s.devices.iter_mut().find(|d| d.id == id) {
                                        d.work_mode = m;
                                    }
                                    s.context_menu_device_id = None;
                                    cx.notify();
                                });
                            },
                        )
                    })
                    .collect(),
            ))
            .when(source_title.is_none(), |menu| {
                menu.child(seg_section(
                    p,
                    "方位",
                    DisplayPosition::ALL
                        .into_iter()
                        .map(|pos| {
                            let st = st_pos.clone();
                            let id = id_pos.clone();
                            let c = Rc::clone(&cmd_pos);
                            seg_pill(
                                p,
                                format!("ctx-pos-{}", pos.short_label()),
                                pos.short_label(),
                                cur_pos == pos,
                                move |_, cx| {
                                    if let Some(lid) = link_id {
                                        c(
                                            "session.set_position",
                                            &format!(
                                                r#"{{"link_id":{lid},"position":"{}"}}"#,
                                                pos_key(pos)
                                            ),
                                        );
                                    } else {
                                        c(
                                            "device.set_preferred_position",
                                            &format!(
                                                r#"{{"device_id":"{id}","position":"{}"}}"#,
                                                pos_key(pos)
                                            ),
                                        );
                                    }
                                    st.update(cx, |s, cx| {
                                        if let Some(d) = s.devices.iter_mut().find(|d| d.id == id) {
                                            d.preferred_position = Some(pos);
                                        }
                                        s.default_position = pos;
                                        s.context_menu_device_id = None;
                                        cx.notify();
                                    });
                                },
                            )
                        })
                        .collect(),
                ))
            })
            .when_some(source_title.zip(link_id), |menu, (title, link_id)| {
                let displays = physical_displays.unwrap_or_default();
                menu.when(!displays.is_empty(), |menu| {
                    menu.child(display_source_section(
                        p,
                        title,
                        displays,
                        device.mirror_source_display_id,
                        link_id,
                        state_entity.clone(),
                        Rc::clone(&on_exec_command),
                    ))
                })
            })
            .when(device.available_transports.len() > 1, |m| {
                let st_tr = state_entity.clone();
                let id_tr = dev_id.clone();
                let cmd_tr = Rc::clone(&on_exec_command);
                m.child(seg_section(
                    p,
                    "连接方式",
                    device
                        .available_transports
                        .iter()
                        .map(|opt| {
                            let st = st_tr.clone();
                            let id = id_tr.clone();
                            let c = Rc::clone(&cmd_tr);
                            let kind = opt.kind.clone();
                            let label = opt.label.clone();
                            seg_pill(
                                p,
                                format!("ctx-tr-{kind}"),
                                label.clone(),
                                opt.active,
                                move |_, cx| {
                                    if let Some(lid) = link_id {
                                        c(
                                            "session.switch_transport",
                                            &format!(
                                                r#"{{"link_id":{lid},"target_transport":"{kind}"}}"#
                                            ),
                                        );
                                    }
                                    st.update(cx, |s, cx| {
                                        if let Some(d) = s.devices.iter_mut().find(|d| d.id == id) {
                                            d.transport_kind = kind.clone();
                                            for o in &mut d.available_transports {
                                                o.active = o.kind == kind;
                                            }
                                        }
                                        s.toast_message =
                                            Some(format!("正在切换连接方式为「{label}」"));
                                        s.context_menu_device_id = None;
                                        cx.notify();
                                    });
                                },
                            )
                        })
                        .collect(),
                ))
            })
            .child(seg_section(
                p,
                "音频",
                vec![
                    seg_pill(p, "ctx-audio-local", "本地", !cur_audio, {
                        let st = st_audio.clone();
                        let id = id_audio.clone();
                        let c = Rc::clone(&cmd_audio);
                        move |_, cx| {
                            c(
                                "audio.set_device_enabled",
                                &format!(r#"{{"device_id":"{id}","enabled":false}}"#),
                            );
                            st.update(cx, |s, cx| {
                                if let Some(d) = s.devices.iter_mut().find(|d| d.id == id) {
                                    d.audio_enabled = false;
                                }
                                s.context_menu_device_id = None;
                                cx.notify();
                            });
                        }
                    }),
                    seg_pill(p, "ctx-audio-remote", "副屏", cur_audio, move |_, cx| {
                        cmd_audio(
                            "audio.set_device_enabled",
                            &format!(r#"{{"device_id":"{id_audio}","enabled":true}}"#),
                        );
                        st_audio.update(cx, |s, cx| {
                            if let Some(d) = s.devices.iter_mut().find(|d| d.id == id_audio) {
                                d.audio_enabled = true;
                            }
                            s.context_menu_device_id = None;
                            cx.notify();
                        });
                    }),
                ],
            ))
            .when(device.hi_dpi_capable && cur_mode == 1, |m| {
                m.child(seg_section(
                    p,
                    "画质",
                    DisplayScalePreset::ALL
                        .into_iter()
                        .map(|preset| {
                            let st = st_scale.clone();
                            let id = id_scale.clone();
                            let c = Rc::clone(&cmd_scale);
                            seg_pill(
                                p,
                                format!("ctx-scale-{}", preset.short_label()),
                                preset.short_label(),
                                cur_scale == preset,
                                move |_, cx| {
                                    if let Some(lid) = link_id {
                                        c(
                                            "session.set_scale_preset",
                                            &format!(
                                                r#"{{"link_id":{lid},"preset":"{}"}}"#,
                                                scale_key(preset)
                                            ),
                                        );
                                    }
                                    st.update(cx, |s, cx| {
                                        if let Some(d) = s.devices.iter_mut().find(|d| d.id == id) {
                                            d.scale_preset = preset;
                                        }
                                        s.context_menu_device_id = None;
                                        cx.notify();
                                    });
                                },
                            )
                        })
                        .collect(),
                ))
            })
            .child(div().w_full().h(px(1.0)).my(px(2.0)).bg(p.line))
            .child(
                div()
                    .id("ctx-open-perf")
                    .flex()
                    .items_center()
                    .gap(px(8.0))
                    .px(px(8.0))
                    .py(px(6.0))
                    .rounded(px(8.0))
                    .text_size(px(12.0))
                    .font_weight(FontWeight::MEDIUM)
                    .text_color(p.accent_deep)
                    .cursor_pointer()
                    .hover(move |s| s.bg(hover_bg))
                    .on_mouse_down(MouseButton::Left, move |_, w, cx| {
                        cx.stop_propagation();
                        close_all(cx);
                        on_open_perf(w, cx);
                    })
                    .child(glyph("performance", px(13.0), p.accent_deep))
                    .child("独立性能监测窗"),
            )
        })
        // Offline reconnect shortcut
        .when(!online && device.allowed, |menu| {
            let st = state_entity.clone();
            let id = dev_id.clone();
            let c = Rc::clone(&cmd_reconn);
            menu.child(menu_action_row(
                p,
                "ctx-reconnect",
                "refresh",
                "重新连接",
                p.accent_deep,
                move |_, cx| {
                    c("device.reconnect", &format!(r#"{{"device_id":"{id}"}}"#));
                    st.update(cx, |s, cx| {
                        s.connect_device(&id);
                        s.context_menu_device_id = None;
                        cx.notify();
                    });
                },
            ))
        })
        // Rename, copy ID, manual-only, allow/block
        .child(menu_action_row(
            p,
            "ctx-rename",
            "edit",
            "重命名",
            p.text,
            {
                let st = state_entity.clone();
                let id = dev_id.clone();
                let name = device.name.clone();
                move |_, cx| {
                    st.update(cx, |s, cx| {
                        s.renaming_device_id = Some(id.clone());
                        s.rename_draft = name.clone();
                        s.context_menu_device_id = None;
                        cx.notify();
                    });
                }
            },
        ))
        .child(menu_action_row(
            p,
            "ctx-copy-id",
            "copy",
            "复制设备 ID",
            p.text2,
            {
                let st = state_entity.clone();
                let id = dev_id.clone();
                move |_, cx| {
                    cx.write_to_clipboard(gpui::ClipboardItem::new_string(id.clone()));
                    st.update(cx, |s, cx| {
                        s.toast_message = Some("已复制设备 ID".to_string());
                        s.context_menu_device_id = None;
                        cx.notify();
                    });
                }
            },
        ))
        .child(menu_action_row(
            p,
            "ctx-manual-only",
            "plug",
            if device.manual_connect_only {
                "改为自动连接"
            } else {
                "改为仅手动连接"
            },
            p.text2,
            {
                let st = state_entity.clone();
                let id = dev_id.clone();
                let next = !device.manual_connect_only;
                move |_, cx| {
                    cmd_manual(
                        "device.set_manual_only",
                        &serde_json::json!({"device_id": id, "manual_only": next}).to_string(),
                    );
                    st.update(cx, |s, cx| {
                        s.context_menu_device_id = None;
                        cx.notify();
                    });
                }
            },
        ))
        .child(menu_action_row(
            p,
            "ctx-allowed",
            if device.allowed { "warning" } else { "check" },
            if device.allowed { "屏蔽设备" } else { "允许连接" },
            if device.allowed {
                p.warning
            } else {
                p.success_text
            },
            {
                let st = state_entity.clone();
                let id = dev_id.clone();
                let next = !device.allowed;
                move |_, cx| {
                    cmd_allowed(
                        "device.set_allowed",
                        &format!(r#"{{"device_id":"{id}","allowed":{next}}}"#),
                    );
                    st.update(cx, |s, cx| {
                        if let Some(d) = s.devices.iter_mut().find(|d| d.id == id) {
                            d.allowed = next;
                        }
                        s.context_menu_device_id = None;
                        cx.notify();
                    });
                }
            },
        ))
        .child(div().w_full().h(px(1.0)).my(px(2.0)).bg(p.line))
        .child(if online {
            menu_action_row(p, "ctx-disconnect", "close", "断开连接", p.danger, {
                let st = state_entity;
                let id = dev_id;
                move |_, cx| {
                    if let Some(lid) = link_id {
                        cmd_disc("session.disconnect_link", &format!(r#"{{"link_id":{lid}}}"#));
                    }
                    st.update(cx, |s, cx| {
                        s.disconnect_device(&id);
                        s.context_menu_device_id = None;
                        cx.notify();
                    });
                }
            })
            .into_any_element()
        } else {
            menu_action_row(p, "ctx-remove", "trash", "移除设备", p.danger, {
                let st = state_entity;
                let id = dev_id;
                move |_, cx| {
                    cmd_rm("device.remove", &format!(r#"{{"device_id":"{id}"}}"#));
                    st.update(cx, |s, cx| {
                        s.remove_device(&id);
                        s.context_menu_device_id = None;
                        cx.notify();
                    });
                }
            })
            .into_any_element()
        })
}

fn seg_section(
    p: &Palette,
    title: &'static str,
    pills: Vec<gpui::Stateful<gpui::Div>>,
) -> impl IntoElement {
    div()
        .px(px(8.0))
        .py(px(4.0))
        .flex()
        .flex_col()
        .gap(px(4.0))
        .child(
            div()
                .text_size(px(10.5))
                .font_weight(FontWeight::MEDIUM)
                .text_color(p.text3)
                .child(title),
        )
        .child(
            div()
                .flex()
                .items_center()
                .gap(px(2.0))
                .p(px(2.0))
                .rounded(px(8.0))
                .bg(p.well)
                .children(pills),
        )
}

fn seg_pill(
    p: &Palette,
    id: impl Into<SharedString>,
    label: impl Into<SharedString>,
    active: bool,
    on_click: impl Fn(&mut Window, &mut App) + 'static,
) -> gpui::Stateful<gpui::Div> {
    let hover_bg = if active { p.card } else { p.hover };
    div()
        .id(id.into())
        .flex_1()
        .py(px(3.5))
        .rounded(px(6.0))
        .bg(if active {
            p.card
        } else {
            gpui::transparent_black()
        })
        .border_1()
        .border_color(if active {
            p.line
        } else {
            gpui::transparent_black()
        })
        .text_size(px(11.5))
        .font_weight(if active {
            FontWeight::SEMIBOLD
        } else {
            FontWeight::MEDIUM
        })
        .text_color(if active { p.text } else { p.text2 })
        .flex()
        .items_center()
        .justify_center()
        .cursor_pointer()
        .whitespace_nowrap()
        .hover(move |s| s.bg(hover_bg))
        .on_mouse_down(MouseButton::Left, move |_, w, cx| {
            cx.stop_propagation();
            on_click(w, cx);
        })
        .child(label.into())
}

fn display_source_section(
    p: &Palette,
    title: &'static str,
    displays: &[SnapshotPhysicalDisplay],
    selected: Option<u32>,
    link_id: u64,
    state: Entity<AppState>,
    command: BackendCommandCallback,
) -> impl IntoElement {
    div()
        .py(px(3.0))
        .flex()
        .flex_col()
        .gap(px(2.0))
        .child(
            div()
                .px(px(8.0))
                .text_size(px(10.5))
                .font_weight(FontWeight::MEDIUM)
                .text_color(p.text3)
                .child(title),
        )
        .children(
            std::iter::once((None, "跟随主屏"))
                .chain(
                    displays
                        .iter()
                        .map(|display| (Some(display.id), display.name.as_str())),
                )
                .map(|(display_id, label)| {
                    let active = display_id == selected;
                    let state = state.clone();
                    let command = Rc::clone(&command);
                    let args = serde_json::json!({"link_id": link_id, "display_id": display_id})
                        .to_string();
                    let row_id = display_id.map_or_else(
                        || "ctx-display-source-default".to_owned(),
                        |id| format!("ctx-display-source-{id}"),
                    );
                    menu_action_row(
                        p,
                        row_id,
                        if active { "check" } else { "display" },
                        label.to_owned(),
                        if active { p.accent_deep } else { p.text2 },
                        move |_, cx| {
                            command("session.set_mirror_source", &args);
                            state.update(cx, |s, cx| {
                                s.context_menu_device_id = None;
                                cx.notify();
                            });
                        },
                    )
                }),
        )
}

fn menu_action_row(
    p: &Palette,
    id: impl Into<SharedString>,
    icon: &'static str,
    label: impl Into<SharedString>,
    fg: gpui::Hsla,
    on_click: impl Fn(&mut Window, &mut App) + 'static,
) -> impl IntoElement {
    let hover_bg = p.hover;
    div()
        .id(id.into())
        .flex()
        .items_center()
        .gap(px(8.0))
        .px(px(8.0))
        .py(px(6.0))
        .rounded(px(8.0))
        .text_size(px(12.0))
        .font_weight(FontWeight::MEDIUM)
        .text_color(fg)
        .cursor_pointer()
        .hover(move |s| s.bg(hover_bg))
        .on_mouse_down(MouseButton::Left, move |_, w, cx| {
            cx.stop_propagation();
            on_click(w, cx);
        })
        .child(glyph(icon, px(13.0), fg))
        .child(div().flex_1().min_w(px(0.0)).truncate().child(label.into()))
}
