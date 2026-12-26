use crate::theme::Palette;
use deskmate_app::ClientPlatform;
use gpui::{
    canvas, div, fill, point, prelude::*, px, quad, rgba, size, BorderStyle, Bounds, Hsla,
    PathBuilder, Styled,
};

/// 1:1 `OinkBrandLogo`: overlapping dual-display mark from `StudioTheme.swift`.
pub fn oink_brand_logo(logo_size: f32, accent: Hsla) -> impl IntoElement {
    let mut fill_accent = accent;
    fill_accent.a = 0.24;

    div().size(px(logo_size)).flex_none().child(
        canvas(
            |bounds, _, _| bounds,
            move |bounds, _, window, _| {
                let w = f32::from(bounds.size.width);
                let h = f32::from(bounds.size.height);
                let back = Bounds::new(
                    point(bounds.origin.x + px(w * 0.08), bounds.origin.y + px(h * 0.16)),
                    size(px(w * 0.56), px(h * 0.44)),
                );
                let front = Bounds::new(
                    point(bounds.origin.x + px(w * 0.42), bounds.origin.y + px(h * 0.42)),
                    size(px(w * 0.50), px(h * 0.44)),
                );
                window.paint_quad(quad(
                    back,
                    px(2.2),
                    gpui::transparent_black(),
                    px(2.0),
                    accent,
                    BorderStyle::Solid,
                ));
                window.paint_quad(quad(
                    front,
                    px(2.2),
                    fill_accent,
                    px(2.0),
                    accent,
                    BorderStyle::Solid,
                ));
            },
        )
        .size_full(),
    )
}

/// 1:1 `OinkSignalBars`: 3-bar signal strength indicator (`[4.0, 7.0, 10.5]`).
pub fn oink_signal_bars(quality: u8, active_color: Hsla, inactive_color: Hsla) -> impl IntoElement {
    let heights = [4.0_f32, 7.0, 10.5];
    div()
        .flex()
        .items_end()
        .gap(px(1.5))
        .h(px(11.0))
        .children(heights.iter().enumerate().map(move |(i, h)| {
            let color = if (i as u8) < quality {
                active_color
            } else {
                inactive_color
            };
            div().w(px(2.5)).h(px(*h)).rounded(px(1.0)).bg(color)
        }))
}

