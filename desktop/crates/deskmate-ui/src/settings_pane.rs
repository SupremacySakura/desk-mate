use crate::main_window::BackendCommandCallback;
use crate::row_kit::{
   SegmentItem, enum_segment_bar, flex_between, flex_row, flex_wrap_row, info_col, info_row,
   min_col_gap, mono_plain_style, mono_txt_style, row_bar, row_sub, row_title, text_block_row,
   txt_plain_style, txt_style,
    flag_toggle_handler,
};
use crate::text_input::StudioTextInput;
use deskmate_app::{
    is_video_work_mode, search_settings_items, AccentPreset, AddDeviceTab, AppState,
    AppearanceMode, BlockerKind, DisplayPosition, HexColor,
    IdleFrameRatePolicy, MultiFingerGestureMode, NavMode, PerformancePreferencePreset,
    ResponsibilitySide, SettingsSearchItem, SettingsSection, TouchInputMode, UsbNetRoutingMode,
    WORK_MODES,
};
use deskmate_ui_kit::{
    glyph, hairline_divider, hairline_toggle, mono_font_family, oink_card, primary_button,
    secondary_button, status_badge, Palette, Radii, Tone,
};
use gpui::{
    div, prelude::*, px, rgba, App, Entity, FontWeight, ScrollHandle, SharedString, Window,
};
use std::cell::Cell;
use std::rc::Rc;

pub const LAN_CLEAR_TRUSTED_SUCCESS_TOAST: &str = "已清空所有已信任无线设备";
pub const LAN_CLEAR_TRUSTED_PERSIST_FAILED_TOAST: &str =
    "当前会话已断开信任，但写入磁盘失败，重启后可能恢复，请重试";
pub const USB_NET_CONFIG_PERSIST_FAILED_FALLBACK: &str =
    "配置已在当前会话生效，但写入磁盘失败（重启后台服务后将恢复旧配置），请重试";

/// Updates UI state after executing `lan.clear_trusted` against the backend.
/// Keeps `persist_failed` set when disk persistence fails so the retry button remains visible.
pub fn apply_clear_lan_trusted_result(
    state: &mut AppState,
    persist_failed: &Cell<bool>,
    ok: bool,
) {
    if ok {
        persist_failed.set(false);
        state.lan_trusted_count = 0;
        state.toast_message = Some(LAN_CLEAR_TRUSTED_SUCCESS_TOAST.to_string());
    } else {
        persist_failed.set(true);
        state.toast_message = Some(LAN_CLEAR_TRUSTED_PERSIST_FAILED_TOAST.to_string());
    }
}

pub fn should_show_clear_lan_trusted_button(
    lan_trusted_count: usize,
    persist_failed: bool,
) -> bool {
    lan_trusted_count > 0 || persist_failed
}

pub fn should_show_usb_net_persist_retry(installed: bool, config_persisted: bool) -> bool {
    installed && !config_persisted
}

pub fn usb_net_persist_error_message(error: &str) -> String {
    let trimmed = error.trim();
    if trimmed.is_empty() {
        USB_NET_CONFIG_PERSIST_FAILED_FALLBACK.to_string()
    } else if trimmed.contains("写入磁盘失败") {
        trimmed.to_string()
    } else {
        format!("配置已在当前会话生效，但写入磁盘失败（重启后台服务后将恢复旧配置）：{trimmed}")
    }
}

