use deskmate_app::{AppState, PerfSample, StabilityLevel};
use deskmate_ui_kit::{
    expand_collapse_icon, glyph, mono_font_family, pin_icon, Palette, Radii,
};
use gpui::{
    canvas, div, ease_out_quint, fill, point, prelude::*, px, quad, size, Animation,
    AnimationExt, App, BorderStyle, Bounds, Context, Entity, Font, FontWeight, MouseButton,
    MouseDownEvent, PathBuilder, SharedString, TextAlign, TextRun, Window,
};
use std::rc::Rc;
use std::time::Duration;

pub type PanelActionCallback = Rc<dyn Fn(&mut Window, &mut App)>;

pub struct PerfPanelCallbacks {
    pub on_close: PanelActionCallback,
    pub on_toggle_mini: PanelActionCallback,
    pub on_toggle_details: PanelActionCallback,
    pub on_toggle_pin: PanelActionCallback,
}

/// 1:1 `PerformanceMonitorPanel` from `PerformanceMonitorPanel.swift`:
/// - Mini pill: `248 × 40` (r14)
/// - Standard card: `316 × 236` (r16)
/// - Details expanded card: `316 × 316` (r16)
/// - 1.0s rolling sampling interval (60 points = 60s window), avoiding 60Hz global redraws.
///
/// Whole blank card drags via `window.start_window_move()`; buttons stop propagation.
pub struct FloatingPerfPanel {
    state: Entity<AppState>,
    callbacks: PerfPanelCallbacks,
    _tick_task: gpui::Task<()>,
}

impl FloatingPerfPanel {
    pub fn new(
        state: Entity<AppState>,
        callbacks: PerfPanelCallbacks,
        window: &mut Window,
        cx: &mut Context<Self>,
    ) -> Self {
        let state_tick = state.clone();
        // Match original macOS `Timer(timeInterval: 1.0)` (60 samples = 60s rolling history).
        let tick_task = cx.spawn_in(window, async move |_this, cx| loop {
            cx.background_executor()
                .timer(Duration::from_millis(1000))
                .await;
            let ok = cx.update(|_window, cx| {
                state_tick.update(cx, |s, cx| {
                    // Only synthesize demo jitter when running without a real backend engine.
                    if !s.perf_real_mode {
                        s.perf_buffer.push_synthetic();
                        cx.notify();
                    }
                });
            });
            if ok.is_err() {
                break;
            }
        });

        cx.observe(&state, |_, _, cx| cx.notify()).detach();

        Self {
            state,
            callbacks,
            _tick_task: tick_task,
        }
    }
}