/// Platform OS mark matching `PlatformGlyph` in `StudioTheme.swift` (pure vector, zero emoji).
pub fn platform_glyph(
    platform: ClientPlatform,
    active: bool,
    dimmed: bool,
    icon_size: f32,
    p: &Palette,
    cutout_bg: Hsla,
) -> impl IntoElement {
    let text_color = p.text;
    let muted_color = p.text3;
    let accent = p.accent;
    let tint = if dimmed {
        let mut c = muted_color;
        c.a *= 0.72;
        c
    } else {
        match platform {
            ClientPlatform::MacOS => text_color,
            ClientPlatform::Windows => rgba(0x0078D4FF).into(),
            ClientPlatform::HarmonyOS => rgba(0xCF0A2CFF).into(),
            ClientPlatform::Android => {
                if active {
                    rgba(0x2FBF71FF).into()
                } else {
                    text_color
                }
            }
            ClientPlatform::Unknown => {
                if active {
                    accent
                } else {
                    muted_color
                }
            }
        }
    };

    div().size(px(icon_size)).flex_none().child(
        canvas(
            |bounds, _, _| bounds,
            move |bounds, _, window, _| {
                let w = f32::from(bounds.size.width);
                let h = f32::from(bounds.size.height);
                let ox = bounds.origin.x;
                let oy = bounds.origin.y;
                match platform {
                    ClientPlatform::MacOS => {
                        // Crisp minimal monitor + stand silhouette
                        let screen = Bounds::new(
                            point(ox + px(w * 0.12), oy + px(h * 0.16)),
                            size(px(w * 0.76), px(h * 0.54)),
                        );
                        window.paint_quad(quad(
                            screen,
                            px(2.8),
                            gpui::transparent_black(),
                            px(1.6),
                            tint,
                            BorderStyle::Solid,
                        ));
                        window.paint_quad(fill(
                            Bounds::new(
                                point(ox + px(w * 0.44), oy + px(h * 0.70)),
                                size(px(w * 0.12), px(h * 0.11)),
                            ),
                            tint,
                        ));
                        window.paint_quad(fill(
                            Bounds::new(
                                point(ox + px(w * 0.28), oy + px(h * 0.81)),
                                size(px(w * 0.44), px(h * 0.08)),
                            ),
                            tint,
                        ));
                    }
                    ClientPlatform::Windows => {
                        let pad = w * 0.14;
                        let gap = w * 0.08;
                        let pane = (w - pad * 2.0 - gap) * 0.5;
                        for (dx, dy) in [
                            (pad, pad),
                            (pad + pane + gap, pad),
                            (pad, pad + pane + gap),
                            (pad + pane + gap, pad + pane + gap),
                        ] {
                            window.paint_quad(quad(
                                Bounds::new(
                                    point(ox + px(dx), oy + px(dy)),
                                    size(px(pane), px(pane)),
                                ),
                                px(1.2),
                                tint,
                                px(0.0),
                                tint,
                                BorderStyle::Solid,
                            ));
                        }
                    }
                    ClientPlatform::HarmonyOS => {
                        // Exact symmetric Bezier petal fan matching `StudioTheme.swift` PlatformGlyph.
                        let pt = |nx: f32, ny: f32, mirror: bool| {
                            point(
                                ox + px((if mirror { 1.0 - nx } else { nx }) * w),
                                oy + px(ny * h),
                            )
                        };
                        for mirror in [false, true] {
                            let mut p1 = PathBuilder::fill();
                            p1.move_to(pt(0.528, 0.680, mirror));
                            p1.cubic_bezier_to(
                                pt(0.572, 0.125, mirror),
                                pt(0.506, 0.470, mirror),
                                pt(0.514, 0.250, mirror),
                            );
                            p1.cubic_bezier_to(
                                pt(0.715, 0.340, mirror),
                                pt(0.710, 0.135, mirror),
                                pt(0.748, 0.220, mirror),
                            );
                            p1.curve_to(pt(0.538, 0.680, mirror), pt(0.640, 0.520, mirror));
                            p1.close();
                            if let Ok(path) = p1.build() {
                                window.paint_path(path, tint);
                            }

                            let mut p2 = PathBuilder::fill();
                            p2.move_to(pt(0.572, 0.702, mirror));
                            p2.curve_to(pt(0.845, 0.258, mirror), pt(0.700, 0.455, mirror));
                            p2.cubic_bezier_to(
                                pt(0.892, 0.495, mirror),
                                pt(0.938, 0.345, mirror),
                                pt(0.948, 0.430, mirror),
                            );
                            p2.curve_to(pt(0.585, 0.714, mirror), pt(0.760, 0.615, mirror));
                            p2.close();
                            if let Ok(path) = p2.build() {
                                window.paint_path(path, tint);
                            }

                            let mut p3 = PathBuilder::fill();
                            p3.move_to(pt(0.594, 0.742, mirror));
                            p3.curve_to(pt(0.986, 0.514, mirror), pt(0.805, 0.610, mirror));
                            p3.cubic_bezier_to(
                                pt(0.842, 0.746, mirror),
                                pt(0.998, 0.635, mirror),
                                pt(0.932, 0.720, mirror),
                            );
                            p3.line_to(pt(0.594, 0.748, mirror));
                            p3.close();
                            if let Ok(path) = p3.build() {
                                window.paint_path(path, tint);
                            }

                            let mut p4 = PathBuilder::fill();
                            p4.move_to(pt(0.594, 0.774, mirror));
                            p4.line_to(pt(0.904, 0.780, mirror));
                            p4.cubic_bezier_to(
                                pt(0.594, 0.782, mirror),
                                pt(0.822, 0.895, mirror),
                                pt(0.742, 0.902, mirror),
                            );
                            p4.close();
                            if let Ok(path) = p4.build() {
                                window.paint_path(path, tint);
                            }
                        }
                    }
                    ClientPlatform::Android => {
                        // Rounded dome head + antennae + cutout eyes
                        let head = Bounds::new(
                            point(ox + px(w * 0.12), oy + px(h * 0.34)),
                            size(px(w * 0.76), px(h * 0.44)),
                        );
                        window.paint_quad(quad(
                            head,
                            px(w * 0.36),
                            tint,
                            px(0.0),
                            tint,
                            BorderStyle::Solid,
                        ));
                        // Flat lower half of dome
                        window.paint_quad(fill(
                            Bounds::new(
                                point(ox + px(w * 0.12), oy + px(h * 0.58)),
                                size(px(w * 0.76), px(h * 0.20)),
                            ),
                            tint,
                        ));
                        let mut ant = PathBuilder::stroke(px((icon_size * 0.08).max(1.3)));
                        ant.move_to(point(ox + px(w * 0.34), oy + px(h * 0.38)));
                        ant.line_to(point(ox + px(w * 0.22), oy + px(h * 0.16)));
                        ant.move_to(point(ox + px(w * 0.66), oy + px(h * 0.38)));
                        ant.line_to(point(ox + px(w * 0.78), oy + px(h * 0.16)));
                        if let Ok(path) = ant.build() {
                            window.paint_path(path, tint);
                        }
                        let er = (icon_size * 0.06).max(1.1);
                        for ex in [0.36_f32, 0.64] {
                            window.paint_quad(quad(
                                Bounds::new(
                                    point(ox + px(w * ex - er), oy + px(h * 0.58 - er)),
                                    size(px(er * 2.0), px(er * 2.0)),
                                ),
                                px(er),
                                cutout_bg,
                                px(0.0),
                                cutout_bg,
                                BorderStyle::Solid,
                            ));
                        }
                    }
                    ClientPlatform::Unknown => {
                        let tab = Bounds::new(
                            point(ox + px(w * 0.12), oy + px(h * 0.22)),
                            size(px(w * 0.76), px(h * 0.56)),
                        );
                        window.paint_quad(quad(
                            tab,
                            px(3.0),
                            gpui::transparent_black(),
                            px(1.5),
                            tint,
                            BorderStyle::Solid,
                        ));
                    }
                }
            },
        )
        .size_full(),
    )
}

