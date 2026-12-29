use crate::preferences::{DevicePriorityTier, PerformancePreferencePreset};
use crate::theme::{AccentPreset, AppearanceMode};
use serde::{Deserialize, Serialize};
use std::collections::BTreeMap;
use std::fs;
use std::io::{self, Write};
use std::path::{Path, PathBuf};

use std::time::{SystemTime, UNIX_EPOCH};

pub const CONFIG_SCHEMA_VERSION: u32 = 2;
pub const CONFIG_V2_BACKUP_FILENAME: &str = "config-v2.backup-pre-2.5.json";
pub const CONFIG_V2_CORRUPT_FILENAME: &str = "config-v2.corrupt.json";

/// Returns the non-destructive pre-2.5 backup path beside `config-v2.json`.
pub fn backup_path_for_config_v2(target_path: &Path) -> PathBuf {
    target_path.with_file_name(CONFIG_V2_BACKUP_FILENAME)
}

/// Returns the default preserved-copy path for a corrupted `config-v2.json`.
pub fn corrupt_path_for_config_v2(target_path: &Path) -> PathBuf {
    target_path.with_file_name(CONFIG_V2_CORRUPT_FILENAME)
}

/// Result of loading/migrating/recovering `config-v2.json` on startup.
#[derive(Debug, Clone)]
pub struct ConfigLoadOutcome {
    pub config: ConfigV2,
    pub warnings: Vec<String>,
    /// False when the original file could not be safely backed up or preserved,
    /// so `ConfigWriter` must not overwrite `target_path`.
    pub allow_overwrite: bool,
}

fn write_bytes_atomic(dest: &Path, bytes: &[u8]) -> io::Result<()> {
    let parent = dest
        .parent()
        .filter(|parent| !parent.as_os_str().is_empty())
        .unwrap_or_else(|| Path::new("."));
    fs::create_dir_all(parent)?;
    let mut temp = tempfile::NamedTempFile::new_in(parent)?;
    temp.write_all(bytes)?;
    temp.persist(dest).map_err(|err| err.error)?;
    Ok(())
}

/// Copies a corrupted `config-v2.json` to a sibling `config-v2.corrupt.json`
/// (or `config-v2.corrupt-<secs>.json` if a different corrupt copy already exists).
/// Reuses an existing `config-v2.corrupt.json` if its contents are byte-identical.
fn preserve_corrupt_config_v2(target_path: &Path) -> io::Result<PathBuf> {
    let bytes = fs::read(target_path)?;
    let primary = corrupt_path_for_config_v2(target_path);
    if primary.exists() {
        if let Ok(existing) = fs::read(&primary) {
            if existing == bytes {
                return Ok(primary);
            }
        }
        let secs = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .unwrap_or_default()
            .as_secs();
        let mut candidate = target_path.with_file_name(format!("config-v2.corrupt-{secs}.json"));
        let mut suffix = 1u32;
        while candidate.exists() {
            candidate = target_path.with_file_name(format!("config-v2.corrupt-{secs}-{suffix}.json"));
            suffix += 1;
        }
        write_bytes_atomic(&candidate, &bytes)?;
        return Ok(candidate);
    }
    write_bytes_atomic(&primary, &bytes)?;
    Ok(primary)
}

/// Restores `target_path` byte-for-byte from `backup_path` atomically.
/// Validates that `backup_path` is valid JSON before replacing `target_path`.
pub fn rollback_config_v2(target_path: &Path, backup_path: &Path) -> io::Result<()> {
    let bytes = fs::read(backup_path)?;
    serde_json::from_slice::<serde_json::Value>(&bytes)
        .map_err(|e| io::Error::new(io::ErrorKind::InvalidData, e))?;
    let parent = target_path
        .parent()
        .filter(|parent| !parent.as_os_str().is_empty())
        .unwrap_or_else(|| Path::new("."));
    fs::create_dir_all(parent)?;
    let mut temp = tempfile::NamedTempFile::new_in(parent)?;
    temp.write_all(&bytes)?;
    temp.persist(target_path).map_err(|err| err.error)?;
    Ok(())
}

