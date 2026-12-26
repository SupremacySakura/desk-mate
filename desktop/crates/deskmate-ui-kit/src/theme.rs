use deskmate_app::{AccentPreset, HexColor};
use gpui::{px, rgba, Hsla, Pixels};

/// Cross-platform monospace font family for numeric telemetry, PINs, and versions.
pub const fn mono_font_family() -> &'static str {
    if cfg!(target_os = "macos") {
        "Menlo"
    } else if cfg!(target_os = "windows") {
        "Consolas"
    } else {
        "monospace"
    }
}

/// Concentric radius system matching `StudioPalette` in `apps/macos-host/Sources/StudioTheme.swift`.
pub struct Radii;

impl Radii {
    pub const CONTROL: Pixels = px(10.0);
    pub const TILE: Pixels = px(12.0);
    pub const SETTINGS_CARD: Pixels = px(16.0);
    pub const CARD: Pixels = px(18.0);
    pub const STAGE: Pixels = px(20.0);
    pub const PILL: Pixels = px(999.0);
}

/// 1:1 `StudioPalette` tokens from `apps/macos-host/Sources/StudioTheme.swift`
/// and `OinkThemeStore` dynamic accent presets (default: `amber` `#F5B82E`).
#[derive(Debug, Clone, Copy)]
pub struct Palette {
    pub is_dark: bool,
    pub surface: Hsla,
    pub card: Hsla,
    pub well: Hsla,
    pub well_hi: Hsla,
    pub fill: Hsla,
    pub pop: Hsla,
    pub hover: Hsla,
    pub line: Hsla,
    pub line2: Hsla,
    pub text: Hsla,
    pub text2: Hsla,
    pub text3: Hsla,
    pub inv: Hsla,
    pub on_inv: Hsla,
    pub success: Hsla,
    pub success_text: Hsla,
    pub success_soft: Hsla,
    pub success_border: Hsla,
    pub warning: Hsla,
    pub warning_soft: Hsla,
    pub warning_border: Hsla,
    pub danger: Hsla,
    pub danger_soft: Hsla,
    pub danger_border: Hsla,
    // Dynamic Oink accent tokens
    pub accent: Hsla,
    pub accent_deep: Hsla,
    pub accent_pressed: Hsla,
    pub on_accent: Hsla,
    pub accent_soft: Hsla,
    pub accent_border: Hsla,
    // Micro-icon capability colors (exact macOS 4-badge set)
    pub cap_display: Hsla,
    pub cap_touch: Hsla,
    pub cap_audio: Hsla,
    pub cap_mic: Hsla,
}

fn c(hex_rgba: u32) -> Hsla {
    rgba(hex_rgba).into()
}

fn hsla_rgb(r: f64, g: f64, b: f64, a: f32) -> Hsla {
    let ri = (r.clamp(0.0, 1.0) * 255.0).round() as u32;
    let gi = (g.clamp(0.0, 1.0) * 255.0).round() as u32;
    let bi = (b.clamp(0.0, 1.0) * 255.0).round() as u32;
    let ai = (a.clamp(0.0, 1.0) * 255.0).round() as u32;
    rgba((ri << 24) | (gi << 16) | (bi << 8) | ai).into()
}