impl Render for FloatingPerfPanel {
    fn render(&mut self, _window: &mut Window, cx: &mut Context<Self>) -> impl IntoElement {
        let s = self.state.read(cx);
        let p = Palette::resolve(s.is_dark(), s.accent_preset, s.active_accent_hex());
        let mini = s.perf_mini_mode;
        let pinned = s.perf_pinned;
        let details = s.perf_details_expanded;
        let online = s.online_devices();
        let active = s.active_perf_device();
        let connected = active.is_some();
        let device_name = active
            .map(|d| d.name.clone())
            .unwrap_or_else(|| "未连接设备".to_string());
        let is_lan = active.is_some_and(|d| d.transport.is_lan());
        let multi_label = if online.len() > 1 {
            Some(format!(
                "{}/{}",
                (s.perf_device_index % online.len()) + 1,
                online.len()
            ))
        } else {
            None
        };

        let stability = s.perf_buffer.evaluate_stability(connected);
        let summary = s.perf_buffer.summary();
        let samples: Vec<PerfSample> = s.perf_buffer.samples().iter().copied().collect();
        let scale_max = s.perf_buffer.fps_scale_max(60);

        let stability_color = match stability {
            StabilityLevel::Excellent => p.success,
            StabilityLevel::Good => p.accent,
            StabilityLevel::Fluctuating => p.warning,
            StabilityLevel::Offline => p.text3,
        };
        let stability_text_color = match stability {
            StabilityLevel::Excellent => p.success_text,
            StabilityLevel::Good => p.accent_deep,
            StabilityLevel::Fluctuating => p.warning,
            StabilityLevel::Offline => p.text3,
        };

        let on_close = self.callbacks.on_close.clone();
        let on_toggle_mini = self.callbacks.on_toggle_mini.clone();
        let on_toggle_details = self.callbacks.on_toggle_details.clone();
        let on_toggle_pin = self.callbacks.on_toggle_pin.clone();
        let st_cycle = self.state.clone();
        let hover_bg = p.hover;

        let reduced_motion = s.reduced_motion;
        if mini {
            let rtt_text = if connected && is_lan {
                format!("{:.1}ms", summary.latest_rtt_ms)
            } else {
                "--".to_string()
            };
            let chan = if connected {
                if is_lan { "LAN" } else { "USB" }
            } else {
                "离线"
            };
            let label = if connected {
                format!("{:.0} FPS · {} · {}", summary.latest_fps, rtt_text, chan)
            } else {
                "离线 · 待连接".to_string()
            };

            let mini_el = div()
                .id("perf-mini-root")
                .size_full()
                .px(px(10.0))
                .rounded(px(14.0))
                .bg(p.pop)
                .border_1()
                .border_color(p.line2)
                .flex()
                .items_center()
                .gap(px(5.0))
                .on_mouse_down(MouseButton::Left, |_: &MouseDownEvent, window, _| {
                    window.start_window_move();
                })
                .child(div().size(px(7.0)).rounded(Radii::PILL).bg(stability_color))
                .child(
                    div()
                        .flex_1()
                        .font_family(mono_font_family())
                        .text_size(px(10.5))
                        .font_weight(FontWeight::SEMIBOLD)
                        .text_color(p.text)
                        .whitespace_nowrap()
                        .overflow_hidden()
                        .child(label),
                )
                .child(
                    div()
                        .id("perf-mini-expand")
                        .size(px(18.0))
                        .rounded(px(5.0))
                        .flex()
                        .items_center()
                        .justify_center()
                        .cursor_pointer()
                        .hover(move |st| st.bg(hover_bg))
                        .on_mouse_down(MouseButton::Left, move |_, w, cx| {
                            cx.stop_propagation();
                            on_toggle_mini(w, cx);
                        })
                        .child(expand_collapse_icon(true, 10.5, p.text2)),
                )
                .child(
                    div()
                        .id("perf-mini-close")
                        .size(px(18.0))
                        .rounded(px(5.0))
                        .flex()
                        .items_center()
                        .justify_center()
                        .cursor_pointer()
                        .hover(move |st| st.bg(hover_bg))
                        .on_mouse_down(MouseButton::Left, move |_, w, cx| {
                            cx.stop_propagation();
                            on_close(w, cx);
                        })
                        .child(glyph("close", px(10.0), p.text2)),
                );
            return if reduced_motion {
                mini_el.into_any_element()
            } else {
                mini_el
                    .with_animation(
                        "perf-mode-mini",
                        Animation::new(Duration::from_millis(160)).with_easing(ease_out_quint()),
                        |el, t| el.opacity(0.65 + 0.35 * t),
                    )
                    .into_any_element()
            };
        }

        // Standard (316×236) / Details Expanded (316×316) card
        let rtt_tile = if !connected {
            "--".to_string()
        } else if !is_lan {
            "USB".to_string()
        } else {
            format!("{:.1} ms", summary.latest_rtt_ms)
        };
        let channel_label = if !connected {
            "未连接"
        } else if is_lan {
            "Wi-Fi UDP+FEC"
        } else {
            "USB 有线"
        };
        let summary_text = if !connected {
            "等待接入".to_string()
        } else if is_lan {
            format!("丢包 {:.1}%", summary.latest_loss_pct)
        } else {
            "有线直连".to_string()
        };

        let expanded_el = div()
            .id("perf-expanded-root")
            .size_full()
            .rounded(px(16.0))
            .bg(p.pop)
            .border_1()
            .border_color(p.line2)
            .flex()
            .flex_col()
            .overflow_hidden()
            .on_mouse_down(MouseButton::Left, |_: &MouseDownEvent, window, _| {
                window.start_window_move();
            })
            // Header (`35px`)
            .child(
                div()
                    .w_full()
                    .h(px(35.0))
                    .px(px(11.0))
                    .flex()
                    .items_center()
                    .gap(px(5.0))
                    .child(
                        div()
                            .id("perf-header-device")
                            .flex_1()
                            .min_w_0()
                            .flex()
                            .items_center()
                            .gap(px(5.0))
                            .overflow_hidden()
                            .when(multi_label.is_some(), |d| {
                                d.cursor_pointer()
                                    .on_mouse_down(MouseButton::Left, move |_, _w, cx| {
                                        cx.stop_propagation();
                                        st_cycle.update(cx, |s, cx| {
                                            s.perf_device_index =
                                                s.perf_device_index.wrapping_add(1);
                                            cx.notify();
                                        });
                                    })
                            })
                            .child(
                                div()
                                    .flex_shrink_0()
                                    .size(px(7.0))
                                    .rounded(Radii::PILL)
                                    .bg(stability_color),
                            )
                            .child(
                                div()
                                    .flex_shrink_0()
                                    .text_size(px(11.5))
                                    .font_weight(FontWeight::SEMIBOLD)
                                    .text_color(stability_text_color)
                                    .whitespace_nowrap()
                                    .child(stability.label()),
                            )
                            .child(
                                div()
                                    .flex_shrink_0()
                                    .text_size(px(11.0))
                                    .text_color(p.text3)
                                    .child("·"),
                            )
                            .child(
                                div()
                                    .flex_1()
                                    .min_w_0()
                                    .truncate()
                                    .text_size(px(11.5))
                                    .font_weight(FontWeight::MEDIUM)
                                    .text_color(p.text)
                                    .whitespace_nowrap()
                                    .overflow_hidden()
                                    .child(device_name),
                            )
                            .when_some(multi_label, |d, lbl| {
                                d.child(
                                    div()
                                        .flex_shrink_0()
                                        .font_family(mono_font_family())
                                        .text_size(px(9.5))
                                        .text_color(p.text3)
                                        .child(lbl),
                                )
                            }),
                    )
                    // Tilted pin toggle
                    .child(
                        div()
                            .id("perf-btn-pin")
                            .size(px(22.0))
                            .rounded(px(6.0))
                            .bg(if pinned {
                                p.accent_soft
                            } else {
                                gpui::transparent_black()
                            })
                            .flex()
                            .items_center()
                            .justify_center()
                            .cursor_pointer()
                            .on_mouse_down(MouseButton::Left, move |_, w, cx| {
                                cx.stop_propagation();
                                on_toggle_pin(w, cx);
                            })
                            .child(pin_icon(
                                12.0,
                                if pinned { p.accent_deep } else { p.text3 },
                                pinned,
                            )),
                    )
                    // Mini toggle
                    .child(
                        div()
                            .id("perf-btn-mini")
                            .size(px(22.0))
                            .rounded(px(6.0))
                            .flex()
                            .items_center()
                            .justify_center()
                            .cursor_pointer()
                            .hover(move |st| st.bg(hover_bg))
                            .on_mouse_down(MouseButton::Left, move |_, w, cx| {
                                cx.stop_propagation();
                                on_toggle_mini(w, cx);
                            })
                            .child(expand_collapse_icon(false, 10.5, p.text2)),
                    )
                    // Close
                    .child(
                        div()
                            .id("perf-btn-close")
                            .size(px(22.0))
                            .rounded(px(6.0))
                            .flex()
                            .items_center()
                            .justify_center()
                            .cursor_pointer()
                            .hover(move |st| st.bg(hover_bg))
                            .on_mouse_down(MouseButton::Left, move |_, w, cx| {
                                cx.stop_propagation();
                                on_close(w, cx);
                            })
                            .child(glyph("close", px(10.0), p.text2)),
                    ),
            )
            // Hairline divider
            .child(div().w_full().h(px(1.0)).bg(p.line))
            // 3 Metric Tiles (left-aligned, 15px Bold Mono + 9.5px Medium)
            .child(
                div()
                    .px(px(12.0))
                    .pt(px(10.0))
                    .pb(px(8.0))
                    .flex()
                    .gap(px(8.0))
                    .child(metric_tile(
                        &p,
                        if connected {
                            format!("{:.0}", summary.latest_fps)
                        } else {
                            "--".to_string()
                        },
                        "FPS",
                        if connected { p.accent_deep } else { p.text3 },
                    ))
                    .child(metric_tile(
                        &p,
                        rtt_tile,
                        "RTT 延迟",
                        if connected { p.text } else { p.text3 },
                    ))
                    .child(metric_tile(
                        &p,
                        if connected {
                            format!("{:.1} M", summary.latest_bitrate_mbps)
                        } else {
                            "--".to_string()
                        },
                        "实时码率",
                        if connected { p.success_text } else { p.text3 },
                    )),
            )
            // 60s Rolling FPS Sparkline Well
            .child(
                div()
                    .mx(px(12.0))
                    .mb(px(if details { 8.0 } else { 12.0 }))
                    .px(px(9.0))
                    .py(px(7.0))
                    .rounded(Radii::CONTROL)
                    .bg(p.well)
                    .flex()
                    .flex_col()
                    .gap(px(5.0))
                    .child(render_fps_sparkline(&p, samples, scale_max))
                    .child(
                        div()
                            .flex()
                            .items_center()
                            .gap(px(4.0))
                            .child(
                                div()
                                    .font_family(mono_font_family())
                                    .text_size(px(9.5))
                                    .font_weight(FontWeight::MEDIUM)
                                    .text_color(p.text2)
                                    .whitespace_nowrap()
                                    .child(channel_label),
                            )
                            .child(div().flex_1())
                            .child(
                                div()
                                    .font_family(mono_font_family())
                                    .text_size(px(9.5))
                                    .text_color(p.text3)
                                    .whitespace_nowrap()
                                    .child(summary_text),
                            )
                            .child(
                                div()
                                    .id("perf-btn-details")
                                    .px(px(4.0))
                                    .py(px(1.5))
                                    .rounded(px(5.0))
                                    .flex()
                                    .items_center()
                                    .gap(px(2.0))
                                    .cursor_pointer()
                                    .hover(move |st| st.bg(hover_bg))
                                    .on_mouse_down(MouseButton::Left, move |_, w, cx| {
                                        cx.stop_propagation();
                                        on_toggle_details(w, cx);
                                    })
                                    .child(
                                        div()
                                            .text_size(px(9.5))
                                            .font_weight(FontWeight::MEDIUM)
                                            .text_color(p.text2)
                                            .child(if details { "收起" } else { "详情" }),
                                    )
                                    .child(glyph(
                                        if details {
                                            "chevron-up"
                                        } else {
                                            "chevron-down"
                                        },
                                        px(9.0),
                                        p.text2,
                                    )),
                            ),
                    ),
            )
            // Expandable pipeline details drawer
            .when(details, |card| {
                card.child(
                    div()
                        .mx(px(12.0))
                        .mb(px(12.0))
                        .py(px(3.0))
                        .rounded(Radii::CONTROL)
                        .bg(p.well)
                        .flex()
                        .flex_col()
                        .child(detail_row(
                            &p,
                            "全链路",
                            format!(
                                "采 {:.0} · 编 {:.0}({:.1}ms) · 发 {:.0}",
                                summary.latest_fps,
                                summary.latest_fps,
                                summary.latest_encode_ms,
                                summary.latest_fps
                            ),
                            p.text,
                        ))
                        .child(div().mx(px(8.0)).h(px(1.0)).bg(p.line))
                        .child(detail_row(
                            &p,
                            "规格",
                            active
                                .map(|d| d.resolution.clone())
                                .unwrap_or_else(|| "--".to_string()),
                            p.text2,
                        ))
                        .child(div().mx(px(8.0)).h(px(1.0)).bg(p.line))
                        .child(detail_row(
                            &p,
                            "异常",
                            "链路无异常".to_string(),
                            p.success_text,
                        )),
                )
            });

        if reduced_motion {
            expanded_el.into_any_element()
        } else {
            let mode_key = if details {
                "perf-mode-details"
            } else {
                "perf-mode-standard"
            };
            expanded_el
                .with_animation(
                    mode_key,
                    Animation::new(Duration::from_millis(180)).with_easing(ease_out_quint()),
                    |el, t| el.opacity(0.70 + 0.30 * t),
                )
                .into_any_element()
        }
    }
}

