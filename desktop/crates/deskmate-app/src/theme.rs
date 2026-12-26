use serde::{Deserialize, Serialize};

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum AppearanceMode {
    #[default]
    System,
    Light,
    Dark,
}

impl AppearanceMode {
    pub const ALL: [Self; 3] = [Self::System, Self::Light, Self::Dark];

    pub fn resolve_dark(self, system_is_dark: bool) -> bool {
        match self {
            AppearanceMode::System => system_is_dark,
            AppearanceMode::Light => false,
            AppearanceMode::Dark => true,
        }
    }

    pub fn label(self) -> &'static str {
        match self {
            AppearanceMode::System => "跟随系统",
            AppearanceMode::Light => "浅色",
            AppearanceMode::Dark => "深色",
        }
    }

    pub fn parse_str(raw: &str) -> Option<Self> {
        match raw.trim().to_ascii_lowercase().as_str() {
            "system" => Some(Self::System),
            "light" => Some(Self::Light),
            "dark" => Some(Self::Dark),
            _ => None,
        }
    }
}

/// Exact `OinkAccentPreset` from `apps/macos-host/Sources/OinkTheme.swift`.
/// Default is `Amber` (`#F5B82E`).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum AccentPreset {
    #[default]
    Amber,
    Pink,
    Blue,
    Teal,
    Violet,
    Orange,
    Custom,
}

impl AccentPreset {
    pub const BUILT_IN: [Self; 6] = [
        Self::Amber,
        Self::Pink,
        Self::Blue,
        Self::Teal,
        Self::Violet,
        Self::Orange,
    ];

    pub fn label(self) -> &'static str {
        match self {
            Self::Amber => "琥珀黄",
            Self::Pink => "珊瑚粉",
            Self::Blue => "极光蓝",
            Self::Teal => "鸿蒙青",
            Self::Violet => "丁香紫",
            Self::Orange => "活力橙",
            Self::Custom => "自定义",
        }
    }

    pub fn hex(self) -> &'static str {
        match self {
            Self::Amber => "#F5B82E",
            Self::Pink => "#FF6B8E",
            Self::Blue => "#2E7BFF",
            Self::Teal => "#0D9488",
            Self::Violet => "#8B5CF6",
            Self::Orange => "#FF7A2F",
            Self::Custom => "#F5B82E",
        }
    }

    pub fn deep_hex(self) -> &'static str {
        match self {
            Self::Amber => "#A66E06",
            Self::Pink => "#D42E62",
            Self::Blue => "#1D5FD1",
            Self::Teal => "#0F766E",
            Self::Violet => "#6D28D9",
            Self::Orange => "#C2470A",
            Self::Custom => "#A66E06",
        }
    }

    pub fn soft_alpha_light(self) -> f32 {
        match self {
            Self::Amber => 0.22,
            Self::Pink | Self::Violet | Self::Orange | Self::Custom => 0.18,
            Self::Blue | Self::Teal => 0.16,
        }
    }

    pub fn soft_alpha_dark(self) -> f32 {
        match self {
            Self::Amber => 0.22,
            _ => 0.20,
        }
    }

    pub fn parse_str(raw: &str) -> Option<Self> {
        match raw.trim().to_ascii_lowercase().as_str() {
            "amber" => Some(Self::Amber),
            "pink" => Some(Self::Pink),
            "blue" => Some(Self::Blue),
            "teal" => Some(Self::Teal),
            "violet" => Some(Self::Violet),
            "orange" => Some(Self::Orange),
            "custom" => Some(Self::Custom),
            _ => None,
        }
    }
}

pub struct HexColor;

impl HexColor {
    pub fn parse(raw: &str) -> Option<(f64, f64, f64)> {
        let cleaned = raw.trim().strip_prefix('#').unwrap_or(raw.trim());
        if cleaned.len() != 6 || !cleaned.chars().all(|c| c.is_ascii_hexdigit()) {
            return None;
        }
        let val = u32::from_str_radix(cleaned, 16).ok()?;
        let r = ((val >> 16) & 0xFF) as f64 / 255.0;
        let g = ((val >> 8) & 0xFF) as f64 / 255.0;
        let b = (val & 0xFF) as f64 / 255.0;
        Some((r, g, b))
    }

    pub fn normalize(raw: &str) -> Option<String> {
        let (r, g, b) = Self::parse(raw)?;
        Some(Self::format(r, g, b))
    }

    pub fn format(r: f64, g: f64, b: f64) -> String {
        let ri = (r.clamp(0.0, 1.0) * 255.0).round() as u8;
        let gi = (g.clamp(0.0, 1.0) * 255.0).round() as u8;
        let bi = (b.clamp(0.0, 1.0) * 255.0).round() as u8;
        format!("#{ri:02X}{gi:02X}{bi:02X}")
    }

    pub fn relative_luminance(r: f64, g: f64, b: f64) -> f64 {
        let lin = |c: f64| {
            if c <= 0.03928 {
                c / 12.92
            } else {
                ((c + 0.055) / 1.055).powf(2.4)
            }
        };
        0.2126 * lin(r) + 0.7152 * lin(g) + 0.0722 * lin(b)
    }

    /// Matches `OinkHexColor.prefersDarkForeground(hex:)`: luminance > 0.44 -> `#1B1C22`, else `#FFFFFF`.
    pub fn prefers_dark_foreground(hex: &str) -> bool {
        let Some((r, g, b)) = Self::parse(hex) else {
            return true;
        };
        Self::relative_luminance(r, g, b) > 0.44
    }

    pub fn darkened(r: f64, g: f64, b: f64, factor: f64) -> (f64, f64, f64) {
        (
            (r * factor).clamp(0.0, 1.0),
            (g * factor).clamp(0.0, 1.0),
            (b * factor).clamp(0.0, 1.0),
        )
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn default_accent_is_amber_with_dark_foreground() {
        assert_eq!(AccentPreset::default(), AccentPreset::Amber);
        assert_eq!(AccentPreset::Amber.hex(), "#F5B82E");
        assert!(HexColor::prefers_dark_foreground("#F5B82E"));
        assert!(!HexColor::prefers_dark_foreground("#2E7BFF"));
        assert!(!HexColor::prefers_dark_foreground("#8B5CF6"));
        assert_eq!(HexColor::normalize("f5b82e").as_deref(), Some("#F5B82E"));
        assert!(HexColor::normalize("not-a-color").is_none());
    }
}