pub fn sidebar_toggle_icon(s: f32, color: Hsla) -> impl IntoElement {
    div().size(px(s)).flex_none().child(
        canvas(
            |b, _, _| b,
            move |b, _, window, _| {
                let w = f32::from(b.size.width);
                let h = f32::from(b.size.height);
                let outer = Bounds::new(
                    point(b.origin.x + px(1.0), b.origin.y + px(2.0)),
                    size(px(w - 2.0), px(h - 4.0)),
                );
                window.paint_quad(quad(
                    outer,
                    px(2.5),
                    gpui::transparent_black(),
                    px(1.4),
                    color,
                    BorderStyle::Solid,
                ));
                window.paint_quad(fill(
                    Bounds::new(
                        point(b.origin.x + px(w * 0.36), b.origin.y + px(2.5)),
                        size(px(1.3), px(h - 5.0)),
                    ),
                    color,
                ));
            },
        )
        .size_full(),
    )
}

pub fn plus_icon(s: f32, color: Hsla) -> impl IntoElement {
    div().size(px(s)).flex_none().child(
        canvas(
            |b, _, _| b,
            move |b, _, window, _| {
                let w = f32::from(b.size.width);
                let h = f32::from(b.size.height);
                let t = 1.6_f32;
                let pad = w * 0.18;
                window.paint_quad(fill(
                    Bounds::new(
                        point(b.origin.x + px(pad), b.origin.y + px((h - t) * 0.5)),
                        size(px(w - pad * 2.0), px(t)),
                    ),
                    color,
                ));
                window.paint_quad(fill(
                    Bounds::new(
                        point(b.origin.x + px((w - t) * 0.5), b.origin.y + px(pad)),
                        size(px(t), px(h - pad * 2.0)),
                    ),
                    color,
                ));
            },
        )
        .size_full(),
    )
}

pub fn search_icon(s: f32, color: Hsla) -> impl IntoElement {
    div().size(px(s)).flex_none().child(
        canvas(
            |b, _, _| b,
            move |b, _, window, _| {
                let w = f32::from(b.size.width);
                let r = w * 0.32;
                window.paint_quad(quad(
                    Bounds::new(
                        point(b.origin.x + px(w * 0.12), b.origin.y + px(w * 0.12)),
                        size(px(r * 2.0), px(r * 2.0)),
                    ),
                    px(r),
                    gpui::transparent_black(),
                    px(1.4),
                    color,
                    BorderStyle::Solid,
                ));
                let mut handle = PathBuilder::stroke(px(1.4));
                handle.move_to(point(b.origin.x + px(w * 0.64), b.origin.y + px(w * 0.64)));
                handle.line_to(point(b.origin.x + px(w * 0.88), b.origin.y + px(w * 0.88)));
                if let Ok(path) = handle.build() {
                    window.paint_path(path, color);
                }
            },
        )
        .size_full(),
    )
}

