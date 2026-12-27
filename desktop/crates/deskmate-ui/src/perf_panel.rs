use deskmate_app::{
    AppState, AttributionContext, AttributionDiagnosis, AttributionKind, PerfAttributionTracker,
    PerfSample, StabilityLevel,
};
use deskmate_ui_kit::{expand_collapse_icon, glyph, mono_font_family, pin_icon, Palette, Radii};
use gpui::{
    canvas, div, ease_out_quint, fill, point, prelude::*, px, quad, size, Animation,
    AnimationExt, App, BorderStyle, Bounds, Context, Entity, Font, FontWeight, MouseButton,
    MouseDownEvent, PathBuilder, SharedString, TextAlign, TextRun, Window, WindowControlArea,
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

/// Floating `PerformanceMonitorPanel` matching Quiet Squircle metrics:
/// - Mini pill: `248 × 40` (r14)
/// - Standard card: `316 × 236` (r16) — consumer status, spec, FPS, link RTT & attribution banner
/// - Details expanded card: `316 × 316` (r16) — independent stages, active/static P95/P99,
///   bitrate/queue breakdown & evidence-based attribution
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
                    // Only synthesize demo jitter when explicitly in mock-demo mode.
                    if s.is_mock_demo_mode() {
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

fn fmt_opt_fps(opt: Option<f32>) -> String {
    opt.map(|v| format!("{v:.0}"))
        .unwrap_or_else(|| "—".to_string())
}

fn build_attribution_context(state: &AppState, active_id: Option<&str>) -> AttributionContext {
    let online = state.online_devices();
    let mut active_video_session_count = 0_usize;
    let mut competing_sessions = Vec::new();
    for dev in online {
        if !matches!(dev.work_mode, 2 | 4 | 5) && dev.video_enabled {
            active_video_session_count += 1;
            if Some(dev.id.as_str()) != active_id {
                competing_sessions.push(dev.name.clone());
            }
        }
    }
    AttributionContext {
        active_video_session_count,
        competing_sessions,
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
        let is_non_video_mode = active.is_some_and(|d| matches!(d.work_mode, 2 | 4 | 5));
        let device_name = active
            .map(|d| d.name.clone())
            .unwrap_or_else(|| "未连接设备".to_string());
        let active_spec = active
            .map(|d| d.resolution.trim().to_string())
            .filter(|r| !r.is_empty());
        let is_lan = active.is_some_and(|d| d.transport.is_lan());
        let multi_label = if online.len() > 1 {
            let idx = active
                .and_then(|a| online.iter().position(|d| d.id == a.id))
                .unwrap_or(0);
            Some(format!("{}/{}", idx + 1, online.len()))
        } else {
            None
        };

        // Guard against showing samples belonging to another device.
        let buffer_matches_active = match (active, s.perf_buffer.active_stream_identity()) {
            (Some(dev), Some((buf_dev, _, _))) => buf_dev == dev.id,
            (Some(_), None) => true,
            (None, _) => false,
        };

        let stability = if buffer_matches_active {
            s.perf_buffer.evaluate_stability(connected)
        } else {
            StabilityLevel::Offline
        };
        let summary = if buffer_matches_active {
            s.perf_buffer.summary()
        } else {
            Default::default()
        };
        let has_samples = buffer_matches_active && summary.has_samples && !is_non_video_mode;
        let samples: Vec<PerfSample> = if !buffer_matches_active || is_non_video_mode {
            Vec::new()
        } else {
            s.perf_buffer.samples().iter().cloned().collect()
        };
        let scale_max = if buffer_matches_active {
            s.perf_buffer
                .fps_scale_max(summary.latest_target_hz.unwrap_or(60))
        } else {
            60.0
        };

        let attribution: Option<AttributionDiagnosis> = if has_samples {
            let ctx = build_attribution_context(s, active.map(|d| d.id.as_str()));
            PerfAttributionTracker::evaluate_window(s.perf_buffer.samples(), &ctx)
        } else {
            None
        };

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

        // Honest FPS readout: prefer real receive FPS, else send FPS, else overall FPS.
        let (primary_fps_text, primary_fps_label) = if !has_samples {
            ("—".to_string(), "接收/发送 FPS")
        } else if let Some(recv) = summary.latest_receive_fps {
            (format!("{recv:.0}"), "接收 FPS")
        } else if let Some(send) = summary.latest_send_fps {
            (format!("{send:.0}"), "发送 FPS")
        } else {
            (format!("{:.0}", summary.latest_fps), "采样 FPS")
        };

        // Honest link RTT readout — NEVER labeled "显示延迟"!
        let (rtt_tile, rtt_label) = if !connected {
            ("—".to_string(), "链路 RTT")
        } else if !is_lan {
            ("USB".to_string(), "链路 RTT (USB)")
        } else {
            let val = summary
                .latest_rtt_ms_opt
                .map(|v| format!("{v:.1} ms"))
                .unwrap_or_else(|| "—".to_string());
            (val, "链路 RTT (LAN)")
        };

        if mini {
            let rtt_text = if connected && is_lan {
                summary
                    .latest_rtt_ms_opt
                    .map(|v| format!("LAN {v:.1}ms"))
                    .unwrap_or_else(|| "LAN —".to_string())
            } else if connected {
                "USB".to_string()
            } else {
                "离线".to_string()
            };
            let label = if !connected {
                "离线 · 待连接".to_string()
            } else if is_non_video_mode {
                format!("无视频模式 · {rtt_text}")
            } else if !has_samples {
                format!("暂无数据 · {rtt_text}")
            } else if attribution
                .as_ref()
                .is_some_and(|a| a.kind == AttributionKind::StaticScreenThrottling)
            {
                format!("静止节能 · {:.0} FPS · {rtt_text}", summary.latest_fps)
            } else {
                let shown_fps = summary
                    .latest_receive_fps
                    .or(summary.latest_send_fps)
                    .unwrap_or(summary.latest_fps);
                format!("{shown_fps:.0} FPS · {rtt_text}")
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
                .when(!cfg!(target_os = "windows"), |d| {
                    d.on_mouse_down(MouseButton::Left, |_: &MouseDownEvent, window, _| {
                        window.start_window_move();
                    })
                })
                .child(
                    div()
                        .flex_1()
                        .h_full()
                        .flex()
                        .items_center()
                        .gap(px(5.0))
                        .min_w_0()
                        .when(cfg!(target_os = "windows"), |d| {
                            d.window_control_area(WindowControlArea::Drag)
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
                        ),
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
        let channel_label = if !connected {
            "未连接"
        } else if is_lan {
            "Wi-Fi UDP+FEC"
        } else {
            "USB 有线"
        };
        let loss_text = if !connected {
            "等待接入".to_string()
        } else if is_non_video_mode {
            "无视频模式".to_string()
        } else if !has_samples {
            "暂无数据".to_string()
        } else if let Some(eff_loss) = summary.latest_effective_loss_pct {
            format!("丢包 {eff_loss:.1}%")
        } else if is_lan {
            "丢包 —".to_string()
        } else {
            active_spec
                .clone()
                .unwrap_or_else(|| "有线直连".to_string())
        };

        let bitrate_value = if has_samples {
            if let Some(wire) = summary.latest_wire_bitrate_mbps {
                format!("{wire:.1} M")
            } else if let Some(src) = summary.latest_source_bitrate_mbps {
                format!("{src:.1} M")
            } else if summary.latest_bitrate_mbps > 0.0 {
                format!("{:.1} M", summary.latest_bitrate_mbps)
            } else {
                "—".to_string()
            }
        } else {
            "—".to_string()
        };
        let bitrate_label = if has_samples && summary.latest_wire_bitrate_mbps.is_some() {
            if summary.latest_wire_includes_fec {
                "传输(含FEC)"
            } else {
                "传输码率"
            }
        } else {
            "源视频码率"
        };

        // Attribution banner (consumer view: neutral/success for static throttling!)
        let (banner_icon, banner_text, banner_color, banner_bg) = if !connected {
            ("info", "等待设备连接".to_string(), p.text3, p.well)
        } else if is_non_video_mode {
            ("info", "当前为无视频模式".to_string(), p.text2, p.well)
        } else if !has_samples {
            ("info", "暂无数据".to_string(), p.text3, p.well)
        } else if let Some(ref diag) = attribution {
            if diag.is_healthy_normal {
                ("check", diag.headline.clone(), p.success_text, p.well)
            } else if diag.kind == AttributionKind::InsufficientOrConflictingEvidence {
                ("info", diag.headline.clone(), p.text2, p.well)
            } else {
                ("warning", diag.headline.clone(), p.warning, p.well)
            }
        } else if let Some(spec) = active_spec.as_deref() {
            ("check", format!("链路正常 · {spec}"), p.success_text, p.well)
        } else {
            ("check", "链路状态正常".to_string(), p.success_text, p.well)
        };

        let spark_h = 70.0_f32;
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
            .when(!cfg!(target_os = "windows"), |d| {
                d.on_mouse_down(MouseButton::Left, |_: &MouseDownEvent, window, _| {
                    window.start_window_move();
                })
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
                            .h_full()
                            .min_w_0()
                            .flex()
                            .items_center()
                            .gap(px(5.0))
                            .overflow_hidden()
                            .when(cfg!(target_os = "windows") && multi_label.is_none(), |d| {
                                d.window_control_area(WindowControlArea::Drag)
                            })
                            .when(multi_label.is_some(), |d| {
                                d.cursor_pointer()
                                    .on_mouse_down(MouseButton::Left, move |_, _w, cx| {
                                        cx.stop_propagation();
                                        st_cycle.update(cx, |s, cx| {
                                            let _ = s.cycle_perf_device();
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
            // 3 Metric Tiles (honest labels: FPS, 链路 RTT, bitrate)
            .child(
                div()
                    .px(px(12.0))
                    .pt(px(8.0))
                    .pb(px(6.0))
                    .flex()
                    .gap(px(8.0))
                    .child(metric_tile(
                        &p,
                        primary_fps_text,
                        primary_fps_label,
                        if has_samples { p.accent_deep } else { p.text3 },
                    ))
                    .child(metric_tile(
                        &p,
                        rtt_tile,
                        rtt_label,
                        if connected { p.text } else { p.text3 },
                    ))
                    .child(metric_tile(
                        &p,
                        bitrate_value,
                        bitrate_label,
                        if has_samples { p.success_text } else { p.text3 },
                    )),
            )
            // Concise attribution hint banner
            .child(
                div()
                    .mx(px(12.0))
                    .mb(px(6.0))
                    .h(px(22.0))
                    .px(px(8.0))
                    .rounded(Radii::CONTROL)
                    .bg(banner_bg)
                    .flex()
                    .items_center()
                    .gap(px(5.0))
                    .child(glyph(banner_icon, px(11.0), banner_color))
                    .child(
                        div()
                            .flex_1()
                            .min_w_0()
                            .truncate()
                            .text_size(px(10.0))
                            .font_weight(FontWeight::MEDIUM)
                            .text_color(banner_color)
                            .whitespace_nowrap()
                            .child(banner_text),
                    ),
            )
            // 60s Rolling FPS Sparkline Well
            .child(
                div()
                    .mx(px(12.0))
                    .mb(px(if details { 6.0 } else { 10.0 }))
                    .px(px(9.0))
                    .py(px(6.0))
                    .rounded(Radii::CONTROL)
                    .bg(p.well)
                    .flex()
                    .flex_col()
                    .gap(px(4.0))
                    .child(
                        div()
                            .relative()
                            .w_full()
                            .h(px(spark_h))
                            .child(render_fps_sparkline(&p, samples, scale_max, spark_h))
                            .when(is_non_video_mode || (connected && !has_samples), |w| {
                                w.child(
                                    div()
                                        .absolute()
                                        .inset_0()
                                        .flex()
                                        .items_center()
                                        .justify_center()
                                        .text_size(px(11.0))
                                        .font_weight(FontWeight::MEDIUM)
                                        .text_color(p.text3)
                                        .child(if is_non_video_mode {
                                            "无视频模式"
                                        } else {
                                            "暂无数据"
                                        }),
                                )
                            }),
                    )
                    .child(
                        div()
                            .flex()
                            .items_center()
                            .gap(px(4.0))
                            .child(
                                div()
                                    .font_family(mono_font_family())
                                    .text_size(px(9.0))
                                    .font_weight(FontWeight::MEDIUM)
                                    .text_color(p.text2)
                                    .whitespace_nowrap()
                                    .child(channel_label),
                            )
                            .child(div().flex_1())
                            .child(
                                div()
                                    .max_w(px(150.0))
                                    .truncate()
                                    .font_family(mono_font_family())
                                    .text_size(px(9.0))
                                    .text_color(p.text3)
                                    .whitespace_nowrap()
                                    .child(loss_text),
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
                                            .text_size(px(9.0))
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
            // Expandable pro pipeline details drawer
            .when(details, |card| {
                // Row 1: Independent per-stage counts — explicit "提交" when only commit exists!
                let stage_text = if !connected {
                    "—".to_string()
                } else if is_non_video_mode {
                    "无视频模式".to_string()
                } else if !has_samples {
                    "暂无数据".to_string()
                } else {
                    let cap_part = match (
                        summary.latest_capture_new_fps,
                        summary.latest_capture_idle_repeat_fps,
                    ) {
                        (Some(n), Some(r)) => format!("{n:.0}/{r:.0}"),
                        (Some(n), None) => format!("{n:.0}/—"),
                        (None, Some(r)) => format!("—/{r:.0}"),
                        (None, None) => fmt_opt_fps(summary.latest_capture_fps),
                    };
                    let (out_lbl, out_val) = match summary.presentation_stage_fps() {
                        Some((lbl, fps)) => (lbl, format!("{fps:.0}")),
                        None => ("提交", "—".to_string()),
                    };
                    format!(
                        "采{cap_part} 编{} 发{} 收{} 解{} {out_lbl}{out_val}",
                        fmt_opt_fps(summary.latest_encode_fps),
                        fmt_opt_fps(summary.latest_send_fps),
                        fmt_opt_fps(summary.latest_receive_fps),
                        fmt_opt_fps(summary.latest_decode_fps),
                    )
                };

                // Row 2: Active frame-interval P95/P99 + sample count
                let interval_text = if !has_samples {
                    "—".to_string()
                } else {
                    let fi = summary.frame_intervals;
                    let fmt_pair = |p95: Option<f32>, p99: Option<f32>| match (p95, p99) {
                        (Some(a), Some(b)) => format!("{a:.1}/{b:.1}ms"),
                        _ => "—".to_string(),
                    };
                    format!(
                        "活 {} · 静 {} · n={}",
                        fmt_pair(fi.active_p95_ms, fi.active_p99_ms),
                        fmt_pair(fi.static_p95_ms, fi.static_p99_ms),
                        summary.sample_count
                    )
                };

                // Row 3: Queue depth/wait & bitrate breakdown
                let queue_bitrate_text = if !has_samples {
                    "—".to_string()
                } else {
                    let qd = summary
                        .latest_send_queue_depth
                        .map(|d| d.to_string())
                        .unwrap_or_else(|| "—".to_string());
                    let qw = summary
                        .latest_send_queue_wait_ms
                        .map(|w| format!("{w:.1}ms"))
                        .unwrap_or_else(|| "—".to_string());
                    let cap_txt = summary
                        .latest_user_bitrate_cap_mbps
                        .map(|v| format!("上{v:.0}"))
                        .unwrap_or_else(|| "上—".to_string());
                    let fec_tag = if summary.latest_wire_bitrate_mbps.is_some()
                        && summary.latest_wire_includes_fec
                    {
                        "(含FEC)"
                    } else {
                        ""
                    };
                    let wire_txt = summary
                        .latest_wire_bitrate_mbps
                        .map(|v| format!("传{v:.1}{fec_tag}"))
                        .unwrap_or_else(|| "传—".to_string());
                    format!("队{qd}/{qw} · {cap_txt} {wire_txt}")
                };

                // Row 4: Attribution evidence summary
                let (diag_text, diag_color) = if !connected {
                    ("未连接".to_string(), p.text3)
                } else if is_non_video_mode {
                    ("无视频模式".to_string(), p.text2)
                } else if !has_samples {
                    ("暂无数据".to_string(), p.text3)
                } else if let Some(ref diag) = attribution {
                    let col = if diag.is_healthy_normal {
                        p.success_text
                    } else if diag.kind == AttributionKind::InsufficientOrConflictingEvidence {
                        p.text2
                    } else {
                        p.warning
                    };
                    (diag.evidence_summary.clone(), col)
                } else {
                    ("链路无异常".to_string(), p.success_text)
                };

                card.child(
                    div()
                        .mx(px(12.0))
                        .mb(px(8.0))
                        .py(px(2.0))
                        .rounded(Radii::CONTROL)
                        .bg(p.well)
                        .flex()
                        .flex_col()
                        .child(detail_row(&p, "阶段", stage_text, p.text))
                        .child(div().mx(px(8.0)).h(px(1.0)).bg(p.line))
                        .child(detail_row(&p, "帧隔", interval_text, p.text2))
                        .child(div().mx(px(8.0)).h(px(1.0)).bg(p.line))
                        .child(detail_row(&p, "积压", queue_bitrate_text, p.text2))
                        .child(div().mx(px(8.0)).h(px(1.0)).bg(p.line))
                        .child(detail_row(&p, "归因", diag_text, diag_color)),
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

/// Compact left-aligned metric tile matching Quiet Squircle palette.
fn metric_tile(
    p: &Palette,
    value: String,
    label: &'static str,
    val_color: gpui::Hsla,
) -> impl IntoElement {
    div()
        .flex_1()
        .px(px(8.0))
        .py(px(6.0))
        .rounded(Radii::CONTROL)
        .bg(p.well)
        .flex()
        .flex_col()
        .items_start()
        .gap(px(2.0))
        .child(
            div()
                .font_family(mono_font_family())
                .text_size(px(14.5))
                .font_weight(FontWeight::BOLD)
                .text_color(val_color)
                .whitespace_nowrap()
                .child(value),
        )
        .child(
            div()
                .text_size(px(9.0))
                .font_weight(FontWeight::MEDIUM)
                .text_color(p.text3)
                .whitespace_nowrap()
                .child(label),
        )
}

/// Rolling FPS sparkline with right Y-axis labels, dashed gridlines, area fill & stroke.
fn render_fps_sparkline(
    p: &Palette,
    samples: Vec<PerfSample>,
    scale_max: f32,
    height: f32,
) -> impl IntoElement {
    let grid_line = p.line;
    let tick_color = p.text3;
    let accent = p.accent;
    let mut area_fill = p.accent;
    area_fill.a = 0.16;

    div().w_full().h(px(height)).overflow_hidden().child(
        canvas(
            |b, _, _| b,
            move |bounds, _, window, cx| {
                let w = f32::from(bounds.size.width);
                let h = f32::from(bounds.size.height);
                let axis_w = 24.0_f32;
                let plot_w = (w - axis_w).max(10.0);
                let top_pad = 5.0_f32;
                let bot_pad = 5.0_f32;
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
        .h(px(19.0))
        .px(px(8.0))
        .flex()
        .items_center()
        .gap(px(4.0))
        .child(
            div()
                .flex_shrink_0()
                .w(px(28.0))
                .text_size(px(9.0))
                .font_weight(FontWeight::MEDIUM)
                .text_color(p.text3)
                .child(label),
        )
        .child(
            div()
                .flex_1()
                .min_w_0()
                .truncate()
                .font_family(mono_font_family())
                .text_size(px(8.5))
                .text_color(value_color)
                .whitespace_nowrap()
                .overflow_hidden()
                .flex()
                .justify_end()
                .child(value),
        )
}
