use crate::config::ConfigV2;
use crate::perf::{PerfRingBuffer, PerfSample};
use crate::preferences::{
    classify_device_identity, DevicePriorityTier, InputShareAuthorizationStore,
    PerformancePreferencePreset, PreferenceResolver, ResolvedPreference,
};
use crate::report::{
    build_redacted_report, build_report_input_from_app_state, export_report_atomic, ExportFormat,
    RedactedReportBundle, RedactedReportInput,
};
use crate::settings::{
    DisplayPosition, DisplayScalePreset, IdleFrameRatePolicy, MultiFingerGestureMode, NavMode,
    SettingsSection, TouchInputMode, UsbNetRoutingMode,
};
use crate::snapshot::{SnapshotPhysicalDisplay, UpdatePhase};
use crate::theme::{AccentPreset, AppearanceMode, HexColor};
use crate::topology::{DisplayNode, TopologyState};
use deskmate_desktop_core::capability::{
    evaluate_device_capabilities, AoaHidProbeState, CapabilityAssessment, CapabilityMatrix,
    CapabilityProbeInput, ClientPlatform as CoreClientPlatform, FeatureKind, HostOs,
    TransportKind as CoreTransportKind,
};
use deskmate_desktop_core::input_focus::{FocusTransitionEffect, InputFocusCoordinator};
use deskmate_desktop_core::multi_device_scheduler::{
    DeviceAllocation, DevicePriority, HostResourceEnvelope, MultiDeviceResourceAllocator,
    ScheduledSessionInput,
};
use deskmate_desktop_core::perf_policy::ThermalPressure;
use deskmate_desktop_core::readiness::{
    ConnectionPhase, DeviceReadinessTracker, ReadinessReceipt, ReceiptOutcome, WorkMode,
};
use deskmate_desktop_core::recovery::{build_guided_fix_plan, BlockerKind, GuidedFixPlan, RecoveryTier};
use deskmate_desktop_core::transport::{transport_label, TransportSwitchTransaction};

/// Backwards-compatible alias for earlier Phase 0 imports.
pub type ThemeMode = AppearanceMode;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum ClientPlatform {
    HarmonyOS,
    Android,
    MacOS,
    Windows,
    Unknown,
}