/// Returns the default platform-standard location for `config-v2.json`.
/// - macOS: `~/Library/Application Support/DeskMate/config-v2.json`
/// - Windows: `%APPDATA%\DeskMate\config-v2.json`
/// - Other: `$HOME/.config/deskmate/config-v2.json`
pub fn default_config_v2_path() -> Option<PathBuf> {
    #[cfg(target_os = "macos")]
    {
        let home = std::env::var_os("HOME")?;
        Some(PathBuf::from(home).join("Library/Application Support/DeskMate/config-v2.json"))
    }
    #[cfg(target_os = "windows")]
    {
        let appdata = std::env::var_os("APPDATA")?;
        Some(PathBuf::from(appdata).join("DeskMate").join("config-v2.json"))
    }
    #[cfg(not(any(target_os = "macos", target_os = "windows")))]
    {
        let home = std::env::var_os("HOME")?;
        Some(PathBuf::from(home).join(".config/deskmate/config-v2.json"))
    }
}

/// Loads `config-v2.json` if present; otherwise attempts a lossless one-time
/// import of legacy macOS / Windows files (without modifying or deleting them).
/// On corrupted JSON, preserves the corrupted file on disk, logs a warning,
/// and falls back safely to the pre-2.5 backup or clean defaults.
pub fn load_or_import_config_v2(target_path: &Path) -> ConfigV2 {
    let (cfg, warnings) = load_config_v2_with_recovery(target_path);
    for warning in warnings {
        eprintln!("{warning}");
    }
    cfg
}

/// Same as `load_or_import_config_v2`, returning any recovery warnings directly.
pub fn load_config_v2_with_recovery(target_path: &Path) -> (ConfigV2, Vec<String>) {
    let outcome = load_config_v2_with_outcome(target_path);
    (outcome.config, outcome.warnings)
}

/// Loads `config-v2.json`, running idempotent v2.4.0 -> v2.5.0 migration first
/// when present. On read-only/IO migration failures, falls back to in-memory
/// upgrade without allowing `ConfigWriter` to overwrite the un-backed-up file.
/// On corrupted JSON/schema, preserves a sibling corrupt copy before falling
/// back to backup or defaults; if preservation fails, disables overwrite.
pub fn load_config_v2_with_outcome(target_path: &Path) -> ConfigLoadOutcome {
    let mut warnings = Vec::new();
    if target_path.exists() {
        let err = match crate::migration::migrate_config_v2_file(target_path, None) {
            Ok(report) => {
                if report.upgraded {
                    if let Some(backup) = report.backup_path {
                        warnings.push(format!(
                            "已将配置从 v2.4.0 迁移至 v2.5.0，原配置已备份至: {}",
                            backup.display()
                        ));
                    } else {
                        warnings.push("已将配置从 v2.4.0 迁移至 v2.5.0".to_string());
                    }
                }
                match ConfigV2::load_from_path(target_path) {
                    Ok(cfg) => {
                        return ConfigLoadOutcome {
                            config: cfg,
                            warnings,
                            allow_overwrite: true,
                        };
                    }
                    Err(err) => err,
                }
            }
            Err(err) if err.kind() != io::ErrorKind::InvalidData => {
                // Likely read-only FS or permission failure while backing up/writing.
                // Upgrade in memory so legacy preferences are preserved without crashing.
                if let Ok(raw_bytes) = fs::read(target_path) {
                    if let Ok(raw_value) = serde_json::from_slice::<serde_json::Value>(&raw_bytes) {
                        if let Ok((cfg, _report)) =
                            crate::migration::upgrade_config_v2_value(&raw_value, None)
                        {
                            warnings.push(format!(
                                "配置文件迁移写入失败，已在内存中完成兼容升级并暂停覆盖原文件: {} ({err})",
                                target_path.display()
                            ));
                            return ConfigLoadOutcome {
                                config: cfg,
                                warnings,
                                allow_overwrite: false,
                            };
                        }
                    }
                }
                err
            }
            Err(err) => err,
        };
        let allow_overwrite = match preserve_corrupt_config_v2(target_path) {
            Ok(preserved_path) => {
                warnings.push(format!(
                    "配置文件已损坏，已将原文件备份至 {} ({err})",
                    preserved_path.display()
                ));
                true
            }
            Err(copy_err) => {
                warnings.push(format!(
                    "配置文件已损坏且备份失败，已保留原文件未覆盖: {} ({err}; backup error: {copy_err})",
                    target_path.display()
                ));
                false
            }
        };

        let backup = backup_path_for_config_v2(target_path);
        if backup.exists() {
            match ConfigV2::load_from_path(&backup) {
                Ok(cfg) => {
                    warnings.push(format!("已从备份恢复配置: {}", backup.display()));
                    return ConfigLoadOutcome {
                        config: cfg,
                        warnings,
                        allow_overwrite,
                    };
                }
                Err(backup_err) => {
                    warnings.push(format!(
                        "备份配置也无法解析: {} ({backup_err})",
                        backup.display()
                    ));
                }
            }
        }
        warnings.push("已安全回退到默认配置".to_string());
        return ConfigLoadOutcome {
            config: ConfigV2::default(),
            warnings,
            allow_overwrite,
        };
    }
    let parent = target_path.parent();
    let mac_devices = parent.map(|p| p.join("paired-devices.json"));
    let mac_snapback = parent.map(|p| p.join("window-snapback-v1.json"));
    let win_settings = parent.map(|p| p.join("settings.json"));
    let (cfg, report) = crate::migration::import_legacy_configs(
        mac_devices.as_deref(),
        mac_snapback.as_deref(),
        win_settings.as_deref(),
    );
    warnings.extend(report.warnings);
    ConfigLoadOutcome {
        config: cfg,
        warnings,
        allow_overwrite: true,
    }
}

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
pub struct FloatingPanelConfig {
    pub enabled: bool,
    pub mini_mode: bool,
    pub pinned: bool,
    pub details_expanded: bool,
    pub x: Option<f32>,
    pub y: Option<f32>,
}