/// 1:1 `metricTile` from `PerformanceMonitorPanel.swift:808-827` (left-aligned).
fn metric_tile(
    p: &Palette,
    value: String,
    label: &'static str,
    val_color: gpui::Hsla,
) -> impl IntoElement {
    div()
        .flex_1()
        .px(px(9.0))
        .py(px(7.0))
        .rounded(Radii::CONTROL)
        .bg(p.well)
        .flex()
        .flex_col()
        .items_start()
        .gap(px(2.0))
        .child(
            div()
                .font_family(mono_font_family())
                .text_size(px(15.0))
                .font_weight(FontWeight::BOLD)
                .text_color(val_color)
                .whitespace_nowrap()
                .child(value),
        )
        .child(
            div()
                .text_size(px(9.5))
                .font_weight(FontWeight::MEDIUM)
                .text_color(p.text3)
                .whitespace_nowrap()
                .child(label),
        )
}

/// 1:1 `FpsSparklineView` from `PerformanceMonitorPanel.swift:835-922`:
/// - 24px right Y-axis column with `60/30/0` (or `120/60/0`) 8.5px monospace labels
/// - dashed `[3, 3]` top & mid grid lines, solid bottom baseline
/// - `0.16` area fill + `1.8px` accent stroke
fn render_fps_sparkline(p: &Palette, samples: Vec<PerfSample>, scale_max: f32) -> impl IntoElement {
    let grid_line = p.line;
    let tick_color = p.text3;
    let accent = p.accent;
    let mut area_fill = p.accent;
    area_fill.a = 0.16;

    div().w_full().h(px(92.0)).overflow_hidden().child(
        canvas(
            |b, _, _| b,
            move |bounds, _, window, cx| {
                let w = f32::from(bounds.size.width);
                let h = f32::from(bounds.size.height);
                let axis_w = 24.0_f32;
                let plot_w = (w - axis_w).max(10.0);
                let top_pad = 6.0_f32;
                let bot_pad = 6.0_f32;
                let plot_h = (h - top_pad - bot_pad).max(10.0);

                let top_tick = scale_max.round() as i32;
                let mid_tick = top_tick / 2;
                let levels = [
                    (0.0_f32, format!("{top_tick}"), true),
                    (0.5_f32, format!("{mid_tick}"), true),
                    (1.0_f32, "0".to_string(), false),
                ];

                let mono_font = Font {
                    family: SharedString::from(mono_font_family()),
                    ..Default::default()
                };

                for (frac, label, dashed) in &levels {
                    let y = bounds.origin.y + px(top_pad + plot_h * frac);
                    if *dashed {
                        let mut sx = 0.0_f32;
                        while sx < plot_w {
                            let seg = (plot_w - sx).min(3.0);
                            window.paint_quad(fill(
                                Bounds::new(
                                    point(bounds.origin.x + px(sx), y),
                                    size(px(seg), px(0.75)),
                                ),
                                grid_line,
                            ));
                            sx += 6.0;
                        }
                    } else {
                        window.paint_quad(fill(
                            Bounds::new(point(bounds.origin.x, y), size(px(plot_w), px(0.75))),
                            grid_line,
                        ));
                    }

                    // Draw Y-axis tick label right-aligned inside the 24px gutter
                    let run = TextRun {
                        len: label.len(),
                        font: mono_font.clone(),
                        color: tick_color,
                        background_color: None,
                        underline: None,
                        strikethrough: None,
                    };
                    let shaped = window.text_system().shape_line(
                        SharedString::from(label.clone()),
                        px(8.5),
                        &[run],
                        None,
                    );
                    let lx = bounds.origin.x + px(w - 1.0) - shaped.width;
                    let ly = y - px(5.0);
                    let _ = shaped.paint(
                        point(lx, ly),
                        px(10.0),
                        TextAlign::Left,
                        None,
                        window,
                        cx,
                    );
                }

                if samples.is_empty() {
                    return;
                }

                let cap = 60_usize;
                let step_x = plot_w / (cap.saturating_sub(1).max(1) as f32);
                let start_idx = cap.saturating_sub(samples.len());
                let bottom_y = bounds.origin.y + px(top_pad + plot_h);

                if samples.len() == 1 {
                    let norm = (samples[0].fps / scale_max.max(1.0)).clamp(0.0, 1.0);
                    let x = bounds.origin.x + px(start_idx as f32 * step_x);
                    let y = bounds.origin.y + px(top_pad + plot_h - norm * plot_h);
                    window.paint_quad(quad(
                        Bounds::new(point(x - px(2.5), y - px(2.5)), size(px(5.0), px(5.0))),
                        px(2.5),
                        accent,
                        px(0.0),
                        accent,
                        BorderStyle::Solid,
                    ));
                    return;
                }

                let mut stroke = PathBuilder::stroke(px(1.8));
                let mut area = PathBuilder::fill();
                let mut last_x = bounds.origin.x;

                for (offset, s) in samples.iter().enumerate() {
                    let x = bounds.origin.x + px((start_idx + offset) as f32 * step_x);
                    let norm = (s.fps / scale_max.max(1.0)).clamp(0.0, 1.0);
                    let y = bounds.origin.y + px(top_pad + plot_h - norm * plot_h);
                    if offset == 0 {
                        stroke.move_to(point(x, y));
                        area.move_to(point(x, bottom_y));
                        area.line_to(point(x, y));
                    } else {
                        stroke.line_to(point(x, y));
                        area.line_to(point(x, y));
                    }
                    last_x = x;
                }

                area.line_to(point(last_x, bottom_y));
                area.close();

                if let Ok(path) = area.build() {
                    window.paint_path(path, area_fill);
                }
                if let Ok(path) = stroke.build() {
                    window.paint_path(path, accent);
                }
            },
        )
        .size_full(),
    )
}

fn detail_row(
    p: &Palette,
    label: &'static str,
    value: String,
    value_color: gpui::Hsla,
) -> impl IntoElement {
    div()
        .h(px(22.0))
        .px(px(9.0))
        .flex()
        .items_center()
        .gap(px(6.0))
        .child(
            div()
                .w(px(36.0))
                .text_size(px(9.5))
                .font_weight(FontWeight::MEDIUM)
                .text_color(p.text3)
                .child(label),
        )
        .child(
            div()
                .flex_1()
                .font_family(mono_font_family())
                .text_size(px(9.5))
                .text_color(value_color)
                .whitespace_nowrap()
                .overflow_hidden()
                .flex()
                .justify_end()
                .child(value),
        )
}
