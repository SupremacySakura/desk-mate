pub mod config;
mod config_writer;
pub mod migration;
pub mod onboarding;
pub mod perf;
pub mod perf_attribution;
pub mod preferences;
pub mod report;
pub mod settings;
pub mod snapshot;
pub mod state;
pub mod theme;
pub mod topology;
pub mod work_modes;

pub use deskmate_desktop_core::capability::{
    AoaHidProbeState, CapabilityAssessment, CapabilityMatrix, CapabilityState, FeatureKind,
    ResponsibilitySide, TransportKind,
};
pub use deskmate_desktop_core::input_focus::{
    FocusEligibility, FocusEntryMode, FocusOwner, FocusRejectReason, FocusReleaseReason,
    FocusTransitionEffect, InputFocusCoordinator,
};
pub use deskmate_desktop_core::multi_device_scheduler::{
    DeviceAllocation, DevicePriority, HostResourceEnvelope, MultiDeviceResourceAllocator,
    ScheduledSessionInput,
};
pub use deskmate_desktop_core::perf_policy::{
    auto_idle_repeat_cap_hz, IdlePacingMode, PerformancePreset, ThermalPressure,
};
pub use deskmate_desktop_core::readiness::{
    ConnectionPhase, DeviceReadinessTracker, InputShareSubState, ReadinessReceipt, ReadinessStage,
    ReceiptOutcome, WorkMode,
};
pub use deskmate_desktop_core::recovery::{
    build_guided_fix_plan, BlockerKind, GuidedFixPlan, RecoveryTier,
};
pub use deskmate_desktop_core::transport::{
    transport_label, TransportSwitchImpact, TransportSwitchTransaction,
};
pub use config::{
    backup_path_for_config_v2, default_config_v2_path, load_config_v2_with_recovery,
    load_or_import_config_v2, rollback_config_v2, ConfigV2, FloatingPanelConfig,
    HostPreferencesV2, LegacyImportMeta, PairedDeviceV2, CONFIG_V2_BACKUP_FILENAME,
};
pub use config_writer::ConfigWriter;
pub use migration::{
    import_legacy_configs, import_legacy_configs_with_oink, migrate_config_v2_file,
    upgrade_config_v2_value, ConfigV25MigrationReport, ImportReport, LEGACY_IDLE_FPS_PRESERVE,
};
pub use onboarding::{
    active_first_extension_hint, compute_first_extension_hint, compute_onboarding_mode,
    download_qr_model, is_unspecified_ip, pairing_qr_model, reopen_first_extension_hint,
    AddDeviceTab, AdjacentEdge, FirstExtensionDirectionHint, MobileDownloadPlatform,
    OfflineInstallGuidance, OnboardingMode, QrAvailability, QrCodeCardModel, QrKind,
    OFFICIAL_DOWNLOAD_URL, OFFICIAL_RELEASES_URL, OFFICIAL_WEBSITE_URL,
};
pub use perf::{
    presentation_stage_label, FrameIntervalPercentiles, PerfRingBuffer, PerfSample, PerfSummary,
    StabilityLevel,
};
pub use perf_attribution::{
    classify_perf_sample, AttributionContext, AttributionDiagnosis, AttributionKind,
    PerfAttributionTracker,
};
pub use report::{
    assert_no_sensitive_leaks, build_redacted_report, build_report_input_from_app_state,
    export_report_atomic, sanitize_whitelist_token, ExportFormat, RedactedCapabilityEntry,
    RedactedDeviceSummary, RedactedPerfSummary, RedactedRepairOutcome, RedactedReportBundle,
    RedactedReportDeviceInput, RedactedReportInput, RedactedReportModel, RedactedStageTiming,
    ReportError, REPORT_SCHEMA_VERSION,
};
pub use preferences::{
    classify_device_identity, clear_device_override, default_input_share_auth_path,
    devices_share_stable_identity, record_work_mode_result, remove_device_and_cleanup,
    DeviceCleanupReport, DeviceIdentityStrength, DevicePreferenceField, DevicePriorityTier,
    EditSessionGuard, InputShareAuthError, InputShareAuthorizationStore, InputShareGrantScope,
    PerformancePreferencePreset, PersistedInputShareGrant, PreferenceResolver, PreferenceSource,
    ResolvedPreference, RuntimeConstraint, SettingApplyTiming, INPUT_SHARE_AUTH_FILENAME,
    INPUT_SHARE_AUTH_SCHEMA_VERSION,
};
pub use settings::{
    resolve_legacy_settings_target, search_settings_items, DisplayPosition, DisplayScalePreset,
    IdleFrameRatePolicy, MultiFingerGestureMode, NavMode, SettingsSearchItem, SettingsSection,
    TouchInputMode, UsbNetRoutingMode, SETTINGS_SEARCH_ITEMS,
};
pub use work_modes::{
    is_video_work_mode, search_work_modes, work_mode_descriptor, work_mode_label,
    work_mode_status_label, work_mode_summary, WorkModeDescriptor, WORK_MODES, WORK_MODE_ORDER,
};
pub use snapshot::{HostStateSnapshot, SnapshotPowerThermal};
pub use state::{
    perf_panel_size, AppState, ClientPlatform, ConnectionAttempt, DeviceCard, DeviceLifecycle,
    DeviceTransport, DiagnosticsRefreshTracker, OverlayDismissed, PendingAction, ThemeMode,
    TransportOption, CMD_DIAGNOSTICS_REFRESH,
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