impl ClientPlatform {
    pub fn label(self) -> &'static str {
        match self {
            Self::HarmonyOS => "HarmonyOS",
            Self::Android => "Android",
            Self::MacOS => "macOS",
            Self::Windows => "Windows",
            Self::Unknown => "USB 设备",
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum DeviceTransport {
    UsbAoa,
    UsbNet,
    LanWifi,
}

impl DeviceTransport {
    pub fn is_lan(self) -> bool {
        matches!(self, Self::LanWifi)
    }

    pub fn label(self) -> &'static str {
        match self {
            Self::UsbAoa => "USB 有线",
            Self::UsbNet => "USB IP",
            Self::LanWifi => "Wi-Fi",
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum DeviceLifecycle {
    Online,
    Pending,
    Offline,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct TransportOption {
    pub kind: String,
    pub label: String,
    pub link_id: u64,
    pub active: bool,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum PendingAction {
    Connect,
    Disconnect,
    SwitchWorkMode(i32),
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct ConnectionAttempt {
    pub attempt_id: u64,
    pub device_id: String,
    pub pending_action: PendingAction,
    pub pending_work_mode: Option<i32>,
    pub negotiated_session_gen: Option<u64>,
    pub negotiated_stream_id: Option<u64>,
    pub expected_surface_gen: Option<u64>,
    pub cancelled: bool,
    pub in_flight_status: String,
}

impl ConnectionAttempt {
    fn new(
        attempt_id: u64,
        device_id: &str,
        pending_action: PendingAction,
        status: &str,
    ) -> Self {
        Self {
            attempt_id,
            device_id: device_id.to_string(),
            pending_action,
            pending_work_mode: None,
            negotiated_session_gen: None,
            negotiated_stream_id: None,
            expected_surface_gen: None,
            cancelled: false,
            in_flight_status: status.to_string(),
        }
    }
}

#[derive(Debug, Clone, PartialEq)]
pub struct DeviceCard {
    pub id: String,
    pub link_id: Option<u64>,
    pub display_id: Option<u32>,
    pub mirror_source_display_id: Option<u32>,
    pub name: String,
    pub platform: ClientPlatform,
    pub transport: DeviceTransport,
    pub transport_kind: String,
    pub available_transports: Vec<TransportOption>,
    pub video_enabled: bool,
    pub input_enabled: bool,
    pub lifecycle: DeviceLifecycle,
    pub resolution: String,
    pub work_mode: i32, // 1=扩展, 2=键鼠, 3=镜像, 4=数位板
    pub scale_preset: DisplayScalePreset,
    pub hi_dpi_capable: bool,
    pub signal_bars: u8,
    pub latency_ms: f32,
    pub fps: f32,
    pub audio_enabled: bool,
    pub mic_enabled: bool,
    pub mic_muted: bool,
    pub allowed: bool,
    pub manual_connect_only: bool,
    pub preferred_position: Option<DisplayPosition>,
    pub last_seen_label: String,
    pub session_gen: u64,
    pub surface_gen: u64,
    pub video_stream_id: u64,
    pub in_flight_attempt_id: Option<u64>,
    pub in_flight_status: Option<String>,
    pub pending_work_mode: Option<i32>,
    pub last_confirmed_work_mode: i32,
    pub ready: bool,
    pub peer_protocol_caps: u16,
    pub peer_is_legacy: bool,
    pub aoa_hid_verified: bool,
}

impl Default for DeviceCard {
    fn default() -> Self {
        Self {
            id: String::new(),
            link_id: None,
            display_id: None,
            mirror_source_display_id: None,
            name: String::new(),
            platform: ClientPlatform::Unknown,
            transport: DeviceTransport::UsbAoa,
            transport_kind: "usb_aoa".to_string(),
            available_transports: Vec::new(),
            video_enabled: true,
            input_enabled: true,
            lifecycle: DeviceLifecycle::Pending,
            resolution: String::new(),
            work_mode: 1,
            scale_preset: DisplayScalePreset::Default,
            hi_dpi_capable: false,
            signal_bars: 0,
            latency_ms: 0.0,
            fps: 0.0,
            audio_enabled: false,
            mic_enabled: false,
            mic_muted: false,
            allowed: true,
            manual_connect_only: false,
            preferred_position: None,
            last_seen_label: String::new(),
            session_gen: 0,
            surface_gen: 0,
            video_stream_id: 0,
            in_flight_attempt_id: None,
            in_flight_status: None,
            pending_work_mode: None,
            last_confirmed_work_mode: 1,
            ready: false,
            peer_protocol_caps: 0,
            peer_is_legacy: false,
            aoa_hid_verified: false,
        }
    }
}

impl DeviceCard {
    pub fn is_online(&self) -> bool {
        self.lifecycle == DeviceLifecycle::Online
    }

    pub fn latency_pill_label(&self) -> String {
        if self.transport == DeviceTransport::UsbAoa {
            "USB".to_string()
        } else if self.latency_ms > 0.05 {
            format!("{:.1}ms", self.latency_ms)
        } else {
            "--".to_string()
        }
    }
}

/// Host command emitted on demand when entering `SettingsSection::SystemDiagnostics`.
pub const CMD_DIAGNOSTICS_REFRESH: &str = "diagnostics.refresh";

/// Transient UI overlay dismissed by `Escape`, in strict top-to-bottom priority order.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum OverlayDismissed {
    None,
    ContextMenu,
    InlineRename,
    UipiPrompt,
    SettingsSearch,
    FocusedSettingItem,
    RedactedReportPreview,
    Toast,
}

impl OverlayDismissed {
    /// Returns the optional host command that should accompany dismissing this overlay.
    pub fn host_command(self) -> Option<&'static str> {
        match self {
            Self::UipiPrompt => Some("uipi.dismiss_prompt"),
            _ => None,
        }
    }

    /// Returns `true` when keyboard focus should move back to the main window root handle
    /// so focus is never stranded on an unmounted overlay element.
    pub fn should_restore_focus(self) -> bool {
        matches!(
            self,
            Self::ContextMenu | Self::InlineRename | Self::UipiPrompt | Self::SettingsSearch
        )
    }
}

/// Edge-triggered tracker that fires `"diagnostics.refresh"` once per transition into
/// `NavMode::Settings` + `SettingsSection::SystemDiagnostics`, preventing frame/re-select spam.
#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub struct DiagnosticsRefreshTracker {
    last_in_diagnostics: bool,
}

impl DiagnosticsRefreshTracker {
    pub fn new() -> Self {
        Self {
            last_in_diagnostics: false,
        }
    }

    /// Records the current `(nav_mode, section)` and returns `true` only when transitioning
    /// from outside `SystemDiagnostics` into it.
    pub fn observe(&mut self, nav_mode: NavMode, section: SettingsSection) -> bool {
        let in_diag =
            nav_mode == NavMode::Settings && section == SettingsSection::SystemDiagnostics;
        let should_refresh = in_diag && !self.last_in_diagnostics;
        self.last_in_diagnostics = in_diag;
        should_refresh
    }

    pub fn is_in_diagnostics(&self) -> bool {
        self.last_in_diagnostics
    }
}

/// Exact metrics matching `PerformanceMonitorMetrics` in `PerformanceMetrics.swift`.
pub fn perf_panel_size(mini_mode: bool, details_expanded: bool) -> (f32, f32) {
    if mini_mode {
        (248.0, 40.0)
    } else if details_expanded {
        (316.0, 316.0)
    } else {
        (316.0, 236.0)
    }
}

#[derive(Debug, Clone)]
pub struct AppState {
    pub config: ConfigV2,
    pub topology: TopologyState,
    pub nav_mode: NavMode,
    pub sidebar_collapsed: bool,
    pub settings_section: SettingsSection,
    pub settings_search_query: String,
    pub settings_return_origin: Option<NavMode>,
    pub focused_setting_item_id: Option<String>,

    // Oink theme state
    pub appearance_mode: AppearanceMode,
    pub system_is_dark: bool,
    pub accent_preset: AccentPreset,
    pub custom_accent_hex: String,
    pub custom_hex_draft: String,
    pub reduced_motion: bool,

    // Service & app metadata
    pub host_name: String,
    pub host_platform: String,
    pub has_real_snapshot: bool,
    pub is_demo_mode: bool,
    pub status_title: String,
    pub status_guidance: String,
    pub status_badge: String,
    pub service_running: bool,
    pub app_version: String,
    pub update_phase: UpdatePhase,
    pub host_restart_requested: bool,
    pub windows_drivers: crate::snapshot::SnapshotPermissions,
    pub update_available_version: Option<String>,
    pub update_skipped: bool,
    pub update_skipped_version: Option<String>,
    pub auto_check_updates: bool,
    pub update_status_text: String,
    pub diagnostic_text: String,
    pub recent_logs: Vec<String>,

    // Selection & UI overlays
    pub local_host_selected: bool,
    pub selected_display_id: Option<u32>,
    pub selected_device_id: Option<String>,
    pub context_menu_device_id: Option<String>,
    pub renaming_device_id: Option<String>,
    pub rename_draft: String,
    pub toast_message: Option<String>,
    pub dock_hidden: bool,

    // Devices
    pub devices: Vec<DeviceCard>,
    pub physical_displays: Vec<SnapshotPhysicalDisplay>,

    // Settings state (all 10 Oink sections)
    pub launch_at_login: bool,
    pub auto_start_service: bool,
    pub auto_connect_on_plug: bool,
    pub lan_enabled: bool,
    pub lan_running: bool,
    pub lan_local_ip: String,
    pub lan_local_ips: Vec<String>,
    pub lan_tcp_port: u16,
    pub lan_bonjour_status: String,
    pub lan_pin: String,
    pub lan_qr_remaining_s: u32,
    pub lan_qr_uri: String,
    pub lan_trusted_count: usize,
    pub lan_firewall_hint: String,
    pub lan_firewall_public_missing: bool,
    pub lan_firewall_fixing: bool,
    pub lan_firewall_fix_message: String,
    pub usb_net_installed: bool,
    pub usb_net_enabled: bool,
    pub usb_net_routing_mode: UsbNetRoutingMode,
    pub usb_net_config_persisted: bool,
    pub usb_net_config_persist_error: String,
    pub auto_virtual_display: bool,
    pub default_position: DisplayPosition,
    pub window_snapback_enabled: bool,
    pub video_enabled: bool,
    pub idle_fps_policy: IdleFrameRatePolicy,
    pub custom_idle_fps_draft: u32,
    pub hardware_hdr10_supported: bool,
    pub input_enabled: bool,
    pub touch_input_mode: TouchInputMode,
    pub multi_finger_gesture_mode: MultiFingerGestureMode,
    pub pointer_speed_gain: f32,
    pub clipboard_sync_enabled: bool,
    pub audio_mute_host: bool,
    pub audio_active: bool,
    pub virtual_mic_installed: bool,
    pub virtual_mic_busy: bool,
    pub auto_switch_mic: bool,
    pub screen_permission: bool,
    pub input_permission: bool,

    // Floating performance monitor window state (3-tier)
    pub floating_panel_open: bool,
    pub perf_mini_mode: bool,
    pub perf_pinned: bool,
    pub perf_details_expanded: bool,
    pub perf_device_index: usize,
    pub perf_device_id: Option<String>,
    pub perf_session_gen: Option<u64>,
    pub perf_real_mode: bool,
    pub next_attempt_id: u64,
    pub connection_attempts: std::collections::HashMap<String, ConnectionAttempt>,
    pub last_snapshot_revision: u64,
    pub topology_locked: bool,
    pub topology_lock_until: Option<std::time::Instant>,
    pub perf_buffer: PerfRingBuffer,

    // Phase 2: Capability matrix, single input focus, per-device readiness & isolated auth
    pub input_focus: InputFocusCoordinator,
    pub input_share_auth: InputShareAuthorizationStore,
    pub device_capabilities: std::collections::HashMap<String, CapabilityMatrix>,
    pub device_readiness: std::collections::HashMap<String, DeviceReadinessTracker>,

    // Phase 3: Embedded onboarding, dual QR tab/platform, dismissible first-extension hint
    pub add_device_tab: crate::onboarding::AddDeviceTab,
    pub download_platform: crate::onboarding::MobileDownloadPlatform,
    pub first_extension_hint_dismissed: bool,

    // v2.5.0: Performance preset, power/thermal, multi-device scheduling, redacted report
    pub performance_preset: PerformancePreferencePreset,
    pub low_battery_auto_saver_consent: bool,
    pub host_battery_percent: Option<u8>,
    pub host_is_charging: Option<bool>,
    pub host_thermal_pressure: String,
    pub redacted_report_preview: Option<String>,
    pub redacted_report_bundle: Option<RedactedReportBundle>,
    pub device_priorities: std::collections::HashMap<String, DevicePriorityTier>,
    pub device_preset_overrides: std::collections::HashMap<String, PerformancePreferencePreset>,
}

impl AppState {
    pub fn new(platform_displays: Vec<DisplayNode>) -> Self {
        let topology = TopologyState::new(platform_displays);
        let first_display_id = topology.displays().first().map(|d| d.id);

        let cfg = ConfigV2::default();
        let host_name = if cfg!(target_os = "macos") {
            "Mac 主机".to_string()
        } else {
            "Windows 主机".to_string()
        };

        Self {
            appearance_mode: cfg.appearance,
            accent_preset: cfg.accent_preset,
            custom_accent_hex: cfg.custom_accent_hex.clone(),
            custom_hex_draft: cfg.custom_accent_hex.clone(),
            reduced_motion: cfg.reduced_motion,
            sidebar_collapsed: cfg.sidebar_collapsed,
            perf_mini_mode: cfg.floating_panel.mini_mode,
            perf_pinned: cfg.floating_panel.pinned,
            perf_details_expanded: cfg.floating_panel.details_expanded,
            performance_preset: cfg.preferences.performance_preset,
            low_battery_auto_saver_consent: cfg.preferences.low_battery_auto_saver_consent,
            config: cfg,
            topology,
            nav_mode: NavMode::Devices,
            settings_section: SettingsSection::General,
            settings_search_query: String::new(),
            settings_return_origin: None,
            focused_setting_item_id: None,
            system_is_dark: true,
            host_name,
            host_platform: if cfg!(target_os = "macos") {
                "macos".to_string()
            } else {
                "windows".to_string()
            },
            has_real_snapshot: false,
            is_demo_mode: false,
            status_title: "等待设备连接".to_string(),
            status_guidance: "打开设备上的桌伴副屏，再接上 USB 数据线。".to_string(),
            status_badge: "未连接".to_string(),
            service_running: true,
            app_version: "2.5.2".to_string(),
            update_phase: UpdatePhase::Idle,
            host_restart_requested: false,
            windows_drivers: Default::default(),
            update_available_version: None,
            update_skipped: false,
            update_skipped_version: None,
            auto_check_updates: true,
            update_status_text: "已是最新版本".to_string(),
            diagnostic_text: String::new(),
            recent_logs: Vec::new(),
            local_host_selected: true,
            selected_display_id: first_display_id,
            selected_device_id: None,
            context_menu_device_id: None,
            renaming_device_id: None,
            rename_draft: String::new(),
            toast_message: None,
            dock_hidden: false,
            devices: Vec::new(),
            physical_displays: Vec::new(),
            launch_at_login: false,
            auto_start_service: true,
            auto_connect_on_plug: true,
            lan_enabled: true,
            lan_running: false,
            lan_local_ip: String::new(),
            lan_local_ips: Vec::new(),
            lan_tcp_port: 19820,
            lan_bonjour_status: "未启动".to_string(),
            lan_pin: String::new(),
            lan_qr_remaining_s: 0,
            lan_qr_uri: String::new(),
            lan_trusted_count: 0,
            lan_firewall_hint: String::new(),
            lan_firewall_public_missing: false,
            lan_firewall_fixing: false,
            lan_firewall_fix_message: String::new(),
            usb_net_installed: false,
            usb_net_enabled: false,
            usb_net_routing_mode: UsbNetRoutingMode::CompanionOnly,
            usb_net_config_persisted: true,
            usb_net_config_persist_error: String::new(),
            auto_virtual_display: true,
            default_position: DisplayPosition::Right,
            window_snapback_enabled: true,
            video_enabled: true,
            idle_fps_policy: IdleFrameRatePolicy::MatchTarget,
            custom_idle_fps_draft: 45,
            hardware_hdr10_supported: false,
            input_enabled: true,
            touch_input_mode: TouchInputMode::CompatibleGestures,
            multi_finger_gesture_mode: MultiFingerGestureMode::default(),
            pointer_speed_gain: 1.0,
            clipboard_sync_enabled: true,
            audio_mute_host: false,
            audio_active: false,
            virtual_mic_installed: false,
            virtual_mic_busy: false,
            auto_switch_mic: true,
            screen_permission: false,
            input_permission: false,
            floating_panel_open: false,
            perf_device_index: 0,
            perf_device_id: None,
            perf_session_gen: None,
            perf_real_mode: false,
            next_attempt_id: 1,
            connection_attempts: std::collections::HashMap::new(),
            last_snapshot_revision: 0,
            topology_locked: false,
            topology_lock_until: None,
            perf_buffer: PerfRingBuffer::new(60),
            input_focus: InputFocusCoordinator::new(),
            input_share_auth: InputShareAuthorizationStore::new(),
            device_capabilities: std::collections::HashMap::new(),
            device_readiness: std::collections::HashMap::new(),
            add_device_tab: crate::onboarding::AddDeviceTab::Pairing,
            download_platform: crate::onboarding::MobileDownloadPlatform::Android,
            first_extension_hint_dismissed: false,
            host_battery_percent: None,
            host_is_charging: None,
            host_thermal_pressure: "unknown".to_string(),
            redacted_report_preview: None,
            redacted_report_bundle: None,
            device_priorities: std::collections::HashMap::new(),
            device_preset_overrides: std::collections::HashMap::new(),
        }
    }

    /// Explicit demo/preview constructor with synthetic devices, LAN info, and perf curve.
    /// NEVER use for real backends.
    pub fn new_demo(platform_displays: Vec<DisplayNode>) -> Self {
        Self::new(platform_displays).with_demo_data()
    }

    /// Populates synthetic demo data for mock backend previews and UI tests.
    pub fn with_demo_data(mut self) -> Self {
        if self.topology.displays().is_empty() {
            self.topology = TopologyState::default_demo();
            self.selected_display_id = self.topology.displays().first().map(|d| d.id);
        }
        self.is_demo_mode = true;
        self.devices = vec![
            DeviceCard {
                id: "dev-matepad".to_string(),
                name: "HUAWEI MatePad Pro 13.2".to_string(),
                platform: ClientPlatform::HarmonyOS,
                lifecycle: DeviceLifecycle::Online,
                resolution: "2800 × 1920 @ 60Hz".to_string(),
                hi_dpi_capable: true,
                signal_bars: 3,
                latency_ms: 1.8,
                fps: 60.0,
                audio_enabled: true,
                preferred_position: Some(DisplayPosition::Right),
                last_seen_label: "在线".to_string(),
                session_gen: 1,
                surface_gen: 1,
                video_stream_id: 1,
                ready: true,
                ..Default::default()
            },
            DeviceCard {
                id: "dev-android-pending".to_string(),
                name: "Xiaomi Pad 6S Pro".to_string(),
                platform: ClientPlatform::Android,
                transport: DeviceTransport::UsbNet,
                transport_kind: "usb_ip".to_string(),
                resolution: "2560 × 1600 @ 60Hz".to_string(),
                hi_dpi_capable: true,
                signal_bars: 3,
                latency_ms: 2.4,
                preferred_position: Some(DisplayPosition::Left),
                last_seen_label: "USB 已接入".to_string(),
                ..Default::default()
            },
            DeviceCard {
                id: "dev-win-offline".to_string(),
                name: "Surface Pro 11".to_string(),
                platform: ClientPlatform::Windows,
                transport: DeviceTransport::LanWifi,
                transport_kind: "lan".to_string(),
                lifecycle: DeviceLifecycle::Offline,
                resolution: "2880 × 1920 @ 60Hz".to_string(),
                last_seen_label: "昨天".to_string(),
                ..Default::default()
            },
        ];
        self.lan_enabled = true;
        self.lan_running = true;
        self.lan_local_ip = "192.168.43.12".to_string();
        self.lan_local_ips = vec!["192.168.43.12".to_string(), "100.64.0.8".to_string()];
        self.lan_bonjour_status = "Bonjour 广播中".to_string();
        self.lan_pin = "482 910".to_string();
        self.lan_qr_remaining_s = 118;
        self.lan_trusted_count = 2;
        self.usb_net_installed = true;
        self.usb_net_enabled = true;
        self.hardware_hdr10_supported = true;
        self.screen_permission = true;
        self.input_permission = true;
        self.perf_device_id = Some("dev-matepad".to_string());
        self.perf_session_gen = Some(1);
        self.perf_buffer = PerfRingBuffer::seeded(60, 48);
        self
    }

    pub fn from_config(platform_displays: Vec<DisplayNode>, cfg: ConfigV2) -> Self {
        let mut st = Self::new(platform_displays);
        st.appearance_mode = cfg.appearance;
        st.accent_preset = cfg.accent_preset;
        st.custom_accent_hex = cfg.custom_accent_hex.clone();
        st.custom_hex_draft = cfg.custom_accent_hex.clone();
        st.reduced_motion = cfg.reduced_motion;
        st.sidebar_collapsed = cfg.sidebar_collapsed;
        st.perf_mini_mode = cfg.floating_panel.mini_mode;
        st.perf_pinned = cfg.floating_panel.pinned;
        st.perf_details_expanded = cfg.floating_panel.details_expanded;
        st.performance_preset = cfg.preferences.performance_preset;
        st.low_battery_auto_saver_consent = cfg.preferences.low_battery_auto_saver_consent;
        if let Some(policy) = IdleFrameRatePolicy::from_config_mode(&cfg.preferences.idle_fps_mode)
        {
            st.idle_fps_policy = policy;
        }
        for pd in &cfg.paired_devices {
            if let Some(tier) = pd.preferred_priority_tier {
                st.device_priorities.insert(pd.id.clone(), tier);
            }
            if let Some(preset) = pd.preferred_performance_preset {
                st.device_preset_overrides.insert(pd.id.clone(), preset);
            }
        }
        st.config = cfg;
        st
    }

    pub fn from_config_demo(platform_displays: Vec<DisplayNode>, cfg: ConfigV2) -> Self {
        Self::from_config(platform_displays, cfg).with_demo_data()
    }

    pub fn is_mock_demo_mode(&self) -> bool {
        !self.has_real_snapshot && self.is_demo_mode
    }

    /// Applies an ABI v2 `HostStateSnapshot` fetched from `PlatformBackend`.
    pub fn apply_host_snapshot(&mut self, snap: &crate::snapshot::HostStateSnapshot) {
        if snap.revision < self.last_snapshot_revision {
            return;
        }
        self.last_snapshot_revision = snap.revision;
        let is_real = snap.is_from_real_backend();
        let entering_real = is_real && !self.has_real_snapshot;
        if is_real {
            self.has_real_snapshot = true;
            self.perf_real_mode = true;
            self.is_demo_mode = false;
        }
        if entering_real {
            // Drop demo synthetic samples once connected to a real backend engine.
            self.perf_buffer.clear();
            self.perf_device_id = None;
            self.perf_session_gen = None;
        }
        macro_rules! copy_nonempty {
            ($($dst:expr, $src:expr);* $(;)?) => { $(
                if !$src.is_empty() {
                    $dst = $src.clone();
                }
            )* };
        }
        copy_nonempty!(
            self.host_platform, snap.platform;
            self.host_name, snap.host_name;
            self.status_title, snap.status.title;
            self.status_guidance, snap.status.guidance;
            self.status_badge, snap.status.badge;
        );
        self.service_running = snap.status.service_running;
        self.auto_start_service = snap.status.auto_start_service;
        self.auto_connect_on_plug = snap.status.auto_connect_on_plug;
        self.launch_at_login = snap.status.launch_at_login;

        let topo_is_locked = self.topology_locked
            || self
                .topology_lock_until
                .is_some_and(|until| std::time::Instant::now() < until);
        if !snap.topology_displays.is_empty() && !topo_is_locked {
            let nodes: Vec<DisplayNode> = snap
                .topology_displays
                .iter()
                .map(|d| DisplayNode {
                    id: d.id,
                    name: d.name.clone(),
                    x: d.x,
                    y: d.y,
                    width: d.width,
                    height: d.height,
                    scale: if d.scale > 0.0 { d.scale } else { 1.0 },
                    is_primary: d.is_primary,
                    is_virtual: d.is_virtual,
                    is_deskmate_virtual: d.is_deskmate_virtual,
                    anchor_key: if d.is_primary {
                        "primary".to_string()
                    } else {
                        format!("d:{}", d.id)
                    },
                })
                .collect();
            self.topology.set_displays(nodes);
        }

        // Sync real device lists when snapshot comes from a real backend engine.
        if is_real {
            self.physical_displays.clone_from(&snap.physical_displays);
            let parse_platform = |raw: &str| match raw.trim().to_ascii_lowercase().as_str() {
                "harmonyos" => ClientPlatform::HarmonyOS,
                "android" => ClientPlatform::Android,
                "macos" => ClientPlatform::MacOS,
                "windows" => ClientPlatform::Windows,
                _ => ClientPlatform::Unknown,
            };
            let parse_pos = DisplayPosition::from_host_id;
            let parse_scale = |raw: &str| match raw.trim() {
                "largerText" | "large" => DisplayScalePreset::LargerText,
                "moreSpace" | "sharp" => DisplayScalePreset::MoreSpace,
                _ => DisplayScalePreset::Default,
            };
            let audio_targets: std::collections::HashSet<&str> = snap
                .audio_mic
                .audio_target_device_ids
                .iter()
                .map(String::as_str)
                .collect();
            let paired_manual_only: std::collections::HashMap<&str, bool> = snap
                .paired_devices
                .iter()
                .map(|device| (device.id.as_str(), device.manual_connect_only))
                .collect();

            let prev_by_id: std::collections::HashMap<String, &DeviceCard> = self
                .devices
                .iter()
                .map(|d| (d.id.clone(), d))
                .collect();
            let mut merged: Vec<DeviceCard> = Vec::new();
            let mut active_ids = std::collections::HashSet::new();
            let mut pending_ids = std::collections::HashSet::new();
            let mut confirmed_online_ids = Vec::new();
            let mut confirmed_offline_ids = Vec::new();

            for sess in &snap.active_sessions {
                let id = if !sess.device_id.is_empty() {
                    sess.device_id.clone()
                } else {
                    format!("link-{}", sess.link_id)
                };
                if let Some(tier) = parse_priority_tier_str(&sess.priority_tier) {
                    self.device_priorities.insert(id.clone(), tier);
                }
                if let Some(preset) = parse_performance_preset_str(&sess.performance_preset) {
                    self.device_preset_overrides.insert(id.clone(), preset);
                }
                active_ids.insert(id.clone());
                let transport = if sess.is_lan {
                    DeviceTransport::LanWifi
                } else if sess.transport_label.to_ascii_lowercase().contains("ip")
                    || sess.transport_label.to_ascii_lowercase().contains("rndis")
                {
                    DeviceTransport::UsbNet
                } else {
                    DeviceTransport::UsbAoa
                };
                let signal_bars = if !sess.linked {
                    0
                } else if !sess.is_lan {
                    3
                } else if sess.lan_loss_pct > 2.5 || sess.lan_rtt_ms > 30.0 {
                    1
                } else if sess.lan_loss_pct > 0.5 || sess.lan_rtt_ms > 12.0 {
                    2
                } else {
                    3
                };
                let transport_kind = if !sess.transport_kind.is_empty() {
                    sess.transport_kind.clone()
                } else {
                    match transport {
                        DeviceTransport::UsbNet => "usb_ip",
                        DeviceTransport::LanWifi => "lan",
                        DeviceTransport::UsbAoa => "usb_aoa",
                    }
                    .to_string()
                };
                let available_transports: Vec<TransportOption> = sess
                    .available_transports
                    .iter()
                    .map(|opt| TransportOption {
                        kind: opt.kind.clone(),
                        label: opt.label.clone(),
                        link_id: opt.link_id,
                        active: opt.active,
                    })
                    .collect();
                let confirmed_mode = if sess.work_mode == 0 {
                    1
                } else {
                    sess.work_mode
                };
                let prev = prev_by_id.get(&id).copied();
                let session_gen = match prev {
                    Some(p) if p.lifecycle == DeviceLifecycle::Online && p.link_id == Some(sess.link_id) => {
                        p.session_gen.max(1)
                    }
                    Some(p) => p.session_gen.saturating_add(1),
                    None => 1,
                };
                let (in_flight_attempt_id, in_flight_status, pending_work_mode) = match self
                    .connection_attempts
                    .get(&id)
                {
                    Some(att) if !att.cancelled => match att.pending_action {
                        PendingAction::Connect => (None, None, None),
                        PendingAction::Disconnect => (
                            Some(att.attempt_id),
                            Some(att.in_flight_status.clone()),
                            None,
                        ),
                        PendingAction::SwitchWorkMode(target) => {
                            if confirmed_mode == target {
                                (None, None, None)
                            } else {
                                (
                                    Some(att.attempt_id),
                                    Some(att.in_flight_status.clone()),
                                    Some(target),
                                )
                            }
                        }
                    },
                    _ => (None, None, None),
                };
                if in_flight_attempt_id.is_none() {
                    confirmed_online_ids.push(id.clone());
                }
                merged.push(DeviceCard {
                    id: id.clone(),
                    link_id: Some(sess.link_id),
                    display_id: sess.display_id,
                    mirror_source_display_id: sess.mirror_source_display_id,
                    name: if sess.device_name.is_empty() {
                        id.clone()
                    } else {
                        sess.device_name.clone()
                    },
                    platform: parse_platform(&sess.platform),
                    transport,
                    transport_kind,
                    available_transports,
                    video_enabled: sess.video_enabled,
                    input_enabled: sess.input_enabled,
                    lifecycle: DeviceLifecycle::Online,
                    resolution: sess.stream_summary.clone(),
                    work_mode: confirmed_mode,
                    scale_preset: parse_scale(&sess.scale_preset),
                    hi_dpi_capable: sess.hidpi_capable,
                    signal_bars,
                    latency_ms: sess.lan_rtt_ms,
                    fps: sess.live_fps,
                    audio_enabled: audio_targets.contains(id.as_str()),
                    mic_enabled: sess.mic_enabled,
                    mic_muted: sess.mic_muted,
                    manual_connect_only: paired_manual_only
                        .get(id.as_str())
                        .copied()
                        .unwrap_or(false),
                    preferred_position: Some(parse_pos(&sess.position)),
                    last_seen_label: if sess.badge.is_empty() {
                        "在线".to_string()
                    } else {
                        sess.badge.clone()
                    },
                    session_gen,
                    surface_gen: if sess.surface_generation > 0 {
                        sess.surface_generation as u64
                    } else {
                        prev.map(|p| p.surface_gen).unwrap_or(0)
                    },
                    video_stream_id: prev.map(|p| p.video_stream_id).unwrap_or(0),
                    in_flight_attempt_id,
                    in_flight_status,
                    pending_work_mode,
                    last_confirmed_work_mode: confirmed_mode,
                    ready: if crate::work_modes::is_video_work_mode(confirmed_mode) {
                        sess.streaming
                    } else {
                        sess.streaming || sess.state == "streaming" || sess.readiness_stage >= 5
                    },
                    peer_protocol_caps: sess.peer_protocol_caps,
                    peer_is_legacy: sess.peer_is_legacy,
                    aoa_hid_verified: sess.aoa_hid_verified,
                    ..Default::default()
                });
            }

            for pend in &snap.pending_devices {
                if active_ids.contains(&pend.id) {
                    continue;
                }
                pending_ids.insert(pend.id.clone());
                let (in_flight_attempt_id, in_flight_status) = match self
                    .connection_attempts
                    .get(&pend.id)
                {
                    Some(att) if !att.cancelled && att.pending_action == PendingAction::Connect => {
                        (Some(att.attempt_id), Some(att.in_flight_status.clone()))
                    }
                    _ => {
                        confirmed_offline_ids.push(pend.id.clone());
                        (None, None)
                    }
                };
                merged.push(DeviceCard {
                    id: pend.id.clone(),
                    name: if pend.name.is_empty() {
                        pend.id.clone()
                    } else {
                        pend.name.clone()
                    },
                    platform: parse_platform(&pend.platform),
                    signal_bars: 3,
                    audio_enabled: audio_targets.contains(pend.id.as_str()),
                    manual_connect_only: paired_manual_only
                        .get(pend.id.as_str())
                        .copied()
                        .unwrap_or(pend.manual_only),
                    last_seen_label: in_flight_status
                        .clone()
                        .unwrap_or_else(|| "USB 已接入".to_string()),
                    in_flight_attempt_id,
                    in_flight_status,
                    ..Default::default()
                });
            }

            for pd in &snap.paired_devices {
                if active_ids.contains(&pd.id) || pending_ids.contains(&pd.id) {
                    continue;
                }
                let display_name = if !pd.custom_name.trim().is_empty() {
                    pd.custom_name.clone()
                } else if !pd.default_name.is_empty() {
                    pd.default_name.clone()
                } else {
                    pd.id.clone()
                };
                let (in_flight_attempt_id, in_flight_status) = match self
                    .connection_attempts
                    .get(&pd.id)
                {
                    Some(att) if !att.cancelled && att.pending_action == PendingAction::Connect => {
                        (Some(att.attempt_id), Some(att.in_flight_status.clone()))
                    }
                    _ => {
                        confirmed_offline_ids.push(pd.id.clone());
                        (None, None)
                    }
                };
                merged.push(DeviceCard {
                    id: pd.id.clone(),
                    name: display_name,
                    platform: parse_platform(&pd.platform),
                    lifecycle: DeviceLifecycle::Offline,
                    resolution: pd.last_resolution.clone(),
                    scale_preset: parse_scale(&pd.scale_preset),
                    audio_enabled: audio_targets.contains(pd.id.as_str()),
                    allowed: pd.allowed,
                    manual_connect_only: pd.manual_connect_only,
                    preferred_position: Some(parse_pos(&pd.preferred_position)),
                    last_seen_label: if let Some(ref st) = in_flight_status {
                        st.clone()
                    } else if !pd.allowed {
                        "已屏蔽".to_string()
                    } else if pd.manually_disconnected {
                        "已手动断开".to_string()
                    } else if pd.passively_disconnected {
                        "连接中断".to_string()
                    } else {
                        "离线".to_string()
                    },
                    in_flight_attempt_id,
                    in_flight_status,
                    ..Default::default()
                });
            }

            for id in confirmed_online_ids.into_iter().chain(confirmed_offline_ids) {
                self.connection_attempts.remove(&id);
            }

            // Clear selection / context menu if target device disappeared from snapshot.
            if let Some(sel_id) = self.selected_device_id.as_deref() {
                if !merged.iter().any(|d| d.id == sel_id) {
                    self.selected_device_id = None;
                    self.local_host_selected = true;
                }
            }
            if let Some(ctx_id) = self.context_menu_device_id.as_deref() {
                if !merged.iter().any(|d| d.id == ctx_id) {
                    self.context_menu_device_id = None;
                }
            }

            // Keep perf monitor target isolated per device and session generation.
            match self.perf_device_id.as_deref() {
                Some(pid) => {
                    if let Some(dev) = merged
                        .iter()
                        .find(|d| d.id == pid && d.lifecycle == DeviceLifecycle::Online)
                    {
                        if self.perf_session_gen != Some(dev.session_gen) {
                            self.perf_session_gen = Some(dev.session_gen);
                            self.perf_buffer.clear();
                        }
                    } else {
                        self.perf_device_id = None;
                        self.perf_session_gen = None;
                        self.perf_buffer.clear();
                    }
                }
                None => {
                    if let Some(first_online) = merged
                        .iter()
                        .find(|d| d.lifecycle == DeviceLifecycle::Online)
                    {
                        self.perf_device_id = Some(first_online.id.clone());
                        self.perf_session_gen = Some(first_online.session_gen);
                    }
                }
            }

            // Identify previously online or focused devices that went offline/disappeared.
            let mut went_offline: Vec<(String, u64)> = prev_by_id
                .iter()
                .filter(|(id, dev)| {
                    dev.lifecycle == DeviceLifecycle::Online && !active_ids.contains(id.as_str())
                })
                .map(|(id, dev)| (id.clone(), dev.session_gen))
                .collect();
            if let Some(focused_id) = self.input_focus.active_remote_device() {
                if !active_ids.contains(focused_id)
                    && !went_offline.iter().any(|(id, _)| id == focused_id)
                {
                    let prev_gen = prev_by_id
                        .get(focused_id)
                        .map(|d| d.session_gen)
                        .unwrap_or(0);
                    went_offline.push((focused_id.to_string(), prev_gen));
                }
            }

            self.devices = merged;

            // Release focus / auth / readiness / selection for any device that went offline.
            for (off_id, off_gen) in went_offline {
                self.on_device_disconnected_cleanup(&off_id);
                if off_gen > 0 {
                    self.input_share_auth.end_session(&off_id, off_gen);
                }
            }

            // Drop cached capabilities for devices no longer present in the snapshot.
            let live_ids: std::collections::HashSet<&str> =
                self.devices.iter().map(|d| d.id.as_str()).collect();
            self.device_capabilities
                .retain(|id, _| live_ids.contains(id.as_str()));
        }

        self.video_enabled = snap.capture_and_input.video_enabled;
        self.input_enabled = snap.capture_and_input.input_enabled;
        self.clipboard_sync_enabled = snap.capture_and_input.clipboard_sync_enabled;
        self.auto_virtual_display = snap.capture_and_input.auto_virtual_display;
        self.window_snapback_enabled = snap.capture_and_input.window_snapback_enabled;
        if !snap.capture_and_input.default_position.is_empty() {
            self.default_position = match snap.capture_and_input.default_position.as_str() {
                "left" => DisplayPosition::Left,
                "top" => DisplayPosition::Top,
                "bottom" => DisplayPosition::Bottom,
                _ => DisplayPosition::Right,
            };
        }
        if !snap.capture_and_input.idle_fps_policy.enabled {
            self.idle_fps_policy = IdleFrameRatePolicy::Off;
        } else if snap
            .capture_and_input
            .idle_fps_policy
            .mode
            .trim()
            .eq_ignore_ascii_case("auto")
            || snap.capture_and_input.idle_fps_policy.idle_fps == -2
        {
            self.idle_fps_policy = IdleFrameRatePolicy::Auto;
        } else if snap.capture_and_input.idle_fps_policy.idle_fps < 0 {
            self.idle_fps_policy = IdleFrameRatePolicy::MatchTarget;
        } else if snap.capture_and_input.idle_fps_policy.idle_fps > 0 {
            self.idle_fps_policy =
                IdleFrameRatePolicy::Fixed(snap.capture_and_input.idle_fps_policy.idle_fps as u32);
        }
        if let Some(mode) = TouchInputMode::from_host_id(&snap.capture_and_input.touch_input_mode) {
            self.touch_input_mode = mode;
        }
        if let Some(mode) =
            MultiFingerGestureMode::from_host_id(&snap.capture_and_input.multi_finger_gesture_mode)
        {
            self.multi_finger_gesture_mode = mode;
        }
        if snap.capture_and_input.pointer_speed_gain > 0.0 {
            self.pointer_speed_gain = snap.capture_and_input.pointer_speed_gain;
        }
        self.hardware_hdr10_supported = snap.capture_and_input.hardware_hdr10_supported;

        self.screen_permission = snap.permissions_and_drivers.screen_permission;
        self.input_permission = snap.permissions_and_drivers.input_permission;
        if self.host_platform == "windows" {
            self.windows_drivers
                .clone_from(&snap.permissions_and_drivers);
        }

        if is_real {
            self.audio_mute_host = snap.audio_mic.audio_mute_host;
            self.audio_active = snap.audio_mic.audio_active;
            self.virtual_mic_installed = snap.audio_mic.virtual_mic_installed;
            self.virtual_mic_busy = snap.audio_mic.virtual_mic_busy;
            self.auto_switch_mic = snap.audio_mic.auto_switch_default_input_for_virtual_mic;
            self.usb_net_installed = snap.usb_net.installed;
            self.usb_net_enabled = snap.usb_net.enabled;
            self.usb_net_config_persisted = snap.usb_net.config_persisted;
            self.usb_net_config_persist_error = snap.usb_net.config_persist_error.clone();
            if let Some(mode) = UsbNetRoutingMode::from_host_id(&snap.usb_net.routing_mode) {
                self.usb_net_routing_mode = mode;
            }
        }

        self.lan_enabled = snap.lan.enabled;
        self.lan_running = snap.lan.running;
        if snap.lan.tcp_port > 0 {
            self.lan_tcp_port = snap.lan.tcp_port;
        }
        if is_real {
            // Never retain placeholder mock IP/PIN once a real snapshot has been delivered.
            self.lan_local_ip = snap.lan.local_ip.clone();
            self.lan_local_ips = snap.lan.local_ips.clone();
            self.lan_pin = snap.lan.pin.clone();
            self.lan_qr_remaining_s = snap.lan.qr_remaining_seconds;
            self.lan_qr_uri = snap.lan.qr_uri.clone();
            self.lan_bonjour_status = if snap.lan.mdns_status.is_empty() {
                "未发布".to_string()
            } else {
                snap.lan.mdns_status.clone()
            };
        } else {
            copy_nonempty!(
                self.lan_local_ip, snap.lan.local_ip;
                self.lan_local_ips, snap.lan.local_ips;
                self.lan_pin, snap.lan.pin;
                self.lan_qr_uri, snap.lan.qr_uri;
                self.lan_bonjour_status, snap.lan.mdns_status;
            );
            if snap.lan.qr_remaining_seconds > 0 {
                self.lan_qr_remaining_s = snap.lan.qr_remaining_seconds;
            }
        }
        self.lan_trusted_count = snap.lan.trusted_count;
        self.lan_firewall_hint.clone_from(&snap.lan.firewall_hint);
        self.lan_firewall_public_missing = snap.lan.firewall_public_missing;
        self.lan_firewall_fixing = snap.lan.firewall_fixing;
        self.lan_firewall_fix_message
            .clone_from(&snap.lan.firewall_fix_message);

        copy_nonempty!(self.app_version, snap.update.current_version);
        self.auto_check_updates = snap.update.auto_check_updates;
        self.update_phase = snap.update.phase;
        self.host_restart_requested = snap.status.needs_restart || snap.update.restart_requested;
        self.update_available_version = snap.update.available_version.clone();
        self.update_skipped = snap.update.is_skipped;
        self.update_skipped_version
            .clone_from(&snap.update.skipped_version);
        copy_nonempty!(
            self.update_status_text, snap.update.status_text;
            self.diagnostic_text, snap.diagnostic_text;
            self.recent_logs, snap.recent_logs;
        );

        self.host_battery_percent = snap.power_thermal.battery_percent;
        self.host_is_charging = snap.power_thermal.is_charging;
        if !snap.power_thermal.thermal_pressure.trim().is_empty() {
            self.host_thermal_pressure = snap.power_thermal.thermal_pressure.trim().to_ascii_lowercase();
        }

        // Re-evaluate capability matrices and ingest real staged perf counters.
        if is_real {
            let device_ids: Vec<String> = self.devices.iter().map(|d| d.id.clone()).collect();
            for dev_id in device_ids {
                self.evaluate_capabilities_for_device(&dev_id);
            }
            self.push_real_staged_perf_from_snapshot(snap);
        }
    }

    pub fn actionable_update_version(&self) -> Option<&str> {
        if self.update_phase == UpdatePhase::Available && !self.update_skipped {
            self.update_available_version
                .as_deref()
                .filter(|version| !version.is_empty())
        } else {
            None
        }
    }

    /// Opens Settings while remembering the exact non-Settings origin so returning lands back
    /// where the user came from (PRD v2.5.0 Section 6.5 / T22 / U06).
    pub fn open_settings_from_origin(
        &mut self,
        section: Option<SettingsSection>,
        focused_item_id: Option<&str>,
    ) {
        if self.nav_mode != NavMode::Settings {
            self.settings_return_origin = Some(self.nav_mode);
        }
        self.nav_mode = NavMode::Settings;
        if let Some(sec) = section {
            self.settings_section = sec;
        }
        if let Some(item_id) = focused_item_id {
            self.focused_setting_item_id = Some(item_id.to_string());
        } else if section.is_some() {
            self.focused_setting_item_id = None;
        }
    }

    /// Resolves a legacy settings deep link into the 6 canonical groups + item ID and opens it.
    pub fn open_legacy_settings_target(&mut self, legacy_key: &str) -> (SettingsSection, &'static str) {
        let (section, item_id) = crate::settings::resolve_legacy_settings_target(legacy_key);
        self.open_settings_from_origin(Some(section), Some(item_id));
        (section, item_id)
    }

    /// Exits Settings back to the exact origin recorded by `open_settings_from_origin`.
    pub fn return_from_settings(&mut self) -> NavMode {
        let origin = self
            .settings_return_origin
            .take()
            .filter(|m| *m != NavMode::Settings)
            .unwrap_or(NavMode::Devices);
        self.nav_mode = origin;
        self.focused_setting_item_id = None;
        origin
    }

    /// Returns `true` when the user is actively viewing Settings -> System & Diagnostics.
    pub fn is_viewing_diagnostics(&self) -> bool {
        self.nav_mode == NavMode::Settings
            && self.settings_section == SettingsSection::SystemDiagnostics
    }

    /// Identifies the highest-priority open transient overlay that `Escape` should dismiss.
    pub fn active_overlay(&self) -> OverlayDismissed {
        if self.context_menu_device_id.is_some() {
            OverlayDismissed::ContextMenu
        } else if self.renaming_device_id.is_some() {
            OverlayDismissed::InlineRename
        } else if self.host_platform == "windows" && self.windows_drivers.uipi_prompt_visible {
            OverlayDismissed::UipiPrompt
        } else if self.nav_mode == NavMode::Settings && !self.settings_search_query.is_empty() {
            OverlayDismissed::SettingsSearch
        } else if self.nav_mode == NavMode::Settings && self.focused_setting_item_id.is_some() {
            OverlayDismissed::FocusedSettingItem
        } else if self.is_viewing_diagnostics()
            && (self.redacted_report_preview.is_some() || self.redacted_report_bundle.is_some())
        {
            OverlayDismissed::RedactedReportPreview
        } else if self.toast_message.is_some() {
            OverlayDismissed::Toast
        } else {
            OverlayDismissed::None
        }
    }

    /// Dismisses only the top-priority open overlay without changing `nav_mode` or `settings_section`.
    pub fn dismiss_top_overlay(&mut self) -> OverlayDismissed {
        let target = self.active_overlay();
        match target {
            OverlayDismissed::ContextMenu => {
                self.context_menu_device_id = None;
            }
            OverlayDismissed::InlineRename => {
                self.renaming_device_id = None;
                self.rename_draft.clear();
            }
            OverlayDismissed::UipiPrompt => {
                self.windows_drivers.uipi_prompt_visible = false;
            }
            OverlayDismissed::SettingsSearch => {
                self.settings_search_query.clear();
            }
            OverlayDismissed::FocusedSettingItem => {
                self.focused_setting_item_id = None;
            }
            OverlayDismissed::RedactedReportPreview => {
                self.redacted_report_preview = None;
                self.redacted_report_bundle = None;
            }
            OverlayDismissed::Toast => {
                self.toast_message = None;
            }
            OverlayDismissed::None => {}
        }
        target
    }

    /// Handles an `Escape` key press by dismissing the top-priority open overlay.
    pub fn handle_escape(&mut self) -> OverlayDismissed {
        self.dismiss_top_overlay()
    }

    /// Cancels an active inline device rename and clears its draft text.
    pub fn cancel_rename(&mut self) -> bool {
        let had = self.renaming_device_id.take().is_some();
        self.rename_draft.clear();
        had
    }

    pub fn is_dark(&self) -> bool {
        self.appearance_mode.resolve_dark(self.system_is_dark)
    }

    pub fn active_accent_hex(&self) -> &str {
        if self.accent_preset == AccentPreset::Custom {
            if HexColor::normalize(&self.custom_accent_hex).is_some() {
                return &self.custom_accent_hex;
            }
            return AccentPreset::Amber.hex();
        }
        self.accent_preset.hex()
    }

    pub fn set_custom_accent_hex(&mut self, raw: &str) -> bool {
        let Some(norm) = HexColor::normalize(raw) else {
            return false;
        };
        self.custom_accent_hex = norm.clone();
        self.custom_hex_draft = norm;
        self.accent_preset = AccentPreset::Custom;
        self.sync_config_fields();
        true
    }

    pub fn sync_config_fields(&mut self) {
        self.config.appearance = self.appearance_mode;
        self.config.accent_preset = self.accent_preset;
        self.config.custom_accent_hex = self.custom_accent_hex.clone();
        self.config.reduced_motion = self.reduced_motion;
        self.config.sidebar_collapsed = self.sidebar_collapsed;
        self.config.floating_panel.enabled = self.floating_panel_open;
        self.config.floating_panel.mini_mode = self.perf_mini_mode;
        self.config.floating_panel.pinned = self.perf_pinned;
        self.config.floating_panel.details_expanded = self.perf_details_expanded;
        self.config.preferences.performance_preset = self.performance_preset;
        self.config.preferences.low_battery_auto_saver_consent = self.low_battery_auto_saver_consent;
        self.config.preferences.idle_fps_mode = self.idle_fps_policy.config_mode();
        for pd in &mut self.config.paired_devices {
            pd.preferred_priority_tier = self.device_priorities.get(&pd.id).copied();
            pd.preferred_performance_preset = self.device_preset_overrides.get(&pd.id).copied();
        }
    }

    pub fn perf_panel_size(&self) -> (f32, f32) {
        perf_panel_size(self.perf_mini_mode, self.perf_details_expanded)
    }

    fn devices_with_lifecycle(&self, lifecycle: DeviceLifecycle) -> Vec<&DeviceCard> {
        self.devices
            .iter()
            .filter(|d| d.lifecycle == lifecycle)
            .collect()
    }

    pub fn online_devices(&self) -> Vec<&DeviceCard> {
        self.devices_with_lifecycle(DeviceLifecycle::Online)
    }

    pub fn pending_devices(&self) -> Vec<&DeviceCard> {
        self.devices_with_lifecycle(DeviceLifecycle::Pending)
    }

    pub fn offline_devices(&self) -> Vec<&DeviceCard> {
        self.devices_with_lifecycle(DeviceLifecycle::Offline)
    }

    /// Resolves the currently selected device strictly from `selected_device_id`
    /// (or `selected_display_id` matched against `device.display_id`).
    /// NEVER redirects to the first online device or highest-FPS device.
    pub fn selected_device(&self) -> Option<&DeviceCard> {
        if let Some(id) = self.selected_device_id.as_deref() {
            return self.devices.iter().find(|d| d.id == id);
        }
        if let Some(display_id) = self.selected_display_id {
            return self
                .devices
                .iter()
                .find(|d| d.display_id == Some(display_id));
        }
        None
    }

    /// Resolves the performance monitor target strictly from `perf_device_id`
    /// (or `perf_device_index` only when no explicit target is pinned).
    /// NEVER silently jumps away from a 0-FPS online device to another streaming device.
    pub fn active_perf_device(&self) -> Option<&DeviceCard> {
        if let Some(perf_id) = self.perf_device_id.as_deref() {
            return self
                .devices
                .iter()
                .find(|d| d.id == perf_id && d.lifecycle == DeviceLifecycle::Online);
        }
        let online = self.online_devices();
        if online.is_empty() {
            return None;
        }
        Some(online[self.perf_device_index % online.len()])
    }

    pub fn set_perf_device(&mut self, device_id: Option<&str>) {
        let next_id = device_id.map(str::to_string);
        if self.perf_device_id != next_id {
            self.perf_device_id = next_id;
            self.perf_session_gen = self.perf_device_id.as_deref().and_then(|id| {
                self.devices
                    .iter()
                    .find(|d| d.id == id && d.lifecycle == DeviceLifecycle::Online)
                    .map(|d| d.session_gen)
            });
            self.perf_buffer.clear();
        }
    }

    pub fn cycle_perf_device(&mut self) -> Option<String> {
        let online: Vec<(String, u64)> = self
            .online_devices()
            .into_iter()
            .map(|d| (d.id.clone(), d.session_gen))
            .collect();
        if online.is_empty() {
            self.perf_device_id = None;
            self.perf_session_gen = None;
            self.perf_buffer.clear();
            return None;
        }
        let cur_idx = self
            .perf_device_id
            .as_deref()
            .and_then(|pid| online.iter().position(|(id, _)| id == pid))
            .unwrap_or_else(|| self.perf_device_index % online.len());
        let next_idx = (cur_idx + 1) % online.len();
        self.perf_device_index = next_idx;
        let (next_id, next_gen) = online[next_idx].clone();
        if self.perf_device_id.as_deref() != Some(next_id.as_str())
            || self.perf_session_gen != Some(next_gen)
        {
            self.perf_device_id = Some(next_id.clone());
            self.perf_session_gen = Some(next_gen);
            self.perf_buffer.clear();
        }
        Some(next_id)
    }

    /// Starts a tracked connection attempt without fabricating Online / FPS / latency.
    /// Deduplicates when a non-cancelled connect attempt is already in flight.
    pub fn begin_connect_attempt(&mut self, device_id: &str) -> Option<u64> {
        let idx = self.devices.iter().position(|d| d.id == device_id)?;
        if self.devices[idx].lifecycle == DeviceLifecycle::Online {
            return None;
        }
        if let Some(existing) = self.connection_attempts.get(device_id) {
            if !existing.cancelled && existing.pending_action == PendingAction::Connect {
                return None;
            }
        }
        let attempt_id = self.next_attempt_id;
        self.next_attempt_id = self.next_attempt_id.saturating_add(1);
        let dev_name = self.devices[idx].name.clone();
        self.connection_attempts.insert(
            device_id.to_string(),
            ConnectionAttempt::new(attempt_id, device_id, PendingAction::Connect, "正在连接..."),
        );
        let dev = &mut self.devices[idx];
        dev.in_flight_attempt_id = Some(attempt_id);
        dev.in_flight_status = Some("正在连接...".to_string());
        dev.last_seen_label = "正在连接...".to_string();
        self.toast_message = Some(format!("正在连接 {dev_name}..."));
        Some(attempt_id)
    }

    pub fn cancel_connect_attempt(&mut self, device_id: &str, attempt_id: u64) -> bool {
        let matched = self
            .connection_attempts
            .get(device_id)
            .is_some_and(|a| a.attempt_id == attempt_id && !a.cancelled);
        if !matched {
            return false;
        }
        if let Some(attempt) = self.connection_attempts.get_mut(device_id) {
            attempt.cancelled = true;
            attempt.in_flight_status = "已取消".to_string();
        }
        if let Some(dev) = self.devices.iter_mut().find(|d| d.id == device_id) {
            if dev.in_flight_attempt_id == Some(attempt_id) {
                dev.in_flight_attempt_id = None;
                dev.in_flight_status = None;
                if dev.lifecycle != DeviceLifecycle::Online {
                    dev.last_seen_label = "已取消".to_string();
                }
            }
        }
        true
    }

    pub fn record_attempt_negotiated(
        &mut self,
        device_id: &str,
        attempt_id: u64,
        session_gen: u64,
        work_mode: i32,
        video_stream_id: u64,
        surface_gen: u64,
    ) -> bool {
        let Some(attempt) = self.connection_attempts.get_mut(device_id) else {
            return false;
        };
        if attempt.attempt_id != attempt_id || attempt.cancelled {
            return false;
        }
        attempt.negotiated_session_gen = Some(session_gen);
        attempt.pending_work_mode = Some(work_mode);
        attempt.negotiated_stream_id = Some(video_stream_id);
        attempt.expected_surface_gen = Some(surface_gen);
        attempt.in_flight_status = "等待设备确认...".to_string();
        if let Some(dev) = self.devices.iter_mut().find(|d| d.id == device_id) {
            dev.in_flight_status = Some("等待设备确认...".to_string());
            dev.pending_work_mode = Some(work_mode);
            dev.ready = false;
        }
        true
    }

    pub fn update_attempt_surface_gen(
        &mut self,
        device_id: &str,
        attempt_id: u64,
        session_gen: u64,
        surface_gen: u64,
    ) -> bool {
        let Some(attempt) = self.connection_attempts.get_mut(device_id) else {
            return false;
        };
        if attempt.attempt_id != attempt_id
            || attempt.cancelled
            || attempt.negotiated_session_gen != Some(session_gen)
        {
            return false;
        }
        attempt.expected_surface_gen = Some(surface_gen);
        if let Some(dev) = self.devices.iter_mut().find(|d| d.id == device_id) {
            dev.ready = false;
        }
        true
    }

    /// Accepts a connect/ready receipt ONLY if attempt_id, session_gen, stream_id, and surface_gen
    /// all match the current non-cancelled attempt. Stale/duplicate receipts are rejected.
    pub fn accept_connect_receipt(
        &mut self,
        device_id: &str,
        attempt_id: u64,
        session_gen: u64,
        work_mode: i32,
        video_stream_id: u64,
        surface_gen: u64,
    ) -> bool {
        let Some(attempt) = self.connection_attempts.get(device_id) else {
            return false;
        };
        if attempt.attempt_id != attempt_id
            || attempt.cancelled
            || attempt.pending_action != PendingAction::Connect
        {
            return false;
        }
        if let Some(expected_gen) = attempt.negotiated_session_gen {
            if expected_gen != session_gen {
                return false;
            }
        }
        if let Some(expected_stream) = attempt.negotiated_stream_id {
            if expected_stream != video_stream_id {
                return false;
            }
        }
        if let Some(expected_surface) = attempt.expected_surface_gen {
            if expected_surface != surface_gen {
                return false;
            }
        }
        if let Some(expected_mode) = attempt.pending_work_mode {
            if expected_mode != work_mode {
                return false;
            }
        }

        let Some(dev) = self.devices.iter_mut().find(|d| d.id == device_id) else {
            return false;
        };
        if dev.lifecycle == DeviceLifecycle::Online
            && dev.session_gen == session_gen
            && dev.work_mode == work_mode
            && dev.video_stream_id == video_stream_id
            && dev.surface_gen == surface_gen
            && dev.ready
        {
            return false;
        }
        dev.lifecycle = DeviceLifecycle::Online;
        dev.session_gen = session_gen;
        dev.work_mode = work_mode;
        dev.last_confirmed_work_mode = work_mode;
        dev.pending_work_mode = None;
        dev.video_stream_id = video_stream_id;
        dev.surface_gen = surface_gen;
        dev.ready = true;
        dev.in_flight_attempt_id = None;
        dev.in_flight_status = None;
        dev.last_seen_label = "在线".to_string();
        let dev_name = dev.name.clone();
        self.connection_attempts.remove(device_id);
        self.toast_message = Some(format!("{dev_name} 已就绪"));
        true
    }

    pub fn begin_disconnect_attempt(&mut self, device_id: &str) -> bool {
        let Some(idx) = self.devices.iter().position(|d| d.id == device_id) else {
            return false;
        };
        if let Some(existing) = self.connection_attempts.get(device_id) {
            if !existing.cancelled && existing.pending_action == PendingAction::Disconnect {
                return false;
            }
        }
        let attempt_id = self.next_attempt_id;
        self.next_attempt_id = self.next_attempt_id.saturating_add(1);
        let dev_name = self.devices[idx].name.clone();
        let sess_gen = self.devices[idx].session_gen;
        self.connection_attempts.insert(
            device_id.to_string(),
            ConnectionAttempt {
                negotiated_session_gen: Some(sess_gen),
                ..ConnectionAttempt::new(attempt_id, device_id, PendingAction::Disconnect, "正在断开...")
            },
        );
        let dev = &mut self.devices[idx];
        dev.in_flight_attempt_id = Some(attempt_id);
        dev.in_flight_status = Some("正在断开...".to_string());
        self.toast_message = Some(format!("正在断开 {dev_name}..."));
        true
    }

    pub fn begin_mode_switch(&mut self, device_id: &str, target_mode: i32) -> bool {
        let Some(idx) = self.devices.iter().position(|d| d.id == device_id) else {
            return false;
        };
        if let Some(existing) = self.connection_attempts.get(device_id) {
            if !existing.cancelled && existing.pending_work_mode == Some(target_mode) {
                return false;
            }
        }
        let attempt_id = self.next_attempt_id;
        self.next_attempt_id = self.next_attempt_id.saturating_add(1);
        let dev_name = self.devices[idx].name.clone();
        let sess_gen = self.devices[idx].session_gen;
        self.connection_attempts.insert(
            device_id.to_string(),
            ConnectionAttempt {
                pending_work_mode: Some(target_mode),
                negotiated_session_gen: Some(sess_gen),
                ..ConnectionAttempt::new(
                    attempt_id,
                    device_id,
                    PendingAction::SwitchWorkMode(target_mode),
                    "正在切换模式...",
                )
            },
        );
        let dev = &mut self.devices[idx];
        dev.pending_work_mode = Some(target_mode);
        dev.in_flight_attempt_id = Some(attempt_id);
        dev.in_flight_status = Some("正在切换模式...".to_string());
        self.toast_message = Some(format!("正在切换 {dev_name} 的工作模式..."));
        true
    }

    pub fn reject_mode_switch(&mut self, device_id: &str, reason: &str) {
        self.connection_attempts.remove(device_id);
        if let Some(dev) = self.devices.iter_mut().find(|d| d.id == device_id) {
            dev.pending_work_mode = None;
            dev.work_mode = dev.last_confirmed_work_mode;
            dev.in_flight_attempt_id = None;
            dev.in_flight_status = None;
            let name = dev.name.clone();
            self.toast_message = Some(if reason.trim().is_empty() {
                format!("{name} 切换模式失败，已恢复原模式")
            } else {
                format!("{name} 切换模式失败：{reason}")
            });
        }
    }

    pub fn connect_device(&mut self, id: &str) {
        let _ = self.begin_connect_attempt(id);
    }

    pub fn disconnect_device(&mut self, id: &str) {
        let _ = self.begin_disconnect_attempt(id);
    }

    pub fn rename_device(&mut self, id: &str, new_name: &str) {
        let trimmed = new_name.trim();
        if trimmed.is_empty() {
            return;
        }
        if let Some(dev) = self.devices.iter_mut().find(|d| d.id == id) {
            dev.name = trimmed.to_string();
            self.toast_message = Some(format!("已重命名为「{trimmed}」"));
        }
    }

    pub fn remove_device(&mut self, id: &str) {
        self.on_device_disconnected_cleanup(id);
        self.devices.retain(|d| d.id != id);
        self.connection_attempts.remove(id);
        self.device_capabilities.remove(id);
        self.device_readiness.remove(id);
    }

    /// Evaluates the full 13-feature capability matrix for `device_id` from real
    /// `AppState`, `DeviceCard`, and `InputShareAuthorizationStore` facts, caching
    /// the result in `self.device_capabilities`.
    ///
    /// Honestly reports `AoaHidProbeState::NotChecked` unless the snapshot explicitly
    /// reported verified H0–H4 evidence via `aoa_hid_verified`.
    pub fn evaluate_capabilities_for_device(&mut self, device_id: &str) -> Option<CapabilityMatrix> {
        let device = self.devices.iter().find(|d| d.id == device_id)?;
        let host_os = match self.host_platform.trim().to_ascii_lowercase().as_str() {
            "macos" => HostOs::MacOs,
            "windows" => HostOs::Windows,
            _ => HostOs::Unknown,
        };
        let client_platform = match device.platform {
            ClientPlatform::Android => CoreClientPlatform::Android,
            ClientPlatform::HarmonyOS => CoreClientPlatform::HarmonyOs,
            _ => CoreClientPlatform::Unknown,
        };
        let active_transport = if device.lifecycle != DeviceLifecycle::Online {
            CoreTransportKind::None
        } else {
            match device.transport {
                DeviceTransport::UsbAoa => CoreTransportKind::UsbAoa,
                DeviceTransport::UsbNet => CoreTransportKind::UsbNet,
                DeviceTransport::LanWifi => CoreTransportKind::LanWifi,
            }
        };
        let available_transports = device
            .available_transports
            .iter()
            .filter_map(|opt| match opt.kind.trim().to_ascii_lowercase().as_str() {
                "usb_aoa" => Some(CoreTransportKind::UsbAoa),
                "usb_ip" | "usb_net" | "rndis" => Some(CoreTransportKind::UsbNet),
                "lan" | "wifi" => Some(CoreTransportKind::LanWifi),
                _ => None,
            })
            .collect();
        let aoa_hid_probe_state = if device.aoa_hid_verified {
            AoaHidProbeState::VerifiedH0ToH4
        } else {
            AoaHidProbeState::NotChecked
        };
        let paired = self.config.paired_devices.iter().find(|p| p.id == device.id);
        let (identity_strength, trusted_fp) = match paired {
            Some(pd) => (
                classify_device_identity(
                    &device.id,
                    &pd.serial,
                    pd.trusted_fingerprint.as_deref(),
                ),
                pd.trusted_fingerprint.as_deref(),
            ),
            None => (classify_device_identity(&device.id, "", None), None),
        };
        let input_share_consent_granted = self
            .input_share_auth
            .is_authorized(&device.id, device.session_gen, identity_strength, trusted_fp)
            .is_some();
        let winusb_ready = host_os == HostOs::Windows
            && !self.windows_drivers.winusb_binding
            && self.windows_drivers.driver_hint.is_empty();
        let checked_epoch_ms = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .map(|d| d.as_millis() as u64)
            .unwrap_or(0);

        let input = CapabilityProbeInput {
            host_os,
            screen_permission: self.screen_permission,
            input_permission: self.input_permission,
            vdd_installed: self.windows_drivers.vdd_installed,
            winusb_ready,
            hardware_hdr10_supported: self.hardware_hdr10_supported,
            virtual_mic_installed: self.virtual_mic_installed,
            aoa_hid_probe_state,
            input_share_hotkey_available: false,
            client_platform,
            is_phone_form_factor: false,
            peer_protocol_caps: device.peer_protocol_caps,
            peer_is_legacy: device.peer_is_legacy,
            client_hdr10_supported: false,
            client_stylus_supported: false,
            client_mic_permission: false,
            active_transport,
            available_transports,
            input_share_consent_granted,
            natural_edge_crossing_verified: false,
            checked_epoch_ms,
        };
        let matrix = evaluate_device_capabilities(&input);
        self.device_capabilities
            .insert(device_id.to_string(), matrix.clone());
        Some(matrix)
    }

    pub fn capability_of(
        &self,
        device_id: &str,
        feature: FeatureKind,
    ) -> Option<&CapabilityAssessment> {
        self.device_capabilities
            .get(device_id)
            .and_then(|matrix| matrix.get(feature))
    }

    pub fn readiness_of(&self, device_id: &str) -> Option<&DeviceReadinessTracker> {
        self.device_readiness.get(device_id)
    }

    /// Routes a readiness receipt strictly to `device_id`'s tracker and updates
    /// `DeviceCard.ready` / `last_seen_label` ONLY for matching device and generation.
    pub fn on_readiness_receipt(
        &mut self,
        device_id: &str,
        receipt: ReadinessReceipt,
    ) -> ReceiptOutcome {
        let (outcome, phase, detail, tracker_session_gen, tracker_surface_gen, tracker_stream_id, is_video) = {
            let Some(tracker) = self.device_readiness.get_mut(device_id) else {
                return ReceiptOutcome::IgnoredStale;
            };
            let outcome = tracker.apply_receipt(receipt);
            let is_video = tracker.work_mode().is_some_and(|m| m.is_video_mode());
            (
                outcome,
                tracker.phase(),
                tracker.status_detail().to_string(),
                tracker.session_gen(),
                tracker.surface_gen(),
                tracker.video_stream_id(),
                is_video,
            )
        };
        if outcome == ReceiptOutcome::Applied {
            if let Some(dev) = self.devices.iter_mut().find(|d| d.id == device_id) {
                let gen_matches = dev.session_gen == tracker_session_gen
                    && (!is_video
                        || ((dev.surface_gen == 0 || dev.surface_gen == tracker_surface_gen)
                            && (dev.video_stream_id == 0
                                || dev.video_stream_id == tracker_stream_id)));
                if gen_matches {
                    dev.ready = phase == ConnectionPhase::Ready;
                    dev.last_seen_label = detail;
                }
            }
        }
        outcome
    }

    /// Cleans up focus, once-only session auth, readiness tracker, selection, and
    /// perf monitor target when `device_id` disconnects—without hijacking another device.
    pub fn on_device_disconnected_cleanup(
        &mut self,
        device_id: &str,
    ) -> Vec<FocusTransitionEffect> {
        let focus_effects = self.input_focus.on_device_disconnected(device_id);

        if let Some(dev_gen) = self
            .devices
            .iter()
            .find(|d| d.id == device_id)
            .map(|d| d.session_gen)
            .filter(|&g| g > 0)
        {
            self.input_share_auth.end_session(device_id, dev_gen);
        }
        if let Some(tracker) = self.device_readiness.get_mut(device_id) {
            let tracker_gen = tracker.session_gen();
            if tracker_gen > 0 {
                self.input_share_auth.end_session(device_id, tracker_gen);
            }
            tracker.on_disconnected("已断开");
        }

        if self.selected_device_id.as_deref() == Some(device_id) {
            self.selected_device_id = None;
            self.local_host_selected = true;
        }
        if self.context_menu_device_id.as_deref() == Some(device_id) {
            self.context_menu_device_id = None;
        }
        if self.perf_device_id.as_deref() == Some(device_id) {
            self.perf_device_id = None;
            self.perf_session_gen = None;
            self.perf_buffer.clear();
        }
        focus_effects
    }

    // -----------------------------------------------------------------------
    // v2.5.0 Wired Engines (perf_policy, multi_device_scheduler, recovery,
    // transport, preferences, report)
    // -----------------------------------------------------------------------

    pub fn thermal_pressure(&self) -> ThermalPressure {
        match self.host_thermal_pressure.trim().to_ascii_lowercase().as_str() {
            "nominal" => ThermalPressure::Nominal,
            "fair" => ThermalPressure::Fair,
            "serious" => ThermalPressure::Serious,
            "critical" => ThermalPressure::Critical,
            _ => ThermalPressure::Unknown,
        }
    }

    pub fn set_global_performance_preset(&mut self, preset: PerformancePreferencePreset) {
        self.performance_preset = preset;
        self.sync_config_fields();
    }

    pub fn set_low_battery_auto_saver_consent(&mut self, consent: bool) {
        self.low_battery_auto_saver_consent = consent;
        self.sync_config_fields();
    }

    pub fn set_device_priority_tier(&mut self, device_id: &str, tier: DevicePriorityTier) {
        self.device_priorities.insert(device_id.to_string(), tier);
        self.ensure_paired_device_entry(device_id);
        self.sync_config_fields();
    }

    pub fn device_priority_tier(&self, device_id: &str) -> DevicePriorityTier {
        self.device_priorities
            .get(device_id)
            .copied()
            .or_else(|| {
                self.config
                    .paired_devices
                    .iter()
                    .find(|p| p.id == device_id)
                    .and_then(|p| p.preferred_priority_tier)
            })
            .unwrap_or(DevicePriorityTier::Auto)
    }

    pub fn set_device_performance_preset(
        &mut self,
        device_id: &str,
        preset: Option<PerformancePreferencePreset>,
    ) {
        match preset {
            Some(p) => {
                self.device_preset_overrides.insert(device_id.to_string(), p);
                self.ensure_paired_device_entry(device_id);
            }
            None => {
                self.device_preset_overrides.remove(device_id);
            }
        }
        self.sync_config_fields();
    }

    /// Resolves effective performance preset for `device_id` via `PreferenceResolver`.
    pub fn resolve_device_performance_preset(
        &self,
        device_id: &str,
    ) -> ResolvedPreference<PerformancePreferencePreset> {
        let paired = self.config.paired_devices.iter().find(|p| p.id == device_id);
        let runtime_override = self.device_preset_overrides.get(device_id).copied();
        let device_val = runtime_override.or_else(|| paired.and_then(|p| p.preferred_performance_preset));
        PreferenceResolver::resolve(
            None,
            device_val,
            Some(self.performance_preset),
            PerformancePreferencePreset::SmartBalanced,
            crate::preferences::DevicePreferenceField::PreferredPerformancePreset.apply_timing(),
            None,
        )
    }

    fn ensure_paired_device_entry(&mut self, device_id: &str) {
        if self.config.paired_devices.iter().any(|p| p.id == device_id) {
            return;
        }
        let Some(dev) = self.devices.iter().find(|d| d.id == device_id) else {
            return;
        };
        self.config
            .paired_devices
            .push(crate::config::PairedDeviceV2 {
                id: dev.id.clone(),
                default_name: dev.name.clone(),
                allowed: dev.allowed,
                platform: Some(dev.platform.label().to_string()),
                last_resolution: (!dev.resolution.is_empty()).then(|| dev.resolution.clone()),
                preferred_position: dev.preferred_position.map(|p| p.host_id().to_string()),
                manual_connect_only: dev.manual_connect_only,
                source: "desktop_gpui".to_string(),
                preferred_transport: Some(dev.transport_kind.clone()),
                preferred_audio_enabled: Some(dev.audio_enabled),
                preferred_performance_preset: self.device_preset_overrides.get(device_id).copied(),
                preferred_priority_tier: self.device_priorities.get(device_id).copied(),
                preferred_work_mode: Some(dev.work_mode),
                last_successful_work_mode: Some(dev.last_confirmed_work_mode),
                ..Default::default()
            });
    }

    /// Computes fair multi-device resource allocations using `MultiDeviceResourceAllocator`.
    pub fn compute_multi_device_allocations(&self) -> Vec<DeviceAllocation> {
        let online = self.online_devices();
        if online.is_empty() {
            return Vec::new();
        }
        let now_ms = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .map(|d| d.as_millis() as u64)
            .unwrap_or(0);
        let envelope = HostResourceEnvelope {
            total_encoder_bitrate_mbps: match self.performance_preset {
                PerformancePreferencePreset::PowerSaver => 30.0,
                PerformancePreferencePreset::LowLatency => 60.0,
                PerformancePreferencePreset::TextOffice => 65.0,
                PerformancePreferencePreset::HighQuality => 120.0,
                PerformancePreferencePreset::SmartBalanced
                | PerformancePreferencePreset::Custom => 80.0,
            },
            total_encoder_fps_units: (online.len().max(1) as f32) * 60.0,
            host_thermal_pressure: self.thermal_pressure(),
        };
        let sessions: Vec<ScheduledSessionInput> = online
            .iter()
            .map(|d| {
                let work_mode = WorkMode::from_wire(d.work_mode.max(0) as u8)
                    .unwrap_or(WorkMode::ExtendedDisplay);
                let transport_kind = match d.transport {
                    DeviceTransport::UsbNet => CoreTransportKind::UsbNet,
                    DeviceTransport::UsbAoa => CoreTransportKind::UsbAoa,
                    DeviceTransport::LanWifi => CoreTransportKind::LanWifi,
                };
                let priority = match self.device_priority_tier(&d.id) {
                    DevicePriorityTier::Auto => DevicePriority::Auto,
                    DevicePriorityTier::Prioritized => DevicePriority::Prioritized,
                    DevicePriorityTier::Background => DevicePriority::Background,
                };
                let link_max_bitrate_mbps = match d.transport {
                    DeviceTransport::UsbNet => 80.0,
                    DeviceTransport::UsbAoa => 45.0,
                    DeviceTransport::LanWifi => 35.0,
                };
                let link_healthy = d.signal_bars >= 2 || !d.transport.is_lan();
                let is_static_idle = self
                    .perf_device_id
                    .as_deref()
                    .is_some_and(|pid| pid == d.id)
                    && self
                        .perf_buffer
                        .latest()
                        .is_some_and(|s| s.is_idle_paced);
                ScheduledSessionInput {
                    device_id: d.id.clone(),
                    work_mode,
                    transport_kind,
                    priority,
                    recent_interaction_score: if self.selected_device_id.as_deref()
                        == Some(d.id.as_str())
                    {
                        0.8
                    } else {
                        0.2
                    },
                    screen_activity_score: if is_static_idle { 0.0 } else { 0.7 },
                    link_healthy,
                    link_max_bitrate_mbps,
                    user_bitrate_cap_mbps: None,
                    requested_fps: 60,
                    is_static_idle,
                }
            })
            .collect();
        let mut allocator = MultiDeviceResourceAllocator::new();
        allocator.allocate(&envelope, &sessions, now_ms)
    }

    /// Generates and caches a strictly redacted diagnostic preview bundle (never uploads).
    pub fn generate_redacted_report_preview(&mut self) {
        let now_s = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .map(|d| d.as_secs())
            .unwrap_or(0);
        let time_label = format!("UTC epoch {now_s}");
        let target_id = self
            .selected_device()
            .or_else(|| self.active_perf_device())
            .or_else(|| self.devices.first())
            .map(|d| d.id.clone());

        let input = target_id
            .as_deref()
            .and_then(|id| {
                build_report_input_from_app_state(
                    self,
                    id,
                    true,
                    "recent-session",
                    "UTC",
                )
            })
            .unwrap_or_else(|| RedactedReportInput {
                time_range_local: "recent-session".to_string(),
                timezone_offset: "UTC".to_string(),
                app_version: self.app_version.clone(),
                os_major: self.host_platform.clone(),
                ..Default::default()
            });
        let _ = time_label;
        let bundle = build_redacted_report(&input);
        self.redacted_report_preview = Some(bundle.readable_text.clone());
        self.redacted_report_bundle = Some(bundle);
    }

    /// Builds the full clipboard diagnostic report combining GPUI state, native backend
    /// `diagnostic_text`, and `recent_logs` (without duplicating logs already embedded).
    ///
    /// Note: This is strictly for explicit user-initiated full diagnostic copying; it is
    /// never used by the redacted report exporter in `report.rs`.
    pub fn build_full_diagnostic_text(&self) -> String {
        use std::fmt::Write as _;

        let active = self.selected_device().filter(|d| d.is_online());
        let stability = self.perf_buffer.evaluate_stability(active.is_some());
        let summary = self.perf_buffer.summary();
        let mut out = String::new();

        if summary.has_samples {
            let rtt_part = summary
                .latest_rtt_ms_opt
                .map(|v| format!("{v:.1}ms"))
                .unwrap_or_else(|| "—".to_string());
            let _ = writeln!(
                out,
                "DeskMate v{} | platform={} | stability={} | fps={:.1} | rtt={} | bitrate={:.1}Mbps",
                self.app_version,
                self.host_platform,
                stability.label(),
                summary.latest_fps,
                rtt_part,
                summary.latest_bitrate_mbps
            );
        } else {
            let _ = writeln!(
                out,
                "DeskMate v{} | platform={} | stability={} | fps=暂无数据",
                self.app_version,
                self.host_platform,
                stability.label(),
            );
        }

        let _ = writeln!(
            out,
            "服务状态：running={} | has_real_snapshot={} | screen_permission={} | input_permission={} | lan_running={}",
            self.service_running,
            self.has_real_snapshot,
            self.screen_permission,
            self.input_permission,
            self.lan_running
        );

        let online_count = self
            .devices
            .iter()
            .filter(|d| d.lifecycle == DeviceLifecycle::Online)
            .count();
        let pending_count = self
            .devices
            .iter()
            .filter(|d| d.lifecycle == DeviceLifecycle::Pending)
            .count();
        let offline_count = self
            .devices
            .iter()
            .filter(|d| d.lifecycle == DeviceLifecycle::Offline)
            .count();
        let _ = writeln!(
            out,
            "GPUI 设备列表 (共 {} 台：在线 {online_count} / 待连接 {pending_count} / 离线 {offline_count})：",
            self.devices.len()
        );
        if self.devices.is_empty() {
            let _ = writeln!(out, "- (无)");
        } else {
            for d in &self.devices {
                let display_id_text = d
                    .display_id
                    .map(|id| id.to_string())
                    .unwrap_or_else(|| "none".to_string());
                let last_seen = if d.last_seen_label.is_empty() {
                    "-"
                } else {
                    d.last_seen_label.as_str()
                };
                let _ = writeln!(
                    out,
                    "- {} (id={} platform={:?} lifecycle={:?} transport={:?}/{} work_mode={} display_id={} ready={} last_seen={})",
                    d.name,
                    d.id,
                    d.platform,
                    d.lifecycle,
                    d.transport,
                    d.transport_kind,
                    d.work_mode,
                    display_id_text,
                    d.ready,
                    last_seen
                );
            }
        }

        let topo_displays = self.topology.displays();
        let _ = writeln!(out, "GPUI 拓扑节点 (共 {} 个)：", topo_displays.len());
        if topo_displays.is_empty() {
            let _ = writeln!(out, "- (无)");
        } else {
            for node in topo_displays {
                let is_ghost =
                    node.id == deskmate_desktop_core::topology::DM_TOPO_GHOST_DISPLAY_ID;
                let _ = writeln!(
                    out,
                    "- id={} name={} primary={} virtual={} deskmate_virtual={} ghost={} pos=({:.0},{:.0}) size={:.0}x{:.0} scale={:.2}",
                    node.id,
                    node.name,
                    node.is_primary,
                    node.is_virtual,
                    node.is_deskmate_virtual,
                    is_ghost,
                    node.x,
                    node.y,
                    node.width,
                    node.height,
                    node.scale
                );
            }
        }

        let diag_trimmed = self.diagnostic_text.trim();
        if !diag_trimmed.is_empty() {
            let _ = writeln!(out, "\n--- 后端诊断信息 ---");
            let _ = writeln!(out, "{diag_trimmed}");
        }

        if !self.recent_logs.is_empty() {
            let already_embedded = !diag_trimmed.is_empty()
                && self
                    .recent_logs
                    .iter()
                    .all(|line| diag_trimmed.contains(line.as_str()));
            if !already_embedded {
                let _ = writeln!(out, "\n--- 最近日志 ({} 条) ---", self.recent_logs.len());
                for line in &self.recent_logs {
                    let _ = writeln!(out, "{line}");
                }
            }
        }

        out.trim_end().to_string()
    }

    /// Atomically exports the currently previewed redacted report as both `.txt` and `.json`.
    pub fn export_current_redacted_report(&self) -> Result<std::path::PathBuf, String> {
        let dir = default_reports_dir()
            .ok_or_else(|| "无法确定本地报告保存目录".to_string())?;
        self.export_current_redacted_report_to(&dir)
    }

    /// Atomically exports the currently previewed redacted report into `dir`, creating
    /// missing parent directories first.
    pub fn export_current_redacted_report_to(
        &self,
        dir: &std::path::Path,
    ) -> Result<std::path::PathBuf, String> {
        let Some(bundle) = self.redacted_report_bundle.as_ref() else {
            return Err("请先生成并预览脱敏报告".to_string());
        };
        std::fs::create_dir_all(dir)
            .map_err(|e| format!("创建报告目录失败：{e}"))?;
        let epoch = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .map(|d| d.as_secs())
            .unwrap_or(0);
        let txt_path = dir.join(format!("deskmate-report-{epoch}.txt"));
        let json_path = dir.join(format!("deskmate-report-{epoch}.json"));
        export_report_atomic(bundle, &txt_path, ExportFormat::ReadableText)
            .map_err(|e| format!("导出文本报告失败：{e}"))?;
        export_report_atomic(bundle, &json_path, ExportFormat::StructuredJson)
            .map_err(|e| format!("导出 JSON 报告失败：{e}"))?;
        Ok(txt_path)
    }

    /// Builds a 3-tier guided fix plan from real snapshot blockers via `desktop-core::recovery`.
    pub fn active_recovery_plan(&self) -> Option<GuidedFixPlan> {
        if !self.has_real_snapshot {
            return None;
        }
        let target_mode = self
            .selected_device()
            .and_then(|d| WorkMode::from_wire(d.work_mode.max(0) as u8))
            .unwrap_or(WorkMode::ExtendedDisplay);
        let blocker = if !self.service_running {
            BlockerKind::ServiceStopped
        } else if self.host_platform == "macos" && !self.screen_permission {
            BlockerKind::MacOsScreenPermissionMissing
        } else if self.host_platform == "macos" && !self.input_permission {
            BlockerKind::MacOsInputPermissionMissing
        } else if self.host_platform == "windows" && !self.windows_drivers.vdd_installed {
            BlockerKind::WindowsVddMissing
        } else if self.host_platform == "windows" && self.lan_firewall_public_missing {
            BlockerKind::WindowsFirewallBlocked
        } else if self.host_platform == "windows"
            && !self.windows_drivers.driver_hint.is_empty()
        {
            BlockerKind::WindowsWinUsbMissing
        } else if self.host_platform == "windows" && !self.windows_drivers.usb_conflicts.is_empty() {
            BlockerKind::UsbPortOccupied
        } else if self.lan_enabled && !self.lan_running && self.lan_local_ip.is_empty() {
            BlockerKind::NoPrivateIp
        } else {
            return None;
        };
        Some(build_guided_fix_plan(
            blocker,
            RecoveryTier::Tier2GuidedUserFix,
            target_mode,
        ))
    }

    /// When a real snapshot supplies staged counters for `active_perf_device()`, constructs an
    /// honest `PerfSample` (leaving missing fields `None`) and pushes via `push_for_stream`.
    pub fn push_real_staged_perf_from_snapshot(
        &mut self,
        snap: &crate::snapshot::HostStateSnapshot,
    ) {
        let Some(active_id) = self.active_perf_device().map(|d| d.id.clone()) else {
            return;
        };
        let Some(sess) = snap
            .active_sessions
            .iter()
            .find(|s| s.device_id == active_id || format!("link-{}", s.link_id) == active_id)
        else {
            return;
        };
        let has_staged = sess.capture_new_fps.is_some()
            || sess.capture_idle_repeat_fps.is_some()
            || sess.encode_fps.is_some()
            || sess.send_fps.is_some()
            || sess.receive_fps.is_some()
            || sess.decode_fps.is_some()
            || sess.commit_fps.is_some()
            || sess.encode_ms.is_some()
            || sess.send_queue_depth.is_some()
            || sess.is_idle_paced;
        if !has_staged {
            return;
        }
        let dev_meta = self
            .devices
            .iter()
            .find(|d| d.id == active_id)
            .map(|d| (d.session_gen, d.video_stream_id, d.work_mode));
        let (session_gen, video_stream_id, work_mode) = dev_meta.unwrap_or((1, 0, sess.work_mode));
        let now_ms = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .map(|d| d.as_millis() as u64)
            .unwrap_or(0);
        let capture_fps = match (sess.capture_new_fps, sess.capture_idle_repeat_fps) {
            (Some(n), Some(r)) => Some(n + r),
            (Some(n), None) => Some(n),
            (None, Some(r)) => Some(r),
            (None, None) => None,
        };
        let rtt_opt = (sess.is_lan && sess.lan_rtt_ms > 0.0).then_some(sess.lan_rtt_ms);
        let sample = PerfSample {
            timestamp_ms: now_ms,
            fps: sess.live_fps.max(0.0),
            bitrate_mbps: sess.live_bitrate_mbps.max(0.0),
            encode_ms: sess.encode_ms.unwrap_or(0.0).max(0.0),
            rtt_ms: rtt_opt.unwrap_or(0.0),
            loss_pct: if sess.is_lan {
                sess.lan_loss_pct.max(0.0)
            } else {
                0.0
            },
            capture_new_fps: sess.capture_new_fps,
            capture_idle_repeat_fps: sess.capture_idle_repeat_fps,
            capture_fps,
            encode_fps: sess.encode_fps,
            send_fps: sess.send_fps,
            receive_fps: sess.receive_fps,
            decode_fps: sess.decode_fps,
            commit_fps: sess.commit_fps,
            present_fps: None,
            source_bitrate_mbps: (sess.live_bitrate_mbps > 0.0).then_some(sess.live_bitrate_mbps),
            send_queue_depth: sess.send_queue_depth,
            is_lan: sess.is_lan,
            is_idle_paced: sess.is_idle_paced,
            video_active: crate::work_modes::is_video_work_mode(work_mode),
            rtt_ms_opt: rtt_opt,
            ..PerfSample::default()
        };
        self.perf_buffer
            .push_for_stream(&active_id, session_gen, video_stream_id as u32, sample);
    }

    /// Computes canonical transport label & switch impact summary via `TransportSwitchTransaction`.
    pub fn plan_transport_switch_hint(
        from_kind: &str,
        to_kind: &str,
        work_mode: i32,
    ) -> (&'static str, String) {
        let parse = |raw: &str| match raw.trim().to_ascii_lowercase().as_str() {
            "usb_ip" | "usb_net" | "rndis" => CoreTransportKind::UsbNet,
            "usb_aoa" | "aoa" => CoreTransportKind::UsbAoa,
            "lan" | "wifi" | "lan_wifi" => CoreTransportKind::LanWifi,
            _ => CoreTransportKind::None,
        };
        let from = parse(from_kind);
        let to = parse(to_kind);
        let wm = WorkMode::from_wire(work_mode.max(0) as u8).unwrap_or(WorkMode::ExtendedDisplay);
        let tx = TransportSwitchTransaction::plan(from, "", to, "", wm, wm);
        (transport_label(to), tx.impact().summary.clone())
    }

    pub fn performance_preset_wire_id(preset: PerformancePreferencePreset) -> &'static str {
        preset.wire_id()
    }

    pub fn priority_tier_wire_id(tier: DevicePriorityTier) -> &'static str {
        tier.wire_id()
    }
}

fn parse_priority_tier_str(raw: &str) -> Option<DevicePriorityTier> {
    DevicePriorityTier::ALL
        .into_iter()
        .find(|tier| tier.wire_id() == raw.trim().to_ascii_lowercase())
}

fn parse_performance_preset_str(raw: &str) -> Option<PerformancePreferencePreset> {
    PerformancePreferencePreset::from_wire_id(raw)
}

fn default_reports_dir() -> Option<std::path::PathBuf> {
    #[cfg(target_os = "macos")]
    {
        let home = std::env::var_os("HOME")?;
        let base = std::path::PathBuf::from(home).join("Library/Application Support/DeskMate/reports");
        Some(base)
    }
    #[cfg(target_os = "windows")]
    {
        let appdata = std::env::var_os("APPDATA")?;
        Some(std::path::PathBuf::from(appdata).join("DeskMate").join("reports"))
    }
    #[cfg(not(any(target_os = "macos", target_os = "windows")))]
    {
        let home = std::env::var_os("HOME")?;
        Some(std::path::PathBuf::from(home).join(".local/share/deskmate/reports"))
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::snapshot::HostStateSnapshot;

    fn make_device(id: &str, lifecycle: DeviceLifecycle, work_mode: i32, fps: f32) -> DeviceCard {
        DeviceCard {
            id: id.to_string(),
            link_id: if lifecycle == DeviceLifecycle::Online {
                Some(1)
            } else {
                None
            },
            name: id.to_string(),
            platform: ClientPlatform::Android,
            lifecycle,
            work_mode,
            signal_bars: if lifecycle == DeviceLifecycle::Online {
                3
            } else {
                0
            },
            fps,
            session_gen: if lifecycle == DeviceLifecycle::Online {
                1
            } else {
                0
            },
            surface_gen: if lifecycle == DeviceLifecycle::Online {
                1
            } else {
                0
            },
            video_stream_id: if lifecycle == DeviceLifecycle::Online {
                1
            } else {
                0
            },
            last_confirmed_work_mode: work_mode,
            ready: lifecycle == DeviceLifecycle::Online,
            ..Default::default()
        }
    }

    #[test]
    fn production_app_state_starts_clean_without_fake_data() {
        let state = AppState::new(Vec::new());
        assert!(!state.is_demo_mode);
        assert!(!state.is_mock_demo_mode());
        assert!(state.devices.is_empty());
        assert!(state.lan_local_ip.is_empty());
        assert!(state.lan_local_ips.is_empty());
        assert!(state.lan_pin.is_empty());
        assert!(!state.lan_running);
        assert_eq!(state.lan_trusted_count, 0);
        assert!(state.perf_buffer.is_empty());
        assert!(state.topology.displays().is_empty());
        assert!(state.selected_device().is_none());
        assert!(state.active_perf_device().is_none());

        let demo = AppState::new_demo(Vec::new());
        assert!(demo.is_demo_mode);
        assert!(demo.is_mock_demo_mode());
        assert!(!demo.devices.is_empty());
        assert!(!demo.perf_buffer.is_empty());
    }

    #[test]
    fn begin_connect_attempt_does_not_fake_online_or_fps_and_deduplicates() {
        let mut state = AppState::new(Vec::new());
        state
            .devices
            .push(make_device("dev-b", DeviceLifecycle::Pending, 1, 0.0));

        let att = state.begin_connect_attempt("dev-b");
        assert!(att.is_some());
        // Duplicate click while connecting is ignored.
        assert!(state.begin_connect_attempt("dev-b").is_none());

        let b = state.devices.iter().find(|d| d.id == "dev-b").unwrap();
        assert_eq!(b.lifecycle, DeviceLifecycle::Pending);
        assert_eq!(b.fps, 0.0);
        assert_eq!(b.latency_ms, 0.0);
        assert_eq!(b.in_flight_status.as_deref(), Some("正在连接..."));
        assert!(!b.ready);

        // connect_device / disconnect_device must also not fake instant completion.
        state
            .devices
            .push(make_device("dev-a", DeviceLifecycle::Online, 1, 60.0));
        state.disconnect_device("dev-a");
        let a = state.devices.iter().find(|d| d.id == "dev-a").unwrap();
        assert_eq!(a.lifecycle, DeviceLifecycle::Online);
        assert_eq!(a.in_flight_status.as_deref(), Some("正在断开..."));
    }

    #[test]
    fn prd_3_2_six_step_attempt_and_surface_generation_sequence() {
        let mut state = AppState::new(Vec::new());
        state.next_attempt_id = 17;

        // Step 1: A online (extended), B pending, perf monitor watching A.
        let mut a = make_device("dev-a", DeviceLifecycle::Online, 1, 60.0);
        a.display_id = Some(100);
        let b = make_device("dev-b", DeviceLifecycle::Pending, 1, 0.0);
        state.devices = vec![a, b];
        state.set_perf_device(Some("dev-a"));
        assert_eq!(state.active_perf_device().map(|d| d.id.as_str()), Some("dev-a"));
        assert!(state.devices.iter().find(|d| d.id == "dev-a").unwrap().ready);
        assert!(!state.devices.iter().find(|d| d.id == "dev-b").unwrap().ready);

        // Step 2: Connect B -> attempt 17, then select A.
        let attempt_17 = state.begin_connect_attempt("dev-b").unwrap();
        assert_eq!(attempt_17, 17);
        state.selected_device_id = Some("dev-a".to_string());
        state.local_host_selected = false;

        assert_eq!(state.selected_device().map(|d| d.id.as_str()), Some("dev-a"));
        assert_eq!(state.active_perf_device().map(|d| d.id.as_str()), Some("dev-a"));
        let b_mid = state.devices.iter().find(|d| d.id == "dev-b").unwrap();
        assert_eq!(b_mid.lifecycle, DeviceLifecycle::Pending);
        assert_eq!(b_mid.in_flight_status.as_deref(), Some("正在连接..."));

        // Step 3: Cancel attempt 17, start attempt 18.
        assert!(state.cancel_connect_attempt("dev-b", attempt_17));
        let attempt_18 = state.begin_connect_attempt("dev-b").unwrap();
        assert_eq!(attempt_18, 18);
        assert!(!state.devices.iter().find(|d| d.id == "dev-b").unwrap().ready);

        // Step 4: Stale success receipt from attempt 17 must be rejected without mutating A or B.
        assert!(!state.accept_connect_receipt("dev-b", attempt_17, 1, 1, 10, 4));
        assert_eq!(
            state.devices.iter().find(|d| d.id == "dev-b").unwrap().lifecycle,
            DeviceLifecycle::Pending
        );
        assert_eq!(
            state.devices.iter().find(|d| d.id == "dev-a").unwrap().lifecycle,
            DeviceLifecycle::Online
        );

        // Step 5: Attempt 18 negotiates mirror (mode 3), surface rebuilds from gen 4 -> gen 5.
        assert!(state.record_attempt_negotiated("dev-b", attempt_18, 2, 3, 99, 4));
        assert!(state.update_attempt_surface_gen("dev-b", attempt_18, 2, 5));
        // Old surface gen 4 cannot confirm ready!
        assert!(!state.accept_connect_receipt("dev-b", attempt_18, 2, 3, 99, 4));
        assert!(!state.devices.iter().find(|d| d.id == "dev-b").unwrap().ready);
        // Wrong mode or stream also rejected.
        assert!(!state.accept_connect_receipt("dev-b", attempt_18, 2, 1, 99, 5));
        assert!(!state.accept_connect_receipt("dev-b", attempt_18, 2, 3, 98, 5));

        // Step 6: Matching attempt 18, session_gen 2, mode 3, stream 99, surface_gen 5 confirms B.
        assert!(state.accept_connect_receipt("dev-b", attempt_18, 2, 3, 99, 5));
        let b_done = state.devices.iter().find(|d| d.id == "dev-b").unwrap();
        assert_eq!(b_done.lifecycle, DeviceLifecycle::Online);
        assert!(b_done.ready);
        assert_eq!(b_done.work_mode, 3);
        assert_eq!(b_done.session_gen, 2);
        assert_eq!(b_done.video_stream_id, 99);
        assert_eq!(b_done.surface_gen, 5);
        assert!(b_done.in_flight_status.is_none());

        // Duplicate receipt is idempotent and does not fire again.
        state.toast_message = None;
        assert!(!state.accept_connect_receipt("dev-b", attempt_18, 2, 3, 99, 5));
        assert!(state.toast_message.is_none());

        // A remains untouched.
        let a_done = state.devices.iter().find(|d| d.id == "dev-a").unwrap();
        assert_eq!(a_done.lifecycle, DeviceLifecycle::Online);
        assert_eq!(a_done.work_mode, 1);
        assert_eq!(state.selected_device().map(|d| d.id.as_str()), Some("dev-a"));
        assert_eq!(state.active_perf_device().map(|d| d.id.as_str()), Some("dev-a"));
    }

    #[test]
    fn selected_and_perf_device_are_decoupled_and_never_hijack() {
        let mut state = AppState::new(Vec::new());
        let mut a = make_device("dev-a", DeviceLifecycle::Online, 1, 0.0); // 0 FPS online!
        a.link_id = Some(10);
        let mut b = make_device("dev-b", DeviceLifecycle::Online, 1, 60.0);
        b.link_id = Some(20);
        state.devices = vec![a, b];

        state.set_perf_device(Some("dev-a"));
        state.perf_buffer.push_synthetic();
        state.selected_device_id = Some("dev-b".to_string());
        state.local_host_selected = false;

        // Perf monitor MUST stay on 0-FPS A, never jump to 60-FPS B!
        assert_eq!(state.active_perf_device().map(|d| d.id.as_str()), Some("dev-a"));
        assert_eq!(state.selected_device().map(|d| d.id.as_str()), Some("dev-b"));

        // Explicit cycle switches perf device to B and clears stale buffer from A.
        let next = state.cycle_perf_device();
        assert_eq!(next.as_deref(), Some("dev-b"));
        assert_eq!(state.active_perf_device().map(|d| d.id.as_str()), Some("dev-b"));
        assert!(state.perf_buffer.is_empty());

        // When selected device B disappears from real snapshot, selected_device() becomes None
        // and MUST NOT redirect to A.
        let snap = HostStateSnapshot::from_json(
            r#"{
                "schema_version": 2,
                "revision": 2,
                "platform": "macos",
                "active_sessions": [
                    {"link_id": 10, "device_id": "dev-a", "device_name": "A", "linked": true, "streaming": true, "work_mode": 1, "live_fps": 0.0}
                ]
            }"#,
        )
        .unwrap();
        state.apply_host_snapshot(&snap);
        assert!(state.selected_device_id.is_none());
        assert!(state.selected_device().is_none());
        assert!(state.local_host_selected);
    }

    #[test]
    fn mode_switch_reject_restores_last_confirmed_mode() {
        let mut state = AppState::new(Vec::new());
        state
            .devices
            .push(make_device("dev-a", DeviceLifecycle::Online, 1, 60.0));

        assert!(state.begin_mode_switch("dev-a", 3));
        let mid = state.devices.iter().find(|d| d.id == "dev-a").unwrap();
        assert_eq!(mid.work_mode, 1); // Last confirmed preserved while switching!
        assert_eq!(mid.pending_work_mode, Some(3));
        assert_eq!(mid.in_flight_status.as_deref(), Some("正在切换模式..."));

        state.reject_mode_switch("dev-a", "目标不支持镜像");
        let after = state.devices.iter().find(|d| d.id == "dev-a").unwrap();
        assert_eq!(after.work_mode, 1);
        assert!(after.pending_work_mode.is_none());
        assert!(after.in_flight_status.is_none());
    }

    #[test]
    fn multi_device_focus_disconnect_isolation() {
        use deskmate_desktop_core::input_focus::{
            FocusEligibility, FocusEntryMode, FocusOwner, FocusReleaseReason,
        };

        let mut state = AppState::new(Vec::new());
        let mut dev_a = make_device("dev-a", DeviceLifecycle::Online, 5, 0.0);
        dev_a.link_id = Some(10);
        dev_a.session_gen = 7;
        let mut dev_b = make_device("dev-b", DeviceLifecycle::Online, 1, 60.0);
        dev_b.link_id = Some(20);
        dev_b.session_gen = 3;
        state.devices = vec![dev_a, dev_b];

        // B is selected and perf monitor watches B.
        state.selected_device_id = Some("dev-b".to_string());
        state.local_host_selected = false;
        state.set_perf_device(Some("dev-b"));

        // A holds input focus and has an in-memory once-only auth grant.
        state.input_share_auth.grant_once("dev-a", 7, 1).unwrap();
        let entered = state
            .input_focus
            .enter_remote(
                FocusEligibility {
                    device_id: "dev-a".to_string(),
                    session_gen: 7,
                    auth_gen: 1,
                    consent_valid: true,
                    hid_ready: true,
                    hotkey_reclaim_available: true,
                    control_channel_alive: true,
                    edge_crossing_verified: false,
                },
                FocusEntryMode::Hotkey,
            )
            .unwrap();
        assert_eq!(entered.len(), 1);
        assert_eq!(state.input_focus.active_remote_device(), Some("dev-a"));

        // Trackers for A and B.
        let mut tracker_a = DeviceReadinessTracker::new();
        assert!(tracker_a.begin_attempt(1));
        assert!(tracker_a.on_connected_idle(1, 7, true));
        state.device_readiness.insert("dev-a".to_string(), tracker_a);

        let mut tracker_b = DeviceReadinessTracker::new();
        assert!(tracker_b.begin_attempt(1));
        assert!(tracker_b.on_connected_idle(1, 3, true));
        state.device_readiness.insert("dev-b".to_string(), tracker_b);

        // Disconnect A via direct cleanup.
        let effects = state.on_device_disconnected_cleanup("dev-a");
        assert!(effects.iter().any(|e| matches!(
            e,
            FocusTransitionEffect::SendReleaseAll {
                device_id,
                session_gen: 7
            } if device_id == "dev-a"
        )));
        assert!(effects.iter().any(|e| matches!(
            e,
            FocusTransitionEffect::RestoreLocalControl {
                reason: FocusReleaseReason::DeviceDisconnected
            }
        )));
        assert!(matches!(state.input_focus.owner(), FocusOwner::LocalHost));
        assert_eq!(state.input_share_auth.once_grants_count(), 0);
        assert_eq!(
            state.readiness_of("dev-a").map(DeviceReadinessTracker::phase),
            Some(ConnectionPhase::CancelledOrDisconnected)
        );

        // B's selection, perf monitoring, and readiness remain completely undisturbed!
        assert_eq!(state.selected_device_id.as_deref(), Some("dev-b"));
        assert!(!state.local_host_selected);
        assert_eq!(state.perf_device_id.as_deref(), Some("dev-b"));
        assert_eq!(
            state.readiness_of("dev-b").map(DeviceReadinessTracker::phase),
            Some(ConnectionPhase::ConnectedIdle)
        );

        // Also verify apply_host_snapshot triggers focus cleanup when focused device vanishes.
        let mut state2 = AppState::new(Vec::new());
        state2.input_share_auth.grant_once("dev-a", 1, 2).unwrap();
        let snap1 = HostStateSnapshot::from_json(
            r#"{
                "schema_version": 2,
                "revision": 1,
                "platform": "macos",
                "active_sessions": [
                    {"link_id": 10, "device_id": "dev-a", "device_name": "A", "linked": true, "streaming": true, "work_mode": 5},
                    {"link_id": 20, "device_id": "dev-b", "device_name": "B", "linked": true, "streaming": true, "work_mode": 1}
                ]
            }"#,
        )
        .unwrap();
        state2.apply_host_snapshot(&snap1);
        state2.selected_device_id = Some("dev-b".to_string());
        state2.local_host_selected = false;
        state2.set_perf_device(Some("dev-b"));
        state2
            .input_focus
            .enter_remote(
                FocusEligibility {
                    device_id: "dev-a".to_string(),
                    session_gen: 1,
                    auth_gen: 2,
                    consent_valid: true,
                    hid_ready: true,
                    hotkey_reclaim_available: true,
                    control_channel_alive: true,
                    edge_crossing_verified: false,
                },
                FocusEntryMode::Hotkey,
            )
            .unwrap();

        let snap2 = HostStateSnapshot::from_json(
            r#"{
                "schema_version": 2,
                "revision": 2,
                "platform": "macos",
                "active_sessions": [
                    {"link_id": 20, "device_id": "dev-b", "device_name": "B", "linked": true, "streaming": true, "work_mode": 1}
                ]
            }"#,
        )
        .unwrap();
        state2.apply_host_snapshot(&snap2);
        assert!(state2.input_focus.is_local());
        assert_eq!(state2.input_share_auth.once_grants_count(), 0);
        assert_eq!(state2.selected_device_id.as_deref(), Some("dev-b"));
        assert_eq!(state2.perf_device_id.as_deref(), Some("dev-b"));
    }

