use crate::config::{ConfigV2, PairedDeviceV2};
use crate::theme::{AccentPreset, AppearanceMode, HexColor};
use serde::Deserialize;
use std::collections::HashMap;
use std::fs;
use std::path::Path;

#[derive(Debug, Default, Clone, PartialEq, Eq)]
pub struct ImportReport {
    pub macos_devices_imported: usize,
    pub macos_snapback_seen: bool,
    pub macos_oink_prefs_imported: bool,
    pub windows_prefs_imported: bool,
    pub warnings: Vec<String>,
}

/// Legacy macOS `PairedDeviceStore` JSON entry (subset of camelCase fields).
#[derive(Debug, Deserialize)]
#[serde(rename_all = "camelCase")]
struct LegacyMacosDevice {
    id: String,
    default_name: String,
    #[serde(default)]
    custom_name: Option<String>,
    #[serde(default)]
    serial: String,
    #[serde(default)]
    manufacturer: String,
    #[serde(default = "default_true")]
    allowed: bool,
    #[serde(default)]
    last_resolution: Option<String>,
    #[serde(default)]
    preferred_position: Option<String>,
    #[serde(default)]
    preferred_scale_preset: Option<String>,
    #[serde(default)]
    manual_connect_only: Option<bool>,
    #[serde(default)]
    platform: Option<String>,
}

fn default_true() -> bool {
    true
}

/// Legacy Windows `HostPreferences` (`settings.json`) schema (snake_case + legacy camelCase alias).
#[derive(Debug, Deserialize)]
struct LegacyWindowsPrefs {
    #[serde(default)]
    auto_virtual_display: Option<bool>,
    #[serde(default)]
    window_snapback_enabled: Option<bool>,
    #[serde(default)]
    default_position: Option<String>,
    #[serde(default)]
    default_virtual_scale_percent: Option<i32>,
    #[serde(default)]
    allow_input: Option<bool>,
    #[serde(default, alias = "clipboardSyncEnabled")]
    clipboard_sync_enabled: Option<bool>,
    #[serde(default)]
    touch_input_mode: Option<String>,
    #[serde(default)]
    multi_finger_gesture_mode: Option<String>,
    #[serde(default)]
    auto_start_service: Option<bool>,
    #[serde(default)]
    auto_connect_on_plug: Option<bool>,
    #[serde(default)]
    auto_check_updates: Option<bool>,
    #[serde(default)]
    lan_service_enabled: Option<bool>,
    #[serde(default)]
    lan_tcp_port: Option<u16>,
    #[serde(default)]
    preferred_monitor_name: Option<String>,
    #[serde(default)]
    update_mirror_prefix: Option<String>,
    #[serde(default)]
    skipped_update_version: Option<String>,
}

/// Imports macOS `oink.*` UserDefaults keys exported as a flat JSON object.
pub fn import_macos_oink_defaults_map(cfg: &mut ConfigV2, map: &HashMap<String, serde_json::Value>) -> bool {
    let mut changed = false;
    if let Some(raw) = map.get("oink.appearanceMode").and_then(|v| v.as_str()) {
        if let Some(mode) = AppearanceMode::parse_str(raw) {
            cfg.appearance = mode;
            changed = true;
        }
    }
    if let Some(raw) = map.get("oink.accentPreset").and_then(|v| v.as_str()) {
        if let Some(preset) = AccentPreset::parse_str(raw) {
            cfg.accent_preset = preset;
            changed = true;
        }
    }
    if let Some(raw) = map.get("oink.customAccentHex").and_then(|v| v.as_str()) {
        if let Some(hex) = HexColor::normalize(raw) {
            cfg.custom_accent_hex = hex;
            changed = true;
        }
    }
    if let Some(v) = map.get("oink.reduceMotion").and_then(|v| v.as_bool()) {
        cfg.reduced_motion = v;
        changed = true;
    }
    if let Some(v) = map.get("oink.sidebarCollapsed").and_then(|v| v.as_bool()) {
        cfg.sidebar_collapsed = v;
        changed = true;
    }
    if let Some(v) = map.get("oink.perfMonitor.miniMode").and_then(|v| v.as_bool()) {
        cfg.floating_panel.mini_mode = v;
        changed = true;
    }
    if let Some(v) = map.get("oink.perfMonitor.pinned").and_then(|v| v.as_bool()) {
        cfg.floating_panel.pinned = v;
        changed = true;
    }
    if let Some(v) = map
        .get("oink.perfMonitor.detailsExpanded")
        .and_then(|v| v.as_bool())
    {
        cfg.floating_panel.details_expanded = v;
        changed = true;
    }
    changed
}