pub type JumpToSettingItemCallback =
    Rc<dyn Fn(SettingsSection, &'static str, &mut Window, &mut App)>;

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
    lan_trust_persist_failed: Rc<Cell<bool>>,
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
                    txt_plain_style(13.0, p.text2)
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
                        flex_between(0.0, false)
                            .px(px(4.0))
                            .child(
                                txt_style(13.0, FontWeight::SEMIBOLD, p.text)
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
                            txt_style(15.0, FontWeight::SEMIBOLD, if is_active { p.text } else { p.text2 })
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
                    Rc::clone(&lan_trust_persist_failed),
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
    let focus_border = p.accent;
    let target_section = item.section;
    let target_id = item.id;
    let on_jump_key = Rc::clone(&on_jump);
    div()
        .id(SharedString::from(format!("search-item-{}", item.id)))
        .tab_index(0)
        .w_full()
        .min_w_0()
        .px(px(16.0))
        .py(px(12.0))
        .rounded(Radii::CARD)
        .bg(p.card)
        .border_1()
        .border_color(p.line)
        .focus_visible(move |s| s.border_color(focus_border))
        .flex()
        .flex_col()
        .gap(px(6.0))
        .cursor_pointer()
        .hover(move |s| s.bg(hover_bg))
        .on_click(move |_, w, cx| {
            on_jump(target_section, target_id, w, cx);
        })
        .on_key_down(move |ev, w, cx| {
            if ev.keystroke.key == "enter" || ev.keystroke.key == "space" {
                cx.stop_propagation();
                on_jump_key(target_section, target_id, w, cx);
            }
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
                    txt_style(13.5, FontWeight::SEMIBOLD, p.text).flex_1().min_w_0().truncate()
                        .child(item.title),
                )
                .child(
                    div()
                        .flex_shrink_0()
                        .flex()
                        .items_center()
                        .gap(px(5.0))
                        .child(
                            txt_style(11.0, FontWeight::MEDIUM, p.accent_deep)
                                .child("直达"),
                        )
                        .child(glyph("chevron-right", px(12.0), p.accent_deep)),
                ),
        )
        .child(
            flex_wrap_row(6.0)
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
                flex_row(5.0)
                    .child(glyph("warning", px(11.5), p.warning))
                    .child(
                        txt_plain_style(11.0, p.warning).min_w_0().truncate()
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
                    txt_style(13.0, FontWeight::MEDIUM, p.text)
                        .child(title),
                )
                .when_some(subtitle, |col, sub| {
                    col.child(txt_plain_style(11.5, p.text3).child(sub))
                }),
        )
        .child(
            hairline_toggle(id.into(), p, is_on, reduced_motion)
                .flex_shrink_0()
                .on_click(move |_, w, cx| on_toggle(w, cx)),
        )
}

struct SettingsCard {
    p: Palette,
    focused: Option<String>,
    st: Entity<AppState>,
    cmd: BackendCommandCallback,
    reduced_motion: bool,
    card: gpui::Div,
    count: usize,
}

impl SettingsCard {
    fn new(
        p: &Palette,
        state: &AppState,
        st: &Entity<AppState>,
        cmd: &BackendCommandCallback,
    ) -> Self {
        Self {
            p: *p,
            focused: state.focused_setting_item_id.clone(),
            st: st.clone(),
            cmd: Rc::clone(cmd),
            reduced_motion: state.reduced_motion,
            card: oink_card(p),
            count: 0,
        }
    }

    fn push(mut self, child: impl IntoElement) -> Self {
        if self.count > 0 {
            self.card = self.card.child(hairline_divider(&self.p));
        }
        self.count += 1;
        self.card = self.card.child(child);
        self
    }

    fn item(self, id: &'static str, child: impl IntoElement) -> Self {
        let el = focusable_item(&self.p, id, self.focused.as_deref(), child);
        self.push(el)
    }

    fn toggle_item(
        self,
        id: &'static str,
        toggle_id: &'static str,
        title: &'static str,
        sub: Option<&'static str>,
        is_on: bool,
        on_toggle: impl Fn(&mut Window, &mut App) + 'static,
    ) -> Self {
        let row = toggle_row(
            &self.p,
            toggle_id,
            title,
            sub,
            is_on,
            self.reduced_motion,
            on_toggle,
        );
        self.item(id, row)
    }

    #[allow(clippy::too_many_arguments)]
    fn cmd_toggle(
        self,
        id: &'static str,
        toggle_id: &'static str,
        title: &'static str,
        sub: Option<&'static str>,
        is_on: bool,
        command: &'static str,
        field: fn(&mut AppState) -> &mut bool,
    ) -> Self {
        self.cmd_toggle_custom(
            id, toggle_id, title, sub, is_on, command, field, "enabled", None,
        )
    }

    #[allow(clippy::too_many_arguments)]
    fn cmd_toggle_custom(
        self,
        id: &'static str,
        toggle_id: &'static str,
        title: &'static str,
        sub: Option<&'static str>,
        is_on: bool,
        command: &'static str,
        field: fn(&mut AppState) -> &mut bool,
        json_key: &'static str,
        after: Option<fn(&mut AppState)>,
    ) -> Self {
        let on_toggle = flag_toggle_handler(
            self.st.clone(),
            Rc::clone(&self.cmd),
            command,
            json_key,
            field,
            after,
        );
        self.toggle_item(id, toggle_id, title, sub, is_on, on_toggle)
    }

    fn into_any(self) -> gpui::AnyElement {
        self.card.into_any_element()
    }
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
    lan_trust_persist_failed: Rc<Cell<bool>>,
) -> gpui::AnyElement {
    match section {
        SettingsSection::General => {
            render_general_section(p, state, st, hex_input, on_exec_command)
        }
        SettingsSection::Connection => {
            render_connection_section(p, state, st, on_exec_command, lan_trust_persist_failed)
        }
        SettingsSection::Display => render_display_section(p, state, st, on_exec_command),
        SettingsSection::Input => render_input_section(p, state, st, on_exec_command),
        SettingsSection::AudioCollab => render_audio_section(p, state, st, on_exec_command),
        SettingsSection::SystemDiagnostics => {
            render_diagnostics_section(p, state, st, on_toggle_perf, on_exec_command)
        }
    }
}

fn render_general_section(
    p: &Palette,
    state: &AppState,
    st: Entity<AppState>,
    hex_input: Entity<StudioTextInput>,
    cmd: BackendCommandCallback,
) -> gpui::AnyElement {
    let preset_label = if state.accent_preset == AccentPreset::Custom {
        state.custom_accent_hex.clone()
    } else {
        state.accent_preset.label().to_string()
    };
    let hex_read = hex_input.clone();
    let st_hex = st.clone();
    let st_dl = st.clone();
    let cmd_upd = Rc::clone(&cmd);
    let cmd_inst = Rc::clone(&cmd);
    let cmd_skip = Rc::clone(&cmd);
    let cmd_unskip = Rc::clone(&cmd);
    let cmd_chk = Rc::clone(&cmd);
    let st_upd = st.clone();
    let st_chk = st.clone();
    let st_mode = st.clone();
    let st_motion = st.clone();

    let accent_row = div()
        .px(px(16.0))
        .py(px(12.0))
        .flex()
        .flex_col()
        .gap(px(10.0))
        .child(
            flex_between(0.0, false)
                .child(row_title(p, "主题色"))
                .child(
                    mono_txt_style(11.5, FontWeight::MEDIUM, p.text3)
                        .child(preset_label),
                ),
        )
        .child(
            flex_wrap_row(10.0)
                .children(AccentPreset::BUILT_IN.into_iter().map(|preset| {
                    let selected = state.accent_preset == preset;
                    let (r, g, b) = HexColor::parse(preset.hex()).unwrap_or((0.96, 0.72, 0.18));
                    let fill_hex = ((r * 255.0).round() as u32) << 24
                        | ((g * 255.0).round() as u32) << 16
                        | ((b * 255.0).round() as u32) << 8
                        | 0xFF;
                    let s_p = st.clone();
                    let hex_sync = hex_input.clone();
                    div()
                        .id(SharedString::from(format!("swatch-{}", preset.label())))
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
                        .child(div().size(px(22.0)).rounded(Radii::PILL).bg(rgba(fill_hex)))
                }))
                .child(div().flex_1())
                .child(div().w(px(88.0)).child(hex_input))
                .child(
                    secondary_button("apply-custom-hex", p, "应用", state.reduced_motion).on_click(
                        move |_, _w, cx| {
                            let raw = hex_read.read(cx).content().to_string();
                            st_hex.update(cx, |s, cx| {
                                if !s.set_custom_accent_hex(&raw) {
                                    s.toast_message = Some("请输入有效的 #RRGGBB 色值".to_string());
                                }
                                cx.notify();
                            });
                        },
                    ),
                ),
        );

    let updates_row = div()
        .flex()
        .flex_col()
        .child(toggle_row(
            p,
            "set-auto-update",
            "自动检查更新",
            None,
            state.auto_check_updates,
            state.reduced_motion,
            flag_toggle_handler(
                st_upd,
                cmd_upd,
                "update.set_auto_check",
                "enabled",
                |s| &mut s.auto_check_updates,
                None,
            ),
        ))
        .child(hairline_divider(p))
        .child(
            row_bar(11.5, 8.0, true)
                .child(
                    min_col_gap(2.0)
                        .child(row_title(p, format!("当前版本 v{}", state.app_version)))
                        .child(row_sub(p, state.update_status_text.clone())),
                )
                .child(
                    flex_wrap_row(6.0)
                        .when(state.actionable_update_version().is_some(), |row| {
                            row.child(
                                primary_button(
                                    "sys-install-upd",
                                    p,
                                    "立即安装",
                                    state.reduced_motion,
                                )
                                .on_click(move |_, _, _| { cmd_inst("update.install", "{}"); }),
                            )
                            .child(
                                secondary_button(
                                    "sys-skip-upd",
                                    p,
                                    "跳过此版本",
                                    state.reduced_motion,
                                )
                                .on_click(move |_, _, _| { cmd_skip("update.skip", "{}"); }),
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
                                .on_click(move |_, _, _| { cmd_unskip("update.clear_skip", "{}"); }),
                            )
                        })
                        .child(
                            secondary_button("sys-check-upd", p, "检查更新", state.reduced_motion)
                                .on_click(move |_, _w, cx| {
                                    cmd_chk("update.check", r#"{"manual":true}"#);
                                    st_chk.update(cx, |s, cx| {
                                        s.update_status_text = "正在检查更新…".to_string();
                                        cx.notify();
                                    });
                                }),
                        ),
                ),
        );

    let work_mode_card = div()
        .px(px(16.0))
        .py(px(12.0))
        .flex()
        .flex_col()
        .gap(px(6.0))
        .child(
            flex_between(8.0, false)
                .child(row_title(p, "默认工作模式"))
                .child(meta_pill(p, "全局默认 · 下次连接生效", p.well, p.text2)),
        )
        .child(row_sub(
            p,
            "可在手机或平板端按电脑记忆「停留首页 / 指定模式 / 恢复上次成功模式」；Vibe Coding 属于「键盘与触控板」内布局。",
        ))
        .child(
            flex_wrap_row(6.0)
                .children(WORK_MODES.iter().map(|wm| meta_pill(p, wm.label, p.well, p.text2))),
        );

    SettingsCard::new(p, state, &st, &cmd)
        .cmd_toggle(
            "general.launch_login",
            "set-launch-login",
            "登录时打开",
            None,
            state.launch_at_login,
            "service.set_launch_at_login",
            |s| &mut s.launch_at_login,
        )
        .cmd_toggle(
            "general.auto_start",
            "set-auto-start",
            "启动后自动运行服务",
            None,
            state.auto_start_service,
            "service.set_auto_start",
            |s| &mut s.auto_start_service,
        )
        .item(
            "general.appearance",
            row_bar(11.0, 12.0, true)
                .child(row_title(p, "外观模式"))
                .child(div().w(px(230.0)).child(enum_segment_bar(
                    p,
                    AppearanceMode::ALL.into_iter().map(|mode| {
                        SegmentItem::new(format!("app-mode-{}", mode.label()), mode.label(), mode)
                    }),
                    state.appearance_mode,
                    true,
                    move |m, _, cx| {
                        st_mode.update(cx, |s, cx| {
                            s.appearance_mode = m;
                            s.sync_config_fields();
                            cx.notify();
                        });
                    },
                ))),
        )
        .item("general.accent", accent_row)
        .toggle_item(
            "general.reduced_motion",
            "set-reduce-motion",
            "减弱动态效果",
            Some("减少位移与弹性动效，保留状态反馈"),
            state.reduced_motion,
            move |_, cx| {
                st_motion.update(cx, |s, cx| {
                    s.reduced_motion = !s.reduced_motion;
                    s.sync_config_fields();
                    cx.notify();
                });
            },
        )
        .item("general.default_work_mode", work_mode_card)
        .item("general.updates", updates_row)
        .item(
            "general.about_download",
            info_row(
                p,
                11.5,
                10.0,
                true,
                "下载手机或平板客户端",
                "提供官方公开下载二维码与离线安装指引，与配对码分离",
                secondary_button("gen-open-download", p, "打开下载指引", state.reduced_motion)
                    .on_click(move |_, _w, cx| {
                        st_dl.update(cx, |s, cx| {
                            s.add_device_tab = AddDeviceTab::Download;
                            s.nav_mode = NavMode::Add;
                            cx.notify();
                        });
                    }),
            ),
        )
        .into_any()
}

fn render_connection_section(
    p: &Palette,
    state: &AppState,
    st: Entity<AppState>,
    cmd: BackendCommandCallback,
    lan_trust_persist_failed: Rc<Cell<bool>>,
) -> gpui::AnyElement {
    let st_add = st.clone();
    let addr = if state.lan_local_ip.is_empty() {
        format!("—:{}", state.lan_tcp_port)
    } else {
        format!("{}:{}", state.lan_local_ip, state.lan_tcp_port)
    };

    let cards = SettingsCard::new(p, state, &st, &cmd)
        .cmd_toggle(
            "connection.auto_plug",
            "set-auto-plug",
            "插入设备时自动连接",
            Some("可在单个设备右键菜单中改为「仅手动连接」"),
            state.auto_connect_on_plug,
            "service.set_auto_connect_on_plug",
            |s| &mut s.auto_connect_on_plug,
        )
        .cmd_toggle_custom(
            "connection.lan_enabled",
            "set-lan-enabled",
            "局域网无线连接",
            Some("同设备接入 USB 时自动有线优先"),
            state.lan_enabled,
            "lan.set_enabled",
            |s| &mut s.lan_enabled,
            "enabled",
            Some(|s| s.lan_running = s.lan_enabled),
        )
        .item(
            "connection.lan_listen",
            info_row(
                p,
                11.5,
                12.0,
                true,
                "监听端口与地址",
                state.lan_bonjour_status.clone(),
                flex_row(8.0)
                    .child(
                        mono_plain_style(12.0, p.text2)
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
        )
        .item(
            "connection.lan_pairing",
            {
                let persist_failed = lan_trust_persist_failed.get();
                let show_clear =
                    should_show_clear_lan_trusted_button(state.lan_trusted_count, persist_failed);
                let pairing_detail = if persist_failed {
                    format!("已信任 {} 台无线设备（写入磁盘失败，请重试）", state.lan_trusted_count)
                } else {
                    format!("已信任 {} 台无线设备", state.lan_trusted_count)
                };
                let clear_label = if persist_failed {
                    "重试清空信任"
                } else {
                    "清空信任"
                };
                info_row(
                    p,
                    11.5,
                    10.0,
                    true,
                    "局域网配对",
                    pairing_detail,
                    flex_row(8.0)
                        .when(show_clear, |row| {
                            let cmd_clear = Rc::clone(&cmd);
                            let st_clear = st.clone();
                            let persist_flag = Rc::clone(&lan_trust_persist_failed);
                            row.child(
                                secondary_button(
                                    "net-clear-trusted",
                                    p,
                                    clear_label,
                                    state.reduced_motion,
                                )
                                .on_click(move |_, _w, cx| {
                                    let ok = cmd_clear("lan.clear_trusted", "{}");
                                    let persist_flag = Rc::clone(&persist_flag);
                                    st_clear.update(cx, |s, cx| {
                                        apply_clear_lan_trusted_result(s, &persist_flag, ok);
                                        cx.notify();
                                    });
                                }),
                            )
                        })
                        .child(
                            primary_button("net-open-qr", p, "扫码配对", state.reduced_motion)
                                .on_click(move |_, _w, cx| {
                                    st_add.update(cx, |s, cx| {
                                        s.add_device_tab = AddDeviceTab::Pairing;
                                        s.nav_mode = NavMode::Add;
                                        cx.notify();
                                    });
                                }),
                        ),
                )
            },
        );

    if state.host_platform == "windows" {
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
        let fixing = state.lan_firewall_fixing;
        let (badge_tone, badge_label) = if fixing {
            (Tone::Accent, "修复中…")
        } else if state.lan_firewall_public_missing {
            (Tone::Warning, "需修复")
        } else {
            (Tone::Positive, "已放行")
        };
        let cmd_fw = Rc::clone(&cmd);
        return cards
            .item(
                "connection.firewall",
                row_bar(11.5, 10.0, true)
                    .child(
                        min_col_gap(2.0)
                            .child(
                                flex_row(8.0)
                                    .child(row_title(p, "Windows 防火墙规则"))
                                    .child(status_badge(p, badge_tone, badge_label)),
                            )
                            .child(row_sub(p, firewall_detail)),
                    )
                    .child(
                        secondary_button(
                            "win-fix-firewall",
                            p,
                            if fixing {
                                "修复中…"
                            } else {
                                "修复防火墙"
                            },
                            state.reduced_motion,
                        )
                        .when(!fixing, |button| {
                            button.on_click(move |_, _w, _| { cmd_fw("lan.fix_firewall", "{}"); })
                        })
                        .opacity(if fixing { 0.6 } else { 1.0 }),
                    ),
            )
            .into_any();
    }

    let needs_persist_retry = should_show_usb_net_persist_retry(
        state.usb_net_installed,
        state.usb_net_config_persisted,
    );
    let cmd_rndis = Rc::clone(&cmd);
    let cmd_inst = Rc::clone(&cmd);
    let cmd_uninst = Rc::clone(&cmd);
    let cmd_reconn = Rc::clone(&cmd);
    let cmd_retry = Rc::clone(&cmd);
    let cmd_route = Rc::clone(&cmd);
    let usb_net_persist_error = usb_net_persist_error_message(&state.usb_net_config_persist_error);
    cards
        .item(
            "connection.usb_net",
            div()
                .px(px(16.0))
                .py(px(11.5))
                .flex()
                .flex_col()
                .gap(px(10.0))
                .child(
                    flex_between(8.0, false)
                        .child(
                            div()
                                .min_w_0()
                                .flex()
                                .items_center()
                                .flex_wrap()
                                .gap(px(8.0))
                                .child(row_title(p, "内置 USB 网络共享（DeskMateUsbNetHelper）"))
                                .child(status_badge(
                                    p,
                                    if needs_persist_retry {
                                        Tone::Warning
                                    } else if state.usb_net_installed && state.usb_net_enabled {
                                        Tone::Positive
                                    } else {
                                        Tone::Neutral
                                    },
                                    if !state.usb_net_installed {
                                        "未安装"
                                    } else if needs_persist_retry {
                                        "配置未保存"
                                    } else if state.usb_net_enabled {
                                        "后台就绪"
                                    } else {
                                        "已暂停"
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
                            .on_click({
                                let handler = flag_toggle_handler(
                                    st.clone(),
                                    cmd_rndis,
                                    "usb_net.set_enabled",
                                    "enabled",
                                    |s| &mut s.usb_net_enabled,
                                    None,
                                );
                                move |_, w, cx| handler(w, cx)
                            }),
                        ),
                )
                .when(needs_persist_retry, |el| {
                    el.child(
                        div()
                            .px(px(10.0))
                            .py(px(8.0))
                            .rounded(Radii::TILE)
                            .bg(p.warning_soft)
                            .border_1()
                            .border_color(p.warning_border)
                            .child(
                                flex_between(8.0, true)
                                    .child(
                                        flex_row(6.0)
                                            .flex_1()
                                            .min_w_0()
                                            .child(glyph("warning", px(13.0), p.warning))
                                            .child(
                                                txt_plain_style(11.5, p.text2)
                                                    .min_w_0()
                                                    .child(usb_net_persist_error),
                                            ),
                                    )
                                    .child(
                                        secondary_button(
                                            "usbnet-retry-persist",
                                            p,
                                            "重试保存",
                                            state.reduced_motion,
                                        )
                                        .flex_shrink_0()
                                        .on_click(move |_, _, _| {
                                            cmd_retry("usb_net.retry_persist", "{}");
                                        }),
                                    ),
                            ),
                    )
                })
                .child(
                    flex_between(8.0, true)
                        .child(
                            flex_row(6.0)
                                .child(if state.usb_net_installed {
                                    secondary_button(
                                        "usbnet-uninstall",
                                        p,
                                        "卸载",
                                        state.reduced_motion,
                                    )
                                    .on_click(move |_, _, _| { cmd_uninst("usb_net.uninstall", "{}"); })
                                } else {
                                    primary_button(
                                        "usbnet-install",
                                        p,
                                        "安装",
                                        state.reduced_motion,
                                    )
                                    .on_click(move |_, _, _| { cmd_inst("usb_net.install", "{}"); })
                                })
                                .child(
                                    secondary_button(
                                        "usbnet-reconnect",
                                        p,
                                        "重连",
                                        state.reduced_motion,
                                    )
                                    .on_click(
                                        move |_, _, _| {
                                            cmd_reconn("usb_net.reconnect", "{}");
                                        },
                                    ),
                                ),
                        )
                        .child(div().w(px(210.0)).child(enum_segment_bar(
                            p,
                            UsbNetRoutingMode::ALL.into_iter().map(|rm| {
                                SegmentItem::new(
                                    format!("usbnet-mode-{}", rm.label()),
                                    rm.label(),
                                    rm,
                                )
                            }),
                            state.usb_net_routing_mode,
                            true,
                            move |m, _, _| {
                                cmd_route(
                                    "usb_net.set_routing_mode",
                                    &format!(r#"{{"mode":"{}"}}"#, m.host_id()),
                                );
                            },
                        ))),
                ),
        )
        .into_any()
}

fn render_display_section(
    p: &Palette,
    state: &AppState,
    st: Entity<AppState>,
    cmd: BackendCommandCallback,
) -> gpui::AnyElement {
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
    let st_idle = st.clone();
    let st_custom = st.clone();
    let cmd_idle = Rc::clone(&cmd);
    let cmd_custom_apply = Rc::clone(&cmd);
    let st_idle_apply = st.clone();

    let st_battery = st.clone();
    let custom_val = state.custom_idle_fps_draft.clamp(1, 120);
    let idle_fps_row = div()
        .px(px(16.0))
        .py(px(12.0))
        .flex()
        .flex_col()
        .gap(px(9.0))
        .child(
            flex_between(0.0, false)
                .child(row_title(p, "屏幕不活跃刷新率"))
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
            txt_plain_style(11.0, p.text3)
                .child("自动：1s→30 / 5s→10 / 30s→2 FPS，活动立即恢复；不改变系统显示器刷新率"),
        )
        .child({
            let mut items = vec![
                SegmentItem::new("idle-auto", "自动", IdleFrameRatePolicy::Auto),
                SegmentItem::new("idle-off", "关闭", IdleFrameRatePolicy::Off),
            ];
            items.extend(IdleFrameRatePolicy::PRESETS.into_iter().map(|fps| {
                SegmentItem::new(
                    format!("idle-{fps}"),
                    format!("{fps}"),
                    IdleFrameRatePolicy::Fixed(fps),
                )
            }));
            items.push(SegmentItem::new(
                "idle-follow",
                "跟随",
                IdleFrameRatePolicy::MatchTarget,
            ));
            enum_segment_bar(p, items, cur_policy, true, move |pol, _, cx| {
                match pol {
                    IdleFrameRatePolicy::Auto => cmd_idle(
                        "capture.set_idle_fps_policy",
                        r#"{"mode":"auto","enabled":true,"idle_fps":-2}"#,
                    ),
                    IdleFrameRatePolicy::Off => cmd_idle(
                        "display.set_idle_fps_policy",
                        r#"{"enabled":false,"idle_fps":0,"active_fps":60}"#,
                    ),
                    IdleFrameRatePolicy::Fixed(fps) => cmd_idle(
                        "display.set_idle_fps_policy",
                        &format!(r#"{{"enabled":true,"idle_fps":{fps},"active_fps":60}}"#),
                    ),
                    IdleFrameRatePolicy::MatchTarget => cmd_idle(
                        "display.set_idle_fps_policy",
                        r#"{"enabled":true,"idle_fps":-1,"active_fps":60}"#,
                    ),
                };
                st_idle.update(cx, |st, cx| {
                    st.idle_fps_policy = pol;
                    st.sync_config_fields();
                    cx.notify();
                });
            })
        })
        .child(
            flex_between(8.0, true)
                .pt(px(2.0))
                .child(
                    txt_plain_style(11.5, p.text2)
                        .child("自定义不活跃帧率（1–120 FPS）"),
                )
                .child(
                    flex_row(6.0)
                        .child(secondary_button("idle-custom-dec", p, "−", true).on_click(
                            move |_, _, cx| {
                                st_custom.update(cx, |s, cx| {
                                    s.custom_idle_fps_draft =
                                        s.custom_idle_fps_draft.saturating_sub(5).max(1);
                                    cx.notify();
                                });
                            },
                        ))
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
                        .child({
                            let st_inc = st.clone();
                            secondary_button("idle-custom-inc", p, "+", true).on_click(
                                move |_, _, cx| {
                                    st_inc.update(cx, |s, cx| {
                                        s.custom_idle_fps_draft =
                                            (s.custom_idle_fps_draft + 5).min(120);
                                        cx.notify();
                                    });
                                },
                            )
                        })
                        .child(
                            primary_button("idle-custom-apply", p, "应用", state.reduced_motion)
                                .on_click(move |_, _, cx| {
                                    let fps =
                                        st_idle_apply.read(cx).custom_idle_fps_draft.clamp(1, 120);
                                    cmd_custom_apply(
                                        "display.set_idle_fps_policy",
                                        &format!(
                                            r#"{{"enabled":true,"idle_fps":{fps},"active_fps":60}}"#
                                        ),
                                    );
                                    st_idle_apply.update(cx, |s, cx| {
                                        s.idle_fps_policy = IdleFrameRatePolicy::Fixed(fps);
                                        s.toast_message =
                                            Some(format!("已应用自定义不活跃帧率 {fps} FPS"));
                                        cx.notify();
                                    });
                                }),
                        ),
                ),
        );

    let power_thermal_row = div()
        .flex()
        .flex_col()
        .child(
            row_bar(11.5, 8.0, true)
                .child(info_col(
                    p,
                    "电量与热压力状态",
                    "仅显示真实系统传感器读数，未上报时显示「未知」",
                ))
                .child(
                    flex_row(6.0)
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
                                deskmate_app::ThermalPressure::Critical => Tone::Danger,
                                deskmate_app::ThermalPressure::Serious => Tone::Warning,
                                deskmate_app::ThermalPressure::Nominal
                                | deskmate_app::ThermalPressure::Fair => Tone::Positive,
                                deskmate_app::ThermalPressure::Unknown => Tone::Neutral,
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
        ));

    let mut card = SettingsCard::new(p, state, &st, &cmd)
        .cmd_toggle(
            "display.auto_virtual",
            "set-auto-virtual",
            "自动匹配生成虚拟屏",
            None,
            state.auto_virtual_display,
            "display.set_auto_virtual",
            |s| &mut s.auto_virtual_display,
        )
        .item(
            "display.default_position",
            row_bar(11.0, 10.0, true)
                .child(row_title(p, "默认排列方位"))
                .child(div().w(px(240.0)).child(enum_segment_bar(
                    p,
                    DisplayPosition::ALL.into_iter().map(|pos| {
                        SegmentItem::new(
                            format!("def-pos-{}", pos.short_label()),
                            pos.short_label(),
                            pos,
                        )
                    }),
                    state.default_position,
                    true,
                    {
                        let cmd_pos = Rc::clone(&cmd);
                        let st_pos = st.clone();
                        move |v, _, cx| {
                            cmd_pos(
                                "display.set_default_position",
                                &format!(r#"{{"position":"{}"}}"#, v.host_id()),
                            );
                            st_pos.update(cx, |s, cx| {
                                s.default_position = v;
                                cx.notify();
                            });
                        }
                    },
                ))),
        )
        .cmd_toggle(
            "display.snapback",
            "set-snapback",
            "拔插窗口记忆归位",
            None,
            state.window_snapback_enabled,
            "display.set_window_snapback",
            |s| &mut s.window_snapback_enabled,
        )
        .cmd_toggle(
            "display.video_stream",
            "set-video-enabled",
            "画面推流",
            None,
            state.video_enabled,
            "capture.set_video_enabled",
            |s| &mut s.video_enabled,
        )
        .item(
            "display.scale_hint",
            info_row(
                p,
                11.5,
                8.0,
                true,
                "画面缩放与文字清晰度",
                "仅作用于当前选中的扩展虚拟屏（更大文字 / 默认 / 更多空间），与编码画质分开",
                meta_pill(p, "当前设备 · 底部快捷栏可调", p.well, p.text2),
            ),
        )
        .item("display.idle_fps", idle_fps_row)
        .item(
            "display.hdr10",
            info_row(
                p,
                11.5,
                0.0,
                false,
                "10-bit / HDR 硬件编码",
                "按客户端色彩协商自动切换 HEVC Main10",
                status_badge(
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
                ),
            ),
        )
        .item(
            "display.perf_preference",
            div()
                .px(px(16.0))
                .py(px(12.0))
                .flex()
                .flex_col()
                .gap(px(9.0))
                .child(
                    flex_between(8.0, true)
                        .child(info_col(
                            p,
                            "性能偏好预设",
                            perf_preset_description(cur_preset),
                        ))
                        .child(meta_pill(
                            p,
                            cur_preset.label(),
                            p.accent_soft,
                            p.accent_deep,
                        )),
                )
                .child({
                    let cmd_preset = Rc::clone(&cmd);
                    enum_segment_bar(
                        p,
                        PerformancePreferencePreset::ALL.into_iter().map(|preset| {
                            SegmentItem::new(
                                format!(
                                    "perf-preset-{}",
                                    AppState::performance_preset_wire_id(preset)
                                ),
                                preset.label(),
                                preset,
                            )
                        }),
                        cur_preset,
                        true,
                        move |val, _, cx| {
                            let wire = AppState::performance_preset_wire_id(val);
                            cmd_preset("perf.set_preset", &format!(r#"{{"preset":"{wire}"}}"#));
                            st.update(cx, |s, cx| {
                                s.set_global_performance_preset(val);
                                s.toast_message =
                                    Some(format!("已切换性能偏好预设为「{}」", val.label()));
                                cx.notify();
                            });
                        },
                    )
                }),
        )
        .item("display.power_thermal", power_thermal_row);

    if !allocations.is_empty() {
        card = card.item(
            "display.multi_device_scheduler",
            div()
                .px(px(16.0))
                .py(px(12.0))
                .flex()
                .flex_col()
                .gap(px(8.0))
                .child(
                    flex_between(0.0, false)
                        .child(row_title(p, "多设备调度概览"))
                        .child(meta_pill(p, "实时公平分配", p.accent_soft, p.accent_deep)),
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
                            flex_between(8.0, false)
                                .child(
                                    txt_style(12.0, FontWeight::SEMIBOLD, p.text).min_w_0()
                                        .truncate()
                                        .child(dev_name),
                                )
                                .child(
                                    flex_row(6.0)
                                        .child(meta_pill(
                                            p,
                                            tier.short_label(),
                                            p.card,
                                            p.text2,
                                        ))
                                        .child(
                                            mono_txt_style(11.0, FontWeight::SEMIBOLD, p.accent_deep)
                                                .child(quota),
                                        ),
                                ),
                        )
                        .child(
                            txt_plain_style(11.0, p.text3)
                                .child(alloc.allocation_reason),
                        )
                })),
        );
    }

    card.into_any()
}

fn render_input_section(
    p: &Palette,
    state: &AppState,
    st: Entity<AppState>,
    cmd: BackendCommandCallback,
) -> gpui::AnyElement {
    let windows = state.host_platform == "windows"
        || (state.host_platform == "mock" && cfg!(target_os = "windows"));
    let input_share_grants = state.input_share_auth.always_grants_count();
    let gain = state.pointer_speed_gain.clamp(0.5, 2.0);
    let frac = ((gain - 0.5) / 1.5).clamp(0.0, 1.0);
    let slider_w = 148.0_f32;
    let thumb_x = (frac * (slider_w - 16.0)).clamp(0.0, slider_w - 16.0);
    let track_bounds: Rc<std::cell::RefCell<Option<gpui::Bounds<gpui::Pixels>>>> =
        Rc::new(std::cell::RefCell::new(None));
    let tb_paint = Rc::clone(&track_bounds);
    let tb_down = Rc::clone(&track_bounds);
    let st_track = st.clone();
    let cmd_track = Rc::clone(&cmd);

    let gain_step = |delta: f32| {
        let st = st.clone();
        let cmd = Rc::clone(&cmd);
        move |_: &gpui::ClickEvent, _: &mut Window, cx: &mut App| {
            st.update(cx, |s, cx| {
                s.pointer_speed_gain = ((s.pointer_speed_gain + delta) * 20.0).round() / 20.0;
                s.pointer_speed_gain = s.pointer_speed_gain.clamp(0.5, 2.0);
                cmd(
                    "touch.set_pointer_speed_gain",
                    &format!(r#"{{"gain":{:.2}}}"#, s.pointer_speed_gain),
                );
                cx.notify();
            });
        }
    };

    let pointer_row = row_bar(11.5, 8.0, true)
        .child(row_title(p, "指针速度增益"))
        .child(
            flex_row(8.0)
                .child(secondary_button("gain-dec", p, "−", true).on_click(gain_step(-0.05)))
                .child(
                    div()
                        .id("gain-slider-track")
                        .w(px(slider_w))
                        .h(px(22.0))
                        .relative()
                        .cursor_pointer()
                        .on_mouse_down(gpui::MouseButton::Left, move |ev, _, cx| {
                            let Some(b) = *tb_down.borrow() else {
                                return;
                            };
                            let local_x = f32::from(ev.position.x - b.origin.x);
                            let f = (local_x / slider_w).clamp(0.0, 1.0);
                            let stepped = ((0.5 + f * 1.5) * 20.0).round() / 20.0;
                            let val = stepped.clamp(0.5, 2.0);
                            cmd_track(
                                "touch.set_pointer_speed_gain",
                                &format!(r#"{{"gain":{val:.2}}}"#),
                            );
                            st_track.update(cx, |s, cx| {
                                s.pointer_speed_gain = val;
                                cx.notify();
                            });
                        })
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
                .child(secondary_button("gain-inc", p, "+", true).on_click(gain_step(0.05))),
        );

    let touch_mode_card = div()
        .px(px(16.0))
        .py(px(11.5))
        .flex()
        .flex_col()
        .gap(px(8.0))
        .child(
            flex_between(0.0, false)
                .child(row_title(p, "触控模式"))
                .child(meta_pill(p, "全局默认 · 立即生效", p.well, p.text2)),
        )
        .child(enum_segment_bar(
            p,
            TouchInputMode::ALL
                .into_iter()
                .filter(|mode| windows || *mode != TouchInputMode::GameTouch)
                .map(|m| {
                    SegmentItem::new(
                        format!("touch-mode-{}", m.host_id()),
                        m.short_label(windows),
                        m,
                    )
                }),
            state.touch_input_mode,
            true,
            {
                let cmd_tm = Rc::clone(&cmd);
                move |v, _, _| {
                    cmd_tm("touch.set_mode", &format!(r#"{{"mode":"{}"}}"#, v.host_id()));
                }
            },
        ));

    let gesture_card = div()
        .px(px(16.0))
        .py(px(11.5))
        .flex()
        .flex_col()
        .gap(px(8.0))
        .child(flex_between(0.0, false).child(row_title(p, "三指手势与四指调度中心")))
        .child(enum_segment_bar(
            p,
            MultiFingerGestureMode::ALL
                .into_iter()
                .filter(|mode| !windows || *mode != MultiFingerGestureMode::Auto)
                .map(|m| SegmentItem::new(format!("mg-mode-{}", m.host_id()), m.label(), m)),
            state.multi_finger_gesture_mode,
            true,
            {
                let cmd_mg = Rc::clone(&cmd);
                move |v, _, _| {
                    cmd_mg(
                        "touch.set_gesture_mode",
                        &format!(r#"{{"mode":"{}"}}"#, v.host_id()),
                    );
                }
            },
        ));

    SettingsCard::new(p, state, &st, &cmd)
        .cmd_toggle(
            "input.enabled",
            "set-input-enabled",
            "允许输入注入",
            None,
            state.input_enabled,
            "capture.set_input_enabled",
            |s| &mut s.input_enabled,
        )
        .item("input.touch_mode", touch_mode_card)
        .item("input.gestures", gesture_card)
        .item("input.pointer_speed", pointer_row)
        .item(
            "input.keyboard_trackpad",
            text_block_row(
                p,
                11.5,
                "键盘与触控板",
                "用手机或平板操控电脑（有线与无线均可用，原名「无线触控板」）；无视频流，仅在侧栏展示。",
            ),
        )
        .item(
            "input.drawing_tablet",
            text_block_row(
                p,
                11.5,
                "数位板与手写笔",
                "在平板上用笔、在电脑上看画面（原名「数位屏画板」）；修改映射屏不改变系统实际显示排列。",
            ),
        )
        .item(
            "input.input_share_auth",
            info_row(
                p,
                11.5,
                8.0,
                true,
                "键鼠共享与授权",
                "仅在已验证有线 AOA HID 组合开放；独立授权与普通配对隔离，随时可紧急取回本机控制。",
                status_badge(
                    p,
                    if input_share_grants > 0 { Tone::Positive } else { Tone::Neutral },
                    if input_share_grants > 0 { "已授权长期信任" } else { "未授权" },
                ),
            ),
        )
        .into_any()
}

fn render_audio_section(
    p: &Palette,
    state: &AppState,
    st: Entity<AppState>,
    cmd: BackendCommandCallback,
) -> gpui::AnyElement {
    let online_devs: Vec<(String, String, bool)> = state
        .online_devices()
        .into_iter()
        .map(|d| (d.id.clone(), d.name.clone(), d.audio_enabled))
        .collect();
    let active_count = online_devs.iter().filter(|(_, _, en)| *en).count();
    let audio_sub = if online_devs.is_empty() {
        "连接设备后可单独选择音频输出目标".to_string()
    } else {
        format!("已启用 {active_count} / {} 台在线设备", online_devs.len())
    };
    let mic_installed = state.virtual_mic_installed;
    let cmd_mic_drv = Rc::clone(&cmd);

    let mut card = SettingsCard::new(p, state, &st, &cmd).item(
        "audio.output",
        info_row(
            p,
            11.5,
            8.0,
            false,
            "音频输出至副屏",
            audio_sub,
            status_badge(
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
            ),
        ),
    );

    for (dev_id, dev_name, enabled) in online_devs {
        let s_d = st.clone();
        let c_d = Rc::clone(&cmd);
        card = card.push(
            div()
                .px(px(16.0))
                .py(px(10.0))
                .flex()
                .items_center()
                .justify_between()
                .gap(px(10.0))
                .child(
                    txt_style(12.5, FontWeight::MEDIUM, p.text2).flex_1().min_w_0().truncate()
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
                            &format!(r#"{{"device_id":"{dev_id}","enabled":{next}}}"#),
                        );
                        s_d.update(cx, |s, cx| {
                            if let Some(d) = s.devices.iter_mut().find(|d| d.id == dev_id) {
                                d.audio_enabled = next;
                            }
                            cx.notify();
                        });
                    }),
                ),
        );
    }

    card.cmd_toggle_custom(
        "audio.mute_host",
        "set-audio-mute-host",
        "路由时本机静音",
        None,
        state.audio_mute_host,
        "audio.set_mute_host",
        |s| &mut s.audio_mute_host,
        "muted",
        None,
    )
    .item(
        "audio.virtual_mic",
        row_bar(11.5, 8.0, false)
            .child(
                div()
                    .min_w_0()
                    .flex()
                    .items_center()
                    .flex_wrap()
                    .gap(px(8.0))
                    .child(row_title(p, "平板虚拟麦克风"))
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
                let st_mic = st.clone();
                if mic_installed {
                    secondary_button("mic-uninstall", p, "卸载插件", state.reduced_motion)
                } else {
                    primary_button("mic-install", p, "一键安装", state.reduced_motion)
                }
                .on_click(move |_, _w, cx| {
                    cmd_mic_drv(
                        if mic_installed {
                            "audio.uninstall_virtual_mic"
                        } else {
                            "audio.install_virtual_mic"
                        },
                        "{}",
                    );
                    st_mic.update(cx, |s, cx| {
                        s.virtual_mic_installed = !mic_installed;
                        cx.notify();
                    });
                })
            }),
    )
    .cmd_toggle(
        "audio.auto_switch_mic",
        "set-auto-switch-mic",
        "手机收音时自动切换系统默认麦克风",
        Some("结束或断连后自动还原"),
        state.auto_switch_mic,
        "audio.set_auto_switch_mic",
        |s| &mut s.auto_switch_mic,
    )
    .cmd_toggle(
        "audio.clipboard",
        "set-clipboard-sync",
        "跨端剪贴板双向同步",
        Some("纯文本 UTF-8，上限 64 KB"),
        state.clipboard_sync_enabled,
        "clipboard.set_sync_enabled",
        |s| &mut s.clipboard_sync_enabled,
    )
    .into_any()
}

fn render_diagnostics_section(
    p: &Palette,
    state: &AppState,
    st: Entity<AppState>,
    on_toggle_perf: impl Fn(&mut Window, &mut App) + 'static,
    cmd: BackendCommandCallback,
) -> gpui::AnyElement {
    let focused = state.focused_setting_item_id.as_deref();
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
    let logs = state.recent_logs.clone();

    let diag_text = state.build_full_diagnostic_text();

    let top_section = if state.host_platform == "windows" {
        focusable_item(
            p,
            "diag.drivers",
            focused,
            windows_driver_settings(p, state, &cmd),
        )
        .into_any_element()
    } else {
        let cmd_ax_req = Rc::clone(&cmd);
        let cmd_ax_rst = Rc::clone(&cmd);
        let cmd_perm_i = Rc::clone(&cmd);
        focusable_item(
            p,
            "diag.permissions",
            focused,
            div()
                .child(permission_row_with_cmd(
                    p,
                    "屏幕录制权限",
                    state.screen_permission,
                    {
                        let cmd_s = Rc::clone(&cmd);
                        move |_, _| { cmd_s("permission.open", r#"{"screen":true}"#); }
                    },
                ))
                .child(hairline_divider(p))
                .child(
                    row_bar(11.0, 8.0, true)
                        .child(
                            flex_row(8.0)
                                .child(row_title(p, "辅助功能权限"))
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
                            flex_wrap_row(6.0)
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
                                        secondary_button("perm-ax-reset", p, "重置旧授权", true)
                                            .on_click(move |_, _, _| {
                                                cmd_ax_rst(
                                                    "permission.request_accessibility",
                                                    r#"{"reset_stale":true}"#,
                                                );
                                            }),
                                    )
                                })
                                .child(
                                    secondary_button("perm-ax-open", p, "打开设置", true).on_click(
                                        move |_, _, _| {
                                            cmd_perm_i("permission.open", r#"{"screen":false}"#);
                                        },
                                    ),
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

    let mut card = SettingsCard::new(p, state, &st, &cmd);
    if let Some(plan) = recovery_plan {
        let blocker = plan.blocker;
        let c_rec = Rc::clone(&cmd);
        card = card.item(
            "diag.recovery",
            row_bar(12.0, 10.0, true)
                .bg(p.warning_soft)
                .child(
                    div()
                        .flex_1()
                        .min_w_0()
                        .flex()
                        .flex_col()
                        .gap(px(3.0))
                        .child(
                            flex_row(6.0)
                                .child(glyph("warning", px(13.0), p.warning))
                                .child(
                                    txt_style(13.0, FontWeight::SEMIBOLD, p.text)
                                        .child(plan.headline),
                                )
                                .child(meta_pill(
                                    p,
                                    responsibility_side_label(plan.responsible_side),
                                    p.card,
                                    p.warning,
                                ))
                                .child(meta_pill(p, plan.tier.label(), p.card, p.text2)),
                        )
                        .child(
                            txt_plain_style(11.5, p.text2)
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
                        let (cmd_name, args) = recovery_primary_command(blocker);
                        c_rec(cmd_name, args);
                    }),
                ),
        );
    }

    let health_sub = active
        .map(|d| d.name.clone())
        .unwrap_or_else(|| "连接设备后自动检测链路健康度".to_string());
    let fps_text = if active.is_none() {
        "—".to_string()
    } else if active.is_some_and(|d| !is_video_work_mode(d.work_mode)) {
        "无视频模式".to_string()
    } else if summary.has_samples {
        format!("{:.0} FPS", summary.latest_fps)
    } else {
        "暂无数据".to_string()
    };
    let health_row = div()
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
                            min_col_gap(2.0)
                                .child(
                                    txt_style(13.5, FontWeight::SEMIBOLD, p.text)
                                        .child(stability.consumer_headline()),
                                )
                                .child(
                                    txt_plain_style(11.5, p.text3).min_w_0().truncate()
                                        .child(health_sub),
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
                            fps_text,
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
                            if active.is_some() && summary.latest_rtt_ms_opt.is_some() {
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
                                format!("{:.1}%", (100.0 - summary.latest_loss_pct).max(0.0))
                            } else {
                                "—".to_string()
                            },
                            "传输平稳",
                        )),
                ),
        );

    let st_copy = st.clone();
    let st_gen_rep = st.clone();
    let st_copy_rep = st.clone();
    let st_export_rep = st.clone();
    let st_clear_rep = st;

    let mut report_card = div()
        .px(px(16.0))
        .py(px(12.0))
        .flex()
        .flex_col()
        .gap(px(10.0))
        .child(
            flex_between(8.0, true)
                .child(info_col(
                    p,
                    "脱敏问题报告",
                    "预览与导出内容完全一致，自动剔除设备名、IP、PIN、路径与日志原文，绝不自动上传",
                ))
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
                    let preview_for_copy = report_preview.clone().unwrap_or_default();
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
                                s.toast_message = Some("已复制脱敏报告".to_string());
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
                                s.toast_message = match s.export_current_redacted_report() {
                                    Ok(path) => {
                                        Some(format!("已导出脱敏报告至 {}", path.display()))
                                    }
                                    Err(err) => Some(err),
                                };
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
        );

    if let Some(preview_text) = report_preview {
        report_card = report_card.child(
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
                    mono_plain_style(10.5, p.text2).w_full()
                        .child(preview_text),
                ),
        );
    }

    card = card
        .push(top_section)
        .item("diag.health", health_row)
        .item(
            "diag.perf_window",
            div()
                .px(px(16.0))
                .py(px(12.0))
                .flex()
                .flex_wrap()
                .items_center()
                .gap(px(10.0))
                .child(
                    secondary_button("diag-copy-btn", p, "复制完整诊断信息", state.reduced_motion)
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
        );

    if !logs.is_empty() {
        let log_count = logs.len();
        card = card.push(
            div()
                .px(px(16.0))
                .py(px(12.0))
                .flex()
                .flex_col()
                .gap(px(8.0))
                .child(
                    flex_between(8.0, false)
                        .child(
                            txt_style(12.0, FontWeight::MEDIUM, p.text2)
                                .child("完整诊断日志"),
                        )
                        .child(
                            mono_txt_style(11.0, FontWeight::MEDIUM, p.text3)
                                .child(format!("{log_count} 条")),
                        ),
                )
                .child(
                    div()
                        .id("diag-logs-scroll")
                        .w_full()
                        .max_h(px(140.0))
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
                        .flex()
                        .flex_col()
                        .gap(px(3.0))
                        .children(logs.into_iter().map(|line| {
                            mono_plain_style(10.0, p.text2).child(line)
                        })),
                ),
        );
    }

    card = card.item("diag.report", report_card);

    card.into_any()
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
            .on_click(move |_, _, _| { commands(command, "{}"); })
    };
    let row = |title: &'static str, detail: String, buttons: gpui::Div| {
        row_bar(11.0, 8.0, true)
            .child(
                min_col_gap(3.0)
                    .child(row_title(p, title))
                    .when(!detail.is_empty(), |col| col.child(row_sub(p, detail))),
            )
            .child(buttons)
    };
    let buttons = || flex_wrap_row(6.0);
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
    row_bar(11.0, 8.0, true)
        .child(
            flex_row(8.0)
                .child(row_title(p, title))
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
            flex_row(5.0)
                .child(glyph(icon, px(12.0), p.accent_deep))
                .child(
                    txt_style(11.5, FontWeight::MEDIUM, p.text3).min_w_0().truncate()
                        .child(title),
                ),
        )
        .child(
            mono_txt_style(16.0, FontWeight::BOLD, p.text).min_w_0().truncate()
                .child(value),
        )
        .child(
            txt_plain_style(11.0, p.text2)
                .child(subtitle),
        )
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

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn clear_lan_trusted_failure_keeps_retry_visible_and_preserves_count() {
        let mut state = AppState::new_demo(vec![]);
        state.lan_trusted_count = 3;
        let persist_failed = Cell::new(false);

        apply_clear_lan_trusted_result(&mut state, &persist_failed, false);
        assert!(persist_failed.get());
        assert_eq!(state.lan_trusted_count, 3);
        assert_eq!(
            state.toast_message.as_deref(),
            Some(LAN_CLEAR_TRUSTED_PERSIST_FAILED_TOAST)
        );
        // Even if a subsequent backend snapshot reports 0 in-memory trusted devices,
        // the retry button must remain visible until persistence succeeds.
        assert!(should_show_clear_lan_trusted_button(0, persist_failed.get()));

        apply_clear_lan_trusted_result(&mut state, &persist_failed, true);
        assert!(!persist_failed.get());
        assert_eq!(state.lan_trusted_count, 0);
        assert_eq!(
            state.toast_message.as_deref(),
            Some(LAN_CLEAR_TRUSTED_SUCCESS_TOAST)
        );
        assert!(!should_show_clear_lan_trusted_button(0, persist_failed.get()));
    }

    #[test]
    fn usb_net_persist_retry_visibility_and_error_formatting() {
        assert!(!should_show_usb_net_persist_retry(false, true));
        assert!(!should_show_usb_net_persist_retry(false, false));
        assert!(!should_show_usb_net_persist_retry(true, true));
        assert!(should_show_usb_net_persist_retry(true, false));

        assert_eq!(
            usb_net_persist_error_message(""),
            USB_NET_CONFIG_PERSIST_FAILED_FALLBACK
        );
        assert_eq!(
            usb_net_persist_error_message("   "),
            USB_NET_CONFIG_PERSIST_FAILED_FALLBACK
        );
        assert_eq!(
            usb_net_persist_error_message("EACCES"),
            "配置已在当前会话生效，但写入磁盘失败（重启后台服务后将恢复旧配置）：EACCES"
        );
        let already_wrapped = "配置已在当前会话生效，但写入磁盘失败（重启后台服务后将恢复旧配置）：Is a directory";
        assert_eq!(
            usb_net_persist_error_message(already_wrapped),
            already_wrapped
        );
    }
}
