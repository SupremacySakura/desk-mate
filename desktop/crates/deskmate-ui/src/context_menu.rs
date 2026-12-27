use crate::main_window::BackendCommandCallback;
use deskmate_app::snapshot::SnapshotPhysicalDisplay;
use deskmate_app::{
    is_video_work_mode, work_mode_descriptor, AppState, CapabilityState, DeviceCard,
    DevicePriorityTier, DisplayPosition, DisplayScalePreset, FeatureKind, FocusReleaseReason,
    PerformancePreferencePreset, PreferenceSource, WORK_MODE_ORDER,
};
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

/// Checks whether a work mode can be selected honestly for `device` given current capabilities.
/// Returns `Ok(())` when selectable, or `Err(reason)` when honestly disabled.
pub fn mode_availability(
    state: &AppState,
    device: &DeviceCard,
    physical_displays: Option<&[SnapshotPhysicalDisplay]>,
    mode: i32,
) -> Result<(), &'static str> {
    match mode {
        1 => Ok(()),
        2 => Ok(()),
        3 => {
            if physical_displays.is_some_and(|d| d.is_empty()) {
                Err("未检测到物理主屏")
            } else {
                Ok(())
            }
        }
        4 => {
            if physical_displays.is_some_and(|d| d.is_empty()) {
                Err("未检测到映射屏")
            } else {
                Ok(())
            }
        }
        5 => {
            if let Some(assess) = state.capability_of(&device.id, FeatureKind::WorkModeInputShare) {
                if assess.state == CapabilityState::Ready {
                    return Ok(());
                }
                return Err(match assess.state {
                    CapabilityState::NeedsPermission => "需独立授权",
                    CapabilityState::NeedsComponentOrTransport => "需有线 AOA 链路",
                    CapabilityState::Unsupported => "当前组合不支持",
                    CapabilityState::PendingCheck => "需先完成有线 HID 验证",
                    CapabilityState::Ready => "可用",
                });
            }
            if device.aoa_hid_verified && device.transport_kind == "usb_aoa" {
                Ok(())
            } else {
                Err("需先完成有线 HID 验证")
            }
        }
        _ => Err("不支持的模式"),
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
        h += 22.0 + 34.0 * WORK_MODE_ORDER.len() as f32; // unified 5 work modes
        if device.work_mode == 5 {
            h += 34.0; // emergency stop control
        }
        match (physical_displays, display_source_title(device)) {
            (Some(displays), Some(_)) if !displays.is_empty() => {
                h += 20.0 + 32.0 * (displays.len() + 1) as f32;
            }
            (Some(_), Some(_)) => {}
            _ if is_video_work_mode(device.work_mode) => h += 54.0, // 排列方位 segmented
            _ => {}
        }
        if device.available_transports.len() > 1 {
            h += 54.0; // 连接方式 segmented
        }
        h += 54.0; // 音频 segmented
        h += 54.0; // 调度优先级 segmented (T35)
        h += 80.0; // 性能偏好（单设备） segmented (T25/T20)
        if device.hi_dpi_capable && device.work_mode == 1 {
            h += 54.0; // 画面缩放 segmented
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

/// Unified segmented right-click device context menu (`260px`), strictly targeting `device`
/// and invoking the exact same targeted backend commands as the bottom quick control bar.
pub fn render_device_context_menu(
    p: &Palette,
    state: &AppState,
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
    let trailing_metric = if online && !is_video_work_mode(device.work_mode) {
        "无视频".to_string()
    } else {
        device.latency_pill_label()
    };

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
    let cmd_stop_share = Rc::clone(&on_exec_command);

    div()
        .id("oink-device-context-menu")
        .w(px(260.0))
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
                .min_w_0()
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
                        .min_w_0()
                        .text_size(px(12.5))
                        .font_weight(FontWeight::SEMIBOLD)
                        .text_color(p.text)
                        .truncate()
                        .child(device.name.clone()),
                )
                .when(online, |h| {
                    h.child(
                        div()
                            .flex_shrink_0()
                            .px(px(6.0))
                            .py(px(2.0))
                            .rounded(Radii::PILL)
                            .bg(p.accent_soft)
                            .font_family(mono_font_family())
                            .text_size(px(10.0))
                            .font_weight(FontWeight::SEMIBOLD)
                            .text_color(p.accent_deep)
                            .whitespace_nowrap()
                            .child(trailing_metric),
                    )
                }),
        )
        .child(div().w_full().h(px(1.0)).my(px(2.0)).bg(p.line))
        // Online controls: exact unified 5 work modes (capability-gated)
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
            let pending_mode = device.pending_work_mode;
            let cur_pos = device.preferred_position.unwrap_or(DisplayPosition::Right);
            let cur_audio = device.audio_enabled;
            let cur_scale = device.scale_preset;
            let source_title = physical_displays.and(display_source_title(device));
            let is_input_share_active =
                state.input_focus.active_remote_device() == Some(device.id.as_str());

            menu.child(
                div()
                    .px(px(6.0))
                    .py(px(4.0))
                    .flex()
                    .flex_col()
                    .gap(px(2.0))
                    .child(
                        div()
                            .px(px(4.0))
                            .pb(px(2.0))
                            .text_size(px(10.5))
                            .font_weight(FontWeight::MEDIUM)
                            .text_color(p.text3)
                            .child("工作模式"),
                    )
                    .children(WORK_MODE_ORDER.into_iter().filter_map(|m| {
                        let desc = work_mode_descriptor(m)?;
                        let avail = mode_availability(state, device, physical_displays, m);
                        let is_enabled = avail.is_ok();
                        let disabled_reason = avail.err();
                        let active = cur_mode == m;
                        let is_pending = pending_mode == Some(m);
                        let st = st_mode.clone();
                        let id = id_mode.clone();
                        let c = Rc::clone(&cmd_mode);
                        let row_hover = p.hover;
                        let row_fg = if !is_enabled {
                            p.text3
                        } else if active {
                            p.accent_deep
                        } else {
                            p.text
                        };

                        Some(
                            div()
                                .id(SharedString::from(format!("ctx-mode-{m}")))
                                .w_full()
                                .min_w_0()
                                .px(px(8.0))
                                .py(px(5.5))
                                .rounded(px(8.0))
                                .bg(if active {
                                    p.accent_soft
                                } else {
                                    gpui::transparent_black()
                                })
                                .opacity(if is_enabled { 1.0 } else { 0.62 })
                                .flex()
                                .items_center()
                                .gap(px(8.0))
                                .when(is_enabled, |d| {
                                    d.cursor_pointer()
                                        .hover(move |s| s.bg(if active { p.accent_soft } else { row_hover }))
                                        .on_mouse_down(MouseButton::Left, move |_, _w, cx| {
                                            cx.stop_propagation();
                                            if let Some(lid) = link_id {
                                                c(
                                                    "session.set_work_mode",
                                                    &format!(r#"{{"link_id":{lid},"mode":{m}}}"#),
                                                );
                                            }
                                            st.update(cx, |s, cx| {
                                                s.begin_mode_switch(&id, m);
                                                if s.is_mock_demo_mode() {
                                                    if let Some(d) =
                                                        s.devices.iter_mut().find(|d| d.id == id)
                                                    {
                                                        d.work_mode = m;
                                                        d.last_confirmed_work_mode = m;
                                                        d.pending_work_mode = None;
                                                        d.in_flight_status = None;
                                                    }
                                                }
                                                s.context_menu_device_id = None;
                                                cx.notify();
                                            });
                                        })
                                })
                                .child(glyph(desc.icon_name, px(13.0), row_fg))
                                .child(
                                    div()
                                        .flex_1()
                                        .min_w_0()
                                        .flex()
                                        .flex_col()
                                        .gap(px(1.0))
                                        .child(
                                            div()
                                                .min_w_0()
                                                .truncate()
                                                .text_size(px(12.0))
                                                .font_weight(if active {
                                                    FontWeight::SEMIBOLD
                                                } else {
                                                    FontWeight::MEDIUM
                                                })
                                                .text_color(row_fg)
                                                .child(desc.label),
                                        )
                                        .when_some(disabled_reason, |col, reason| {
                                            col.child(
                                                div()
                                                    .min_w_0()
                                                    .truncate()
                                                    .text_size(px(10.0))
                                                    .text_color(p.text3)
                                                    .child(reason),
                                            )
                                        }),
                                )
                                .when(is_pending, |r| {
                                    r.child(
                                        div()
                                            .flex_shrink_0()
                                            .text_size(px(10.0))
                                            .text_color(p.accent_deep)
                                            .child("切换中…"),
                                    )
                                })
                                .when(active && !is_pending, |r| {
                                    r.child(glyph("check", px(12.0), p.accent_deep))
                                }),
                        )
                    })),
            )
            // Emergency stop always reachable inside menu when device is in InputShare mode
            .when(cur_mode == 5 || is_input_share_active, |menu| {
                let st_stop = state_entity.clone();
                let id_stop = dev_id.clone();
                let c_stop = Rc::clone(&cmd_stop_share);
                menu.child(menu_action_row(
                    p,
                    "ctx-stop-input-share",
                    "warning",
                    "停止控制并取回本机",
                    p.danger,
                    move |_, cx| {
                        c_stop(
                            "input_share.stop",
                            &format!(r#"{{"device_id":"{id_stop}"}}"#),
                        );
                        st_stop.update(cx, |s, cx| {
                            let _ = s
                                .input_focus
                                .reclaim_local_emergency(FocusReleaseReason::EmergencyReclaim);
                            s.toast_message = Some("已停止远程键鼠控制，本机输入已取回".to_string());
                            s.context_menu_device_id = None;
                            cx.notify();
                        });
                    },
                ))
            })
            .when(source_title.is_none() && is_video_work_mode(cur_mode), |menu| {
                menu.child(seg_section(
                    p,
                    "排列方位",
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
                                        if s.is_mock_demo_mode() {
                                            if let Some(d) =
                                                s.devices.iter_mut().find(|d| d.id == id)
                                            {
                                                d.preferred_position = Some(pos);
                                            }
                                        } else {
                                            s.toast_message = Some(format!(
                                                "正在调整设备方位为「{}」...",
                                                pos.short_label()
                                            ));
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
                            let from_kind = device.transport_kind.clone();
                            let mode_for_tx = device.work_mode;
                            let kind = opt.kind.clone();
                            let (canonical_label, impact_summary) =
                                AppState::plan_transport_switch_hint(
                                    &from_kind,
                                    &kind,
                                    mode_for_tx,
                                );
                            let label = if opt.label.is_empty() {
                                canonical_label.to_string()
                            } else {
                                opt.label.clone()
                            };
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
                                        if s.is_mock_demo_mode() {
                                            if let Some(d) =
                                                s.devices.iter_mut().find(|d| d.id == id)
                                            {
                                                d.transport_kind = kind.clone();
                                                for o in &mut d.available_transports {
                                                    o.active = o.kind == kind;
                                                }
                                            }
                                        }
                                        s.toast_message = Some(format!(
                                            "正在切换为「{canonical_label}」：{impact_summary}"
                                        ));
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
                "音频输出",
                vec![
                    seg_pill(p, "ctx-audio-local", "本机", !cur_audio, {
                        let st = st_audio.clone();
                        let id = id_audio.clone();
                        let c = Rc::clone(&cmd_audio);
                        move |_, cx| {
                            c(
                                "audio.set_device_enabled",
                                &format!(r#"{{"device_id":"{id}","enabled":false}}"#),
                            );
                            st.update(cx, |s, cx| {
                                if s.is_mock_demo_mode() {
                                    if let Some(d) = s.devices.iter_mut().find(|d| d.id == id) {
                                        d.audio_enabled = false;
                                    }
                                } else {
                                    s.toast_message = Some("正在切换音频至本机...".to_string());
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
                            if s.is_mock_demo_mode() {
                                if let Some(d) = s.devices.iter_mut().find(|d| d.id == id_audio) {
                                    d.audio_enabled = true;
                                }
                            } else {
                                s.toast_message = Some("正在切换音频至副屏...".to_string());
                            }
                            s.context_menu_device_id = None;
                            cx.notify();
                        });
                    }),
                ],
            ))
            // T35: Per-device scheduling priority tier
            .child({
                let cur_tier = state.device_priority_tier(&device.id);
                let st_prio = state_entity.clone();
                let id_prio = dev_id.clone();
                let cmd_prio = Rc::clone(&on_exec_command);
                seg_section(
                    p,
                    "调度优先级",
                    [
                        (DevicePriorityTier::Auto, "自动"),
                        (DevicePriorityTier::Prioritized, "优先"),
                        (DevicePriorityTier::Background, "后台"),
                    ]
                    .into_iter()
                    .map(|(tier, label)| {
                        let st = st_prio.clone();
                        let id = id_prio.clone();
                        let c = Rc::clone(&cmd_prio);
                        let wire = AppState::priority_tier_wire_id(tier);
                        let lid_json = link_id
                            .map(|v| v.to_string())
                            .unwrap_or_else(|| "null".to_string());
                        seg_pill(
                            p,
                            format!("ctx-prio-{wire}"),
                            label,
                            cur_tier == tier,
                            move |_, cx| {
                                c(
                                    "session.set_priority_tier",
                                    &format!(
                                        r#"{{"device_id":"{id}","link_id":{lid_json},"priority":"{wire}"}}"#
                                    ),
                                );
                                st.update(cx, |s, cx| {
                                    s.set_device_priority_tier(&id, tier);
                                    s.toast_message =
                                        Some(format!("已将设备调度优先级设为「{label}」"));
                                    s.context_menu_device_id = None;
                                    cx.notify();
                                });
                            },
                        )
                    })
                    .collect(),
                )
            })
            // T25 + T20: Per-device performance preset override & reset to global
            .child({
                let resolved = state.resolve_device_performance_preset(&device.id);
                let is_override = resolved.source == PreferenceSource::DeviceOverride;
                let active_override = is_override.then_some(resolved.preferred_value);
                let st_pr = state_entity.clone();
                let id_pr = dev_id.clone();
                let cmd_pr = Rc::clone(&on_exec_command);
                let lid_json = link_id
                    .map(|v| v.to_string())
                    .unwrap_or_else(|| "null".to_string());
                let row1 = vec![
                    (None, "跟随全局"),
                    (Some(PerformancePreferencePreset::SmartBalanced), "智能均衡"),
                    (Some(PerformancePreferencePreset::TextOffice), "文字办公"),
                ];
                let row2 = vec![
                    (Some(PerformancePreferencePreset::LowLatency), "低延迟"),
                    (Some(PerformancePreferencePreset::HighQuality), "高画质"),
                    (Some(PerformancePreferencePreset::PowerSaver), "节能"),
                ];
                let make_pill = |opt: Option<PerformancePreferencePreset>, label: &'static str| {
                    let st = st_pr.clone();
                    let id = id_pr.clone();
                    let c = Rc::clone(&cmd_pr);
                    let lid_s = lid_json.clone();
                    let active = active_override == opt;
                    let pill_id = match opt {
                        None => "ctx-dev-preset-global".to_string(),
                        Some(pr) => format!(
                            "ctx-dev-preset-{}",
                            AppState::performance_preset_wire_id(pr)
                        ),
                    };
                    seg_pill(p, pill_id, label, active, move |_, cx| {
                        let preset_json = match opt {
                            None => "null".to_string(),
                            Some(pr) => {
                                format!(r#""{}""#, AppState::performance_preset_wire_id(pr))
                            }
                        };
                        c(
                            "perf.set_device_preset",
                            &format!(
                                r#"{{"device_id":"{id}","link_id":{lid_s},"preset":{preset_json}}}"#
                            ),
                        );
                        st.update(cx, |s, cx| {
                            s.set_device_performance_preset(&id, opt);
                            s.toast_message = Some(match opt {
                                None => "已恢复跟随全局性能预设".to_string(),
                                Some(pr) => {
                                    format!("已为该设备单独设为「{}」", pr.label())
                                }
                            });
                            s.context_menu_device_id = None;
                            cx.notify();
                        });
                    })
                };
                div()
                    .px(px(8.0))
                    .py(px(4.0))
                    .flex()
                    .flex_col()
                    .gap(px(4.0))
                    .child(
                        div()
                            .px(px(2.0))
                            .flex()
                            .items_center()
                            .justify_between()
                            .child(
                                div()
                                    .text_size(px(10.5))
                                    .font_weight(FontWeight::MEDIUM)
                                    .text_color(p.text3)
                                    .child("性能偏好（单设备）"),
                            )
                            .child(
                                div()
                                    .text_size(px(9.5))
                                    .text_color(if is_override { p.accent_deep } else { p.text3 })
                                    .child(resolved.source.label()),
                            ),
                    )
                    .child(
                        div()
                            .flex()
                            .items_center()
                            .gap(px(2.0))
                            .p(px(2.0))
                            .rounded(px(8.0))
                            .bg(p.well)
                            .children(row1.into_iter().map(|(opt, lbl)| make_pill(opt, lbl))),
                    )
                    .child(
                        div()
                            .flex()
                            .items_center()
                            .gap(px(2.0))
                            .p(px(2.0))
                            .rounded(px(8.0))
                            .bg(p.well)
                            .children(row2.into_iter().map(|(opt, lbl)| make_pill(opt, lbl))),
                    )
            })
            .when(device.hi_dpi_capable && cur_mode == 1, |m| {
                m.child(seg_section(
                    p,
                    "画面缩放",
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
                                        if s.is_mock_demo_mode() {
                                            if let Some(d) =
                                                s.devices.iter_mut().find(|d| d.id == id)
                                            {
                                                d.scale_preset = preset;
                                            }
                                        }
                                        s.toast_message = Some(format!(
                                            "正在切换画面缩放为「{}」",
                                            preset.short_label()
                                        ));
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
                        let _ = s.begin_connect_attempt(&id);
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
            "link",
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
                        if s.is_mock_demo_mode() {
                            if let Some(d) = s.devices.iter_mut().find(|d| d.id == id) {
                                d.allowed = next;
                            }
                        } else {
                            s.toast_message = Some(if next {
                                "正在允许设备连接...".to_string()
                            } else {
                                "正在屏蔽设备...".to_string()
                            });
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
                        let _ = s.begin_disconnect_attempt(&id);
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
        .min_w_0()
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
        .w_full()
        .min_w_0()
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
        .child(div().flex_1().min_w_0().truncate().child(label.into()))
}