pub fn scope_icon(s: f32, color: Hsla) -> impl IntoElement {
    div().size(px(s)).flex_none().child(
        canvas(
            |b, _, _| b,
            move |b, _, window, _| {
                let w = f32::from(b.size.width);
                let r = w * 0.30;
                window.paint_quad(quad(
                    Bounds::new(
                        point(b.origin.x + px((w - r * 2.0) * 0.5), b.origin.y + px((w - r * 2.0) * 0.5)),
                        size(px(r * 2.0), px(r * 2.0)),
                    ),
                    px(r),
                    gpui::transparent_black(),
                    px(1.3),
                    color,
                    BorderStyle::Solid,
                ));
                window.paint_quad(fill(
                    Bounds::new(
                        point(b.origin.x + px(w * 0.08), b.origin.y + px(w * 0.5 - 0.6)),
                        size(px(w * 0.84), px(1.2)),
                    ),
                    color,
                ));
                window.paint_quad(fill(
                    Bounds::new(
                        point(b.origin.x + px(w * 0.5 - 0.6), b.origin.y + px(w * 0.08)),
                        size(px(1.2), px(w * 0.84)),
                    ),
                    color,
                ));
            },
        )
        .size_full(),
    )
}

/// Quiet Glyph standard microphone icon (24px grid, 1.5px rounded stroke proportions):
/// capsule head + U-shaped cradle + stem + base bar; diagonal slash when `muted`.
pub fn mic_icon(s: f32, color: Hsla, muted: bool) -> impl IntoElement {
    div().size(px(s)).flex_none().child(
        canvas(
            |b, _, _| b,
            move |b, _, window, _| {
                let w = f32::from(b.size.width);
                let h = f32::from(b.size.height);
                let ox = b.origin.x;
                let oy = b.origin.y;
                let stroke = (s * 0.085).max(1.1);
                let pt = |nx: f32, ny: f32| point(ox + px(nx * w), oy + px(ny * h));

                // Capsule head (rounded pill)
                let cap_w = w * 0.28;
                let cap_h = h * 0.44;
                window.paint_quad(quad(
                    Bounds::new(
                        point(ox + px((w - cap_w) * 0.5), oy + px(h * 0.12)),
                        size(px(cap_w), px(cap_h)),
                    ),
                    px(cap_w * 0.5),
                    gpui::transparent_black(),
                    px(stroke),
                    color,
                    BorderStyle::Solid,
                ));

                // U-shaped cradle around lower capsule
                let mut cradle = PathBuilder::stroke(px(stroke));
                cradle.move_to(pt(0.24, 0.42));
                cradle.cubic_bezier_to(pt(0.24, 0.72), pt(0.76, 0.72), pt(0.76, 0.42));
                // Stem & base bar
                cradle.move_to(pt(0.50, 0.67));
                cradle.line_to(pt(0.50, 0.86));
                cradle.move_to(pt(0.34, 0.86));
                cradle.line_to(pt(0.66, 0.86));
                if muted {
                    cradle.move_to(pt(0.20, 0.18));
                    cradle.line_to(pt(0.82, 0.82));
                }
                if let Ok(path) = cradle.build() {
                    window.paint_path(path, color);
                }
            },
        )
        .size_full(),
    )
}

/// 45°-tilted pushpin icon matching SF Symbol `pin.fill` / `pin`.
pub fn pin_icon(s: f32, color: Hsla, filled: bool) -> impl IntoElement {
    div().size(px(s)).flex_none().child(
        canvas(
            |b, _, _| b,
            move |b, _, window, _| {
                let w = f32::from(b.size.width);
                let h = f32::from(b.size.height);
                let ox = b.origin.x;
                let oy = b.origin.y;
                let pt = |nx: f32, ny: f32| point(ox + px(nx * w), oy + px(ny * h));

                // Tilted pushpin body along top-right -> bottom-left diagonal
                let mut body = if filled {
                    PathBuilder::fill()
                } else {
                    PathBuilder::stroke(px(1.25))
                };
                body.move_to(pt(0.60, 0.14));
                body.line_to(pt(0.86, 0.40));
                body.line_to(pt(0.74, 0.50));
                body.line_to(pt(0.62, 0.46));
                body.line_to(pt(0.48, 0.60));
                body.line_to(pt(0.56, 0.72));
                body.line_to(pt(0.28, 0.44));
                body.line_to(pt(0.40, 0.52));
                body.line_to(pt(0.54, 0.38));
                body.line_to(pt(0.50, 0.26));
                body.close();
                if let Ok(path) = body.build() {
                    window.paint_path(path, color);
                }

                // Needle pointing bottom-left
                let mut needle = PathBuilder::stroke(px(1.3));
                needle.move_to(pt(0.40, 0.60));
                needle.line_to(pt(0.16, 0.84));
                if let Ok(path) = needle.build() {
                    window.paint_path(path, color);
                }
            },
        )
        .size_full(),
    )
}

