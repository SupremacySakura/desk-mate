use crate::config::{backup_path_for_config_v2, ConfigV2, PairedDeviceV2};
use crate::preferences::PerformancePreferencePreset;
use crate::theme::{AccentPreset, AppearanceMode, HexColor};
use serde::Deserialize;
use std::collections::HashMap;
use std::fs;
use std::io::{self, Write};
use std::path::{Path, PathBuf};

/// Stored when upgrading a v2.4.0 config that lacks `idle_fps_mode`, so an
/// existing user's fixed idle FPS policy is never silently overwritten with `"auto"`.
pub const LEGACY_IDLE_FPS_PRESERVE: &str = "legacy_fixed";

#[derive(Debug, Default, Clone, PartialEq, Eq)]
pub struct ConfigV25MigrationReport {
    pub upgraded: bool,
    pub already_migrated: bool,
    pub backup_created: bool,
    pub backup_path: Option<PathBuf>,
    pub idle_fps_preserved: Option<String>,
    pub warnings: Vec<String>,
}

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
                            trusted_fingerprint: None,
                            preferred_transport: None,
                            preferred_audio_enabled: None,
                            preferred_performance_preset: None,
                            preferred_priority_tier: None,
                            preferred_mirror_source: None,
                            preferred_work_mode: None,
                            last_successful_work_mode: None,
                            custom_bitrate_mbps: None,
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

fn infer_legacy_performance_preset(
    raw_prefs: Option<&serde_json::Map<String, serde_json::Value>>,
) -> PerformancePreferencePreset {
    let Some(prefs) = raw_prefs else {
        return PerformancePreferencePreset::SmartBalanced;
    };
    let manual_cap = prefs
        .get("manual_bitrate_cap_mbps")
        .or_else(|| prefs.get("bitrate_cap_mbps"))
        .and_then(|v| v.as_u64())
        .unwrap_or(0);
    let quality = prefs
        .get("quality_preset")
        .or_else(|| prefs.get("stream_quality_preset"))
        .and_then(|v| v.as_str())
        .map(str::to_ascii_lowercase);

    if manual_cap > 0 {
        return PerformancePreferencePreset::Custom;
    }
    match quality.as_deref() {
        Some("text_sharp") | Some("textsharp") => PerformancePreferencePreset::TextOffice,
        Some("standard") | None => PerformancePreferencePreset::SmartBalanced,
        Some(_) => PerformancePreferencePreset::Custom,
    }
}

/// Losslessly and idempotently upgrades a parsed v2.4.0 (or already-migrated v2.5.0)
/// `config-v2.json` value to the v2.5.0 schema shape without overwriting legacy settings.
pub fn upgrade_config_v2_value(
    raw: &serde_json::Value,
    legacy_idle_fps_hint: Option<&str>,
) -> Result<(ConfigV2, ConfigV25MigrationReport), serde_json::Error> {
    let mut report = ConfigV25MigrationReport::default();
    let mut cfg: ConfigV2 = serde_json::from_value(raw.clone())?;

    if cfg.legacy_import_meta.migrated_v2_5 {
        report.already_migrated = true;
        report.idle_fps_preserved = Some(cfg.preferences.idle_fps_mode.clone());
        return Ok((cfg, report));
    }

    let raw_prefs = raw.get("preferences").and_then(|v| v.as_object());

    // Preserve explicit idle_fps_mode verbatim; if absent in v2.4.0, never silently
    // overwrite with "auto".
    let explicit_idle = raw_prefs
        .and_then(|p| p.get("idle_fps_mode"))
        .and_then(|v| v.as_str())
        .filter(|s| !s.trim().is_empty())
        .map(str::to_string);
    let resolved_idle = explicit_idle
        .or_else(|| legacy_idle_fps_hint.filter(|s| !s.trim().is_empty()).map(str::to_string))
        .unwrap_or_else(|| LEGACY_IDLE_FPS_PRESERVE.to_string());
    cfg.preferences.idle_fps_mode = resolved_idle.clone();
    report.idle_fps_preserved = Some(resolved_idle);

    // Infer performance_preset only if the v2.4.0 file did not explicitly store one.
    let has_explicit_preset = raw_prefs
        .and_then(|p| p.get("performance_preset"))
        .is_some();
    if !has_explicit_preset {
        cfg.preferences.performance_preset = infer_legacy_performance_preset(raw_prefs);
    }

    cfg.legacy_import_meta.migrated_v2_5 = true;
    report.upgraded = true;
    Ok((cfg, report))
}

