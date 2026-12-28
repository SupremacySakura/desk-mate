use crate::preferences::{DevicePriorityTier, PerformancePreferencePreset};
use crate::theme::{AccentPreset, AppearanceMode};
use serde::{Deserialize, Serialize};
use std::collections::BTreeMap;
use std::fs;
use std::io::{self, Write};
use std::path::{Path, PathBuf};

pub const CONFIG_SCHEMA_VERSION: u32 = 2;
pub const CONFIG_V2_BACKUP_FILENAME: &str = "config-v2.backup-pre-2.5.json";

/// Returns the non-destructive pre-2.5 backup path beside `config-v2.json`.
pub fn backup_path_for_config_v2(target_path: &Path) -> PathBuf {
    target_path.with_file_name(CONFIG_V2_BACKUP_FILENAME)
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
    let mut warnings = Vec::new();
    if target_path.exists() {
        match ConfigV2::load_from_path(target_path) {
            Ok(cfg) => return (cfg, warnings),
            Err(err) => {
                warnings.push(format!(
                    "配置文件已损坏，已保留原文件未覆盖: {} ({err})",
                    target_path.display()
                ));
                let backup = backup_path_for_config_v2(target_path);
                if backup.exists() {
                    match ConfigV2::load_from_path(&backup) {
                        Ok(cfg) => {
                            warnings.push(format!(
                                "已从备份恢复配置: {}",
                                backup.display()
                            ));
                            return (cfg, warnings);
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
                return (ConfigV2::default(), warnings);
            }
        }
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
    (cfg, warnings)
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
        let corrupt_raw = "{ not valid json !!!";
        fs::write(&path, corrupt_raw).unwrap();

        // Without backup: preserves corrupted file and falls back to defaults.
        let (cfg, warnings) = load_config_v2_with_recovery(&path);
        assert_eq!(cfg, ConfigV2::default());
        assert!(!warnings.is_empty());
        assert_eq!(fs::read_to_string(&path).unwrap(), corrupt_raw);

        // With valid backup: preserves corrupted file and restores from backup.
        let mut good = ConfigV2::default();
        good.preferences.lan_tcp_port = 23456;
        good.save_to_path(&backup).unwrap();

        let (recovered, warnings) = load_config_v2_with_recovery(&path);
        assert_eq!(recovered.preferences.lan_tcp_port, 23456);
        assert!(warnings.iter().any(|w| w.contains("已从备份恢复配置")));
        assert_eq!(fs::read_to_string(&path).unwrap(), corrupt_raw);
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