impl Default for FloatingPanelConfig {
    fn default() -> Self {
        Self {
            enabled: false,
            mini_mode: false,
            pinned: true,
            details_expanded: false,
            x: None,
            y: None,
        }
    }
}

fn default_true() -> bool {
    true
}

fn default_performance_preset() -> PerformancePreferencePreset {
    PerformancePreferencePreset::SmartBalanced
}

fn default_transport_order() -> Vec<String> {
    vec![
        "usb_ip".to_string(),
        "usb_aoa".to_string(),
        "lan".to_string(),
    ]
}

fn default_idle_fps_mode() -> String {
    "auto".to_string()
}

#[derive(Debug, Clone, Default, PartialEq, Serialize, Deserialize)]
pub struct PairedDeviceV2 {
    pub id: String,
    pub default_name: String,
    pub custom_name: Option<String>,
    pub serial: String,
    pub manufacturer: String,
    pub allowed: bool,
    pub platform: Option<String>,
    pub last_resolution: Option<String>,
    pub preferred_position: Option<String>,
    pub preferred_scale_preset: Option<String>,
    pub manual_connect_only: bool,
    pub source: String,
    #[serde(default)]
    pub trusted_fingerprint: Option<String>,
    #[serde(default)]
    pub preferred_transport: Option<String>,
    #[serde(default)]
    pub preferred_audio_enabled: Option<bool>,
    #[serde(default)]
    pub preferred_performance_preset: Option<PerformancePreferencePreset>,
    #[serde(default)]
    pub preferred_priority_tier: Option<DevicePriorityTier>,
    #[serde(default)]
    pub preferred_mirror_source: Option<String>,
    #[serde(default)]
    pub preferred_work_mode: Option<i32>,
    /// Written ONLY on actual confirmed success; never overwritten by failed attempts.
    #[serde(default)]
    pub last_successful_work_mode: Option<i32>,
    #[serde(default)]
    pub custom_bitrate_mbps: Option<u16>,
}

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
pub struct HostPreferencesV2 {
    pub auto_virtual_display: bool,
    pub window_snapback_enabled: bool,
    pub default_position: String,
    pub default_virtual_scale_percent: i32,
    pub allow_input: bool,
    pub clipboard_sync_enabled: bool,
    pub touch_input_mode: String,
    pub multi_finger_gesture_mode: String,
    pub auto_start_service: bool,
    pub auto_connect_on_plug: bool,
    pub auto_check_updates: bool,
    pub lan_service_enabled: bool,
    pub lan_tcp_port: u16,
    pub preferred_monitor_name: String,
    pub update_mirror_prefix: String,
    pub skipped_update_version: String,
    #[serde(default = "default_performance_preset")]
    pub performance_preset: PerformancePreferencePreset,
    #[serde(default = "default_transport_order")]
    pub transport_order: Vec<String>,
    #[serde(default = "default_idle_fps_mode")]
    pub idle_fps_mode: String,
    #[serde(default = "default_true")]
    pub audio_follow_global: bool,
    /// Never auto-enable low-battery saver without explicit user consent.
    #[serde(default)]
    pub low_battery_auto_saver_consent: bool,
    /// Losslessly preserves legacy/extra fields (e.g. v2.4.0 quality or bitrate cap).
    #[serde(flatten, default, skip_serializing_if = "BTreeMap::is_empty")]
    pub preserved_fields: BTreeMap<String, serde_json::Value>,
}

