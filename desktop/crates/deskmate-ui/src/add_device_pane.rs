use deskmate_app::{
    download_qr_model, pairing_qr_model, AddDeviceTab, AppState, MobileDownloadPlatform,
    OfflineInstallGuidance, QrAvailability, OFFICIAL_RELEASES_URL,
};
use deskmate_ui_kit::{
    glyph, mono_font_family, primary_button, secondary_button, segment_bar, segment_option,
    status_badge, Palette, Radii, Tone,
};
use gpui::{
    canvas, div, fill, point, prelude::*, px, rgba, size, App, Bounds, Entity, FontWeight, Window,
};
use qrcode::{Color as QrColor, QrCode};
use std::rc::Rc;

/// Computes a valid pairing payload URI for QR code generation and clipboard copy.
/// Returns `None` when LAN is disabled/stopped, IP is unspecified (`0.0.0.0` / `::`), PIN is empty,
/// or the pairing code has expired.
pub fn pairing_qr_payload(state: &AppState) -> Option<String> {
    match pairing_qr_model(state).availability {
        QrAvailability::Ready { payload } => Some(payload),
        QrAvailability::Unavailable { .. } => None,
    }
}

/// Renders a standards-compliant, scannable QR code using `qrcode` with a 4-module quiet zone.
fn real_qr_canvas(payload: String, box_size: f32) -> impl IntoElement {
    let encoded = QrCode::new(payload.as_bytes()).ok().map(|code| {
        let width = code.width();
        let dark: Vec<bool> = code
            .to_colors()
            .into_iter()
            .map(|c| c == QrColor::Dark)
            .collect();
        (width, dark)
    });

    canvas(
        |b, _, _| b,
        move |bounds, _, window, _| {
            let side = f32::from(bounds.size.width)
                .min(f32::from(bounds.size.height))
                .max(1.0);
            window.paint_quad(fill(bounds, gpui::white()));

            let Some((modules, ref dark)) = encoded else {
                return;
            };
            let quiet = 4usize;
            let total = modules + quiet * 2;
            let cell = (side / total as f32).floor().max(1.0);
            let draw_side = cell * total as f32;
            let ox = f32::from(bounds.origin.x) + ((side - draw_side) * 0.5).floor();
            let oy = f32::from(bounds.origin.y) + ((side - draw_side) * 0.5).floor();
            let fg = rgba(0x1B1C22FF);

            for r in 0..modules {
                for c in 0..modules {
                    if dark[r * modules + c] {
                        let x = ox + (c + quiet) as f32 * cell;
                        let y = oy + (r + quiet) as f32 * cell;
                        window.paint_quad(fill(
                            Bounds::new(point(px(x), px(y)), size(px(cell), px(cell))),
                            fg,
                        ));
                    }
                }
            }
        },
    )
    .size(px(box_size))
}

pub type ExecCommandCallback = Rc<dyn Fn(&str, &str)>;