pub fn expand_collapse_icon(expand: bool, s: f32, color: Hsla) -> impl IntoElement {
    div().size(px(s)).flex_none().child(
        canvas(
            |b, _, _| b,
            move |b, _, window, _| {
                let w = f32::from(b.size.width);
                let mut pb = PathBuilder::stroke(px(1.3));
                if expand {
                    pb.move_to(point(b.origin.x + px(w * 0.20), b.origin.y + px(w * 0.46)));
                    pb.line_to(point(b.origin.x + px(w * 0.20), b.origin.y + px(w * 0.20)));
                    pb.line_to(point(b.origin.x + px(w * 0.46), b.origin.y + px(w * 0.20)));
                    pb.move_to(point(b.origin.x + px(w * 0.80), b.origin.y + px(w * 0.54)));
                    pb.line_to(point(b.origin.x + px(w * 0.80), b.origin.y + px(w * 0.80)));
                    pb.line_to(point(b.origin.x + px(w * 0.54), b.origin.y + px(w * 0.80)));
                } else {
                    pb.move_to(point(b.origin.x + px(w * 0.44), b.origin.y + px(w * 0.18)));
                    pb.line_to(point(b.origin.x + px(w * 0.44), b.origin.y + px(w * 0.44)));
                    pb.line_to(point(b.origin.x + px(w * 0.18), b.origin.y + px(w * 0.44)));
                    pb.move_to(point(b.origin.x + px(w * 0.56), b.origin.y + px(w * 0.82)));
                    pb.line_to(point(b.origin.x + px(w * 0.56), b.origin.y + px(w * 0.56)));
                    pb.line_to(point(b.origin.x + px(w * 0.82), b.origin.y + px(w * 0.56)));
                }
                if let Ok(path) = pb.build() {
                    window.paint_path(path, color);
                }
            },
        )
        .size_full(),
    )
}

/// Deterministic crisp vector QR-style matrix for the Add Device wireless pairing card.
pub fn qr_matrix_canvas(seed: u64, fg: Hsla, bg: Hsla, panel_size: f32) -> impl IntoElement {
    div().size(px(panel_size)).bg(bg).child(
        canvas(
            |b, _, _| b,
            move |b, _, window, _| {
                let n = 21_usize;
                let cell = f32::from(b.size.width) / n as f32;
                let is_finder = |r: usize, c: usize, ox: usize, oy: usize| -> Option<bool> {
                    if r >= oy && r < oy + 7 && c >= ox && c < ox + 7 {
                        let lr = r - oy;
                        let lc = c - ox;
                        let outer = lr == 0 || lr == 6 || lc == 0 || lc == 6;
                        let inner = (2..=4).contains(&lr) && (2..=4).contains(&lc);
                        return Some(outer || inner);
                    }
                    None
                };

                for r in 0..n {
                    for c in 0..n {
                        let dark = if let Some(v) = is_finder(r, c, 0, 0) {
                            v
                        } else if let Some(v) = is_finder(r, c, n - 7, 0) {
                            v
                        } else if let Some(v) = is_finder(r, c, 0, n - 7) {
                            v
                        } else if (r < 8 && c < 8) || (r < 8 && c >= n - 8) || (r >= n - 8 && c < 8)
                        {
                            false
                        } else {
                            let h = seed
                                .wrapping_mul(6364136223846793005)
                                .wrapping_add((r as u64 * 31 + c as u64 * 17) ^ 0x9E3779B97F4A7C15);
                            ((h >> ((r + c) % 24)) & 1) == 1
                        };
                        if dark {
                            window.paint_quad(fill(
                                Bounds::new(
                                    point(
                                        b.origin.x + px(c as f32 * cell),
                                        b.origin.y + px(r as f32 * cell),
                                    ),
                                    size(px(cell + 0.3), px(cell + 0.3)),
                                ),
                                fg,
                            ));
                        }
                    }
                }
            },
        )
        .size_full(),
    )
}
