use crate::theme::{AccentPreset, AppearanceMode};
use serde::{Deserialize, Serialize};
use std::fs;
use std::io::{self, Write};
use std::path::{Path, PathBuf};

pub const CONFIG_SCHEMA_VERSION: u32 = 2;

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
pub fn load_or_import_config_v2(target_path: &Path) -> ConfigV2 {
    if target_path.exists() {
        if let Ok(cfg) = ConfigV2::load_from_path(target_path) {
            return cfg;
        }
    }
    let parent = target_path.parent();
    let mac_devices = parent.map(|p| p.join("paired-devices.json"));
    let mac_snapback = parent.map(|p| p.join("window-snapback-v1.json"));
    let win_settings = parent.map(|p| p.join("settings.json"));
    let (cfg, _report) = crate::migration::import_legacy_configs(
        mac_devices.as_deref(),
        mac_snapback.as_deref(),
        win_settings.as_deref(),
    );
    cfg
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

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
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