/// Migrates `target_path` in-place from v2.4.0 to v2.5.0 idempotently, creating a
/// non-destructive `config-v2.backup-pre-2.5.json` backup before the first upgrade.
pub fn migrate_config_v2_file(
    target_path: &Path,
    legacy_idle_fps_hint: Option<&str>,
) -> io::Result<ConfigV25MigrationReport> {
    let raw_bytes = fs::read(target_path)?;
    let raw_value: serde_json::Value = serde_json::from_slice(&raw_bytes)
        .map_err(|e| io::Error::new(io::ErrorKind::InvalidData, e))?;

    let (upgraded_cfg, mut report) = upgrade_config_v2_value(&raw_value, legacy_idle_fps_hint)
        .map_err(|e| io::Error::new(io::ErrorKind::InvalidData, e))?;

    let backup_path = backup_path_for_config_v2(target_path);
    if report.already_migrated {
        if backup_path.exists() {
            report.backup_path = Some(backup_path);
        }
        return Ok(report);
    }

    if !backup_path.exists() {
        let parent = backup_path
            .parent()
            .filter(|parent| !parent.as_os_str().is_empty())
            .unwrap_or_else(|| Path::new("."));
        fs::create_dir_all(parent)?;
        let mut temp = tempfile::NamedTempFile::new_in(parent)?;
        temp.write_all(&raw_bytes)?;
        temp.persist(&backup_path).map_err(|err| err.error)?;
        report.backup_created = true;
    }
    report.backup_path = Some(backup_path);

    upgraded_cfg.save_to_path(target_path)?;
    Ok(report)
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

    #[test]
    fn u05_upgrade_v240_is_idempotent_preserves_custom_settings_and_rolls_back() {
        use crate::config::{backup_path_for_config_v2, rollback_config_v2};
        use crate::preferences::{
            clear_device_override, DevicePreferenceField, PreferenceResolver, PreferenceSource,
        };

        let dir = tempdir().unwrap();
        let v2_path = dir.path().join("config-v2.json");
        let v240_json = r##"{
  "schema_version": 2,
  "appearance": "dark",
  "accent_preset": "amber",
  "custom_accent_hex": "#FF7A2F",
  "reduced_motion": false,
  "sidebar_collapsed": false,
  "floating_panel": {
    "enabled": true,
    "mini_mode": false,
    "pinned": true,
    "details_expanded": false,
    "x": 120.0,
    "y": 80.0
  },
  "paired_devices": [
    {
      "id": "dev-pad-1",
      "default_name": "Xiaomi Pad 6S Pro",
      "custom_name": null,
      "serial": "SN-001",
      "manufacturer": "Xiaomi",
      "allowed": true,
      "platform": "android",
      "last_resolution": "3048x2032",
      "preferred_position": "left",
      "preferred_scale_preset": "larger_text",
      "manual_connect_only": false,
      "source": "usb"
    },
    {
      "id": "dev-pad-2",
      "default_name": "Xiaomi Pad 6S Pro",
      "custom_name": null,
      "serial": "SN-002",
      "manufacturer": "Xiaomi",
      "allowed": true,
      "platform": "android",
      "last_resolution": "3048x2032",
      "preferred_position": "right",
      "preferred_scale_preset": "more_space",
      "manual_connect_only": true,
      "source": "usb"
    }
  ],
  "preferences": {
    "auto_virtual_display": true,
    "window_snapback_enabled": true,
    "default_position": "left",
    "default_virtual_scale_percent": 150,
    "allow_input": true,
    "clipboard_sync_enabled": true,
    "touch_input_mode": "compatible_gestures",
    "multi_finger_gesture_mode": "three_or_four_fingers",
    "auto_start_service": true,
    "auto_connect_on_plug": true,
    "auto_check_updates": true,
    "lan_service_enabled": false,
    "lan_tcp_port": 19820,
    "preferred_monitor_name": "Studio Display",
    "update_mirror_prefix": "",
    "skipped_update_version": "",
    "quality_preset": "text_sharp",
    "bitrate_cap_mbps": 45
  },
  "legacy_import_meta": {
    "imported_macos_paired_devices": true,
    "imported_macos_snapback": false,
    "imported_macos_oink_prefs": false,
    "imported_windows_preferences": false,
    "source_paths_preserved": []
  }
}"##;
        fs::write(&v2_path, v240_json).unwrap();

        // First upgrade with explicit legacy fixed idle FPS hint (60 FPS).
        let report1 = migrate_config_v2_file(&v2_path, Some("fixed:60")).unwrap();
        assert!(report1.upgraded);
        assert!(!report1.already_migrated);
        assert!(report1.backup_created);
        assert_eq!(report1.idle_fps_preserved.as_deref(), Some("fixed:60"));

        let after_first = ConfigV2::load_from_path(&v2_path).unwrap();
        assert_eq!(after_first.preferences.idle_fps_mode, "fixed:60");
        assert_ne!(after_first.preferences.idle_fps_mode, "auto");
        // Manual bitrate cap => Custom preset, and extra fields preserved losslessly.
        assert_eq!(
            after_first.preferences.performance_preset,
            PerformancePreferencePreset::Custom
        );
        assert_eq!(
            after_first
                .preferences
                .preserved_fields
                .get("quality_preset")
                .and_then(|v| v.as_str()),
            Some("text_sharp")
        );
        assert_eq!(
            after_first
                .preferences
                .preserved_fields
                .get("bitrate_cap_mbps")
                .and_then(|v| v.as_u64()),
            Some(45)
        );
        assert!(!after_first.preferences.low_battery_auto_saver_consent);
        assert_eq!(after_first.paired_devices.len(), 2);

        // Second upgrade MUST be a complete no-op (idempotent).
        let report2 = migrate_config_v2_file(&v2_path, Some("fixed:15")).unwrap();
        assert!(!report2.upgraded);
        assert!(report2.already_migrated);
        assert!(!report2.backup_created);

        let after_second = ConfigV2::load_from_path(&v2_path).unwrap();
        assert_eq!(after_second, after_first);
        assert_eq!(after_second.preferences.idle_fps_mode, "fixed:60");

        // Independent per-device overrides on identical-name devices.
        let mut cfg_edit = after_second;
        cfg_edit.paired_devices[0].preferred_transport = Some("usb_aoa".to_string());
        cfg_edit.paired_devices[1].preferred_transport = Some("lan".to_string());
        assert_eq!(
            PreferenceResolver::resolve_transport(
                &cfg_edit.preferences,
                Some(&cfg_edit.paired_devices[0]),
                None,
                None,
            )
            .preferred_value,
            "usb_aoa"
        );
        assert_eq!(
            PreferenceResolver::resolve_transport(
                &cfg_edit.preferences,
                Some(&cfg_edit.paired_devices[1]),
                None,
                None,
            )
            .preferred_value,
            "lan"
        );
        assert!(clear_device_override(
            &mut cfg_edit.paired_devices[0],
            DevicePreferenceField::PreferredTransport
        ));
        let cleared = PreferenceResolver::resolve_transport(
            &cfg_edit.preferences,
            Some(&cfg_edit.paired_devices[0]),
            None,
            None,
        );
        assert_eq!(cleared.preferred_value, "usb_ip");
        assert_eq!(cleared.source, PreferenceSource::GlobalDefault);
        assert_eq!(
            cfg_edit.paired_devices[1].preferred_transport.as_deref(),
            Some("lan")
        );

        // Rollback restores original v2.4.0 JSON byte-for-byte.
        let backup = backup_path_for_config_v2(&v2_path);
        assert_eq!(fs::read_to_string(&backup).unwrap(), v240_json);
        rollback_config_v2(&v2_path, &backup).unwrap();
        assert_eq!(fs::read_to_string(&v2_path).unwrap(), v240_json);
    }

    #[test]
    fn upgrade_v240_without_idle_fps_never_silently_switches_to_auto() {
        let raw: serde_json::Value = serde_json::from_str(
            r##"{
  "schema_version": 2,
  "appearance": "system",
  "accent_preset": "amber",
  "custom_accent_hex": "#FF7A2F",
  "reduced_motion": false,
  "sidebar_collapsed": false,
  "floating_panel": { "enabled": false, "mini_mode": false, "pinned": true, "details_expanded": false, "x": null, "y": null },
  "paired_devices": [],
  "preferences": {
    "auto_virtual_display": true,
    "window_snapback_enabled": true,
    "default_position": "right",
    "default_virtual_scale_percent": 0,
    "allow_input": true,
    "clipboard_sync_enabled": true,
    "touch_input_mode": "compatible_gestures",
    "multi_finger_gesture_mode": "three_or_four_fingers",
    "auto_start_service": true,
    "auto_connect_on_plug": true,
    "auto_check_updates": true,
    "lan_service_enabled": false,
    "lan_tcp_port": 19820,
    "preferred_monitor_name": "",
    "update_mirror_prefix": "",
    "skipped_update_version": "",
    "quality_preset": "text_sharp"
  },
  "legacy_import_meta": {
    "imported_macos_paired_devices": false,
    "imported_macos_snapback": false,
    "imported_macos_oink_prefs": false,
    "imported_windows_preferences": false,
    "source_paths_preserved": []
  }
}"##,
        )
        .unwrap();

        let (cfg, report) = upgrade_config_v2_value(&raw, None).unwrap();
        assert!(report.upgraded);
        assert_eq!(cfg.preferences.idle_fps_mode, LEGACY_IDLE_FPS_PRESERVE);
        assert_ne!(cfg.preferences.idle_fps_mode, "auto");
        assert_eq!(
            cfg.preferences.performance_preset,
            PerformancePreferencePreset::TextOffice
        );
    }
}