impl Default for HostPreferencesV2 {
    fn default() -> Self {
        Self {
            auto_virtual_display: true,
            window_snapback_enabled: true,
            default_position: "right".to_string(),
            default_virtual_scale_percent: 0,
            allow_input: true,
            clipboard_sync_enabled: true,
            touch_input_mode: "compatible_gestures".to_string(),
            multi_finger_gesture_mode: "three_or_four_fingers".to_string(),
            auto_start_service: true,
            auto_connect_on_plug: true,
            auto_check_updates: true,
            lan_service_enabled: false,
            lan_tcp_port: 19820,
            preferred_monitor_name: String::new(),
            update_mirror_prefix: String::new(),
            skipped_update_version: String::new(),
            performance_preset: default_performance_preset(),
            transport_order: default_transport_order(),
            idle_fps_mode: default_idle_fps_mode(),
            audio_follow_global: true,
            low_battery_auto_saver_consent: false,
            preserved_fields: BTreeMap::new(),
        }
    }
}

#[derive(Debug, Clone, Default, PartialEq, Eq, Serialize, Deserialize)]
pub struct LegacyImportMeta {
    pub imported_macos_paired_devices: bool,
    pub imported_macos_snapback: bool,
    pub imported_macos_oink_prefs: bool,
    pub imported_windows_preferences: bool,
    pub source_paths_preserved: Vec<String>,
    #[serde(default)]
    pub migrated_v2_5: bool,
}

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
pub struct ConfigV2 {
    pub schema_version: u32,
    pub appearance: AppearanceMode,
    pub accent_preset: AccentPreset,
    pub custom_accent_hex: String,
    pub reduced_motion: bool,
    pub sidebar_collapsed: bool,
    pub floating_panel: FloatingPanelConfig,
    pub paired_devices: Vec<PairedDeviceV2>,
    pub preferences: HostPreferencesV2,
    pub legacy_import_meta: LegacyImportMeta,
}

impl Default for ConfigV2 {
    fn default() -> Self {
        Self {
            schema_version: CONFIG_SCHEMA_VERSION,
            appearance: AppearanceMode::System,
            accent_preset: AccentPreset::Amber,
            custom_accent_hex: AccentPreset::Amber.hex().to_string(),
            reduced_motion: false,
            sidebar_collapsed: false,
            floating_panel: FloatingPanelConfig::default(),
            paired_devices: Vec::new(),
            preferences: HostPreferencesV2::default(),
            legacy_import_meta: LegacyImportMeta::default(),
        }
    }
}

impl ConfigV2 {
    pub fn load_from_path(path: &Path) -> io::Result<Self> {
        let bytes = fs::read(path)?;
        serde_json::from_slice(&bytes)
            .map_err(|e| io::Error::new(io::ErrorKind::InvalidData, e))
    }

