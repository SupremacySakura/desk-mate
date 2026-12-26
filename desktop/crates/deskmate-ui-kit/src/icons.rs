use gpui::{svg, AssetSource, Hsla, Pixels, Result, SharedString, Styled, Svg};
use std::borrow::Cow;
use std::fs;
use std::path::PathBuf;

/// Core glyphs displayed in the Phase 0 POC showcase strip.
pub const SHOWCASE_GLYPHS: &[(&str, &str)] = &[
    ("display", "显示"),
    ("usb", "USB"),
    ("link", "连接"),
    ("performance", "性能"),
    ("diagnostics", "诊断"),
    ("settings", "设置"),
    ("touch", "触控"),
    ("keyboard", "键盘"),
    ("audio", "声音"),
    ("refresh", "刷新"),
    ("reconnect", "重连"),
    ("check", "完成"),
];

/// GPUI `AssetSource` serving Quiet Glyph SVGs directly from `shared/icons/svg/`.
///
/// Paths use the logical form `icons/<name>.svg`. Core icons also have an
/// embedded fallback so standalone binaries work even outside the repo root.
pub struct QuietGlyphAssets {
    svg_dir: PathBuf,
}

impl Default for QuietGlyphAssets {
    fn default() -> Self {
        Self::new()
    }
}

impl QuietGlyphAssets {
    pub fn new() -> Self {
        let svg_dir = resolve_shared_icons_svg_dir();
        Self { svg_dir }
    }

    pub fn svg_dir(&self) -> &PathBuf {
        &self.svg_dir
    }

    pub fn count_available_svgs(&self) -> usize {
        fs::read_dir(&self.svg_dir)
            .map(|entries| {
                entries
                    .filter_map(|e| e.ok())
                    .filter(|e| e.path().extension().and_then(|s| s.to_str()) == Some("svg"))
                    .count()
            })
            .unwrap_or(0)
    }

    fn normalize_icon_filename(path: &str) -> Option<&str> {
        let stripped = path.strip_prefix("icons/").unwrap_or(path);
        if stripped.ends_with(".svg") && !stripped.contains("..") && !stripped.contains('/') {
            Some(stripped)
        } else {
            None
        }
    }

    fn embedded_fallback(filename: &str) -> Option<&'static [u8]> {
        match filename {
            "display.svg" => Some(include_bytes!("../../../../shared/icons/svg/display.svg")),
            "usb.svg" => Some(include_bytes!("../../../../shared/icons/svg/usb.svg")),
            "link.svg" => Some(include_bytes!("../../../../shared/icons/svg/link.svg")),
            "performance.svg" => {
                Some(include_bytes!("../../../../shared/icons/svg/performance.svg"))
            }
            "diagnostics.svg" => {
                Some(include_bytes!("../../../../shared/icons/svg/diagnostics.svg"))
            }
            "settings.svg" => Some(include_bytes!("../../../../shared/icons/svg/settings.svg")),
            "close.svg" => Some(include_bytes!("../../../../shared/icons/svg/close.svg")),
            "refresh.svg" => Some(include_bytes!("../../../../shared/icons/svg/refresh.svg")),
            "reconnect.svg" => Some(include_bytes!("../../../../shared/icons/svg/reconnect.svg")),
            "check.svg" => Some(include_bytes!("../../../../shared/icons/svg/check.svg")),
            "warning.svg" => Some(include_bytes!("../../../../shared/icons/svg/warning.svg")),
            "info.svg" => Some(include_bytes!("../../../../shared/icons/svg/info.svg")),
            "chevron-up.svg" => {
                Some(include_bytes!("../../../../shared/icons/svg/chevron-up.svg"))
            }
            "chevron-down.svg" => {
                Some(include_bytes!("../../../../shared/icons/svg/chevron-down.svg"))
            }
            "drag.svg" => Some(include_bytes!("../../../../shared/icons/svg/drag.svg")),
            "power.svg" => Some(include_bytes!("../../../../shared/icons/svg/power.svg")),
            _ => None,
        }
    }
}

fn resolve_shared_icons_svg_dir() -> PathBuf {
    let manifest_rel = PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("../../../shared/icons/svg");
    if manifest_rel.is_dir() {
        return manifest_rel;
    }
    let cwd_rel = PathBuf::from("shared/icons/svg");
    if cwd_rel.is_dir() {
        return cwd_rel;
    }
    manifest_rel
}

impl AssetSource for QuietGlyphAssets {
    fn load(&self, path: &str) -> Result<Option<Cow<'static, [u8]>>> {
        let Some(filename) = Self::normalize_icon_filename(path) else {
            return Ok(None);
        };
        let disk_path = self.svg_dir.join(filename);
        if let Ok(bytes) = fs::read(&disk_path) {
            return Ok(Some(Cow::Owned(bytes)));
        }
        Ok(Self::embedded_fallback(filename).map(Cow::Borrowed))
    }

    fn list(&self, path: &str) -> Result<Vec<SharedString>> {
        if !path.is_empty() && path != "icons" && path != "icons/" {
            return Ok(Vec::new());
        }
        let mut names = Vec::new();
        if let Ok(entries) = fs::read_dir(&self.svg_dir) {
            for entry in entries.filter_map(|e| e.ok()) {
                let p = entry.path();
                if p.extension().and_then(|s| s.to_str()) == Some("svg") {
                    if let Some(file) = p.file_name().and_then(|s| s.to_str()) {
                        names.push(SharedString::from(format!("icons/{file}")));
                    }
                }
            }
        }
        names.sort();
        Ok(names)
    }
}

/// Renders a monochrome Quiet Glyph icon using `currentColor` tinting.
pub fn glyph(name: &str, size: Pixels, color: Hsla) -> Svg {
    svg()
        .path(format!("icons/{name}.svg"))
        .size(size)
        .flex_none()
        .text_color(color)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn loads_real_svgs_from_shared_icons_dir() {
        let assets = QuietGlyphAssets::new();
        assert!(
            assets.count_available_svgs() >= 30,
            "expected shared/icons/svg to contain >= 30 icons"
        );
        let bytes = assets.load("icons/display.svg").unwrap().unwrap();
        let text = std::str::from_utf8(&bytes).unwrap();
        assert!(text.contains("<svg"));
        assert!(text.contains("currentColor"));
    }

    #[test]
    fn rejects_path_traversal() {
        let assets = QuietGlyphAssets::new();
        assert!(assets.load("icons/../../Cargo.toml").unwrap().is_none());
    }
}