/// Add Device pane separating **Wireless Pairing QR** vs **Official Download QR** (T14 / PRD 4.1).
pub fn render_add_device_canvas(
    p: &Palette,
    state: &AppState,
    state_entity: Entity<AppState>,
    on_exec_command: ExecCommandCallback,
) -> impl IntoElement {
    let active_tab = state.add_device_tab;
    let st_tab_pair = state_entity.clone();
    let st_tab_dl = state_entity.clone();

    let card_body = match active_tab {
        AddDeviceTab::Pairing => {
            render_pairing_section(p, state, state_entity.clone(), Rc::clone(&on_exec_command))
                .into_any_element()
        }
        AddDeviceTab::Download => {
            render_download_section(p, state, state_entity.clone()).into_any_element()
        }
    };

    div()
        .id("add-device-stage")
        .size_full()
        .rounded(Radii::STAGE)
        .bg(p.well)
        .flex()
        .flex_col()
        .items_center()
        .justify_start()
        .overflow_y_scroll()
        .px(px(20.0))
        .pt(px(20.0))
        .pb(px(28.0))
        .child(
            div()
                .w_full()
                .max_w(px(520.0))
                .flex_shrink_0()
                .p(px(24.0))
                .rounded(Radii::CARD)
                .bg(p.card)
                .border_1()
                .border_color(p.line)
                .flex()
                .flex_col()
                .items_center()
                .gap(px(16.0))
                .child(
                    segment_bar(p)
                        .w_full()
                        .child(segment_option(
                            "add-tab-pairing",
                            p,
                            AddDeviceTab::Pairing.label(),
                            AddDeviceTab::Pairing,
                            active_tab == AddDeviceTab::Pairing,
                            true,
                            move |tab, _w: &mut Window, cx: &mut App| {
                                st_tab_pair.update(cx, |s, cx| {
                                    s.add_device_tab = tab;
                                    cx.notify();
                                });
                            },
                        ))
                        .child(segment_option(
                            "add-tab-download",
                            p,
                            AddDeviceTab::Download.label(),
                            AddDeviceTab::Download,
                            active_tab == AddDeviceTab::Download,
                            true,
                            move |tab, _w: &mut Window, cx: &mut App| {
                                st_tab_dl.update(cx, |s, cx| {
                                    s.add_device_tab = tab;
                                    cx.notify();
                                });
                            },
                        )),
                )
                .child(card_body),
        )
}

fn render_pairing_section(
    p: &Palette,
    state: &AppState,
    state_entity: Entity<AppState>,
    on_exec_command: ExecCommandCallback,
) -> impl IntoElement {
    let model = pairing_qr_model(state);
    let address_text = model
        .display_address
        .clone()
        .unwrap_or_else(|| "未监听 / 暂无可用局域网地址".to_string());
    let pin_copy = state.lan_pin.clone();
    let is_ready = matches!(model.availability, QrAvailability::Ready { .. });
    let link_opt = match &model.availability {
        QrAvailability::Ready { payload } => Some(payload.clone()),
        QrAvailability::Unavailable { .. } => None,
    };
    let can_refresh = match &model.availability {
        QrAvailability::Ready { .. } => true,
        QrAvailability::Unavailable { can_refresh, .. } => *can_refresh,
    };

    let st_pin = state_entity.clone();
    let st_link = state_entity.clone();
    let st_refresh = state_entity;
    let cmd_refresh = on_exec_command;

    div()
        .w_full()
        .flex()
        .flex_col()
        .items_center()
        .gap(px(14.0))
        .child(status_badge(
            p,
            if is_ready { Tone::Accent } else { Tone::Warning },
            if is_ready {
                format!(
                    "配对二维码 · 剩余 {} 秒",
                    model.remaining_seconds.unwrap_or(0)
                )
            } else {
                "配对二维码暂不可用".to_string()
            },
        ))
        .child(match model.availability {
            QrAvailability::Ready { payload } => div()
                .p(px(12.0))
                .rounded(px(16.0))
                .bg(gpui::white())
                .border_1()
                .border_color(p.line)
                .child(real_qr_canvas(payload, 200.0))
                .into_any_element(),
            QrAvailability::Unavailable { reason, .. } => div()
                .size(px(224.0))
                .rounded(px(16.0))
                .bg(p.well)
                .border_1()
                .border_color(p.line)
                .flex()
                .flex_col()
                .items_center()
                .justify_center()
                .gap(px(10.0))
                .px(px(20.0))
                .child(glyph("warning", px(20.0), p.warning))
                .child(
                    div()
                        .text_size(px(12.0))
                        .font_weight(FontWeight::MEDIUM)
                        .text_color(p.text2)
                        .text_center()
                        .child(reason),
                )
                .into_any_element(),
        })
        .child(
            div()
                .w_full()
                .flex()
                .flex_col()
                .items_center()
                .gap(px(4.0))
                .child(
                    div()
                        .text_size(px(14.0))
                        .font_weight(FontWeight::SEMIBOLD)
                        .text_color(p.text)
                        .text_center()
                        .child(model.instruction_label),
                )
                .child(
                    div()
                        .w_full()
                        .font_family(mono_font_family())
                        .text_size(px(11.5))
                        .text_color(p.text3)
                        .text_center()
                        .child(format!("{address_text} · 接入 USB 数据线可免配对直连")),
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
                    primary_button("add-copy-pin", p, "复制配对码", state.reduced_motion)
                        .on_click(move |_, _w: &mut Window, cx: &mut App| {
                            if !is_ready || pin_copy.trim().is_empty() {
                                st_pin.update(cx, |s, cx| {
                                    s.toast_message =
                                        Some("当前配对码已过期或不可用，请先刷新".to_string());
                                    cx.notify();
                                });
                                return;
                            }
                            cx.write_to_clipboard(gpui::ClipboardItem::new_string(
                                pin_copy.clone(),
                            ));
                            st_pin.update(cx, |s, cx| {
                                s.toast_message = Some("已复制 6 位配对码".to_string());
                                cx.notify();
                            });
                        }),
                )
                .child(
                    secondary_button("add-copy-link", p, "复制连接链接", state.reduced_motion)
                        .on_click(move |_, _w: &mut Window, cx: &mut App| {
                            let Some(uri) = link_opt.clone() else {
                                st_link.update(cx, |s, cx| {
                                    s.toast_message =
                                        Some("暂无有效的无线配对链接，请先检查或刷新".to_string());
                                    cx.notify();
                                });
                                return;
                            };
                            cx.write_to_clipboard(gpui::ClipboardItem::new_string(uri));
                            st_link.update(cx, |s, cx| {
                                s.toast_message = Some("已复制无线连接链接".to_string());
                                cx.notify();
                            });
                        }),
                )
                .when(can_refresh, |row| {
                    row.child(
                        secondary_button(
                            "add-refresh-pin",
                            p,
                            "刷新配对码",
                            state.reduced_motion,
                        )
                        .on_click(move |_, _w: &mut Window, cx: &mut App| {
                            cmd_refresh("lan.refresh_pairing", "{}");
                            st_refresh.update(cx, |s, cx| {
                                s.toast_message = Some("已请求刷新无线配对码".to_string());
                                cx.notify();
                            });
                        }),
                    )
                }),
        )
}

