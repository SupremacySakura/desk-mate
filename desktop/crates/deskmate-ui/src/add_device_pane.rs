use deskmate_app::AppState;
use deskmate_ui_kit::{mono_font_family, primary_button, secondary_button, Palette, Radii};
use gpui::{
    canvas, div, fill, point, prelude::*, px, rgba, size, App, Bounds, Entity, FontWeight, Window,
};
use qrcode::{Color as QrColor, QrCode};

/// Computes the canonical pairing payload URI for QR code generation and clipboard copy.
pub fn pairing_qr_payload(state: &AppState) -> String {
    if !state.lan_qr_uri.trim().is_empty() {
        return state.lan_qr_uri.trim().to_string();
    }
    let ip = if state.lan_local_ip.trim().is_empty() {
        "0.0.0.0"
    } else {
        state.lan_local_ip.trim()
    };
    let clean_pin: String = state.lan_pin.chars().filter(|c| !c.is_whitespace()).collect();
    format!("deskmate://pair?ip={ip}&port={}&pin={clean_pin}", state.lan_tcp_port)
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
            // White quiet-zone background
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

/// 1:1 `addDeviceCanvasPane` from `HostWindowDevices.swift`.
pub fn render_add_device_canvas(
    p: &Palette,
    state: &AppState,
    state_entity: Entity<AppState>,
) -> impl IntoElement {
    let has_ip = !state.lan_local_ip.trim().is_empty();
    let address_text = if has_ip {
        format!("{}:{}", state.lan_local_ip, state.lan_tcp_port)
    } else {
        "未监听 / 暂无可用局域网地址".to_string()
    };
    let qr_payload = pairing_qr_payload(state);

    let st_pin = state_entity.clone();
    let st_link = state_entity;
    let pin_copy = state.lan_pin.clone();
    let link_copy = qr_payload.clone();

    div()
        .size_full()
        .rounded(Radii::STAGE)
        .bg(p.well)
        .flex()
        .items_center()
        .justify_center()
        .child(
            div()
                .p(px(28.0))
                .rounded(Radii::CARD)
                .bg(p.card)
                .border_1()
                .border_color(p.line)
                .flex()
                .flex_col()
                .items_center()
                .gap(px(16.0))
                .child(if state.lan_enabled && has_ip {
                    div()
                        .p(px(12.0))
                        .rounded(px(16.0))
                        .bg(gpui::white())
                        .border_1()
                        .border_color(p.line)
                        .child(real_qr_canvas(qr_payload, 200.0))
                        .into_any_element()
                } else {
                    div()
                        .size(px(224.0))
                        .rounded(px(16.0))
                        .bg(p.well)
                        .border_1()
                        .border_color(p.line)
                        .flex()
                        .items_center()
                        .justify_center()
                        .px(px(16.0))
                        .text_size(px(12.0))
                        .font_weight(FontWeight::MEDIUM)
                        .text_color(p.text2)
                        .child(if !state.lan_enabled {
                            "请先开启局域网无线连接"
                        } else {
                            "未监听 / 暂无可用局域网地址"
                        })
                        .into_any_element()
                })
                .child(
                    div()
                        .flex()
                        .flex_col()
                        .items_center()
                        .gap(px(4.0))
                        .child(
                            div()
                                .text_size(px(14.0))
                                .font_weight(FontWeight::SEMIBOLD)
                                .text_color(p.text)
                                .child("使用平板端「桌伴副屏」扫描二维码"),
                        )
                        .child(
                            div()
                                .font_family(mono_font_family())
                                .text_size(px(11.5))
                                .text_color(p.text3)
                                .child(format!("{address_text} · 接入 USB 数据线时自动切换有线直连")),
                        ),
                )
                .child(
                    div()
                        .flex()
                        .items_center()
                        .gap(px(10.0))
                        .child(
                            primary_button("add-copy-pin", p, "复制配对码", state.reduced_motion)
                                .on_click(move |_, _w: &mut Window, cx: &mut App| {
                                    if pin_copy.trim().is_empty() {
                                        st_pin.update(cx, |s, cx| {
                                            s.toast_message = Some("当前暂无可用配对码".to_string());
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
                            secondary_button(
                                "add-copy-link",
                                p,
                                "复制连接链接",
                                state.reduced_motion,
                            )
                            .on_click(move |_, _w: &mut Window, cx: &mut App| {
                                cx.write_to_clipboard(gpui::ClipboardItem::new_string(
                                    link_copy.clone(),
                                ));
                                st_link.update(cx, |s, cx| {
                                    s.toast_message = Some("已复制无线连接链接".to_string());
                                    cx.notify();
                                });
                            }),
                        ),
                ),
        )
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn generates_valid_scannable_qr_matrix() {
        let mut state = AppState::new(Vec::new());
        state.lan_local_ip = "192.168.101.100".to_string();
        state.lan_tcp_port = 19820;
        state.lan_pin = "482 910".to_string();
        state.lan_qr_uri.clear();

        let uri = pairing_qr_payload(&state);
        assert_eq!(uri, "deskmate://pair?ip=192.168.101.100&port=19820&pin=482910");

        let code = QrCode::new(uri.as_bytes()).expect("QR code encoding must succeed");
        assert!(code.width() >= 29);
        assert!(code.to_colors().contains(&QrColor::Dark));
    }
}