/// Losslessly imports legacy macOS and Windows config files into `ConfigV2`.
///
/// Design invariant (D8): legacy source files are NEVER modified or deleted.
pub fn import_legacy_configs(
    macos_paired_devices_path: Option<&Path>,
    macos_snapback_path: Option<&Path>,
    windows_settings_path: Option<&Path>,
) -> (ConfigV2, ImportReport) {
    import_legacy_configs_with_oink(
        macos_paired_devices_path,
        macos_snapback_path,
        None,
        windows_settings_path,
    )
}

pub fn import_legacy_configs_with_oink(
    macos_paired_devices_path: Option<&Path>,
    macos_snapback_path: Option<&Path>,
    macos_oink_defaults_path: Option<&Path>,
    windows_settings_path: Option<&Path>,
) -> (ConfigV2, ImportReport) {
    let mut cfg = ConfigV2::default();
    let mut report = ImportReport::default();

    if let Some(path) = macos_paired_devices_path {
        if path.exists() {
            match fs::read(path)
                .ok()
                .and_then(|bytes| serde_json::from_slice::<Vec<LegacyMacosDevice>>(&bytes).ok())
            {
                Some(devices) => {
                    for dev in devices {
                        cfg.paired_devices.push(PairedDeviceV2 {
                            id: dev.id,
                            default_name: dev.default_name,
                            custom_name: dev.custom_name,
                            serial: dev.serial,
                            manufacturer: dev.manufacturer,
                            allowed: dev.allowed,
                            platform: dev.platform,
                            last_resolution: dev.last_resolution,
                            preferred_position: dev.preferred_position,
                            preferred_scale_preset: dev.preferred_scale_preset,
                            manual_connect_only: dev.manual_connect_only.unwrap_or(false),
                            source: "macos_legacy".to_string(),
                        });
                    }
                    report.macos_devices_imported = cfg.paired_devices.len();
                    cfg.legacy_import_meta.imported_macos_paired_devices = true;
                    cfg.legacy_import_meta
                        .source_paths_preserved
                        .push(path.display().to_string());
                }
                None => {
                    report.warnings.push(format!(
                        "无法解析旧 macOS 配对设备文件: {}",
                        path.display()
                    ));
                }
            }
        }
    }

    if let Some(path) = macos_snapback_path {
        if path.exists() {
            let valid_json = fs::read(path)
                .ok()
                .and_then(|bytes| serde_json::from_slice::<serde_json::Value>(&bytes).ok())
                .is_some();
            if valid_json {
                report.macos_snapback_seen = true;
                cfg.legacy_import_meta.imported_macos_snapback = true;
                cfg.legacy_import_meta
                    .source_paths_preserved
                    .push(path.display().to_string());
            } else {
                report.warnings.push(format!(
                    "无法解析旧 macOS 窗口回弹文件: {}",
                    path.display()
                ));
            }
        }
    }

    if let Some(path) = macos_oink_defaults_path {
        if path.exists() {
            match fs::read(path)
                .ok()
                .and_then(|bytes| {
                    serde_json::from_slice::<HashMap<String, serde_json::Value>>(&bytes).ok()
                }) {
                Some(map) => {
                    if import_macos_oink_defaults_map(&mut cfg, &map) {
                        report.macos_oink_prefs_imported = true;
                        cfg.legacy_import_meta.imported_macos_oink_prefs = true;
                        cfg.legacy_import_meta
                            .source_paths_preserved
                            .push(path.display().to_string());
                    }
                }
                None => {
                    report.warnings.push(format!(
                        "无法解析旧 macOS Oink 外观偏好文件: {}",
                        path.display()
                    ));
                }
            }
        }
    }

    if let Some(path) = windows_settings_path {
        if path.exists() {
            match fs::read(path)
                .ok()
                .and_then(|bytes| serde_json::from_slice::<LegacyWindowsPrefs>(&bytes).ok())
            {
                Some(win) => {
                    let prefs = &mut cfg.preferences;
                    if let Some(v) = win.auto_virtual_display {
                        prefs.auto_virtual_display = v;
                    }
                    if let Some(v) = win.window_snapback_enabled {
                        prefs.window_snapback_enabled = v;
                    }
                    if let Some(v) = win.default_position {
                        prefs.default_position = v;
                    }
                    if let Some(v) = win.default_virtual_scale_percent {
                        prefs.default_virtual_scale_percent = v;
                    }
                    if let Some(v) = win.allow_input {
                        prefs.allow_input = v;
                    }
                    if let Some(v) = win.clipboard_sync_enabled {
                        prefs.clipboard_sync_enabled = v;
                    }
                    if let Some(v) = win.touch_input_mode {
                        prefs.touch_input_mode = v;
                    }
                    if let Some(v) = win.multi_finger_gesture_mode {
                        prefs.multi_finger_gesture_mode = v;
                    }
                    if let Some(v) = win.auto_start_service {
                        prefs.auto_start_service = v;
                    }
                    if let Some(v) = win.auto_connect_on_plug {
                        prefs.auto_connect_on_plug = v;
                    }
                    if let Some(v) = win.auto_check_updates {
                        prefs.auto_check_updates = v;
                    }
                    if let Some(v) = win.lan_service_enabled {
                        prefs.lan_service_enabled = v;
                    }
                    if let Some(v) = win.lan_tcp_port.filter(|&p| p > 0) {
                        prefs.lan_tcp_port = v;
                    }
                    if let Some(v) = win.preferred_monitor_name {
                        prefs.preferred_monitor_name = v;
                    }
                    if let Some(v) = win.update_mirror_prefix {
                        prefs.update_mirror_prefix = v;
                    }
                    if let Some(v) = win.skipped_update_version {
                        prefs.skipped_update_version = v;
                    }
                    report.windows_prefs_imported = true;
                    cfg.legacy_import_meta.imported_windows_preferences = true;
                    cfg.legacy_import_meta
                        .source_paths_preserved
                        .push(path.display().to_string());
                }
                None => {
                    report.warnings.push(format!(
                        "无法解析旧 Windows 配置文件: {}",
                        path.display()
                    ));
                }
            }
        }
    }

    (cfg, report)
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::config::CONFIG_SCHEMA_VERSION;
    use tempfile::tempdir;

    #[test]
    fn imports_macos_oink_and_windows_legacy_json_without_deleting_sources() {
        let dir = tempdir().unwrap();

        let mac_devices_path = dir.path().join("paired-devices.json");
        let mac_devices_raw = r#"[
          {
            "id": "usb-harmony-001",
            "defaultName": "HUAWEI MatePad Pro",
            "customName": "我的副屏",
            "serial": "SN-12345",
            "manufacturer": "HUAWEI",
            "allowed": true,
            "lastResolution": "2800x1920",
            "preferredPosition": "right",
            "preferredScalePreset": "hidpi_200",
            "manualConnectOnly": false,
            "platform": "harmonyos"
          }
        ]"#;
        fs::write(&mac_devices_path, mac_devices_raw).unwrap();

        let mac_snapback_path = dir.path().join("window-snapback-v1.json");
        let mac_snapback_raw = r#"{"version":1,"devices":{}}"#;
        fs::write(&mac_snapback_path, mac_snapback_raw).unwrap();

        let mac_oink_path = dir.path().join("oink-defaults.json");
        let mac_oink_raw = r##"{
          "oink.appearanceMode": "dark",
          "oink.accentPreset": "amber",
          "oink.customAccentHex": "#ff7a2f",
          "oink.reduceMotion": true,
          "oink.sidebarCollapsed": true,
          "oink.perfMonitor.miniMode": true,
          "oink.perfMonitor.pinned": false,
          "oink.perfMonitor.detailsExpanded": true
        }"##;
        fs::write(&mac_oink_path, mac_oink_raw).unwrap();

        let win_settings_path = dir.path().join("settings.json");
        let win_settings_raw = r#"{
          "auto_virtual_display": false,
          "window_snapback_enabled": true,
          "default_position": "left",
          "default_virtual_scale_percent": 150,
          "allow_input": true,
          "clipboardSyncEnabled": false,
          "touch_input_mode": "direct_pointer",
          "multi_finger_gesture_mode": "four_fingers_only",
          "lan_service_enabled": true,
          "lan_tcp_port": 40123,
          "preferred_monitor_name": "DELL U2723QE"
        }"#;
        fs::write(&win_settings_path, win_settings_raw).unwrap();

        let (cfg, report) = import_legacy_configs_with_oink(
            Some(&mac_devices_path),
            Some(&mac_snapback_path),
            Some(&mac_oink_path),
            Some(&win_settings_path),
        );

        assert_eq!(cfg.schema_version, CONFIG_SCHEMA_VERSION);
        assert!(report.warnings.is_empty());
        assert_eq!(report.macos_devices_imported, 1);
        assert!(report.macos_snapback_seen);
        assert!(report.macos_oink_prefs_imported);
        assert!(report.windows_prefs_imported);

        assert_eq!(cfg.appearance, AppearanceMode::Dark);
        assert_eq!(cfg.accent_preset, AccentPreset::Amber);
        assert_eq!(cfg.custom_accent_hex, "#FF7A2F");
        assert!(cfg.reduced_motion);
        assert!(cfg.sidebar_collapsed);
        assert!(cfg.floating_panel.mini_mode);
        assert!(!cfg.floating_panel.pinned);
        assert!(cfg.floating_panel.details_expanded);

        let dev = &cfg.paired_devices[0];
        assert_eq!(dev.id, "usb-harmony-001");
        assert_eq!(dev.custom_name.as_deref(), Some("我的副屏"));
        assert_eq!(dev.platform.as_deref(), Some("harmonyos"));
        assert_eq!(dev.source, "macos_legacy");

        assert!(!cfg.preferences.auto_virtual_display);
        assert_eq!(cfg.preferences.default_position, "left");
        assert_eq!(cfg.preferences.default_virtual_scale_percent, 150);
        assert!(!cfg.preferences.clipboard_sync_enabled);
        assert_eq!(cfg.preferences.touch_input_mode, "direct_pointer");
        assert!(cfg.preferences.lan_service_enabled);
        assert_eq!(cfg.preferences.lan_tcp_port, 40123);
        assert_eq!(cfg.preferences.preferred_monitor_name, "DELL U2723QE");

        // Legacy files MUST still exist with identical contents.
        assert_eq!(fs::read_to_string(&mac_devices_path).unwrap(), mac_devices_raw);
        assert_eq!(fs::read_to_string(&mac_snapback_path).unwrap(), mac_snapback_raw);
        assert_eq!(fs::read_to_string(&mac_oink_path).unwrap(), mac_oink_raw);
        assert_eq!(fs::read_to_string(&win_settings_path).unwrap(), win_settings_raw);

        // ConfigV2 round-trip serialization.
        let v2_path = dir.path().join("config-v2.json");
        cfg.save_to_path(&v2_path).unwrap();
        let reloaded = ConfigV2::load_from_path(&v2_path).unwrap();
        assert_eq!(reloaded, cfg);
    }
}