    #[test]
    fn capability_matrix_integration_blocks_rndis_lan_and_legacy_readiness() {
        use deskmate_desktop_core::capability::{
            CapabilityState, INPUT_CAP_INPUT_SHARE, INPUT_CAP_READINESS_FEEDBACK,
        };

        let mut state = AppState::new(Vec::new());
        let caps = INPUT_CAP_INPUT_SHARE | INPUT_CAP_READINESS_FEEDBACK;
        let snap = HostStateSnapshot::from_json(&format!(
            r#"{{
                "schema_version": 2,
                "revision": 5,
                "platform": "macos",
                "permissions_and_drivers": {{ "screen_permission": true, "input_permission": true }},
                "active_sessions": [
                    {{
                        "link_id": 1,
                        "device_id": "rndis-dev",
                        "device_name": "RNDIS Tab",
                        "platform": "android",
                        "linked": true,
                        "streaming": true,
                        "transport_label": "USB RNDIS",
                        "transport_kind": "usb_ip",
                        "is_lan": false,
                        "peer_protocol_caps": {caps},
                        "peer_is_legacy": false,
                        "aoa_hid_verified": true
                    }},
                    {{
                        "link_id": 2,
                        "device_id": "lan-dev",
                        "device_name": "LAN Tab",
                        "platform": "harmonyos",
                        "linked": true,
                        "streaming": true,
                        "is_lan": true,
                        "transport_kind": "lan",
                        "peer_protocol_caps": {caps},
                        "peer_is_legacy": false,
                        "aoa_hid_verified": true
                    }},
                    {{
                        "link_id": 3,
                        "device_id": "legacy-dev",
                        "device_name": "Legacy Tab",
                        "platform": "android",
                        "linked": true,
                        "streaming": true,
                        "is_lan": false,
                        "transport_kind": "usb_aoa",
                        "peer_protocol_caps": 0,
                        "peer_is_legacy": true,
                        "aoa_hid_verified": false
                    }},
                    {{
                        "link_id": 4,
                        "device_id": "unverified-aoa",
                        "device_name": "AOA Unverified",
                        "platform": "android",
                        "linked": true,
                        "streaming": true,
                        "is_lan": false,
                        "transport_kind": "usb_aoa",
                        "peer_protocol_caps": {caps},
                        "peer_is_legacy": false,
                        "aoa_hid_verified": false
                    }}
                ]
            }}"#
        ))
        .unwrap();

        state.apply_host_snapshot(&snap);

        assert_ne!(
            state
                .capability_of("rndis-dev", FeatureKind::WorkModeInputShare)
                .map(|a| a.state),
            Some(CapabilityState::Ready)
        );
        assert_eq!(
            state
                .capability_of("rndis-dev", FeatureKind::WorkModeInputShare)
                .map(|a| a.state),
            Some(CapabilityState::NeedsComponentOrTransport)
        );
        assert_ne!(
            state
                .capability_of("lan-dev", FeatureKind::WorkModeInputShare)
                .map(|a| a.state),
            Some(CapabilityState::Ready)
        );
        assert_eq!(
            state
                .capability_of("lan-dev", FeatureKind::WorkModeInputShare)
                .map(|a| a.state),
            Some(CapabilityState::NeedsComponentOrTransport)
        );
        assert_eq!(
            state
                .capability_of("legacy-dev", FeatureKind::ReadinessFeedback)
                .map(|a| a.state),
            Some(CapabilityState::Unsupported)
        );
        // Unverified AOA must honestly stay PendingCheck, never Ready.
        assert_eq!(
            state
                .capability_of("unverified-aoa", FeatureKind::WorkModeInputShare)
                .map(|a| a.state),
            Some(CapabilityState::PendingCheck)
        );
    }

    #[test]
    fn on_readiness_receipt_routes_strictly_and_rejects_stale_generations() {
        use deskmate_desktop_core::readiness::{ReadinessStage, WorkMode};

        let mut state = AppState::new(Vec::new());
        let mut dev_a = make_device("dev-a", DeviceLifecycle::Online, 1, 0.0);
        dev_a.session_gen = 10;
        dev_a.video_stream_id = 100;
        dev_a.surface_gen = 5;
        dev_a.ready = false;
        dev_a.last_seen_label = "正在发送画面".to_string();

        let mut dev_b = make_device("dev-b", DeviceLifecycle::Online, 1, 0.0);
        dev_b.session_gen = 20;
        dev_b.video_stream_id = 200;
        dev_b.surface_gen = 2;
        dev_b.ready = false;
        dev_b.last_seen_label = "正在发送画面".to_string();

        state.devices = vec![dev_a, dev_b];

        let mut tracker_a = DeviceReadinessTracker::new();
        assert!(tracker_a.begin_attempt(1));
        assert!(tracker_a.on_connected_idle(1, 10, true));
        assert!(tracker_a.request_work_mode(1, 10, WorkMode::ExtendedDisplay));
        assert_eq!(
            tracker_a.on_work_mode_ack(1, 10, WorkMode::ExtendedDisplay, 100, 5),
            ReceiptOutcome::Applied
        );
        state.device_readiness.insert("dev-a".to_string(), tracker_a);

        let mut tracker_b = DeviceReadinessTracker::new();
        assert!(tracker_b.begin_attempt(2));
        assert!(tracker_b.on_connected_idle(2, 20, true));
        assert!(tracker_b.request_work_mode(2, 20, WorkMode::ExtendedDisplay));
        assert_eq!(
            tracker_b.on_work_mode_ack(2, 20, WorkMode::ExtendedDisplay, 200, 2),
            ReceiptOutcome::Applied
        );
        state.device_readiness.insert("dev-b".to_string(), tracker_b);

        // Stale surface generation for A must be ignored.
        assert_eq!(
            state.on_readiness_receipt(
                "dev-a",
                ReadinessReceipt {
                    attempt_id: 1,
                    session_gen: 10,
                    work_mode: WorkMode::ExtendedDisplay,
                    video_stream_id: 100,
                    surface_gen: 4,
                    stage: ReadinessStage::SystemPresented,
                    detail: None,
                },
            ),
            ReceiptOutcome::IgnoredStale
        );
        assert!(!state.devices[0].ready);

        // Receipt with A's identity routed to B must be ignored.
        assert_eq!(
            state.on_readiness_receipt(
                "dev-b",
                ReadinessReceipt {
                    attempt_id: 1,
                    session_gen: 10,
                    work_mode: WorkMode::ExtendedDisplay,
                    video_stream_id: 100,
                    surface_gen: 5,
                    stage: ReadinessStage::SystemPresented,
                    detail: None,
                },
            ),
            ReceiptOutcome::IgnoredStale
        );
        assert!(!state.devices[1].ready);

        // Matching receipt for A marks ONLY A ready.
        assert_eq!(
            state.on_readiness_receipt(
                "dev-a",
                ReadinessReceipt {
                    attempt_id: 1,
                    session_gen: 10,
                    work_mode: WorkMode::ExtendedDisplay,
                    video_stream_id: 100,
                    surface_gen: 5,
                    stage: ReadinessStage::SystemPresented,
                    detail: None,
                },
            ),
            ReceiptOutcome::Applied
        );
        assert!(state.devices[0].ready);
        assert_eq!(state.devices[0].last_seen_label, "画面已就绪");
        assert!(!state.devices[1].ready);
        assert_eq!(state.devices[1].last_seen_label, "正在发送画面");
    }

    #[test]
    fn settings_open_from_origin_and_return_round_trip() {
        let mut state = AppState::new(Vec::new());
        assert_eq!(state.nav_mode, NavMode::Devices);
        assert!(state.settings_return_origin.is_none());

        // Enter Settings from Add via legacy deep link ("updates").
        state.nav_mode = NavMode::Add;
        let (sec, item_id) = state.open_legacy_settings_target("updates");
        assert_eq!(sec, SettingsSection::General);
        assert_eq!(item_id, "general.updates");
        assert_eq!(state.nav_mode, NavMode::Settings);
        assert_eq!(state.settings_return_origin, Some(NavMode::Add));
        assert_eq!(state.focused_setting_item_id.as_deref(), Some("general.updates"));

        // Jumping within Settings preserves original origin (Add), not Settings!
        state.open_settings_from_origin(Some(SettingsSection::Input), Some("input.touch_mode"));
        assert_eq!(state.settings_return_origin, Some(NavMode::Add));
        assert_eq!(state.settings_section, SettingsSection::Input);
        assert_eq!(state.focused_setting_item_id.as_deref(), Some("input.touch_mode"));

        // Returning lands back on Add and clears focus ring & origin.
        let returned = state.return_from_settings();
        assert_eq!(returned, NavMode::Add);
        assert_eq!(state.nav_mode, NavMode::Add);
        assert!(state.settings_return_origin.is_none());
        assert!(state.focused_setting_item_id.is_none());

        // Fallback when returning without recorded origin goes to Devices.
        state.nav_mode = NavMode::Settings;
        assert_eq!(state.return_from_settings(), NavMode::Devices);
    }

    #[test]
    fn v250_wired_engines_and_snapshot_fields_work_end_to_end() {
        let mut state = AppState::new(Vec::new());
        let json = r#"{
            "schema_version": 2,
            "revision": 10,
            "platform": "macos",
            "status": { "service_running": true },
            "permissions_and_drivers": { "screen_permission": false, "input_permission": true },
            "power_thermal": {
                "battery_percent": 18,
                "is_charging": false,
                "thermal_pressure": "serious"
            },
            "capture_and_input": {
                "idle_fps_policy": { "enabled": true, "idle_fps": -2, "active_fps": 60, "mode": "auto" }
            },
            "active_sessions": [
                {
                    "link_id": 1,
                    "device_id": "tab-a",
                    "device_name": "Tab A",
                    "platform": "harmonyos",
                    "linked": true,
                    "streaming": true,
                    "work_mode": 1,
                    "live_fps": 58.0,
                    "live_bitrate_mbps": 24.0,
                    "performance_preset": "low_latency",
                    "priority_tier": "prioritized",
                    "capture_new_fps": 55.0,
                    "capture_idle_repeat_fps": 3.0,
                    "encode_fps": 58.0,
                    "send_fps": 58.0,
                    "receive_fps": null,
                    "decode_fps": null,
                    "commit_fps": 57.0,
                    "encode_ms": 4.2,
                    "send_queue_depth": 1,
                    "is_idle_paced": false
                },
                {
                    "link_id": 2,
                    "device_id": "tab-b",
                    "device_name": "Tab B",
                    "platform": "android",
                    "linked": true,
                    "streaming": true,
                    "work_mode": 1,
                    "live_fps": 60.0,
                    "priority_tier": "background"
                }
            ]
        }"#;
        let snap = HostStateSnapshot::from_json(json).unwrap();
        state.apply_host_snapshot(&snap);

        // Idle auto + power/thermal
        assert_eq!(state.idle_fps_policy, IdleFrameRatePolicy::Auto);
        assert_eq!(state.host_battery_percent, Some(18));
        assert_eq!(state.host_is_charging, Some(false));
        assert_eq!(state.thermal_pressure(), ThermalPressure::Serious);
        assert!(!state.low_battery_auto_saver_consent);

        // Per-device priority & preset resolution
        assert_eq!(state.device_priority_tier("tab-a"), DevicePriorityTier::Prioritized);
        assert_eq!(state.device_priority_tier("tab-b"), DevicePriorityTier::Background);
        let res_a = state.resolve_device_performance_preset("tab-a");
        assert_eq!(res_a.source, crate::preferences::PreferenceSource::DeviceOverride);
        assert_eq!(res_a.preferred_value, PerformancePreferencePreset::LowLatency);
        state.set_device_performance_preset("tab-a", None);
        let res_a_global = state.resolve_device_performance_preset("tab-a");
        assert_eq!(res_a_global.source, crate::preferences::PreferenceSource::GlobalDefault);

        // Real staged perf pushed honestly (missing receive/decode stay None)
        let summary = state.perf_buffer.summary();
        assert!(summary.has_samples);
        assert_eq!(summary.latest_capture_new_fps, Some(55.0));
        assert_eq!(summary.latest_capture_idle_repeat_fps, Some(3.0));
        assert_eq!(summary.latest_encode_fps, Some(58.0));
        assert_eq!(summary.latest_send_fps, Some(58.0));
        assert_eq!(summary.latest_receive_fps, None);
        assert_eq!(summary.latest_decode_fps, None);
        assert_eq!(summary.latest_commit_fps, Some(57.0));
        assert_eq!(summary.latest_send_queue_depth, Some(1));

        // Multi-device scheduler computes real allocations
        let allocs = state.compute_multi_device_allocations();
        assert_eq!(allocs.len(), 2);
        let alloc_a = allocs.iter().find(|a| a.device_id == "tab-a").unwrap();
        let alloc_b = allocs.iter().find(|a| a.device_id == "tab-b").unwrap();
        assert!(alloc_a.allocated_bitrate_mbps > alloc_b.allocated_bitrate_mbps);

        // Active recovery plan detects missing macOS screen permission
        let plan = state.active_recovery_plan().expect("missing screen perm plan");
        assert_eq!(plan.blocker, BlockerKind::MacOsScreenPermissionMissing);

        // Redacted report preview contains zero device name leaks
        state.generate_redacted_report_preview();
        let preview = state.redacted_report_preview.as_deref().unwrap();
        assert!(!preview.contains("Tab A"));
        assert!(!preview.contains("tab-a"));
        assert!(preview.contains("Device-1"));

        // Transport switch hint uses canonical labels
        let (lbl, summary_txt) = AppState::plan_transport_switch_hint("usb_ip", "usb_aoa", 1);
        assert_eq!(lbl, "USB 直连");
        assert!(!summary_txt.is_empty());

        // New settings search keywords jump to exact controls
        for (kw, expected_id) in [
            ("性能预设", "display.perf_preference"),
            ("节能", "display.perf_preference"),
            ("低延迟", "display.perf_preference"),
            ("智能空闲", "display.idle_fps"),
            ("优先级", "display.multi_device_scheduler"),
            ("多设备调度", "display.multi_device_scheduler"),
            ("脱敏报告", "diag.report"),
            ("电量", "display.power_thermal"),
            ("热压力", "display.power_thermal"),
        ] {
            let hits = crate::settings::search_settings_items(kw);
            assert!(
                hits.iter().any(|i| i.id == expected_id),
                "keyword {kw} did not hit {expected_id}"
            );
        }
    }

    #[test]
    fn export_current_redacted_report_creates_missing_nested_dir_and_matches_preview() {
        let mut state = AppState::new(Vec::new());
        let dir = tempfile::tempdir().unwrap();
        let nested = dir.path().join("a").join("b").join("reports");
        assert!(!nested.exists());

        // Exporting before generating a preview must fail cleanly.
        assert!(state.export_current_redacted_report_to(&nested).is_err());

        state.devices.push(make_device("secret-dev-id", DeviceLifecycle::Online, 1, 60.0));
        state.selected_device_id = Some("secret-dev-id".to_string());
        state.generate_redacted_report_preview();

        let bundle = state.redacted_report_bundle.as_ref().expect("bundle generated");
        let txt_path = state
            .export_current_redacted_report_to(&nested)
            .expect("export should create missing parent dirs");
        let json_path = txt_path.with_extension("json");

        assert!(nested.is_dir());
        assert_eq!(
            std::fs::read_to_string(&txt_path).unwrap(),
            bundle.preview_text()
        );
        assert_eq!(
            std::fs::read_to_string(&json_path).unwrap(),
            bundle.preview_json()
        );
        assert!(!bundle.preview_text().contains("secret-dev-id"));
    }

    #[test]
    fn build_full_diagnostic_text_combines_gpui_backend_and_logs() {
        let mut state = AppState::new(Vec::new());
        state.app_version = "2.5.1".to_string();
        state.host_platform = "macos".to_string();
        state.service_running = true;
        state.has_real_snapshot = true;
        state.screen_permission = true;
        state.input_permission = false;
        state.lan_running = true;

        let mut online = make_device("dev-online", DeviceLifecycle::Online, 1, 60.0);
        online.name = "MatePad".to_string();
        online.platform = ClientPlatform::HarmonyOS;
        online.transport = DeviceTransport::UsbAoa;
        online.transport_kind = "usb_aoa".to_string();
        online.display_id = Some(42);
        online.last_seen_label = "刚刚".to_string();

        let mut pending = make_device("dev-pending", DeviceLifecycle::Pending, 1, 0.0);
        pending.name = "Phone".to_string();
        pending.last_seen_label = "等待确认".to_string();

        let mut offline = make_device("dev-offline", DeviceLifecycle::Offline, 2, 0.0);
        offline.name = "OldTab".to_string();
        offline.last_seen_label = "5分钟前".to_string();

        state.devices = vec![online, pending, offline];
        state.topology.set_displays(vec![
            DisplayNode {
                id: 1,
                name: "Mac 主屏".to_string(),
                x: 0.0,
                y: 0.0,
                width: 1728.0,
                height: 1117.0,
                scale: 2.0,
                is_primary: true,
                is_virtual: false,
                is_deskmate_virtual: false,
                anchor_key: "primary".to_string(),
            },
            DisplayNode {
                id: deskmate_desktop_core::topology::DM_TOPO_GHOST_DISPLAY_ID,
                name: "Ghost Preview".to_string(),
                x: 1728.0,
                y: 0.0,
                width: 1400.0,
                height: 900.0,
                scale: 1.0,
                is_primary: false,
                is_virtual: true,
                is_deskmate_virtual: true,
                anchor_key: "ghost".to_string(),
            },
        ]);

        // Case 1: without diagnostic_text and without recent_logs
        let text_minimal = state.build_full_diagnostic_text();
        assert!(text_minimal.contains("DeskMate v2.5.1 | platform=macos"));
        assert!(text_minimal.contains("screen_permission=true | input_permission=false"));
        assert!(text_minimal.contains("在线 1 / 待连接 1 / 离线 1"));
        assert!(text_minimal.contains("id=dev-online platform=HarmonyOS lifecycle=Online transport=UsbAoa/usb_aoa work_mode=1 display_id=42 ready=true last_seen=刚刚"));
        assert!(text_minimal.contains("id=dev-pending"));
        assert!(text_minimal.contains("id=dev-offline"));
        assert!(text_minimal.contains("ghost=true"));
        assert!(!text_minimal.contains("--- 后端诊断信息 ---"));
        assert!(!text_minimal.contains("--- 最近日志"));

        // Case 2: with diagnostic_text and separate recent_logs
        state.diagnostic_text = "服务：运行中\nBridge快照解码：ok".to_string();
        state.recent_logs = vec![
            "12:00:01.100 [bridge] [discovery] usb scan ok".to_string(),
            "12:00:02.200 [link 1] handshake complete".to_string(),
        ];
        let text_full = state.build_full_diagnostic_text();
        assert!(text_full.contains("--- 后端诊断信息 ---"));
        assert!(text_full.contains("Bridge快照解码：ok"));
        assert!(text_full.contains("--- 最近日志 (2 条) ---"));
        assert!(text_full.contains("[discovery] usb scan ok"));
        assert!(text_full.contains("[link 1] handshake complete"));

        // Case 3: when all recent_logs lines are already in diagnostic_text, do not duplicate
        state.diagnostic_text = format!(
            "服务：运行中\n{}\n{}",
            state.recent_logs[0], state.recent_logs[1]
        );
        let text_dedup = state.build_full_diagnostic_text();
        assert!(!text_dedup.contains("--- 最近日志"));
    }

    #[test]
    fn escape_dismisses_overlays_in_strict_priority_order() {
        let mut state = AppState::new_demo(Vec::new());
        state.host_platform = "windows".to_string();
        state.nav_mode = NavMode::Settings;
        state.settings_section = SettingsSection::SystemDiagnostics;

        // Open every transient overlay simultaneously.
        state.context_menu_device_id = Some("dev-matepad".to_string());
        state.renaming_device_id = Some("dev-matepad".to_string());
        state.rename_draft = "我的平板".to_string();
        state.windows_drivers.uipi_prompt_visible = true;
        state.settings_search_query = "诊断".to_string();
        state.focused_setting_item_id = Some("diag.health".to_string());
        state.generate_redacted_report_preview();
        state.toast_message = Some("提示".to_string());

        // 1. Context menu first
        assert_eq!(state.active_overlay(), OverlayDismissed::ContextMenu);
        assert_eq!(state.handle_escape(), OverlayDismissed::ContextMenu);
        assert!(state.context_menu_device_id.is_none());
        assert!(state.renaming_device_id.is_some());
        assert!(OverlayDismissed::ContextMenu.should_restore_focus());
        assert_eq!(OverlayDismissed::ContextMenu.host_command(), None);

        // 2. Inline rename (clears both id and draft)
        assert_eq!(state.handle_escape(), OverlayDismissed::InlineRename);
        assert!(state.renaming_device_id.is_none());
        assert!(state.rename_draft.is_empty());
        assert!(state.windows_drivers.uipi_prompt_visible);
        assert!(OverlayDismissed::InlineRename.should_restore_focus());

        // 3. Windows UIPI prompt (carries uipi.dismiss_prompt host command)
        assert_eq!(state.handle_escape(), OverlayDismissed::UipiPrompt);
        assert!(!state.windows_drivers.uipi_prompt_visible);
        assert_eq!(
            OverlayDismissed::UipiPrompt.host_command(),
            Some("uipi.dismiss_prompt")
        );
        assert!(OverlayDismissed::UipiPrompt.should_restore_focus());

        // 4. Settings search query
        assert_eq!(state.handle_escape(), OverlayDismissed::SettingsSearch);
        assert!(state.settings_search_query.is_empty());
        assert_eq!(
            state.focused_setting_item_id.as_deref(),
            Some("diag.health")
        );
        assert!(OverlayDismissed::SettingsSearch.should_restore_focus());

        // 5. Focused setting highlight ring
        assert_eq!(state.handle_escape(), OverlayDismissed::FocusedSettingItem);
        assert!(state.focused_setting_item_id.is_none());
        assert!(state.redacted_report_preview.is_some());

        // 6. Redacted report preview drawer (clears both preview and bundle)
        assert_eq!(
            state.handle_escape(),
            OverlayDismissed::RedactedReportPreview
        );
        assert!(state.redacted_report_preview.is_none());
        assert!(state.redacted_report_bundle.is_none());
        assert!(state.toast_message.is_some());

        // 7. Toast pill last
        assert_eq!(state.handle_escape(), OverlayDismissed::Toast);
        assert!(state.toast_message.is_none());

        // 8. Pure no-op when nothing is open; navigation state untouched
        assert_eq!(state.handle_escape(), OverlayDismissed::None);
        assert_eq!(state.nav_mode, NavMode::Settings);
        assert_eq!(state.settings_section, SettingsSection::SystemDiagnostics);
    }

    #[test]
    fn escape_ignores_windows_and_settings_overlays_when_inactive() {
        let mut state = AppState::new(Vec::new());
        state.host_platform = "macos".to_string();
        state.windows_drivers.uipi_prompt_visible = true;
        state.nav_mode = NavMode::Devices;
        state.settings_search_query = "帧率".to_string();
        state.focused_setting_item_id = Some("display.hdr".to_string());
        state.redacted_report_preview = Some("preview".to_string());

        assert_eq!(state.handle_escape(), OverlayDismissed::None);
        assert!(state.windows_drivers.uipi_prompt_visible);
        assert_eq!(state.settings_search_query, "帧率");
        assert_eq!(
            state.focused_setting_item_id.as_deref(),
            Some("display.hdr")
        );
        assert_eq!(state.redacted_report_preview.as_deref(), Some("preview"));
    }

    #[test]
    fn diagnostics_refresh_tracker_fires_once_per_entry() {
        let mut tracker = DiagnosticsRefreshTracker::new();
        assert!(!tracker.is_in_diagnostics());

        // Initial non-diagnostics views never fire.
        assert!(!tracker.observe(NavMode::Devices, SettingsSection::General));
        assert!(!tracker.observe(NavMode::Devices, SettingsSection::SystemDiagnostics));
        assert!(!tracker.observe(NavMode::Add, SettingsSection::SystemDiagnostics));
        assert!(!tracker.observe(NavMode::Settings, SettingsSection::General));

        // Transitioning into Settings -> SystemDiagnostics fires exactly once.
        assert!(tracker.observe(NavMode::Settings, SettingsSection::SystemDiagnostics));
        assert!(tracker.is_in_diagnostics());

        // Re-selecting or ticking on the same section does not spam.
        assert!(!tracker.observe(NavMode::Settings, SettingsSection::SystemDiagnostics));
        assert!(!tracker.observe(NavMode::Settings, SettingsSection::SystemDiagnostics));

        // Switching to another section resets the latch.
        assert!(!tracker.observe(NavMode::Settings, SettingsSection::Input));
        assert!(!tracker.is_in_diagnostics());

        // Re-entering SystemDiagnostics triggers one fresh refresh.
        assert!(tracker.observe(NavMode::Settings, SettingsSection::SystemDiagnostics));
        assert!(!tracker.observe(NavMode::Settings, SettingsSection::SystemDiagnostics));

        // Leaving Settings resets the latch even when settings_section stays SystemDiagnostics.
        assert!(!tracker.observe(NavMode::Devices, SettingsSection::SystemDiagnostics));
        assert!(tracker.observe(NavMode::Settings, SettingsSection::SystemDiagnostics));
    }

    #[test]
    fn non_video_work_mode_streaming_state_resolves_ready_without_video_streaming() {
        let mut state = AppState::new(Vec::new());
        let snap: crate::snapshot::HostStateSnapshot = serde_json::from_value(serde_json::json!({
            "schema_version": 2,
            "revision": 10,
            "platform": "macos",
            "host_name": "Mac",
            "active_sessions": [
                {
                    "link_id": 1,
                    "device_id": "pad-kbd",
                    "device_name": "MatePad",
                    "platform": "harmonyos",
                    "state": "streaming",
                    "linked": true,
                    "streaming": false,
                    "work_mode": 2,
                    "readiness_stage": 5
                },
                {
                    "link_id": 2,
                    "device_id": "pad-pen",
                    "device_name": "MatePad Pen",
                    "platform": "harmonyos",
                    "state": "streaming",
                    "linked": true,
                    "streaming": false,
                    "work_mode": 4,
                    "readiness_stage": 5
                },
                {
                    "link_id": 3,
                    "device_id": "pad-ext",
                    "device_name": "MatePad Ext",
                    "platform": "harmonyos",
                    "state": "streaming",
                    "linked": true,
                    "streaming": false,
                    "work_mode": 1,
                    "readiness_stage": 5
                }
            ]
        }))
        .unwrap();
        state.apply_host_snapshot(&snap);

        let kbd = state.devices.iter().find(|d| d.id == "pad-kbd").unwrap();
        assert!(kbd.ready);
        assert_eq!(
            crate::work_modes::work_mode_status_label(kbd.work_mode, kbd.ready, None),
            "键盘与触控板"
        );

        let pen = state.devices.iter().find(|d| d.id == "pad-pen").unwrap();
        assert!(pen.ready);
        assert_eq!(
            crate::work_modes::work_mode_status_label(pen.work_mode, pen.ready, None),
            "数位板"
        );

        // Video work modes still require active video streaming.
        let ext = state.devices.iter().find(|d| d.id == "pad-ext").unwrap();
        assert!(!ext.ready);
    }
}