impl Palette {
    pub fn resolve(is_dark: bool, preset: AccentPreset, custom_hex: &str) -> Self {
        let active_hex = if preset == AccentPreset::Custom {
            if HexColor::parse(custom_hex).is_some() {
                custom_hex
            } else {
                AccentPreset::Amber.hex()
            }
        } else {
            preset.hex()
        };

        let (ar, ag, ab) = HexColor::parse(active_hex).unwrap_or((0.961, 0.722, 0.180));
        let (dr, dg, db) = if preset == AccentPreset::Custom {
            HexColor::darkened(ar, ag, ab, 0.72)
        } else {
            HexColor::parse(preset.deep_hex()).unwrap_or((0.651, 0.431, 0.024))
        };
        let (pr, pg, pb) = HexColor::darkened(ar, ag, ab, 0.86);

        let accent = hsla_rgb(ar, ag, ab, 1.0);
        let accent_pressed = hsla_rgb(pr, pg, pb, 1.0);
        let accent_deep = if is_dark {
            accent
        } else {
            hsla_rgb(dr, dg, db, 1.0)
        };
        let on_accent = if HexColor::prefers_dark_foreground(active_hex) {
            c(0x1B1C22FF)
        } else {
            c(0xFFFFFFFF)
        };
        let accent_soft = hsla_rgb(
            ar,
            ag,
            ab,
            if is_dark {
                preset.soft_alpha_dark()
            } else {
                preset.soft_alpha_light()
            },
        );
        let accent_border = hsla_rgb(ar, ag, ab, if is_dark { 0.42 } else { 0.36 });

        if is_dark {
            // Exact Oink warm dark neutral palette
            Self {
                is_dark: true,
                surface: c(0x1B1A18FF),
                card: c(0x242321FF),
                well: c(0x141312FF),
                well_hi: c(0x292725FF),
                fill: c(0x312F2CFF),
                pop: c(0x2A2927FF),
                hover: c(0xFFFFFF0F),       // rgba(255,255,255,0.06)
                line: c(0xFFFFFF13),        // rgba(255,255,255,0.075)
                line2: c(0xFFFFFF26),       // rgba(255,255,255,0.15)
                text: c(0xF4F4F6FF),
                text2: c(0xAEACA8FF),
                text3: c(0x7A7875FF),
                inv: c(0xEEEEF0FF),
                on_inv: c(0x1B1C22FF),
                success: c(0x5FD99AFF),
                success_text: c(0x5FD99AFF),
                success_soft: c(0x5FD99A29),
                success_border: c(0x5FD99A5C),
                warning: c(0xF5B238FF),
                warning_soft: c(0x2D2415FF),
                warning_border: c(0x54411FFF),
                danger: c(0xF04452FF),
                danger_soft: c(0x3D2225FF),
                danger_border: c(0xF044526B),
                accent,
                accent_deep,
                accent_pressed,
                on_accent,
                accent_soft,
                accent_border,
                cap_display: c(0x2E7BFFFF),
                cap_touch: c(0x2FBF71FF),
                cap_audio: c(0xFF7A2FFF),
                cap_mic: c(0x8B5CF6FF),
            }
        } else {
            // Exact Oink light neutral palette
            Self {
                is_dark: false,
                surface: c(0xFFFFFFFF),
                card: c(0xFFFFFFFF),
                well: c(0xEFEFF2FF),
                well_hi: c(0xF4F4F7FF),
                fill: c(0xE9E9EEFF),
                pop: c(0xFFFFFFFF),
                hover: c(0x1B1C220D),       // rgba(27,28,34,0.05)
                line: c(0x1B1C2213),        // rgba(27,28,34,0.075)
                line2: c(0x1B1C2224),       // rgba(27,28,34,0.14)
                text: c(0x1B1C22FF),
                text2: c(0x5F606AFF),
                text3: c(0x9698A2FF),
                inv: c(0x1B1C22FF),
                on_inv: c(0xF4F4F6FF),
                success: c(0x2FBF71FF),
                success_text: c(0x17794DFF),
                success_soft: c(0x2FBF7124),
                success_border: c(0x2FBF7157),
                warning: c(0xB25E09FF),
                warning_soft: c(0xFEF6E7FF),
                warning_border: c(0xF9DFA8FF),
                danger: c(0xF04452FF),
                danger_soft: c(0xFDE5E7FF),
                danger_border: c(0xF044524D),
                accent,
                accent_deep,
                accent_pressed,
                on_accent,
                accent_soft,
                accent_border,
                cap_display: c(0x2E7BFFFF),
                cap_touch: c(0x2FBF71FF),
                cap_audio: c(0xFF7A2FFF),
                cap_mic: c(0x8B5CF6FF),
            }
        }
    }

    pub fn for_mode(is_dark: bool) -> Self {
        Self::resolve(is_dark, AccentPreset::Amber, AccentPreset::Amber.hex())
    }
}
