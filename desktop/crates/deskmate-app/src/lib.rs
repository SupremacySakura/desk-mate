pub mod config;
mod config_writer;
pub mod migration;
pub mod perf;
pub mod settings;
pub mod snapshot;
pub mod state;
pub mod theme;
pub mod topology;

pub use config::{
    default_config_v2_path, load_or_import_config_v2, ConfigV2, FloatingPanelConfig,
    HostPreferencesV2, LegacyImportMeta, PairedDeviceV2,
};
pub use config_writer::ConfigWriter;
pub use migration::{import_legacy_configs, import_legacy_configs_with_oink, ImportReport};
pub use perf::{PerfRingBuffer, PerfSample, PerfSummary, StabilityLevel};
pub use settings::{
    DisplayPosition, DisplayScalePreset, IdleFrameRatePolicy, MultiFingerGestureMode, NavMode,
    SettingsSection, TouchInputMode, UsbNetRoutingMode,
};
pub use snapshot::HostStateSnapshot;
pub use state::{
    perf_panel_size, AppState, ClientPlatform, DeviceCard, DeviceLifecycle, DeviceTransport,
    ThemeMode, TransportOption,
};
pub use theme::{AccentPreset, AppearanceMode, HexColor};
pub use topology::{DisplayNode, GuideLine, TopologyState, ViewportTransform};

/// Returns the compiled `desktop-core` C-ABI version used by `deskmate-app`.
pub fn desktop_core_abi_version() -> u32 {
    deskmate_desktop_core::dm_desktop_core_abi_version()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn links_desktop_core_zero_dep_crate() {
        assert_eq!(desktop_core_abi_version(), 1);
    }

    #[test]
    fn perf_panel_sizes_match_macos_metrics() {
        assert_eq!(perf_panel_size(true, false), (248.0, 40.0));
        assert_eq!(perf_panel_size(true, true), (248.0, 40.0));
        assert_eq!(perf_panel_size(false, false), (316.0, 236.0));
        assert_eq!(perf_panel_size(false, true), (316.0, 316.0));
    }
}