    /// Atomically writes `config-v2.json` via temp file + rename.
    pub fn save_to_path(&self, path: &Path) -> io::Result<()> {
        let parent = path
            .parent()
            .filter(|parent| !parent.as_os_str().is_empty())
            .unwrap_or_else(|| Path::new("."));
        fs::create_dir_all(parent)?;
        let json = serde_json::to_vec_pretty(self)
            .map_err(|e| io::Error::new(io::ErrorKind::InvalidData, e))?;
        let mut temp = tempfile::NamedTempFile::new_in(parent)?;
        temp.write_all(&json)?;
        temp.persist(path).map_err(|err| err.error)?;
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use tempfile::tempdir;

    #[test]
    fn corrupt_config_is_preserved_and_recovers_from_backup_or_defaults() {
        let dir = tempdir().unwrap();
        let path = dir.path().join("config-v2.json");
        let backup = backup_path_for_config_v2(&path);
        let corrupt_copy = corrupt_path_for_config_v2(&path);
        let corrupt_raw = "{ not valid json !!!";
        fs::write(&path, corrupt_raw).unwrap();

        // Without backup: preserves corrupted copy and falls back to defaults.
        let outcome = load_config_v2_with_outcome(&path);
        assert_eq!(outcome.config, ConfigV2::default());
        assert!(!outcome.warnings.is_empty());
        assert!(outcome.allow_overwrite);
        assert_eq!(fs::read_to_string(&path).unwrap(), corrupt_raw);
        assert_eq!(fs::read_to_string(&corrupt_copy).unwrap(), corrupt_raw);

        // With valid backup: preserves corrupted copy and restores from backup.
        let mut good = ConfigV2::default();
        good.preferences.lan_tcp_port = 23456;
        good.save_to_path(&backup).unwrap();

        let (recovered, warnings) = load_config_v2_with_recovery(&path);
        assert_eq!(recovered.preferences.lan_tcp_port, 23456);
        assert!(warnings.iter().any(|w| w.contains("已从备份恢复配置")));
        assert_eq!(fs::read_to_string(&path).unwrap(), corrupt_raw);
        assert_eq!(fs::read_to_string(&corrupt_copy).unwrap(), corrupt_raw);

        // Subsequent ConfigWriter overwrite of config-v2.json must not lose original corrupt bytes.
        let mut writer = crate::ConfigWriter::new(path.clone(), recovered.clone()).unwrap();
        let mut updated = recovered;
        updated.preferences.lan_tcp_port = 34567;
        writer.submit(&updated);
        writer.flush().unwrap();
        assert_eq!(ConfigV2::load_from_path(&path).unwrap().preferences.lan_tcp_port, 34567);
        assert_eq!(fs::read_to_string(&corrupt_copy).unwrap(), corrupt_raw);
    }

    #[test]
    fn corrupt_config_with_different_existing_corrupt_copy_creates_timestamped_backup() {
        let dir = tempdir().unwrap();
        let path = dir.path().join("config-v2.json");
        let primary_corrupt = corrupt_path_for_config_v2(&path);
        let earlier = "{ earlier corrupt }";
        let newer = "{ newer corrupt }";
        fs::write(&primary_corrupt, earlier).unwrap();
        fs::write(&path, newer).unwrap();

        let outcome = load_config_v2_with_outcome(&path);
        assert!(outcome.allow_overwrite);
        assert_eq!(fs::read_to_string(&primary_corrupt).unwrap(), earlier);

        let timestamped: Vec<_> = fs::read_dir(dir.path())
            .unwrap()
            .filter_map(|e| e.ok())
            .map(|e| e.path())
            .filter(|p| {
                p.file_name()
                    .and_then(|n| n.to_str())
                    .is_some_and(|n| n.starts_with("config-v2.corrupt-") && n.ends_with(".json"))
            })
            .collect();
        assert_eq!(timestamped.len(), 1);
        assert_eq!(fs::read_to_string(&timestamped[0]).unwrap(), newer);
    }

    #[test]
    fn v240_config_is_migrated_backed_up_and_idempotent_on_reload() {
        let dir = tempdir().unwrap();
        let path = dir.path().join("config-v2.json");
        let backup = backup_path_for_config_v2(&path);
        let v240_raw = r##"{
  "schema_version": 2,
  "appearance": "dark",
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
}"##;
        fs::write(&path, v240_raw).unwrap();

        let (cfg1, warnings1) = load_config_v2_with_recovery(&path);
        assert!(backup.exists());
        assert_eq!(fs::read_to_string(&backup).unwrap(), v240_raw);
        assert_eq!(cfg1.preferences.idle_fps_mode, crate::migration::LEGACY_IDLE_FPS_PRESERVE);
        assert_ne!(cfg1.preferences.idle_fps_mode, "auto");
        assert_eq!(cfg1.preferences.performance_preset, PerformancePreferencePreset::TextOffice);
        assert!(cfg1.legacy_import_meta.migrated_v2_5);
        assert!(warnings1.iter().any(|w| w.contains("v2.4.0")));

        let after_first_bytes = fs::read_to_string(&path).unwrap();

        // Second load must be completely idempotent (no new migration warnings, backup untouched).
        let (cfg2, warnings2) = load_config_v2_with_recovery(&path);
        assert_eq!(cfg2, cfg1);
        assert!(warnings2.is_empty());
        assert_eq!(fs::read_to_string(&path).unwrap(), after_first_bytes);
        assert_eq!(fs::read_to_string(&backup).unwrap(), v240_raw);
    }

    #[test]
    fn rollback_restores_backup_byte_for_byte() {
        let dir = tempdir().unwrap();
        let path = dir.path().join("config-v2.json");
        let backup = backup_path_for_config_v2(&path);
        let original = "{\n  \"schema_version\": 2,\n  \"custom\": \"v2.4.0\"\n}\n";
        fs::write(&backup, original).unwrap();
        fs::write(&path, "{\"schema_version\":2,\"upgraded\":true}").unwrap();

        rollback_config_v2(&path, &backup).unwrap();
        assert_eq!(fs::read_to_string(&path).unwrap(), original);
        assert_eq!(fs::read_to_string(&backup).unwrap(), original);
    }
}
