use crate::main_window::BackendCommandCallback;
use crate::text_input::StudioTextInput;
use deskmate_app::{
    is_video_work_mode, search_settings_items, AccentPreset, AddDeviceTab, AppState,
    AppearanceMode, BlockerKind, DevicePriorityTier, DisplayPosition, HexColor,
    IdleFrameRatePolicy, MultiFingerGestureMode, NavMode, PerformancePreferencePreset,
    ResponsibilitySide, SettingsSearchItem, SettingsSection, TouchInputMode, UsbNetRoutingMode,
    WORK_MODES,
};
use deskmate_ui_kit::{
    glyph, hairline_divider, hairline_toggle, mono_font_family, oink_card, primary_button,
    secondary_button, segment_bar, segment_option, status_badge, Palette, Radii, Tone,
};
use gpui::{div, prelude::*, px, rgba, App, Entity, FontWeight, ScrollHandle, SharedString, Window};
use std::rc::Rc;

pub type JumpToSettingItemCallback = Rc<dyn Fn(SettingsSection, &'static str, &mut Window, &mut App)>;

/// Renders the 6 canonical Settings groups (PRD v2.5.0 Section 6.5 / T22), plus item-level
/// search result cards with path / scope / apply-timing / permission hints & focus highlight.
#[allow(clippy::too_many_arguments)]
pub fn render_settings_pane(
    p: &Palette,
    state: &AppState,
    state_entity: Entity<AppState>,
    hex_input: Entity<StudioTextInput>,
    scroll_handle: &ScrollHandle,
    on_scroll_spy: crate::main_window::WindowActionCallback,
    on_jump_to_item: JumpToSettingItemCallback,
    on_toggle_perf: impl Fn(&mut Window, &mut App) + 'static + Clone,
    on_exec_command: BackendCommandCallback,
) -> impl IntoElement {
    let query = state.settings_search_query.trim();
    if !query.is_empty() {
        let items = search_settings_items(query);
        if items.is_empty() {
            let st_clear = state_entity;
            return div()
                .id("oink-settings-scroll")
                .size_full()
                .rounded(Radii::STAGE)
                .bg(p.well)
                .flex()
                .flex_col()
                .items_center()
                .pt(px(90.0))
                .gap(px(10.0))
                .child(glyph("info", px(20.0), p.text3))
                .child(
                    div()
                        .text_size(px(13.0))
                        .text_color(p.text2)
                        .child("未找到匹配的设置项"),
                )
                .child(
                    secondary_button("settings-empty-clear", p, "清空搜索", state.reduced_motion)
                        .on_click(move |_, _w, cx| {
                            st_clear.update(cx, |s, cx| {
                                s.settings_search_query.clear();
                                cx.notify();
                            });
                        }),
                )
                .into_any_element();
        }

        let count = items.len();
        let st_clear = state_entity;
        return div()
            .id("oink-settings-scroll")
            .size_full()
            .rounded(Radii::STAGE)
            .bg(p.well)
            .overflow_y_scroll()
            .track_scroll(scroll_handle)
            .flex()
            .flex_col()
            .items_center()
            .px(px(24.0))
            .py(px(16.0))
            .child(
                div()
                    .w_full()
                    .max_w(px(680.0))
                    .flex()
                    .flex_col()
                    .gap(px(10.0))
                    .child(
                        div()
                            .flex()
                            .items_center()
                            .justify_between()
                            .px(px(4.0))
                            .child(
                                div()
                                    .text_size(px(13.0))
                                    .font_weight(FontWeight::SEMIBOLD)
                                    .text_color(p.text)
                                    .child(format!("找到 {count} 个匹配设置项")),
                            )
                            .child(
                                secondary_button(
                                    "settings-search-reset",
                                    p,
                                    "清空搜索",
                                    state.reduced_motion,
                                )
                                .on_click(move |_, _w, cx| {
                                    st_clear.update(cx, |s, cx| {
                                        s.settings_search_query.clear();
                                        cx.notify();
                                    });
                                }),
                            ),
                    )
                    .children(items.into_iter().map(|item| {
                        render_search_result_card(p, item, Rc::clone(&on_jump_to_item))
                    })),
            )
            .into_any_element();
    }

    let visible = SettingsSection::ALL;
    let total = visible.len();
    div()
        .id("oink-settings-scroll")
        .size_full()
        .rounded(Radii::STAGE)
        .bg(p.well)
        .overflow_y_scroll()
        .track_scroll(scroll_handle)
        .on_scroll(move |_, w, cx| {
            on_scroll_spy(w, cx);
        })
        .flex()
        .flex_col()
        .items_center()
        .px(px(24.0))
        .children(visible.into_iter().enumerate().map(|(idx, section)| {
            let is_first = idx == 0;
            let is_last = idx + 1 == total;
            let is_active = section == state.settings_section;
            div()
                .w_full()
                .max_w(px(680.0))
                .pt(px(if is_first { 14.0 } else { 10.0 }))
                .pb(px(if is_last { 44.0 } else { 12.0 }))
                .flex()
                .flex_col()
                .gap(px(8.0))
                .child(
                    div()
                        .pl(px(4.0))
                        .flex()
                        .items_center()
                        .gap(px(7.0))
                        .child(
                            div()
                                .text_size(px(15.0))
                                .font_weight(FontWeight::SEMIBOLD)
                                .text_color(if is_active { p.text } else { p.text2 })
                                .child(section.label()),
                        )
                        .when(is_active, |hdr| {
                            hdr.child(div().size(px(5.0)).rounded(Radii::PILL).bg(p.accent))
                        }),
                )
                .child(render_section_card(
                    p,
                    state,
                    section,
                    state_entity.clone(),
                    hex_input.clone(),
                    on_toggle_perf.clone(),
                    Rc::clone(&on_exec_command),
                ))
        }))
        .into_any_element()
}

fn render_search_result_card(
    p: &Palette,
    item: &'static SettingsSearchItem,
    on_jump: JumpToSettingItemCallback,
) -> impl IntoElement {
    let hover_bg = p.hover;
    let target_section = item.section;
    let target_id = item.id;
    div()
        .id(SharedString::from(format!("search-item-{}", item.id)))
        .w_full()
        .min_w_0()
        .px(px(16.0))
        .py(px(12.0))
        .rounded(Radii::CARD)
        .bg(p.card)
        .border_1()
        .border_color(p.line)
        .flex()
        .flex_col()
        .gap(px(6.0))
        .cursor_pointer()
        .hover(move |s| s.bg(hover_bg))
        .on_click(move |_, w, cx| {
            on_jump(target_section, target_id, w, cx);
        })
        .child(
            div()
                .w_full()
                .min_w_0()
                .flex()
                .items_center()
                .justify_between()
                .gap(px(10.0))
                .child(
                    div()
                        .flex_1()
                        .min_w_0()
                        .truncate()
                        .text_size(px(13.5))
                        .font_weight(FontWeight::SEMIBOLD)
                        .text_color(p.text)
                        .child(item.title),
                )
                .child(
                    div()
                        .flex_shrink_0()
                        .flex()
                        .items_center()
                        .gap(px(5.0))
                        .child(
                            div()
                                .text_size(px(11.0))
                                .font_weight(FontWeight::MEDIUM)
                                .text_color(p.accent_deep)
                                .child("直达"),
                        )
                        .child(glyph("chevron-right", px(12.0), p.accent_deep)),
                ),
        )
        .child(
            div()
                .flex()
                .items_center()
                .flex_wrap()
                .gap(px(6.0))
                .child(meta_pill(p, item.path_label, p.well, p.text2))
                .child(meta_pill(p, item.scope_label, p.accent_soft, p.accent_deep))
                .child(meta_pill(
                    p,
                    item.apply_timing,
                    if item.apply_timing == "下次连接生效" {
                        p.warning_soft
                    } else {
                        p.success_soft
                    },
                    if item.apply_timing == "下次连接生效" {
                        p.warning
                    } else {
                        p.success_text
                    },
                )),
        )
        .when_some(item.permission_hint, |col, hint| {
            col.child(
                div()
                    .flex()
                    .items_center()
                    .gap(px(5.0))
                    .child(glyph("warning", px(11.5), p.warning))
                    .child(
                        div()
                            .min_w_0()
                            .truncate()
                            .text_size(px(11.0))
                            .text_color(p.warning)
                            .child(hint),
                    ),
            )
        })
}

fn meta_pill(
    _p: &Palette,
    label: &'static str,
    bg: gpui::Hsla,
    fg: gpui::Hsla,
) -> impl IntoElement {
    div()
        .px(px(7.5))
        .py(px(2.0))
        .rounded(Radii::PILL)
        .bg(bg)
        .text_size(px(10.5))
        .font_weight(FontWeight::MEDIUM)
        .text_color(fg)
        .whitespace_nowrap()
        .child(label)
}

/// Wraps a settings row/block with a visible focus highlight ring when targeted by search or deep link.
fn focusable_item(
    p: &Palette,
    item_id: &'static str,
    focused_id: Option<&str>,
    child: impl IntoElement,
) -> impl IntoElement {
    let is_focused = focused_id == Some(item_id);
    if !is_focused {
        return div().w_full().child(child).into_any_element();
    }
    let mut soft = p.accent_soft;
    soft.a = 0.45;
    div()
        .id(SharedString::from(format!("focused-{item_id}")))
        .w_full()
        .bg(soft)
        .border_2()
        .border_color(p.accent)
        .rounded(px(10.0))
        .relative()
        .child(child)
        .into_any_element()
}

fn toggle_row(
    p: &Palette,
    id: impl Into<SharedString>,
    title: &'static str,
    subtitle: Option<&'static str>,
    is_on: bool,
    reduced_motion: bool,
    on_toggle: impl Fn(&mut Window, &mut App) + 'static,
) -> impl IntoElement {
    div()
        .px(px(16.0))
        .py(px(12.0))
        .flex()
        .items_center()
        .justify_between()
        .gap(px(12.0))
        .child(
            div()
                .flex_1()
                .min_w_0()
                .flex()
                .flex_col()
                .gap(px(2.0))
                .child(
                    div()
                        .text_size(px(13.0))
                        .font_weight(FontWeight::MEDIUM)
                        .text_color(p.text)
                        .child(title),
                )
                .when_some(subtitle, |col, sub| {
                    col.child(div().text_size(px(11.5)).text_color(p.text3).child(sub))
                }),
        )
        .child(
            hairline_toggle(id.into(), p, is_on, reduced_motion)
                .flex_shrink_0()
                .on_click(move |_, w, cx| on_toggle(w, cx)),
        )
}

#[allow(clippy::too_many_arguments)]
fn render_section_card(
    p: &Palette,
    state: &AppState,
    section: SettingsSection,
    st: Entity<AppState>,
    hex_input: Entity<StudioTextInput>,
    on_toggle_perf: impl Fn(&mut Window, &mut App) + 'static,
    on_exec_command: BackendCommandCallback,
) -> gpui::AnyElement {
    let focused = state.focused_setting_item_id.as_deref();

    match section {
        // 1. 通用: 启动 / 外观 / 默认工作模式 / 更新 / 下载指引
        SettingsSection::General => {
            let st1 = st.clone();
            let st2 = st.clone();
            let st_mode = st.clone();
            let st_motion = st.clone();
            let st_hex = st.clone();
            let st_upd = st.clone();
            let st_chk = st.clone();
            let st_dl = st.clone();
            let hex_read = hex_input.clone();
            let cmd1 = Rc::clone(&on_exec_command);
            let cmd2 = Rc::clone(&on_exec_command);
            let cmd_upd = Rc::clone(&on_exec_command);
            let cmd_chk = Rc::clone(&on_exec_command);
            let cmd_inst = Rc::clone(&on_exec_command);
            let cmd_skip = Rc::clone(&on_exec_command);
            let cmd_unskip = on_exec_command;

            let preset_label = if state.accent_preset == AccentPreset::Custom {
                state.custom_accent_hex.clone()
            } else {
                state.accent_preset.label().to_string()
            };

            oink_card(p)
                .child(focusable_item(
                    p,
                    "general.launch_login",
                    focused,
                    toggle_row(
                        p,
                        "set-launch-login",
                        "登录时打开",
                        None,
                        state.launch_at_login,
                        state.reduced_motion,
                        move |_, cx| {
                            let cmd = Rc::clone(&cmd1);
                            st1.update(cx, |s, cx| {
                                s.launch_at_login = !s.launch_at_login;
                                cmd(
                                    "service.set_launch_at_login",
                                    if s.launch_at_login {
                                        r#"{"enabled":true}"#
                                    } else {
                                        r#"{"enabled":false}"#
                                    },
                                );
                                cx.notify();
                            });
                        },
                    ),
                ))
                .child(hairline_divider(p))
                .child(focusable_item(
                    p,
                    "general.auto_start",
                    focused,
                    toggle_row(
                        p,
                        "set-auto-start",
                        "启动后自动运行服务",
                        None,
                        state.auto_start_service,
                        state.reduced_motion,
                        move |_, cx| {
                            let cmd = Rc::clone(&cmd2);
                            st2.update(cx, |s, cx| {
                                s.auto_start_service = !s.auto_start_service;
                                cmd(
                                    "service.set_auto_start",
                                    if s.auto_start_service {
                                        r#"{"enabled":true}"#
                                    } else {
                                        r#"{"enabled":false}"#
                                    },
                                );
                                cx.notify();
                            });
                        },
                    ),
                ))
                .child(hairline_divider(p))
                // 外观模式
                .child(focusable_item(
                    p,
                    "general.appearance",
                    focused,
                    div()
                        .px(px(16.0))
                        .py(px(11.0))
                        .flex()
                        .flex_wrap()
                        .items_center()
                        .justify_between()
                        .gap(px(12.0))
                        .child(
                            div()
                                .text_size(px(13.0))
                                .font_weight(FontWeight::MEDIUM)
                                .text_color(p.text)
                                .child("外观模式"),
                        )
                        .child(
                            div().w(px(230.0)).child(
                                segment_bar(p).children(AppearanceMode::ALL.into_iter().map(
                                    |mode| {
                                        let s_m = st_mode.clone();
                                        segment_option(
                                            SharedString::from(format!(
                                                "app-mode-{}",
                                                mode.label()
                                            )),
                                            p,
                                            mode.label(),
                                            mode,
                                            state.appearance_mode == mode,
                                            true,
                                            move |m, _, cx| {
                                                s_m.update(cx, |s, cx| {
                                                    s.appearance_mode = m;
                                                    s.sync_config_fields();
                                                    cx.notify();
                                                });
                                            },
                                        )
                                    },
                                )),
                            ),
                        ),
                ))
                .child(hairline_divider(p))
                // 主题色 6 presets + custom #RRGGBB
                .child(focusable_item(
                    p,
                    "general.accent",
                    focused,
                    div()
                        .px(px(16.0))
                        .py(px(12.0))
                        .flex()
                        .flex_col()
                        .gap(px(10.0))
                        .child(
                            div()
                                .flex()
                                .items_center()
                                .justify_between()
                                .child(
                                    div()
                                        .text_size(px(13.0))
                                        .font_weight(FontWeight::MEDIUM)
                                        .text_color(p.text)
                                        .child("主题色"),
                                )
                                .child(
                                    div()
                                        .font_family(mono_font_family())
                                        .text_size(px(11.5))
                                        .font_weight(FontWeight::MEDIUM)
                                        .text_color(p.text3)
                                        .child(preset_label),
                                ),
                        )
                        .child(
                            div()
                                .flex()
                                .items_center()
                                .flex_wrap()
                                .gap(px(10.0))
                                .children(AccentPreset::BUILT_IN.into_iter().map(|preset| {
                                    let selected = state.accent_preset == preset;
                                    let (r, g, b) =
                                        HexColor::parse(preset.hex()).unwrap_or((0.96, 0.72, 0.18));
                                    let fill_hex = ((r * 255.0).round() as u32) << 24
                                        | ((g * 255.0).round() as u32) << 16
                                        | ((b * 255.0).round() as u32) << 8
                                        | 0xFF;
                                    let s_p = st.clone();
                                    let hex_sync = hex_input.clone();
                                    div()
                                        .id(SharedString::from(format!(
                                            "swatch-{}",
                                            preset.label()
                                        )))
                                        .size(px(30.0))
                                        .rounded(Radii::PILL)
                                        .border_2()
                                        .border_color(if selected {
                                            p.text
                                        } else {
                                            gpui::transparent_black()
                                        })
                                        .flex()
                                        .items_center()
                                        .justify_center()
                                        .cursor_pointer()
                                        .on_click(move |_, _w, cx| {
                                            hex_sync.update(cx, |i, cx| {
                                                i.set_content(preset.hex(), cx);
                                            });
                                            s_p.update(cx, |s, cx| {
                                                s.accent_preset = preset;
                                                s.custom_accent_hex = preset.hex().to_string();
                                                s.sync_config_fields();
                                                cx.notify();
                                            });
                                        })
                                        .child(
                                            div()
                                                .size(px(22.0))
                                                .rounded(Radii::PILL)
                                                .bg(rgba(fill_hex)),
                                        )
                                }))
                                .child(div().flex_1())
                                .child(div().w(px(88.0)).child(hex_input))
                                .child(
                                    secondary_button(
                                        "apply-custom-hex",
                                        p,
                                        "应用",
                                        state.reduced_motion,
                                    )
                                    .on_click(move |_, _w, cx| {
                                        let raw = hex_read.read(cx).content().to_string();
                                        st_hex.update(cx, |s, cx| {
                                            if !s.set_custom_accent_hex(&raw) {
                                                s.toast_message =
                                                    Some("请输入有效的 #RRGGBB 色值".to_string());
                                            }
                                            cx.notify();
                                        });
                                    }),
                                ),
                        ),
                ))
                .child(hairline_divider(p))
                .child(focusable_item(
                    p,
                    "general.reduced_motion",
                    focused,
                    toggle_row(
                        p,
                        "set-reduce-motion",
                        "减弱动态效果",
                        Some("减少位移与弹性动效，保留状态反馈"),
                        state.reduced_motion,
                        state.reduced_motion,
                        move |_, cx| {
                            st_motion.update(cx, |s, cx| {
                                s.reduced_motion = !s.reduced_motion;
                                s.sync_config_fields();
                                cx.notify();
                            });
                        },
                    ),
                ))
                .child(hairline_divider(p))
                // 默认工作模式（统一 5 模式词典说明）
                .child(focusable_item(
                    p,
                    "general.default_work_mode",
                    focused,
                    div()
                        .px(px(16.0))
                        .py(px(12.0))
                        .flex()
                        .flex_col()
                        .gap(px(6.0))
                        .child(
                            div()
                                .flex()
                                .items_center()
                                .justify_between()
                                .gap(px(8.0))
                                .child(
                                    div()
                                        .text_size(px(13.0))
                                        .font_weight(FontWeight::MEDIUM)
                                        .text_color(p.text)
                                        .child("默认工作模式"),
                                )
                                .child(meta_pill(p, "全局默认 · 下次连接生效", p.well, p.text2)),
                        )
                        .child(
                            div()
                                .text_size(px(11.5))
                                .text_color(p.text3)
                                .child("可在手机或平板端按电脑记忆「停留首页 / 指定模式 / 恢复上次成功模式」；Vibe Coding 属于「键盘与触控板」内布局。"),
                        )
                        .child(
                            div()
                                .flex()
                                .items_center()
                                .flex_wrap()
                                .gap(px(6.0))
                                .children(WORK_MODES.iter().map(|wm| {
                                    meta_pill(p, wm.label, p.well, p.text2)
                                })),
                        ),
                ))
                .child(hairline_divider(p))
                // 更新与版本
                .child(focusable_item(
                    p,
                    "general.updates",
                    focused,
                    div()
                        .flex()
                        .flex_col()
                        .child(toggle_row(
                            p,
                            "set-auto-update",
                            "自动检查更新",
                            None,
                            state.auto_check_updates,
                            state.reduced_motion,
                            move |_, cx| {
                                let cmd = Rc::clone(&cmd_upd);
                                st_upd.update(cx, |s, cx| {
                                    s.auto_check_updates = !s.auto_check_updates;
                                    cmd(
                                        "update.set_auto_check",
                                        if s.auto_check_updates {
                                            r#"{"enabled":true}"#
                                        } else {
                                            r#"{"enabled":false}"#
                                        },
                                    );
                                    cx.notify();
                                });
                            },
                        ))
                        .child(hairline_divider(p))
                        .child(
                            div()
                                .px(px(16.0))
                                .py(px(11.5))
                                .flex()
                                .flex_wrap()
                                .items_center()
                                .justify_between()
                                .gap(px(8.0))
                                .child(
                                    div()
                                        .min_w_0()
                                        .flex()
                                        .flex_col()
                                        .gap(px(2.0))
                                        .child(
                                            div()
                                                .text_size(px(13.0))
                                                .font_weight(FontWeight::MEDIUM)
                                                .text_color(p.text)
                                                .child(format!("当前版本 v{}", state.app_version)),
                                        )
                                        .child(
                                            div()
                                                .text_size(px(11.5))
                                                .text_color(p.text3)
                                                .child(state.update_status_text.clone()),
                                        ),
                                )
                                .child(
                                    div()
                                        .flex()
                                        .items_center()
                                        .flex_wrap()
                                        .gap(px(6.0))
                                        .when(state.actionable_update_version().is_some(), |row| {
                                            row.child(
                                                primary_button(
                                                    "sys-install-upd",
                                                    p,
                                                    "立即安装",
                                                    state.reduced_motion,
                                                )
                                                .on_click(move |_, _, _| {
                                                    cmd_inst("update.install", "{}");
                                                }),
                                            )
                                            .child(
                                                secondary_button(
                                                    "sys-skip-upd",
                                                    p,
                                                    "跳过此版本",
                                                    state.reduced_motion,
                                                )
                                                .on_click(move |_, _, _| {
                                                    cmd_skip("update.skip", "{}");
                                                }),
                                            )
                                        })
                                        .when(state.update_skipped_version.is_some(), |row| {
                                            row.child(
                                                secondary_button(
                                                    "sys-clear-skip",
                                                    p,
                                                    "恢复提醒",
                                                    state.reduced_motion,
                                                )
                                                .on_click(move |_, _, _| {
                                                    cmd_unskip("update.clear_skip", "{}");
                                                }),
                                            )
                                        })
                                        .child(
                                            secondary_button(
                                                "sys-check-upd",
                                                p,
                                                "检查更新",
                                                state.reduced_motion,
                                            )
                                            .on_click(move |_, _w, cx| {
                                                cmd_chk("update.check", r#"{"manual":true}"#);
                                                st_chk.update(cx, |s, cx| {
                                                    s.update_status_text =
                                                        "正在检查更新…".to_string();
                                                    cx.notify();
                                                });
                                            }),
                                        ),
                                ),
                        ),
                ))
                .child(hairline_divider(p))
                // 关于与下载指引
                .child(focusable_item(
                    p,
                    "general.about_download",
                    focused,
                    div()
                        .px(px(16.0))
                        .py(px(11.5))
                        .flex()
                        .flex_wrap()
                        .items_center()
                        .justify_between()
                        .gap(px(10.0))
                        .child(
                            div()
                                .min_w_0()
                                .flex()
                                .flex_col()
                                .gap(px(2.0))
                                .child(
                                    div()
                                        .text_size(px(13.0))
                                        .font_weight(FontWeight::MEDIUM)
                                        .text_color(p.text)
                                        .child("下载手机或平板客户端"),
                                )
                                .child(
                                    div()
                                        .text_size(px(11.5))
                                        .text_color(p.text3)
                                        .child("提供官方公开下载二维码与离线安装指引，与配对码分离"),
                                ),
                        )
                        .child(
                            secondary_button(
                                "gen-open-download",
                                p,
                                "打开下载指引",
                                state.reduced_motion,
                            )
                            .on_click(move |_, _w, cx| {
                                st_dl.update(cx, |s, cx| {
                                    s.add_device_tab = AddDeviceTab::Download;
                                    s.nav_mode = NavMode::Add;
                                    cx.notify();
                                });
                            }),
                        ),
                ))
                .into_any_element()
        }

        // 2. 连接: USB / 无线 / 自动重连 / 配对 / 链路偏好 / 防火墙
        SettingsSection::Connection => {
            let st_plug = st.clone();
            let st_lan = st.clone();
            let st_add = st.clone();
            let st_rndis = st.clone();
            let cmd_lan = Rc::clone(&on_exec_command);
            let cmd_plug = Rc::clone(&on_exec_command);
            let cmd_rndis = Rc::clone(&on_exec_command);
            let cmd_route = Rc::clone(&on_exec_command);
            let addr = if state.lan_local_ip.is_empty() {
                format!("—:{}", state.lan_tcp_port)
            } else {
                format!("{}:{}", state.lan_local_ip, state.lan_tcp_port)
            };

            oink_card(p)
                .child(focusable_item(
                    p,
                    "connection.auto_plug",
                    focused,
                    toggle_row(
                        p,
                        "set-auto-plug",
                        "插入设备时自动连接",
                        Some("可在单个设备右键菜单中改为「仅手动连接」"),
                        state.auto_connect_on_plug,
                        state.reduced_motion,
                        move |_, cx| {
                            let cmd = Rc::clone(&cmd_plug);
                            st_plug.update(cx, |s, cx| {
                                s.auto_connect_on_plug = !s.auto_connect_on_plug;
                                cmd(
                                    "service.set_auto_connect_on_plug",
                                    if s.auto_connect_on_plug {
                                        r#"{"enabled":true}"#
                                    } else {
                                        r#"{"enabled":false}"#
                                    },
                                );
                                cx.notify();
                            });
                        },
                    ),
                ))
                .child(hairline_divider(p))
                .child(focusable_item(
                    p,
                    "connection.lan_enabled",
                    focused,
                    toggle_row(
                        p,
                        "set-lan-enabled",
                        "局域网无线连接",
                        Some("同设备接入 USB 时自动有线优先"),
                        state.lan_enabled,
                        state.reduced_motion,
                        move |_, cx| {
                            let cmd = Rc::clone(&cmd_lan);
                            st_lan.update(cx, |s, cx| {
                                s.lan_enabled = !s.lan_enabled;
                                s.lan_running = s.lan_enabled;
                                cmd(
                                    "lan.set_enabled",
                                    if s.lan_enabled {
                                        r#"{"enabled":true}"#
                                    } else {
                                        r#"{"enabled":false}"#
                                    },
                                );
                                cx.notify();
                            });
                        },
                    ),
                ))
                .child(hairline_divider(p))
                .child(focusable_item(
                    p,
                    "connection.lan_listen",
                    focused,
                    div()
                        .px(px(16.0))
                        .py(px(11.5))
                        .flex()
                        .flex_wrap()
                        .items_center()
                        .justify_between()
                        .gap(px(12.0))
                        .child(
                            div()
                                .min_w_0()
                                .flex()
                                .flex_col()
                                .gap(px(2.0))
                                .child(
                                    div()
                                        .text_size(px(13.0))
                                        .font_weight(FontWeight::MEDIUM)
                                        .text_color(p.text)
                                        .child("监听端口与地址"),
                                )
                                .child(
                                    div()
                                        .text_size(px(11.5))
                                        .text_color(p.text3)
                                        .child(state.lan_bonjour_status.clone()),
                                ),
                        )
                        .child(
                            div()
                                .flex()
                                .items_center()
                                .gap(px(8.0))
                                .child(
                                    div()
                                        .font_family(mono_font_family())
                                        .text_size(px(12.0))
                                        .text_color(p.text2)
                                        .child(addr),
                                )
                                .child(status_badge(
                                    p,
                                    if state.lan_running {
                                        Tone::Positive
                                    } else {
                                        Tone::Neutral
                                    },
                                    if state.lan_running {
                                        "监听中"
                                    } else {
                                        "未运行"
                                    },
                                )),
                        ),
                ))
                .child(hairline_divider(p))
                .child(focusable_item(
                    p,
                    "connection.lan_pairing",
                    focused,
                    div()
                        .px(px(16.0))
                        .py(px(11.5))
                        .flex()
                        .flex_wrap()
                        .items_center()
                        .justify_between()
                        .gap(px(10.0))
                        .child(
                            div()
                                .min_w_0()
                                .flex()
                                .flex_col()
                                .gap(px(2.0))
                                .child(
                                    div()
                                        .text_size(px(13.0))
                                        .font_weight(FontWeight::MEDIUM)
                                        .text_color(p.text)
                                        .child("局域网配对"),
                                )
                                .child(
                                    div()
                                        .text_size(px(11.5))
                                        .text_color(p.text3)
                                        .child(format!("已信任 {} 台无线设备", state.lan_trusted_count)),
                                ),
                        )
                        .child({
                            let cmd_clear = Rc::clone(&on_exec_command);
                            let st_clear = st.clone();
                            div()
                                .flex()
                                .items_center()
                                .gap(px(8.0))
                                .when(state.lan_trusted_count > 0, |row| {
                                    row.child(
                                        secondary_button(
                                            "net-clear-trusted",
                                            p,
                                            "清空信任",
                                            state.reduced_motion,
                                        )
                                        .on_click(move |_, _w, cx| {
                                            cmd_clear("lan.clear_trusted", "{}");
                                            st_clear.update(cx, |s, cx| {
                                                s.lan_trusted_count = 0;
                                                s.toast_message =
                                                    Some("已清空所有已信任无线设备".to_string());
                                                cx.notify();
                                            });
                                        }),
                                    )
                                })
                                .child(
                                    primary_button(
                                        "net-open-qr",
                                        p,
                                        "扫码配对",
                                        state.reduced_motion,
                                    )
                                    .on_click(move |_, _w, cx| {
                                        st_add.update(cx, |s, cx| {
                                            s.add_device_tab = AddDeviceTab::Pairing;
                                            s.nav_mode = NavMode::Add;
                                            cx.notify();
                                        });
                                    }),
                                )
                        }),
                ))
                .child(hairline_divider(p))
                .child(if state.host_platform == "windows" {
                    let cmd_fw = Rc::clone(&on_exec_command);
                    let firewall_detail = if state.lan_firewall_fixing {
                        if state.lan_firewall_fix_message.is_empty() {
                            "正在请求权限并更新防火墙规则…".to_string()
                        } else {
                            state.lan_firewall_fix_message.clone()
                        }
                    } else if !state.lan_firewall_fix_message.is_empty() {
                        state.lan_firewall_fix_message.clone()
                    } else if state.lan_firewall_public_missing {
                        "公用网络入站规则缺失，点击修复".to_string()
                    } else {
                        "放行 TCP 19820 和 UDP 19821–19822".to_string()
                    };
                    focusable_item(
                        p,
                        "connection.firewall",
                        focused,
                        div()
                            .px(px(16.0))
                            .py(px(11.5))
                            .flex()
                            .flex_wrap()
                            .items_center()
                            .justify_between()
                            .gap(px(10.0))
                            .child(
                                div()
                                    .min_w_0()
                                    .flex()
                                    .flex_col()
                                    .gap(px(2.0))
                                    .child(
                                        div()
                                            .flex()
                                            .items_center()
                                            .gap(px(8.0))
                                            .child(
                                                div()
                                                    .text_size(px(13.0))
                                                    .font_weight(FontWeight::MEDIUM)
                                                    .text_color(p.text)
                                                    .child("Windows 防火墙规则"),
                                            )
                                            .child(status_badge(
                                                p,
                                                if state.lan_firewall_fixing {
                                                    Tone::Accent
                                                } else if state.lan_firewall_public_missing {
                                                    Tone::Warning
                                                } else {
                                                    Tone::Positive
                                                },
                                                if state.lan_firewall_fixing {
                                                    "修复中…"
                                                } else if state.lan_firewall_public_missing {
                                                    "需修复"
                                                } else {
                                                    "已放行"
                                                },
                                            )),
                                    )
                                    .child(
                                        div()
                                            .text_size(px(11.5))
                                            .text_color(p.text3)
                                            .child(firewall_detail),
                                    ),
                            )
                            .child(
                                secondary_button(
                                    "win-fix-firewall",
                                    p,
                                    if state.lan_firewall_fixing {
                                        "修复中…"
                                    } else {
                                        "修复防火墙"
                                    },
                                    state.reduced_motion,
                                )
                                .when(!state.lan_firewall_fixing, |button| {
                                    button.on_click(move |_, _w, _| {
                                        cmd_fw("lan.fix_firewall", "{}");
                                    })
                                })
                                .opacity(if state.lan_firewall_fixing { 0.6 } else { 1.0 }),
                            ),
                    )
                    .into_any_element()
                } else {
                    let cmd_inst = Rc::clone(&on_exec_command);
                    let cmd_uninst = Rc::clone(&on_exec_command);
                    let cmd_reconn = Rc::clone(&on_exec_command);
                    focusable_item(
                        p,
                        "connection.usb_net",
                        focused,
                        div()
                            .px(px(16.0))
                            .py(px(11.5))
                            .flex()
                            .flex_col()
                            .gap(px(10.0))
                            .child(
                                div()
                                    .flex()
                                    .items_center()
                                    .justify_between()
                                    .gap(px(8.0))
                                    .child(
                                        div()
                                            .min_w_0()
                                            .flex()
                                            .items_center()
                                            .flex_wrap()
                                            .gap(px(8.0))
                                            .child(
                                                div()
                                                    .text_size(px(13.0))
                                                    .font_weight(FontWeight::MEDIUM)
                                                    .text_color(p.text)
                                                    .child("内置 USB 网络共享（DeskMateUsbNetHelper）"),
                                            )
                                            .child(status_badge(
                                                p,
                                                if state.usb_net_installed && state.usb_net_enabled {
                                                    Tone::Positive
                                                } else {
                                                    Tone::Neutral
                                                },
                                                if state.usb_net_installed {
                                                    if state.usb_net_enabled {
                                                        "后台就绪"
                                                    } else {
                                                        "已暂停"
                                                    }
                                                } else {
                                                    "未安装"
                                                },
                                            )),
                                    )
                                    .child(
                                        hairline_toggle(
                                            "set-usbnet-enabled",
                                            p,
                                            state.usb_net_enabled,
                                            state.reduced_motion,
                                        )
                                        .flex_shrink_0()
                                        .on_click(move |_, _w, cx| {
                                            let cmd = Rc::clone(&cmd_rndis);
                                            st_rndis.update(cx, |s, cx| {
                                                s.usb_net_enabled = !s.usb_net_enabled;
                                                cmd(
                                                    "usb_net.set_enabled",
                                                    if s.usb_net_enabled {
                                                        r#"{"enabled":true}"#
                                                    } else {
                                                        r#"{"enabled":false}"#
                                                    },
                                                );
                                                cx.notify();
                                            });
                                        }),
                                    ),
                            )
                            .child(
                                div()
                                    .flex()
                                    .flex_wrap()
                                    .items_center()
                                    .justify_between()
                                    .gap(px(8.0))
                                    .child(
                                        div()
                                            .flex()
                                            .items_center()
                                            .gap(px(6.0))
                                            .child(if state.usb_net_installed {
                                                secondary_button(
                                                    "usbnet-uninstall",
                                                    p,
                                                    "卸载",
                                                    state.reduced_motion,
                                                )
                                                .on_click(move |_, _, _| {
                                                    cmd_uninst("usb_net.uninstall", "{}");
                                                })
                                            } else {
                                                primary_button(
                                                    "usbnet-install",
                                                    p,
                                                    "安装",
                                                    state.reduced_motion,
                                                )
                                                .on_click(move |_, _, _| {
                                                    cmd_inst("usb_net.install", "{}");
                                                })
                                            })
                                            .child(
                                                secondary_button(
                                                    "usbnet-reconnect",
                                                    p,
                                                    "重连",
                                                    state.reduced_motion,
                                                )
                                                .on_click(move |_, _, _| {
                                                    cmd_reconn("usb_net.reconnect", "{}");
                                                }),
                                            ),
                                    )
                                    .child(div().w(px(210.0)).child(segment_bar(p).children(
                                        UsbNetRoutingMode::ALL.into_iter().map(|rm| {
                                            let cmd = Rc::clone(&cmd_route);
                                            segment_option(
                                                SharedString::from(format!(
                                                    "usbnet-mode-{}",
                                                    rm.label()
                                                )),
                                                p,
                                                rm.label(),
                                                rm,
                                                state.usb_net_routing_mode == rm,
                                                true,
                                                move |m, _, _| {
                                                    cmd(
                                                        "usb_net.set_routing_mode",
                                                        &format!(r#"{{"mode":"{}"}}"#, m.host_id()),
                                                    );
                                                },
                                            )
                                        }),
                                    ))),
                            ),
                    )
                    .into_any_element()
                })
                .into_any_element()
        }

        // 3. 显示: 布局 / 虚拟屏 / 缩放 / 性能偏好 / 补帧 / HDR / 电量与热压力 / 多设备调度
        SettingsSection::Display => {
            let st_auto = st.clone();
            let st_pos = st.clone();
            let st_snap = st.clone();
            let st_vid = st.clone();
            let st_idle = st.clone();
            let st_preset = st.clone();
            let st_battery = st;
            let cmd_auto = Rc::clone(&on_exec_command);
            let cmd_pos = Rc::clone(&on_exec_command);
            let cmd_snap = Rc::clone(&on_exec_command);
            let cmd_vid = Rc::clone(&on_exec_command);
            let cmd_idle = Rc::clone(&on_exec_command);
            let cmd_preset = Rc::clone(&on_exec_command);
            let cur_policy = state.idle_fps_policy;
            let cur_preset = state.performance_preset;
            let thermal = state.thermal_pressure();
            let battery_text = match (state.host_battery_percent, state.host_is_charging) {
                (Some(pct), Some(true)) => format!("{pct}% · 充电中"),
                (Some(pct), Some(false)) => format!("{pct}% · 电池供电"),
                (Some(pct), None) => format!("{pct}% · 充电状态未知"),
                (None, Some(true)) => "未知 · 充电中".to_string(),
                (None, _) => "未知".to_string(),
            };
            let allocations = state.compute_multi_device_allocations();

            oink_card(p)
                .child(focusable_item(
                    p,
                    "display.auto_virtual",
                    focused,
                    toggle_row(
                        p,
                        "set-auto-virtual",
                        "自动匹配生成虚拟屏",
                        None,
                        state.auto_virtual_display,
                        state.reduced_motion,
                        move |_, cx| {
                            let cmd = Rc::clone(&cmd_auto);
                            st_auto.update(cx, |s, cx| {
                                s.auto_virtual_display = !s.auto_virtual_display;
                                cmd(
                                    "display.set_auto_virtual",
                                    if s.auto_virtual_display {
                                        r#"{"enabled":true}"#
                                    } else {
                                        r#"{"enabled":false}"#
                                    },
                                );
                                cx.notify();
                            });
                        },
                    ),
                ))
                .child(hairline_divider(p))
                .child(focusable_item(
                    p,
                    "display.default_position",
                    focused,
                    div()
                        .px(px(16.0))
                        .py(px(11.0))
                        .flex()
                        .flex_wrap()
                        .items_center()
                        .justify_between()
                        .gap(px(10.0))
                        .child(
                            div()
                                .text_size(px(13.0))
                                .font_weight(FontWeight::MEDIUM)
                                .text_color(p.text)
                                .child("默认排列方位"),
                        )
                        .child(
                            div().w(px(240.0)).child(
                                segment_bar(p).children(DisplayPosition::ALL.into_iter().map(
                                    |pos| {
                                        let s_p = st_pos.clone();
                                        let cmd = Rc::clone(&cmd_pos);
                                        segment_option(
                                            SharedString::from(format!(
                                                "def-pos-{}",
                                                pos.short_label()
                                            )),
                                            p,
                                            pos.short_label(),
                                            pos,
                                            state.default_position == pos,
                                            true,
                                            move |v, _, cx| {
                                                let pos_str = match v {
                                                    DisplayPosition::Right => "right",
                                                    DisplayPosition::Left => "left",
                                                    DisplayPosition::Top => "top",
                                                    DisplayPosition::Bottom => "bottom",
                                                };
                                                cmd(
                                                    "display.set_default_position",
                                                    &format!(r#"{{"position":"{pos_str}"}}"#),
                                                );
                                                s_p.update(cx, |s, cx| {
                                                    s.default_position = v;
                                                    cx.notify();
                                                });
                                            },
                                        )
                                    },
                                )),
                            ),
                        ),
                ))
                .child(hairline_divider(p))
                .child(focusable_item(
                    p,
                    "display.snapback",
                    focused,
                    toggle_row(
                        p,
                        "set-snapback",
                        "拔插窗口记忆归位",
                        None,
                        state.window_snapback_enabled,
                        state.reduced_motion,
                        move |_, cx| {
                            let cmd = Rc::clone(&cmd_snap);
                            st_snap.update(cx, |s, cx| {
                                s.window_snapback_enabled = !s.window_snapback_enabled;
                                cmd(
                                    "display.set_window_snapback",
                                    if s.window_snapback_enabled {
                                        r#"{"enabled":true}"#
                                    } else {
                                        r#"{"enabled":false}"#
                                    },
                                );
                                cx.notify();
                            });
                        },
                    ),
                ))
                .child(hairline_divider(p))
                .child(focusable_item(
                    p,
                    "display.video_stream",
                    focused,
                    toggle_row(
                        p,
                        "set-video-enabled",
                        "画面推流",
                        None,
                        state.video_enabled,
                        state.reduced_motion,
                        move |_, cx| {
                            let cmd = Rc::clone(&cmd_vid);
                            st_vid.update(cx, |s, cx| {
                                s.video_enabled = !s.video_enabled;
                                cmd(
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
                    ),
                ))
                .child(hairline_divider(p))
                .child(focusable_item(
                    p,
                    "display.scale_hint",
                    focused,
                    div()
                        .px(px(16.0))
                        .py(px(11.5))
                        .flex()
                        .flex_wrap()
                        .items_center()
                        .justify_between()
                        .gap(px(8.0))
                        .child(
                            div()
                                .min_w_0()
                                .flex()
                                .flex_col()
                                .gap(px(2.0))
                                .child(
                                    div()
                                        .text_size(px(13.0))
                                        .font_weight(FontWeight::MEDIUM)
                                        .text_color(p.text)
                                        .child("画面缩放与文字清晰度"),
                                )
                                .child(
                                    div()
                                        .text_size(px(11.5))
                                        .text_color(p.text3)
                                        .child("仅作用于当前选中的扩展虚拟屏（更大文字 / 默认 / 更多空间），与编码画质分开"),
                                ),
                        )
                        .child(meta_pill(p, "当前设备 · 底部快捷栏可调", p.well, p.text2)),
                ))
                .child(hairline_divider(p))
                .child(focusable_item(
                    p,
                    "display.idle_fps",
                    focused,
                    div()
                        .px(px(16.0))
                        .py(px(12.0))
                        .flex()
                        .flex_col()
                        .gap(px(9.0))
                        .child(
                            div()
                                .flex()
                                .items_center()
                                .justify_between()
                                .child(
                                    div()
                                        .text_size(px(13.0))
                                        .font_weight(FontWeight::MEDIUM)
                                        .text_color(p.text)
                                        .child("屏幕不活跃刷新率"),
                                )
                                .child(
                                    div()
                                        .px(px(8.5))
                                        .py(px(3.0))
                                        .rounded(Radii::PILL)
                                        .bg(if cur_policy == IdleFrameRatePolicy::Off {
                                            p.well
                                        } else {
                                            p.accent_soft
                                        })
                                        .font_family(mono_font_family())
                                        .text_size(px(11.0))
                                        .font_weight(FontWeight::SEMIBOLD)
                                        .text_color(if cur_policy == IdleFrameRatePolicy::Off {
                                            p.text2
                                        } else {
                                            p.accent_deep
                                        })
                                        .child(cur_policy.badge_label()),
                                ),
                        )
                        .child(
                            div()
                                .text_size(px(11.0))
                                .text_color(p.text3)
                                .child("自动：1s→30 / 5s→10 / 30s→2 FPS，活动立即恢复；不改变系统显示器刷新率"),
                        )
                        .child(
                            segment_bar(p)
                                .child(segment_option(
                                    "idle-auto",
                                    p,
                                    "自动",
                                    IdleFrameRatePolicy::Auto,
                                    cur_policy == IdleFrameRatePolicy::Auto,
                                    true,
                                    {
                                        let s = st_idle.clone();
                                        let c = Rc::clone(&cmd_idle);
                                        move |pol, _, cx| {
                                            c(
                                                "capture.set_idle_fps_policy",
                                                r#"{"mode":"auto","enabled":true,"idle_fps":-2}"#,
                                            );
                                            s.update(cx, |st, cx| {
                                                st.idle_fps_policy = pol;
                                                st.sync_config_fields();
                                                cx.notify();
                                            });
                                        }
                                    },
                                ))
                                .child(segment_option(
                                    "idle-off",
                                    p,
                                    "关闭",
                                    IdleFrameRatePolicy::Off,
                                    cur_policy == IdleFrameRatePolicy::Off,
                                    true,
                                    {
                                        let s = st_idle.clone();
                                        let c = Rc::clone(&cmd_idle);
                                        move |pol, _, cx| {
                                            c(
                                                "display.set_idle_fps_policy",
                                                r#"{"enabled":false,"idle_fps":0,"active_fps":60}"#,
                                            );
                                            s.update(cx, |st, cx| {
                                                st.idle_fps_policy = pol;
                                                st.sync_config_fields();
                                                cx.notify();
                                            });
                                        }
                                    },
                                ))
                                .children(IdleFrameRatePolicy::PRESETS.into_iter().map(|fps| {
                                    let s = st_idle.clone();
                                    let c = Rc::clone(&cmd_idle);
                                    let pol = IdleFrameRatePolicy::Fixed(fps);
                                    segment_option(
                                        SharedString::from(format!("idle-{fps}")),
                                        p,
                                        format!("{fps}"),
                                        pol,
                                        cur_policy == pol,
                                        true,
                                        move |v, _, cx| {
                                            c(
                                                "display.set_idle_fps_policy",
                                                &format!(
                                                    r#"{{"enabled":true,"idle_fps":{fps},"active_fps":60}}"#
                                                ),
                                            );
                                            s.update(cx, |st, cx| {
                                                st.idle_fps_policy = v;
                                                st.sync_config_fields();
                                                cx.notify();
                                            });
                                        },
                                    )
                                }))
                                .child(segment_option(
                                    "idle-follow",
                                    p,
                                    "跟随",
                                    IdleFrameRatePolicy::MatchTarget,
                                    cur_policy == IdleFrameRatePolicy::MatchTarget,
                                    true,
                                    {
                                        let c = Rc::clone(&cmd_idle);
                                        let s = st_idle.clone();
                                        move |v, _, cx| {
                                            c(
                                                "display.set_idle_fps_policy",
                                                r#"{"enabled":true,"idle_fps":-1,"active_fps":60}"#,
                                            );
                                            s.update(cx, |st, cx| {
                                                st.idle_fps_policy = v;
                                                st.sync_config_fields();
                                                cx.notify();
                                            });
                                        }
                                    },
                                )),
                        )
                        .child({
                            let custom_val = state.custom_idle_fps_draft.clamp(1, 120);
                            let st_dec = st_idle.clone();
                            let st_inc = st_idle.clone();
                            let st_app = st_idle;
                            let c_app = cmd_idle;
                            div()
                                .pt(px(2.0))
                                .flex()
                                .flex_wrap()
                                .items_center()
                                .justify_between()
                                .gap(px(8.0))
                                .child(
                                    div()
                                        .text_size(px(11.5))
                                        .text_color(p.text2)
                                        .child("自定义不活跃帧率（1–120 FPS）"),
                                )
                                .child(
                                    div()
                                        .flex()
                                        .items_center()
                                        .gap(px(6.0))
                                        .child(
                                            secondary_button("idle-custom-dec", p, "−", true)
                                                .on_click(move |_, _, cx| {
                                                    st_dec.update(cx, |s, cx| {
                                                        s.custom_idle_fps_draft = s
                                                            .custom_idle_fps_draft
                                                            .saturating_sub(5)
                                                            .max(1);
                                                        cx.notify();
                                                    });
                                                }),
                                        )
                                        .child(
                                            div()
                                                .w(px(58.0))
                                                .flex()
                                                .justify_center()
                                                .font_family(mono_font_family())
                                                .text_size(px(11.5))
                                                .font_weight(FontWeight::SEMIBOLD)
                                                .text_color(p.text)
                                                .child(format!("{custom_val} FPS")),
                                        )
                                        .child(
                                            secondary_button("idle-custom-inc", p, "+", true)
                                                .on_click(move |_, _, cx| {
                                                    st_inc.update(cx, |s, cx| {
                                                        s.custom_idle_fps_draft =
                                                            (s.custom_idle_fps_draft + 5).min(120);
                                                        cx.notify();
                                                    });
                                                }),
                                        )
                                        .child(
                                            primary_button(
                                                "idle-custom-apply",
                                                p,
                                                "应用",
                                                state.reduced_motion,
                                            )
                                            .on_click(move |_, _, cx| {
                                                let fps =
                                                    st_app.read(cx).custom_idle_fps_draft.clamp(1, 120);
                                                c_app(
                                                    "display.set_idle_fps_policy",
                                                    &format!(
                                                        r#"{{"enabled":true,"idle_fps":{fps},"active_fps":60}}"#
                                                    ),
                                                );
                                                st_app.update(cx, |s, cx| {
                                                    s.idle_fps_policy =
                                                        IdleFrameRatePolicy::Fixed(fps);
                                                    s.toast_message = Some(format!(
                                                        "已应用自定义不活跃帧率 {fps} FPS"
                                                    ));
                                                    cx.notify();
                                                });
                                            }),
                                        ),
                                )
                        }),
                ))
                .child(hairline_divider(p))
                .child(focusable_item(
                    p,
                    "display.hdr10",
                    focused,
                    div()
                        .px(px(16.0))
                        .py(px(11.5))
                        .flex()
                        .items_center()
                        .justify_between()
                        .child(
                            div()
                                .min_w_0()
                                .flex()
                                .flex_col()
                                .gap(px(2.0))
                                .child(
                                    div()
                                        .text_size(px(13.0))
                                        .font_weight(FontWeight::MEDIUM)
                                        .text_color(p.text)
                                        .child("10-bit / HDR 硬件编码"),
                                )
                                .child(
                                    div()
                                        .text_size(px(11.5))
                                        .text_color(p.text3)
                                        .child("按客户端色彩协商自动切换 HEVC Main10"),
                                ),
                        )
                        .child(status_badge(
                            p,
                            if state.hardware_hdr10_supported {
                                Tone::Positive
                            } else {
                                Tone::Neutral
                            },
                            if state.hardware_hdr10_supported {
                                "硬件支持"
                            } else {
                                "8-bit 回退"
                            },
                        )),
                ))
                .child(hairline_divider(p))
                .child(focusable_item(
                    p,
                    "display.perf_preference",
                    focused,
                    div()
                        .px(px(16.0))
                        .py(px(12.0))
                        .flex()
                        .flex_col()
                        .gap(px(9.0))
                        .child(
                            div()
                                .flex()
                                .flex_wrap()
                                .items_center()
                                .justify_between()
                                .gap(px(8.0))
                                .child(
                                    div()
                                        .min_w_0()
                                        .flex()
                                        .flex_col()
                                        .gap(px(2.0))
                                        .child(
                                            div()
                                                .text_size(px(13.0))
                                                .font_weight(FontWeight::MEDIUM)
                                                .text_color(p.text)
                                                .child("性能偏好预设"),
                                        )
                                        .child(
                                            div()
                                                .text_size(px(11.5))
                                                .text_color(p.text3)
                                                .child(perf_preset_description(cur_preset)),
                                        ),
                                )
                                .child(meta_pill(
                                    p,
                                    cur_preset.label(),
                                    p.accent_soft,
                                    p.accent_deep,
                                )),
                        )
                        .child(
                            segment_bar(p).children(
                                PerformancePreferencePreset::ALL.into_iter().map(|preset| {
                                    let s_p = st_preset.clone();
                                    let c_p = Rc::clone(&cmd_preset);
                                    segment_option(
                                        SharedString::from(format!(
                                            "perf-preset-{}",
                                            AppState::performance_preset_wire_id(preset)
                                        )),
                                        p,
                                        preset.label(),
                                        preset,
                                        cur_preset == preset,
                                        true,
                                        move |val, _, cx| {
                                            let wire = AppState::performance_preset_wire_id(val);
                                            c_p(
                                                "perf.set_preset",
                                                &format!(r#"{{"preset":"{wire}"}}"#),
                                            );
                                            s_p.update(cx, |s, cx| {
                                                s.set_global_performance_preset(val);
                                                s.toast_message = Some(format!(
                                                    "已切换性能偏好预设为「{}」",
                                                    val.label()
                                                ));
                                                cx.notify();
                                            });
                                        },
                                    )
                                }),
                            ),
                        ),
                ))
                .child(hairline_divider(p))
                .child(focusable_item(
                    p,
                    "display.power_thermal",
                    focused,
                    div()
                        .flex()
                        .flex_col()
                        .child(
                            div()
                                .px(px(16.0))
                                .py(px(11.5))
                                .flex()
                                .flex_wrap()
                                .items_center()
                                .justify_between()
                                .gap(px(8.0))
                                .child(
                                    div()
                                        .min_w_0()
                                        .flex()
                                        .flex_col()
                                        .gap(px(2.0))
                                        .child(
                                            div()
                                                .text_size(px(13.0))
                                                .font_weight(FontWeight::MEDIUM)
                                                .text_color(p.text)
                                                .child("电量与热压力状态"),
                                        )
                                        .child(
                                            div()
                                                .text_size(px(11.5))
                                                .text_color(p.text3)
                                                .child("仅显示真实系统传感器读数，未上报时显示「未知」"),
                                        ),
                                )
                                .child(
                                    div()
                                        .flex()
                                        .items_center()
                                        .gap(px(6.0))
                                        .child(status_badge(
                                            p,
                                            if state.host_battery_percent.is_some_and(|b| b <= 20)
                                                && state.host_is_charging == Some(false)
                                            {
                                                Tone::Warning
                                            } else {
                                                Tone::Neutral
                                            },
                                            format!("电量：{battery_text}"),
                                        ))
                                        .child(status_badge(
                                            p,
                                            match thermal {
                                                deskmate_app::ThermalPressure::Critical => {
                                                    Tone::Danger
                                                }
                                                deskmate_app::ThermalPressure::Serious => {
                                                    Tone::Warning
                                                }
                                                deskmate_app::ThermalPressure::Nominal
                                                | deskmate_app::ThermalPressure::Fair => {
                                                    Tone::Positive
                                                }
                                                deskmate_app::ThermalPressure::Unknown => {
                                                    Tone::Neutral
                                                }
                                            },
                                            format!("热压力：{}", thermal.label()),
                                        )),
                                ),
                        )
                        .child(hairline_divider(p))
                        .child(toggle_row(
                            p,
                            "set-low-battery-auto-saver",
                            "电量低于 10% 时允许自动临时节能",
                            Some("默认关闭；仅在你明确开启且拔电低于 10% 时临时启用"),
                            state.low_battery_auto_saver_consent,
                            state.reduced_motion,
                            move |_, cx| {
                                st_battery.update(cx, |s, cx| {
                                    let next = !s.low_battery_auto_saver_consent;
                                    s.set_low_battery_auto_saver_consent(next);
                                    cx.notify();
                                });
                            },
                        )),
                ))
                .when(!allocations.is_empty(), |card| {
                    card.child(hairline_divider(p)).child(focusable_item(
                        p,
                        "display.multi_device_scheduler",
                        focused,
                        div()
                            .px(px(16.0))
                            .py(px(12.0))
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
                                            .text_size(px(13.0))
                                            .font_weight(FontWeight::MEDIUM)
                                            .text_color(p.text)
                                            .child("多设备调度概览"),
                                    )
                                    .child(meta_pill(
                                        p,
                                        "实时公平分配",
                                        p.accent_soft,
                                        p.accent_deep,
                                    )),
                            )
                            .children(allocations.into_iter().map(|alloc| {
                                let dev_name = state
                                    .devices
                                    .iter()
                                    .find(|d| d.id == alloc.device_id)
                                    .map(|d| d.name.clone())
                                    .unwrap_or_else(|| alloc.device_id.clone());
                                let tier = state.device_priority_tier(&alloc.device_id);
                                let quota = if alloc.video_quota_active {
                                    format!(
                                        "{:.1} Mbps · {} FPS",
                                        alloc.allocated_bitrate_mbps, alloc.allocated_fps
                                    )
                                } else {
                                    "无视频配额".to_string()
                                };
                                div()
                                    .px(px(10.0))
                                    .py(px(8.0))
                                    .rounded(Radii::CONTROL)
                                    .bg(p.well)
                                    .flex()
                                    .flex_col()
                                    .gap(px(3.0))
                                    .child(
                                        div()
                                            .flex()
                                            .items_center()
                                            .justify_between()
                                            .gap(px(8.0))
                                            .child(
                                                div()
                                                    .min_w_0()
                                                    .truncate()
                                                    .text_size(px(12.0))
                                                    .font_weight(FontWeight::SEMIBOLD)
                                                    .text_color(p.text)
                                                    .child(dev_name),
                                            )
                                            .child(
                                                div()
                                                    .flex()
                                                    .items_center()
                                                    .gap(px(6.0))
                                                    .child(meta_pill(
                                                        p,
                                                        tier_short_label(tier),
                                                        p.card,
                                                        p.text2,
                                                    ))
                                                    .child(
                                                        div()
                                                            .font_family(mono_font_family())
                                                            .text_size(px(11.0))
                                                            .font_weight(FontWeight::SEMIBOLD)
                                                            .text_color(p.accent_deep)
                                                            .child(quota),
                                                    ),
                                            ),
                                    )
                                    .child(
                                        div()
                                            .text_size(px(11.0))
                                            .text_color(p.text3)
                                            .child(alloc.allocation_reason),
                                    )
                            })),
                    ))
                })
                .into_any_element()
        }

        // 4. 输入: 触控 / 手势 / 指针 / 键盘与触控板 / 数位板 / 键鼠共享与授权
        SettingsSection::Input => {
            let st_in = st.clone();
            let st_dec = st.clone();
            let st_inc = st;
            let cmd_in = Rc::clone(&on_exec_command);
            let cmd_tm = Rc::clone(&on_exec_command);
            let cmd_mg = Rc::clone(&on_exec_command);
            let cmd_dec = Rc::clone(&on_exec_command);
            let cmd_inc = on_exec_command;
            let windows = state.host_platform == "windows"
                || (state.host_platform == "mock" && cfg!(target_os = "windows"));
            let input_share_grants = state.input_share_auth.always_grants_count();

            oink_card(p)
                .child(focusable_item(
                    p,
                    "input.enabled",
                    focused,
                    toggle_row(
                        p,
                        "set-input-enabled",
                        "允许输入注入",
                        None,
                        state.input_enabled,
                        state.reduced_motion,
                        move |_, cx| {
                            let c = Rc::clone(&cmd_in);
                            st_in.update(cx, |s, cx| {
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
                    ),
                ))
                .child(hairline_divider(p))
                .child(focusable_item(
                    p,
                    "input.touch_mode",
                    focused,
                    div()
                        .px(px(16.0))
                        .py(px(11.5))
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
                                        .text_size(px(13.0))
                                        .font_weight(FontWeight::MEDIUM)
                                        .text_color(p.text)
                                        .child("触控模式"),
                                )
                                .child(meta_pill(p, "全局默认 · 立即生效", p.well, p.text2)),
                        )
                        .child(
                            segment_bar(p).children(
                                TouchInputMode::ALL
                                    .into_iter()
                                    .filter(|mode| windows || *mode != TouchInputMode::GameTouch)
                                    .map(|m| {
                                        let c = Rc::clone(&cmd_tm);
                                        segment_option(
                                            SharedString::from(format!(
                                                "touch-mode-{}",
                                                m.host_id()
                                            )),
                                            p,
                                            m.short_label(windows),
                                            m,
                                            state.touch_input_mode == m,
                                            true,
                                            move |v, _, _| {
                                                c(
                                                    "touch.set_mode",
                                                    &format!(r#"{{"mode":"{}"}}"#, v.host_id()),
                                                );
                                            },
                                        )
                                    }),
                            ),
                        ),
                ))
                .child(hairline_divider(p))
                .child(focusable_item(
                    p,
                    "input.gestures",
                    focused,
                    div()
                        .px(px(16.0))
                        .py(px(11.5))
                        .flex()
                        .flex_col()
                        .gap(px(8.0))
                        .child(
                            div()
                                .text_size(px(13.0))
                                .font_weight(FontWeight::MEDIUM)
                                .text_color(p.text)
                                .child("三指手势与四指调度中心"),
                        )
                        .child(
                            segment_bar(p).children(
                                MultiFingerGestureMode::ALL
                                    .into_iter()
                                    .filter(|mode| {
                                        !windows || *mode != MultiFingerGestureMode::Auto
                                    })
                                    .map(|m| {
                                        let c = Rc::clone(&cmd_mg);
                                        segment_option(
                                            SharedString::from(format!("mg-mode-{}", m.host_id())),
                                            p,
                                            m.label(),
                                            m,
                                            state.multi_finger_gesture_mode == m,
                                            true,
                                            move |v, _, _| {
                                                c(
                                                    "touch.set_gesture_mode",
                                                    &format!(r#"{{"mode":"{}"}}"#, v.host_id()),
                                                );
                                            },
                                        )
                                    }),
                            ),
                        ),
                ))
                .child(hairline_divider(p))
                .child(focusable_item(
                    p,
                    "input.pointer_speed",
                    focused,
                    div()
                        .px(px(16.0))
                        .py(px(11.5))
                        .flex()
                        .flex_wrap()
                        .items_center()
                        .justify_between()
                        .gap(px(8.0))
                        .child(
                            div()
                                .text_size(px(13.0))
                                .font_weight(FontWeight::MEDIUM)
                                .text_color(p.text)
                                .child("指针速度增益"),
                        )
                        .child({
                            let gain = state.pointer_speed_gain.clamp(0.5, 2.0);
                            let frac = ((gain - 0.5) / 1.5).clamp(0.0, 1.0);
                            let slider_w = 148.0_f32;
                            let thumb_x = (frac * (slider_w - 16.0)).clamp(0.0, slider_w - 16.0);
                            let st_s = st_dec.clone();
                            let c_s = Rc::clone(&cmd_dec);
                            let track_bounds: std::rc::Rc<
                                std::cell::RefCell<Option<gpui::Bounds<gpui::Pixels>>>,
                            > = std::rc::Rc::new(std::cell::RefCell::new(None));
                            let tb_paint = std::rc::Rc::clone(&track_bounds);
                            let tb_down = std::rc::Rc::clone(&track_bounds);
                            div()
                                .flex()
                                .items_center()
                                .gap(px(8.0))
                                .child(
                                    secondary_button("gain-dec", p, "−", true).on_click(
                                        move |_, _, cx| {
                                            let c = Rc::clone(&cmd_dec);
                                            st_dec.update(cx, |s, cx| {
                                                s.pointer_speed_gain =
                                                    ((s.pointer_speed_gain - 0.05) * 20.0).round()
                                                        / 20.0;
                                                s.pointer_speed_gain =
                                                    s.pointer_speed_gain.clamp(0.5, 2.0);
                                                c(
                                                    "touch.set_pointer_speed_gain",
                                                    &format!(
                                                        r#"{{"gain":{:.2}}}"#,
                                                        s.pointer_speed_gain
                                                    ),
                                                );
                                                cx.notify();
                                            });
                                        },
                                    ),
                                )
                                .child(
                                    div()
                                        .id("gain-slider-track")
                                        .w(px(slider_w))
                                        .h(px(22.0))
                                        .relative()
                                        .cursor_pointer()
                                        .on_mouse_down(
                                            gpui::MouseButton::Left,
                                            move |ev, _, cx| {
                                                let Some(b) = *tb_down.borrow() else {
                                                    return;
                                                };
                                                let local_x = f32::from(ev.position.x - b.origin.x);
                                                let f = (local_x / slider_w).clamp(0.0, 1.0);
                                                let stepped =
                                                    ((0.5 + f * 1.5) * 20.0).round() / 20.0;
                                                let val = stepped.clamp(0.5, 2.0);
                                                c_s(
                                                    "touch.set_pointer_speed_gain",
                                                    &format!(r#"{{"gain":{val:.2}}}"#),
                                                );
                                                st_s.update(cx, |s, cx| {
                                                    s.pointer_speed_gain = val;
                                                    cx.notify();
                                                });
                                            },
                                        )
                                        .child(
                                            gpui::canvas(
                                                move |b, _, _| {
                                                    *tb_paint.borrow_mut() = Some(b);
                                                    b
                                                },
                                                |_, _, _, _| {},
                                            )
                                            .absolute()
                                            .inset_0(),
                                        )
                                        .child(
                                            div()
                                                .absolute()
                                                .left_0()
                                                .right_0()
                                                .top(px(8.5))
                                                .h(px(5.0))
                                                .rounded(Radii::PILL)
                                                .bg(p.fill),
                                        )
                                        .child(
                                            div()
                                                .absolute()
                                                .left_0()
                                                .top(px(8.5))
                                                .w(px(thumb_x + 8.0))
                                                .h(px(5.0))
                                                .rounded(Radii::PILL)
                                                .bg(p.accent),
                                        )
                                        .child(
                                            div()
                                                .absolute()
                                                .left(px(thumb_x))
                                                .top(px(3.0))
                                                .size(px(16.0))
                                                .rounded(Radii::PILL)
                                                .bg(gpui::white())
                                                .border_1()
                                                .border_color(p.line2)
                                                .shadow_sm(),
                                        ),
                                )
                                .child(
                                    div()
                                        .w(px(44.0))
                                        .flex()
                                        .justify_center()
                                        .font_family(mono_font_family())
                                        .text_size(px(11.5))
                                        .font_weight(FontWeight::SEMIBOLD)
                                        .text_color(p.text)
                                        .child(format!("{gain:.2}x")),
                                )
                                .child(
                                    secondary_button("gain-inc", p, "+", true).on_click(
                                        move |_, _, cx| {
                                            let c = Rc::clone(&cmd_inc);
                                            st_inc.update(cx, |s, cx| {
                                                s.pointer_speed_gain =
                                                    ((s.pointer_speed_gain + 0.05) * 20.0).round()
                                                        / 20.0;
                                                s.pointer_speed_gain =
                                                    s.pointer_speed_gain.clamp(0.5, 2.0);
                                                c(
                                                    "touch.set_pointer_speed_gain",
                                                    &format!(
                                                        r#"{{"gain":{:.2}}}"#,
                                                        s.pointer_speed_gain
                                                    ),
                                                );
                                                cx.notify();
                                            });
                                        },
                                    ),
                                )
                        }),
                ))
                .child(hairline_divider(p))
                .child(focusable_item(
                    p,
                    "input.keyboard_trackpad",
                    focused,
                    div()
                        .px(px(16.0))
                        .py(px(11.5))
                        .flex()
                        .flex_col()
                        .gap(px(2.0))
                        .child(
                            div()
                                .text_size(px(13.0))
                                .font_weight(FontWeight::MEDIUM)
                                .text_color(p.text)
                                .child("键盘与触控板"),
                        )
                        .child(
                            div()
                                .text_size(px(11.5))
                                .text_color(p.text3)
                                .child("用手机或平板操控电脑（有线与无线均可用，原名「无线触控板」）；无视频流，仅在侧栏展示。"),
                        ),
                ))
                .child(hairline_divider(p))
                .child(focusable_item(
                    p,
                    "input.drawing_tablet",
                    focused,
                    div()
                        .px(px(16.0))
                        .py(px(11.5))
                        .flex()
                        .flex_col()
                        .gap(px(2.0))
                        .child(
                            div()
                                .text_size(px(13.0))
                                .font_weight(FontWeight::MEDIUM)
                                .text_color(p.text)
                                .child("数位板与手写笔"),
                        )
                        .child(
                            div()
                                .text_size(px(11.5))
                                .text_color(p.text3)
                                .child("在平板上用笔、在电脑上看画面（原名「数位屏画板」）；修改映射屏不改变系统实际显示排列。"),
                        ),
                ))
                .child(hairline_divider(p))
                .child(focusable_item(
                    p,
                    "input.input_share_auth",
                    focused,
                    div()
                        .px(px(16.0))
                        .py(px(11.5))
                        .flex()
                        .flex_wrap()
                        .items_center()
                        .justify_between()
                        .gap(px(8.0))
                        .child(
                            div()
                                .min_w_0()
                                .flex()
                                .flex_col()
                                .gap(px(2.0))
                                .child(
                                    div()
                                        .text_size(px(13.0))
                                        .font_weight(FontWeight::MEDIUM)
                                        .text_color(p.text)
                                        .child("键鼠共享与授权"),
                                )
                                .child(
                                    div()
                                        .text_size(px(11.5))
                                        .text_color(p.text3)
                                        .child("仅在已验证有线 AOA HID 组合开放；独立授权与普通配对隔离，随时可紧急取回本机控制。"),
                                ),
                        )
                        .child(status_badge(
                            p,
                            if input_share_grants > 0 {
                                Tone::Positive
                            } else {
                                Tone::Neutral
                            },
                            if input_share_grants > 0 {
                                "已授权长期信任"
                            } else {
                                "未授权"
                            },
                        )),
                ))
                .into_any_element()
        }

        // 5. 音频与协同: 音频输出 / 虚拟麦克风 / 默认输入 / 剪贴板
        SettingsSection::AudioCollab => {
            let st_mute = st.clone();
            let st_mic = st.clone();
            let st_auto = st.clone();
            let st_clip = st.clone();
            let cmd_mute = Rc::clone(&on_exec_command);
            let cmd_mic_drv = Rc::clone(&on_exec_command);
            let cmd_dev_aud = Rc::clone(&on_exec_command);
            let cmd_auto = Rc::clone(&on_exec_command);
            let cmd_clip = on_exec_command;
            let online_devs: Vec<(String, String, bool)> = state
                .online_devices()
                .into_iter()
                .map(|d| (d.id.clone(), d.name.clone(), d.audio_enabled))
                .collect();
            let active_count = online_devs.iter().filter(|(_, _, en)| *en).count();

            let mut card = oink_card(p).child(focusable_item(
                p,
                "audio.output",
                focused,
                div()
                    .px(px(16.0))
                    .py(px(11.5))
                    .flex()
                    .items_center()
                    .justify_between()
                    .gap(px(8.0))
                    .child(
                        div()
                            .min_w_0()
                            .flex()
                            .flex_col()
                            .gap(px(2.0))
                            .child(
                                div()
                                    .text_size(px(13.0))
                                    .font_weight(FontWeight::MEDIUM)
                                    .text_color(p.text)
                                    .child("音频输出至副屏"),
                            )
                            .child(div().text_size(px(11.5)).text_color(p.text3).child(
                                if online_devs.is_empty() {
                                    "连接设备后可单独选择音频输出目标".to_string()
                                } else {
                                    format!(
                                        "已启用 {active_count} / {} 台在线设备",
                                        online_devs.len()
                                    )
                                },
                            )),
                    )
                    .child(status_badge(
                        p,
                        if active_count > 0 || state.audio_active {
                            Tone::Accent
                        } else {
                            Tone::Neutral
                        },
                        if active_count > 0 || state.audio_active {
                            "输出中"
                        } else {
                            "仅本机"
                        },
                    )),
            ));

            for (dev_id, dev_name, enabled) in online_devs {
                let s_d = st.clone();
                let c_d = Rc::clone(&cmd_dev_aud);
                let id_for_toggle = dev_id.clone();
                card = card.child(hairline_divider(p)).child(
                    div()
                        .px(px(16.0))
                        .py(px(10.0))
                        .flex()
                        .items_center()
                        .justify_between()
                        .gap(px(10.0))
                        .child(
                            div()
                                .flex_1()
                                .min_w_0()
                                .truncate()
                                .text_size(px(12.5))
                                .font_weight(FontWeight::MEDIUM)
                                .text_color(p.text2)
                                .child(dev_name),
                        )
                        .child(
                            hairline_toggle(
                                SharedString::from(format!("aud-dev-{dev_id}")),
                                p,
                                enabled,
                                state.reduced_motion,
                            )
                            .flex_shrink_0()
                            .on_click(move |_, _, cx| {
                                let next = !enabled;
                                c_d(
                                    "audio.set_device_enabled",
                                    &format!(
                                        r#"{{"device_id":"{id_for_toggle}","enabled":{next}}}"#
                                    ),
                                );
                                s_d.update(cx, |s, cx| {
                                    if let Some(d) =
                                        s.devices.iter_mut().find(|d| d.id == id_for_toggle)
                                    {
                                        d.audio_enabled = next;
                                    }
                                    cx.notify();
                                });
                            }),
                        ),
                );
            }

            card.child(hairline_divider(p))
                .child(focusable_item(
                    p,
                    "audio.mute_host",
                    focused,
                    toggle_row(
                        p,
                        "set-audio-mute-host",
                        "路由时本机静音",
                        None,
                        state.audio_mute_host,
                        state.reduced_motion,
                        move |_, cx| {
                            let c = Rc::clone(&cmd_mute);
                            st_mute.update(cx, |s, cx| {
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
                    ),
                ))
                .child(hairline_divider(p))
                .child(focusable_item(
                    p,
                    "audio.virtual_mic",
                    focused,
                    div()
                        .px(px(16.0))
                        .py(px(11.5))
                        .flex()
                        .items_center()
                        .justify_between()
                        .gap(px(8.0))
                        .child(
                            div()
                                .min_w_0()
                                .flex()
                                .items_center()
                                .flex_wrap()
                                .gap(px(8.0))
                                .child(
                                    div()
                                        .text_size(px(13.0))
                                        .font_weight(FontWeight::MEDIUM)
                                        .text_color(p.text)
                                        .child("平板虚拟麦克风"),
                                )
                                .child(status_badge(
                                    p,
                                    if state.virtual_mic_installed {
                                        Tone::Positive
                                    } else {
                                        Tone::Neutral
                                    },
                                    if state.virtual_mic_busy {
                                        "处理中…"
                                    } else if state.virtual_mic_installed {
                                        "已安装"
                                    } else {
                                        "未安装"
                                    },
                                )),
                        )
                        .child({
                            let installed = state.virtual_mic_installed;
                            if installed {
                                secondary_button(
                                    "mic-uninstall",
                                    p,
                                    "卸载插件",
                                    state.reduced_motion,
                                )
                            } else {
                                primary_button("mic-install", p, "一键安装", state.reduced_motion)
                            }
                            .on_click(move |_, _w, cx| {
                                cmd_mic_drv(
                                    if installed {
                                        "audio.uninstall_virtual_mic"
                                    } else {
                                        "audio.install_virtual_mic"
                                    },
                                    "{}",
                                );
                                st_mic.update(cx, |s, cx| {
                                    s.virtual_mic_installed = !installed;
                                    cx.notify();
                                });
                            })
                        }),
                ))
                .child(hairline_divider(p))
                .child(focusable_item(
                    p,
                    "audio.auto_switch_mic",
                    focused,
                    toggle_row(
                        p,
                        "set-auto-switch-mic",
                        "手机收音时自动切换系统默认麦克风",
                        Some("结束或断连后自动还原"),
                        state.auto_switch_mic,
                        state.reduced_motion,
                        move |_, cx| {
                            let c = Rc::clone(&cmd_auto);
                            st_auto.update(cx, |s, cx| {
                                s.auto_switch_mic = !s.auto_switch_mic;
                                c(
                                    "audio.set_auto_switch_mic",
                                    if s.auto_switch_mic {
                                        r#"{"enabled":true}"#
                                    } else {
                                        r#"{"enabled":false}"#
                                    },
                                );
                                cx.notify();
                            });
                        },
                    ),
                ))
                .child(hairline_divider(p))
                .child(focusable_item(
                    p,
                    "audio.clipboard",
                    focused,
                    toggle_row(
                        p,
                        "set-clipboard-sync",
                        "跨端剪贴板双向同步",
                        Some("纯文本 UTF-8，上限 64 KB"),
                        state.clipboard_sync_enabled,
                        state.reduced_motion,
                        move |_, cx| {
                            let c = Rc::clone(&cmd_clip);
                            st_clip.update(cx, |s, cx| {
                                s.clipboard_sync_enabled = !s.clipboard_sync_enabled;
                                c(
                                    "clipboard.set_sync_enabled",
                                    if s.clipboard_sync_enabled {
                                        r#"{"enabled":true}"#
                                    } else {
                                        r#"{"enabled":false}"#
                                    },
                                );
                                cx.notify();
                            });
                        },
                    ),
                ))
                .into_any_element()
        }

        // 6. 系统与诊断: 本机权限 / 驱动 / 防火墙 / 性能监测 / 连接健康 / 脱敏报告
        SettingsSection::SystemDiagnostics => {
            let active = state.selected_device().filter(|d| d.is_online());
            let stability = state.perf_buffer.evaluate_stability(active.is_some());
            let tone = match stability {
                deskmate_app::StabilityLevel::Excellent => Tone::Positive,
                deskmate_app::StabilityLevel::Good => Tone::Accent,
                deskmate_app::StabilityLevel::Fluctuating => Tone::Warning,
                deskmate_app::StabilityLevel::Offline => Tone::Neutral,
            };
            let summary = state.perf_buffer.summary();
            let recovery_plan = state.active_recovery_plan();
            let report_preview = state.redacted_report_preview.clone();
            let st_copy = st.clone();
            let st_gen_rep = st.clone();
            let st_copy_rep = st.clone();
            let st_export_rep = st.clone();
            let st_clear_rep = st.clone();
            let cmd_perm_s = Rc::clone(&on_exec_command);
            let cmd_perm_i = Rc::clone(&on_exec_command);
            let cmd_ax_req = Rc::clone(&on_exec_command);
            let cmd_ax_rst = Rc::clone(&on_exec_command);
            let cmd_recovery = Rc::clone(&on_exec_command);

            let diag_text = if !state.diagnostic_text.trim().is_empty() {
                state.diagnostic_text.clone()
            } else if summary.has_samples {
                let rtt_part = summary
                    .latest_rtt_ms_opt
                    .map(|v| format!("{v:.1}ms"))
                    .unwrap_or_else(|| "—".to_string());
                format!(
                    "DeskMate v{} | stability={} | fps={:.1} | rtt={} | bitrate={:.1}Mbps",
                    state.app_version,
                    stability.label(),
                    summary.latest_fps,
                    rtt_part,
                    summary.latest_bitrate_mbps
                )
            } else {
                format!(
                    "DeskMate v{} | stability={} | fps=暂无数据",
                    state.app_version,
                    stability.label(),
                )
            };
            let logs = state.recent_logs.clone();

            let top_section = if state.host_platform == "windows" {
                focusable_item(
                    p,
                    "diag.drivers",
                    focused,
                    windows_driver_settings(p, state, &on_exec_command),
                )
                .into_any_element()
            } else {
                focusable_item(
                    p,
                    "diag.permissions",
                    focused,
                    div()
                        .child(permission_row_with_cmd(
                            p,
                            "屏幕录制权限",
                            state.screen_permission,
                            move |_, _| {
                                cmd_perm_s("permission.open", r#"{"screen":true}"#);
                            },
                        ))
                        .child(hairline_divider(p))
                        .child(
                            div()
                                .px(px(16.0))
                                .py(px(11.0))
                                .flex()
                                .flex_wrap()
                                .items_center()
                                .justify_between()
                                .gap(px(8.0))
                                .child(
                                    div()
                                        .flex()
                                        .items_center()
                                        .gap(px(8.0))
                                        .child(
                                            div()
                                                .text_size(px(13.0))
                                                .font_weight(FontWeight::MEDIUM)
                                                .text_color(p.text)
                                                .child("辅助功能权限"),
                                        )
                                        .child(status_badge(
                                            p,
                                            if state.input_permission {
                                                Tone::Positive
                                            } else {
                                                Tone::Warning
                                            },
                                            if state.input_permission {
                                                "已授权"
                                            } else {
                                                "未授权"
                                            },
                                        )),
                                )
                                .child(
                                    div()
                                        .flex()
                                        .items_center()
                                        .flex_wrap()
                                        .gap(px(6.0))
                                        .when(!state.input_permission, |row| {
                                            row.child(
                                                primary_button("perm-ax-req", p, "请求授权", true)
                                                    .on_click(move |_, _, _| {
                                                        cmd_ax_req(
                                                            "permission.request_accessibility",
                                                            r#"{"reset_stale":false}"#,
                                                        );
                                                    }),
                                            )
                                            .child(
                                                secondary_button(
                                                    "perm-ax-reset",
                                                    p,
                                                    "重置旧授权",
                                                    true,
                                                )
                                                .on_click(move |_, _, _| {
                                                    cmd_ax_rst(
                                                        "permission.request_accessibility",
                                                        r#"{"reset_stale":true}"#,
                                                    );
                                                }),
                                            )
                                        })
                                        .child(
                                            secondary_button("perm-ax-open", p, "打开设置", true)
                                                .on_click(move |_, _, _| {
                                                    cmd_perm_i(
                                                        "permission.open",
                                                        r#"{"screen":false}"#,
                                                    );
                                                }),
                                        ),
                                ),
                        )
                        .child(hairline_divider(p))
                        .child(permission_row_with_cmd(
                            p,
                            "本地网络权限",
                            state.lan_running,
                            |_, _| {},
                        )),
                )
                .into_any_element()
            };

            oink_card(p)
                .when_some(recovery_plan, |card, plan| {
                    let blocker = plan.blocker;
                    let c_rec = Rc::clone(&cmd_recovery);
                    card.child(focusable_item(
                        p,
                        "diag.recovery",
                        focused,
                        div()
                            .px(px(16.0))
                            .py(px(12.0))
                            .bg(p.warning_soft)
                            .flex()
                            .flex_wrap()
                            .items_center()
                            .justify_between()
                            .gap(px(10.0))
                            .child(
                                div()
                                    .flex_1()
                                    .min_w_0()
                                    .flex()
                                    .flex_col()
                                    .gap(px(3.0))
                                    .child(
                                        div()
                                            .flex()
                                            .items_center()
                                            .gap(px(6.0))
                                            .child(glyph("warning", px(13.0), p.warning))
                                            .child(
                                                div()
                                                    .text_size(px(13.0))
                                                    .font_weight(FontWeight::SEMIBOLD)
                                                    .text_color(p.text)
                                                    .child(plan.headline),
                                            )
                                            .child(meta_pill(
                                                p,
                                                responsibility_side_label(plan.responsible_side),
                                                p.card,
                                                p.warning,
                                            ))
                                            .child(meta_pill(
                                                p,
                                                plan.tier.label(),
                                                p.card,
                                                p.text2,
                                            )),
                                    )
                                    .child(
                                        div()
                                            .text_size(px(11.5))
                                            .text_color(p.text2)
                                            .child(plan.detail),
                                    ),
                            )
                            .child(
                                primary_button(
                                    "diag-recovery-primary",
                                    p,
                                    plan.primary_action_label,
                                    state.reduced_motion,
                                )
                                .on_click(move |_, _, _| {
                                    let (cmd, args) = recovery_primary_command(blocker);
                                    c_rec(cmd, args);
                                }),
                            ),
                    ))
                    .child(hairline_divider(p))
                })
                .child(top_section)
                .child(hairline_divider(p))
                .child(focusable_item(
                    p,
                    "diag.health",
                    focused,
                    div()
                        .flex()
                        .flex_col()
                        .child(
                            div()
                                .px(px(16.0))
                                .py(px(12.5))
                                .flex()
                                .items_center()
                                .justify_between()
                                .gap(px(10.0))
                                .child(
                                    div()
                                        .min_w_0()
                                        .flex()
                                        .items_center()
                                        .gap(px(10.0))
                                        .child(
                                            div()
                                                .size(px(8.0))
                                                .flex_shrink_0()
                                                .rounded(Radii::PILL)
                                                .bg(tone.colors(p).2),
                                        )
                                        .child(
                                            div()
                                                .min_w_0()
                                                .flex()
                                                .flex_col()
                                                .gap(px(2.0))
                                                .child(
                                                    div()
                                                        .text_size(px(13.5))
                                                        .font_weight(FontWeight::SEMIBOLD)
                                                        .text_color(p.text)
                                                        .child(stability.consumer_headline()),
                                                )
                                                .child(
                                                    div()
                                                        .min_w_0()
                                                        .truncate()
                                                        .text_size(px(11.5))
                                                        .text_color(p.text3)
                                                        .child(
                                                            active
                                                                .map(|d| d.name.clone())
                                                                .unwrap_or_else(|| {
                                                                    "连接设备后自动检测链路健康度"
                                                                        .to_string()
                                                                }),
                                                        ),
                                                ),
                                        ),
                                )
                                .child(status_badge(p, tone, stability.label())),
                        )
                        .child(hairline_divider(p))
                        .child(
                            div()
                                .p(px(14.0))
                                .flex()
                                .flex_col()
                                .gap(px(10.0))
                                .child(
                                    div()
                                        .flex()
                                        .gap(px(10.0))
                                        .child(consumer_metric_card(
                                            p,
                                            "usb",
                                            "连接方式",
                                            active
                                                .map(|d| d.transport.label().to_string())
                                                .unwrap_or_else(|| "未连接".to_string()),
                                            "低延迟通道",
                                        ))
                                        .child(consumer_metric_card(
                                            p,
                                            "display",
                                            "画面流畅度",
                                            if active.is_none() {
                                                "—".to_string()
                                            } else if active
                                                .is_some_and(|d| !is_video_work_mode(d.work_mode))
                                            {
                                                "无视频模式".to_string()
                                            } else if summary.has_samples {
                                                format!("{:.0} FPS", summary.latest_fps)
                                            } else {
                                                "暂无数据".to_string()
                                            },
                                            if summary.has_samples {
                                                "流畅稳定"
                                            } else {
                                                "等待采样"
                                            },
                                        )),
                                )
                                .child(
                                    div()
                                        .flex()
                                        .gap(px(10.0))
                                        .child(consumer_metric_card(
                                            p,
                                            "performance",
                                            "操作延迟",
                                            if active.is_some() && summary.latest_rtt_ms_opt.is_some()
                                            {
                                                format!("{:.1} ms", summary.latest_rtt_ms)
                                            } else {
                                                "—".to_string()
                                            },
                                            "实时 RTT",
                                        ))
                                        .child(consumer_metric_card(
                                            p,
                                            "check",
                                            "传输稳定度",
                                            if active.is_some() && summary.has_samples {
                                                format!(
                                                    "{:.1}%",
                                                    (100.0 - summary.latest_loss_pct).max(0.0)
                                                )
                                            } else {
                                                "—".to_string()
                                            },
                                            "传输平稳",
                                        )),
                                ),
                        ),
                ))
                .child(hairline_divider(p))
                .child(focusable_item(
                    p,
                    "diag.perf_window",
                    focused,
                    div()
                        .px(px(16.0))
                        .py(px(12.0))
                        .flex()
                        .flex_wrap()
                        .items_center()
                        .gap(px(10.0))
                        .child(
                            secondary_button(
                                "diag-copy-btn",
                                p,
                                "复制完整诊断信息",
                                state.reduced_motion,
                            )
                            .on_click(move |_, _w, cx| {
                                cx.write_to_clipboard(gpui::ClipboardItem::new_string(
                                    diag_text.clone(),
                                ));
                                st_copy.update(cx, |s, cx| {
                                    s.toast_message = Some("已复制完整诊断信息".to_string());
                                    cx.notify();
                                });
                            }),
                        )
                        .child(
                            primary_button(
                                "diag-toggle-perf",
                                p,
                                if state.floating_panel_open {
                                    "隐藏独立性能窗"
                                } else {
                                    "弹出独立性能窗"
                                },
                                state.reduced_motion,
                            )
                            .on_click(move |_, w, cx| on_toggle_perf(w, cx)),
                        ),
                ))
                .child(hairline_divider(p))
                .child(focusable_item(
                    p,
                    "diag.report",
                    focused,
                    div()
                        .px(px(16.0))
                        .py(px(12.0))
                        .flex()
                        .flex_col()
                        .gap(px(10.0))
                        .child(
                            div()
                                .flex()
                                .flex_wrap()
                                .items_center()
                                .justify_between()
                                .gap(px(8.0))
                                .child(
                                    div()
                                        .min_w_0()
                                        .flex()
                                        .flex_col()
                                        .gap(px(2.0))
                                        .child(
                                            div()
                                                .text_size(px(13.0))
                                                .font_weight(FontWeight::MEDIUM)
                                                .text_color(p.text)
                                                .child("脱敏问题报告"),
                                        )
                                        .child(
                                            div()
                                                .text_size(px(11.5))
                                                .text_color(p.text3)
                                                .child("预览与导出内容完全一致，自动剔除设备名、IP、PIN、路径与日志原文，绝不自动上传"),
                                        ),
                                )
                                .child(meta_pill(p, "仅本地保存", p.well, p.text2)),
                        )
                        .child(
                            div()
                                .flex()
                                .flex_wrap()
                                .items_center()
                                .gap(px(8.0))
                                .child(
                                    primary_button(
                                        "diag-gen-redacted-btn",
                                        p,
                                        "生成并预览脱敏报告",
                                        state.reduced_motion,
                                    )
                                    .on_click(move |_, _, cx| {
                                        st_gen_rep.update(cx, |s, cx| {
                                            s.generate_redacted_report_preview();
                                            s.toast_message =
                                                Some("已生成脱敏报告预览，请核对后再复制或导出".to_string());
                                            cx.notify();
                                        });
                                    }),
                                )
                                .when(report_preview.is_some(), |row| {
                                    let preview_for_copy =
                                        report_preview.clone().unwrap_or_default();
                                    row.child(
                                        secondary_button(
                                            "diag-copy-redacted-btn",
                                            p,
                                            "复制脱敏报告",
                                            state.reduced_motion,
                                        )
                                        .on_click(move |_, _, cx| {
                                            cx.write_to_clipboard(gpui::ClipboardItem::new_string(
                                                preview_for_copy.clone(),
                                            ));
                                            st_copy_rep.update(cx, |s, cx| {
                                                s.toast_message =
                                                    Some("已复制脱敏报告".to_string());
                                                cx.notify();
                                            });
                                        }),
                                    )
                                    .child(
                                        secondary_button(
                                            "diag-export-redacted-btn",
                                            p,
                                            "导出到本地文件",
                                            state.reduced_motion,
                                        )
                                        .on_click(move |_, _, cx| {
                                            st_export_rep.update(cx, |s, cx| {
                                                match s.export_current_redacted_report() {
                                                    Ok(path) => {
                                                        s.toast_message = Some(format!(
                                                            "已导出脱敏报告至 {}",
                                                            path.display()
                                                        ));
                                                    }
                                                    Err(err) => {
                                                        s.toast_message = Some(err);
                                                    }
                                                }
                                                cx.notify();
                                            });
                                        }),
                                    )
                                    .child(
                                        secondary_button(
                                            "diag-clear-redacted-btn",
                                            p,
                                            "关闭预览",
                                            state.reduced_motion,
                                        )
                                        .on_click(move |_, _, cx| {
                                            st_clear_rep.update(cx, |s, cx| {
                                                s.redacted_report_preview = None;
                                                s.redacted_report_bundle = None;
                                                cx.notify();
                                            });
                                        }),
                                    )
                                }),
                        )
                        .when_some(report_preview, |col, preview_text| {
                            col.child(
                                div()
                                    .id("diag-redacted-preview-scroll")
                                    .w_full()
                                    .max_h(px(200.0))
                                    .flex_shrink_0()
                                    .p(px(12.0))
                                    .rounded(Radii::CONTROL)
                                    .bg(p.well)
                                    .border_1()
                                    .border_color(p.line)
                                    .overflow_y_scroll()
                                    .on_scroll(|_ev, _w, cx| {
                                        cx.stop_propagation();
                                    })
                                    .child(
                                        div()
                                            .w_full()
                                            .font_family(mono_font_family())
                                            .text_size(px(10.5))
                                            .text_color(p.text2)
                                            .child(preview_text),
                                    ),
                            )
                        }),
                ))
                .when(!logs.is_empty(), |card| {
                    card.child(hairline_divider(p)).child(
                        div()
                            .id("diag-logs-scroll")
                            .w_full()
                            .max_h(px(140.0))
                            .flex_shrink_0()
                            .p(px(12.0))
                            .bg(p.well)
                            .overflow_y_scroll()
                            .on_scroll(|_ev, _w, cx| {
                                cx.stop_propagation();
                            })
                            .flex()
                            .flex_col()
                            .gap(px(3.0))
                            .children(logs.into_iter().map(|line| {
                                div()
                                    .font_family(mono_font_family())
                                    .text_size(px(10.0))
                                    .text_color(p.text2)
                                    .child(line)
                            })),
                    )
                })
                .into_any_element()
        }
    }
}

fn windows_driver_settings(
    p: &Palette,
    state: &AppState,
    commands: &BackendCommandCallback,
) -> impl IntoElement {
    let drivers = &state.windows_drivers;
    let action = |id, label, command| {
        let commands = Rc::clone(commands);
        secondary_button(id, p, label, state.reduced_motion)
            .on_click(move |_, _, _| commands(command, "{}"))
    };
    let row = |title: &'static str, detail: String, buttons: gpui::Div| {
        div()
            .px(px(16.0))
            .py(px(11.0))
            .flex()
            .flex_wrap()
            .justify_between()
            .items_center()
            .gap(px(8.0))
            .child(
                div()
                    .min_w_0()
                    .flex()
                    .flex_col()
                    .gap(px(3.0))
                    .child(
                        div()
                            .text_size(px(13.0))
                            .font_weight(FontWeight::MEDIUM)
                            .text_color(p.text)
                            .child(title),
                    )
                    .when(!detail.is_empty(), |row| {
                        row.child(div().text_size(px(11.5)).text_color(p.text3).child(detail))
                    }),
            )
            .child(buttons)
    };
    let buttons = || div().flex().items_center().flex_wrap().gap(px(6.0));
    let usb_detail = [&drivers.winusb_bind_message, &drivers.driver_hint]
        .into_iter()
        .find(|value| !value.is_empty())
        .map_or_else(
            || "使用 USB 网络共享时可跳过此项".to_string(),
            |value| value.clone(),
        );
    let usb_actions = buttons()
        .child(action("win-zadig", "Zadig", "driver.open_zadig"))
        .when(
            drivers.has_wdi_bind_helper && !drivers.winusb_binding,
            |row| row.child(action("win-bind", "绑定 WinUSB", "driver.bind_winusb")),
        );
    let conflict_names = drivers
        .usb_conflicts
        .iter()
        .map(|conflict| {
            if conflict.display_name.is_empty() {
                conflict.process_name.as_str()
            } else {
                conflict.display_name.as_str()
            }
        })
        .collect::<Vec<_>>()
        .join("、");
    let conflict_detail = if drivers.usb_conflicts_message.is_empty() {
        conflict_names
    } else {
        drivers.usb_conflicts_message.clone()
    };
    div()
        .child(row(
            "虚拟屏驱动",
            drivers.vdd_status_detail.clone(),
            buttons().child(if drivers.vdd_installed {
                action("win-display", "显示设置", "driver.open_display_settings")
            } else {
                action("win-vdd", "安装驱动", "driver.install_vdd")
            }),
        ))
        .child(hairline_divider(p))
        .child(row("USB AOA 驱动（可选）", usb_detail, usb_actions))
        .child(hairline_divider(p))
        .child(row(
            "UsbDk（可选）",
            drivers.usbdk_install_message.clone(),
            buttons().when(
                !drivers.usbdk_installed && !drivers.usbdk_installing,
                |row| row.child(action("win-usbdk", "安装 UsbDk", "driver.install_usbdk")),
            ),
        ))
        .child(hairline_divider(p))
        .child(row(
            "USB 端口占用",
            conflict_detail,
            buttons().when(!drivers.usb_conflicts_resolving, |row| {
                row.child(action("win-usb-scan", "扫描", "driver.scan_usb_conflicts"))
                    .when(!drivers.usb_conflicts.is_empty(), |row| {
                        row.child(action(
                            "win-usb-resolve",
                            "关闭占用进程",
                            "driver.resolve_usb_conflicts",
                        ))
                    })
            }),
        ))
}

fn permission_row_with_cmd(
    p: &Palette,
    title: &'static str,
    granted: bool,
    on_open: impl Fn(&mut Window, &mut App) + 'static,
) -> impl IntoElement {
    div()
        .px(px(16.0))
        .py(px(11.0))
        .flex()
        .flex_wrap()
        .items_center()
        .justify_between()
        .gap(px(8.0))
        .child(
            div()
                .flex()
                .items_center()
                .gap(px(8.0))
                .child(
                    div()
                        .text_size(px(13.0))
                        .font_weight(FontWeight::MEDIUM)
                        .text_color(p.text)
                        .child(title),
                )
                .child(status_badge(
                    p,
                    if granted {
                        Tone::Positive
                    } else {
                        Tone::Warning
                    },
                    if granted { "已授权" } else { "未授权" },
                )),
        )
        .child(
            secondary_button(
                SharedString::from(format!("perm-{title}")),
                p,
                "系统设置",
                true,
            )
            .on_click(move |_, w, cx| on_open(w, cx)),
        )
}

fn consumer_metric_card(
    p: &Palette,
    icon: &'static str,
    title: &'static str,
    value: String,
    subtitle: &'static str,
) -> impl IntoElement {
    div()
        .flex_1()
        .min_w_0()
        .px(px(13.0))
        .py(px(11.0))
        .rounded(Radii::TILE)
        .bg(p.well)
        .flex()
        .flex_col()
        .gap(px(6.0))
        .child(
            div()
                .flex()
                .items_center()
                .gap(px(5.0))
                .child(glyph(icon, px(12.0), p.accent_deep))
                .child(
                    div()
                        .min_w_0()
                        .truncate()
                        .text_size(px(11.5))
                        .font_weight(FontWeight::MEDIUM)
                        .text_color(p.text3)
                        .child(title),
                ),
        )
        .child(
            div()
                .min_w_0()
                .truncate()
                .font_family(mono_font_family())
                .text_size(px(16.0))
                .font_weight(FontWeight::BOLD)
                .text_color(p.text)
                .child(value),
        )
        .child(div().text_size(px(11.0)).text_color(p.text2).child(subtitle))
}

fn perf_preset_description(preset: PerformancePreferencePreset) -> &'static str {
    match preset {
        PerformancePreferencePreset::SmartBalanced => {
            "管理：智能码率上限、自动空闲补帧、均衡延迟与画质"
        }
        PerformancePreferencePreset::TextOffice => {
            "管理：文字锐化、4:4:4 色彩优先、自动空闲补帧，适合代码与文档"
        }
        PerformancePreferencePreset::LowLatency => {
            "管理：关闭空闲节流、低排队缓冲，优先保障触控与指针响应"
        }
        PerformancePreferencePreset::HighQuality => {
            "管理：高码率上限、4:4:4 与 HDR10 协商、跟随目标补帧"
        }
        PerformancePreferencePreset::PowerSaver => {
            "管理：20 Mbps 码率上限与自动空闲补帧，降低电量与发热消耗"
        }
        PerformancePreferencePreset::Custom => {
            "保留你手动调整的画质、码率上限与补帧参数，不被预设覆盖"
        }
    }
}

fn responsibility_side_label(side: ResponsibilitySide) -> &'static str {
    match side {
        ResponsibilitySide::None => "无需处理",
        ResponsibilitySide::Host => "电脑端",
        ResponsibilitySide::Client => "移动端",
        ResponsibilitySide::Both => "双端配合",
    }
}

fn tier_short_label(tier: DevicePriorityTier) -> &'static str {
    match tier {
        DevicePriorityTier::Auto => "自动",
        DevicePriorityTier::Prioritized => "优先",
        DevicePriorityTier::Background => "后台",
    }
}

fn recovery_primary_command(blocker: BlockerKind) -> (&'static str, &'static str) {
    match blocker {
        BlockerKind::ServiceStopped => ("service.set_running", r#"{"enabled":true}"#),
        BlockerKind::MacOsScreenPermissionMissing => ("permission.open", r#"{"screen":true}"#),
        BlockerKind::MacOsInputPermissionMissing => ("permission.open", r#"{"screen":false}"#),
        BlockerKind::WindowsVddMissing => ("driver.install_vdd", "{}"),
        BlockerKind::WindowsWinUsbMissing => ("driver.bind_winusb", "{}"),
        BlockerKind::WindowsFirewallBlocked => ("lan.fix_firewall", "{}"),
        BlockerKind::UsbPortOccupied => ("driver.resolve_usb_conflicts", "{}"),
        _ => ("display.refresh", "{}"),
    }
}