fn render_download_section(
    p: &Palette,
    state: &AppState,
    state_entity: Entity<AppState>,
) -> impl IntoElement {
    let platform = state.download_platform;
    let model = download_qr_model(platform);
    let url = match &model.availability {
        QrAvailability::Ready { payload } => payload.clone(),
        QrAvailability::Unavailable { .. } => String::new(),
    };
    let offline = OfflineInstallGuidance::default_guidance();

    let st_android = state_entity.clone();
    let st_harmony = state_entity.clone();
    let st_copy_dl = state_entity.clone();
    let st_copy_rel = state_entity;
    let url_copy = url.clone();

    div()
        .w_full()
        .flex()
        .flex_col()
        .items_center()
        .gap(px(14.0))
        .child(
            segment_bar(p)
                .child(segment_option(
                    "dl-platform-android",
                    p,
                    MobileDownloadPlatform::Android.label(),
                    MobileDownloadPlatform::Android,
                    platform == MobileDownloadPlatform::Android,
                    false,
                    move |pl, _w: &mut Window, cx: &mut App| {
                        st_android.update(cx, |s, cx| {
                            s.download_platform = pl;
                            cx.notify();
                        });
                    },
                ))
                .child(segment_option(
                    "dl-platform-harmony",
                    p,
                    MobileDownloadPlatform::HarmonyOsNext.label(),
                    MobileDownloadPlatform::HarmonyOsNext,
                    platform == MobileDownloadPlatform::HarmonyOsNext,
                    false,
                    move |pl, _w: &mut Window, cx: &mut App| {
                        st_harmony.update(cx, |s, cx| {
                            s.download_platform = pl;
                            cx.notify();
                        });
                    },
                )),
        )
        .child(status_badge(
            p,
            Tone::Positive,
            format!("{} 官方下载码（不含配对信息）", platform.label()),
        ))
        .child(
            div()
                .p(px(12.0))
                .rounded(px(16.0))
                .bg(gpui::white())
                .border_1()
                .border_color(p.line)
                .child(real_qr_canvas(url.clone(), 184.0)),
        )
        .child(
            div()
                .w_full()
                .flex()
                .flex_col()
                .items_center()
                .gap(px(4.0))
                .child(
                    div()
                        .text_size(px(14.0))
                        .font_weight(FontWeight::SEMIBOLD)
                        .text_color(p.text)
                        .text_center()
                        .child(model.instruction_label),
                )
                .child(
                    div()
                        .w_full()
                        .text_size(px(12.0))
                        .text_color(p.text2)
                        .text_center()
                        .child(platform.install_channel_note()),
                )
                .child(
                    div()
                        .w_full()
                        .font_family(mono_font_family())
                        .text_size(px(11.0))
                        .text_color(p.text3)
                        .text_center()
                        .child(url),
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
                    primary_button("dl-copy-url", p, "复制下载链接", state.reduced_motion)
                        .on_click(move |_, _w: &mut Window, cx: &mut App| {
                            cx.write_to_clipboard(gpui::ClipboardItem::new_string(
                                url_copy.clone(),
                            ));
                            st_copy_dl.update(cx, |s, cx| {
                                s.toast_message = Some("已复制官方下载页链接".to_string());
                                cx.notify();
                            });
                        }),
                )
                .child(
                    secondary_button(
                        "dl-copy-releases",
                        p,
                        "复制 Releases 地址",
                        state.reduced_motion,
                    )
                    .on_click(move |_, _w: &mut Window, cx: &mut App| {
                        cx.write_to_clipboard(gpui::ClipboardItem::new_string(
                            OFFICIAL_RELEASES_URL.to_string(),
                        ));
                        st_copy_rel.update(cx, |s, cx| {
                            s.toast_message = Some("已复制 GitHub Releases 地址".to_string());
                            cx.notify();
                        });
                    }),
                ),
        )
        .child(
            div()
                .w_full()
                .p(px(14.0))
                .rounded(px(14.0))
                .bg(p.well)
                .border_1()
                .border_color(p.line)
                .flex()
                .flex_col()
                .gap(px(6.0))
                .child(
                    div()
                        .flex()
                        .items_center()
                        .gap(px(6.0))
                        .child(glyph("usb", px(13.0), p.text2))
                        .child(
                            div()
                                .text_size(px(12.0))
                                .font_weight(FontWeight::SEMIBOLD)
                                .text_color(p.text)
                                .child(offline.title),
                        ),
                )
                .child(
                    div()
                        .text_size(px(11.5))
                        .text_color(p.text2)
                        .child(offline.summary),
                )
                .children(offline.steps.into_iter().enumerate().map(|(idx, step)| {
                    div()
                        .text_size(px(11.5))
                        .text_color(p.text3)
                        .child(format!("{}. {step}", idx + 1))
                })),
        )
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn generates_valid_scannable_qr_matrix_only_when_valid() {
        let mut state = AppState::new(Vec::new());
        state.lan_enabled = true;
        state.lan_running = true;
        state.lan_local_ip = "0.0.0.0".to_string();
        state.lan_tcp_port = 19820;
        state.lan_pin = "482 910".to_string();
        state.lan_qr_remaining_s = 120;
        assert_eq!(pairing_qr_payload(&state), None);

        state.lan_local_ip = "192.168.101.100".to_string();
        state.lan_qr_uri.clear();
        let uri = pairing_qr_payload(&state).expect("valid pairing URI expected");
        assert_eq!(uri, "deskmate://pair?ip=192.168.101.100&port=19820&pin=482910");

        let code = QrCode::new(uri.as_bytes()).expect("QR code encoding must succeed");
        assert!(code.width() >= 29);
        assert!(code.to_colors().contains(&QrColor::Dark));

        // Download QR must always encode only the official public URL.
        let dl = download_qr_model(MobileDownloadPlatform::Android);
        let QrAvailability::Ready { payload } = dl.availability else {
            panic!("download QR should always be ready");
        };
        assert!(!payload.contains("192.168"));
        assert!(!payload.contains("pin="));
        assert!(QrCode::new(payload.as_bytes()).is_ok());
    }
}
