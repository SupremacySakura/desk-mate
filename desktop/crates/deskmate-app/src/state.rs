use crate::config::ConfigV2;
use crate::perf::PerfRingBuffer;
use crate::settings::{
    DisplayPosition, DisplayScalePreset, IdleFrameRatePolicy, MultiFingerGestureMode, NavMode,
    SettingsSection, TouchInputMode, UsbNetRoutingMode,
};
use crate::snapshot::{SnapshotPhysicalDisplay, UpdatePhase};
use crate::theme::{AccentPreset, AppearanceMode, HexColor};
use crate::topology::{DisplayNode, TopologyState};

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
    pub perf_real_mode: bool,
    pub last_snapshot_revision: u64,
    pub topology_locked: bool,
    pub topology_lock_until: Option<std::time::Instant>,
    pub perf_buffer: PerfRingBuffer,
}

impl AppState {
    pub fn new(platform_displays: Vec<DisplayNode>) -> Self {
        let topology = if platform_displays.is_empty() {
            TopologyState::default_demo()
        } else {
            TopologyState::new(platform_displays)
        };
        let first_display_id = topology.displays().first().map(|d| d.id);

        let devices = vec![
            DeviceCard {
                id: "dev-matepad".to_string(),
                link_id: None,
                display_id: None,
                mirror_source_display_id: None,
                name: "HUAWEI MatePad Pro 13.2".to_string(),
                platform: ClientPlatform::HarmonyOS,
                transport: DeviceTransport::UsbAoa,
                transport_kind: "usb_aoa".to_string(),
                available_transports: vec![],
                video_enabled: true,
                input_enabled: true,
                lifecycle: DeviceLifecycle::Online,
                resolution: "2800 × 1920 @ 60Hz".to_string(),
                work_mode: 1,
                scale_preset: DisplayScalePreset::Default,
                hi_dpi_capable: true,
                signal_bars: 3,
                latency_ms: 1.8,
                fps: 60.0,
                audio_enabled: true,
                mic_enabled: false,
                mic_muted: false,
                allowed: true,
                manual_connect_only: false,
                preferred_position: Some(DisplayPosition::Right),
                last_seen_label: "在线".to_string(),
            },
            DeviceCard {
                id: "dev-android-pending".to_string(),
                link_id: None,
                display_id: None,
                mirror_source_display_id: None,
                name: "Xiaomi Pad 6S Pro".to_string(),
                platform: ClientPlatform::Android,
                transport: DeviceTransport::UsbNet,
                transport_kind: "usb_ip".to_string(),
                available_transports: vec![],
                video_enabled: true,
                input_enabled: true,
                lifecycle: DeviceLifecycle::Pending,
                resolution: "2560 × 1600 @ 60Hz".to_string(),
                work_mode: 1,
                scale_preset: DisplayScalePreset::Default,
                hi_dpi_capable: true,
                signal_bars: 3,
                latency_ms: 2.4,
                fps: 0.0,
                audio_enabled: false,
                mic_enabled: false,
                mic_muted: false,
                allowed: true,
                manual_connect_only: false,
                preferred_position: Some(DisplayPosition::Left),
                last_seen_label: "USB 已接入".to_string(),
            },
            DeviceCard {
                id: "dev-win-offline".to_string(),
                link_id: None,
                display_id: None,
                mirror_source_display_id: None,
                name: "Surface Pro 11".to_string(),
                platform: ClientPlatform::Windows,
                transport: DeviceTransport::LanWifi,
                transport_kind: "lan".to_string(),
                available_transports: vec![],
                video_enabled: true,
                input_enabled: true,
                lifecycle: DeviceLifecycle::Offline,
                resolution: "2880 × 1920 @ 60Hz".to_string(),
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
                last_seen_label: "昨天".to_string(),
            },
        ];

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
            config: cfg,
            topology,
            nav_mode: NavMode::Devices,
            settings_section: SettingsSection::General,
            settings_search_query: String::new(),
            system_is_dark: true,
            host_name,
            host_platform: if cfg!(target_os = "macos") {
                "macos".to_string()
            } else {
                "windows".to_string()
            },
            has_real_snapshot: false,
            status_title: "等待设备连接".to_string(),
            status_guidance: "打开设备上的桌伴副屏，再接上 USB 数据线。".to_string(),
            status_badge: "未连接".to_string(),
            service_running: true,
            app_version: "2.1.0".to_string(),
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
            devices,
            physical_displays: Vec::new(),
            launch_at_login: false,
            auto_start_service: true,
            auto_connect_on_plug: true,
            lan_enabled: true,
            lan_running: true,
            lan_local_ip: "192.168.43.12".to_string(),
            lan_local_ips: vec!["192.168.43.12".to_string(), "100.64.0.8".to_string()],
            lan_tcp_port: 19820,
            lan_bonjour_status: "Bonjour 广播中".to_string(),
            lan_pin: "482 910".to_string(),
            lan_qr_remaining_s: 118,
            lan_qr_uri: String::new(),
            lan_trusted_count: 2,
            lan_firewall_hint: String::new(),
            lan_firewall_public_missing: false,
            lan_firewall_fixing: false,
            lan_firewall_fix_message: String::new(),
            usb_net_installed: true,
            usb_net_enabled: true,
            usb_net_routing_mode: UsbNetRoutingMode::CompanionOnly,
            auto_virtual_display: true,
            default_position: DisplayPosition::Right,
            window_snapback_enabled: true,
            video_enabled: true,
            idle_fps_policy: IdleFrameRatePolicy::MatchTarget,
            custom_idle_fps_draft: 45,
            hardware_hdr10_supported: true,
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
            screen_permission: true,
            input_permission: true,
            floating_panel_open: false,
            perf_device_index: 0,
            perf_real_mode: false,
            last_snapshot_revision: 0,
            topology_locked: false,
            topology_lock_until: None,
            perf_buffer: PerfRingBuffer::seeded(60, 48),
        }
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
        st.config = cfg;
        st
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
        }
        if entering_real {
            // Drop demo synthetic samples once connected to a real backend engine.
            self.perf_buffer.clear();
        }
        if !snap.platform.is_empty() {
            self.host_platform = snap.platform.clone();
        }
        if !snap.host_name.is_empty() {
            self.host_name = snap.host_name.clone();
        }
        if !snap.status.title.is_empty() {
            self.status_title = snap.status.title.clone();
        }
        if !snap.status.guidance.is_empty() {
            self.status_guidance = snap.status.guidance.clone();
        }
        if !snap.status.badge.is_empty() {
            self.status_badge = snap.status.badge.clone();
        }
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
            let parse_pos = |raw: &str| match raw.trim().to_ascii_lowercase().as_str() {
                "left" => DisplayPosition::Left,
                "top" => DisplayPosition::Top,
                "bottom" => DisplayPosition::Bottom,
                _ => DisplayPosition::Right,
            };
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

            let mut merged: Vec<DeviceCard> = Vec::new();
            let mut active_ids = std::collections::HashSet::new();
            let mut pending_ids = std::collections::HashSet::new();

            for sess in &snap.active_sessions {
                let id = if !sess.device_id.is_empty() {
                    sess.device_id.clone()
                } else {
                    format!("link-{}", sess.link_id)
                };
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
                    work_mode: if sess.work_mode == 0 {
                        1
                    } else {
                        sess.work_mode
                    },
                    scale_preset: parse_scale(&sess.scale_preset),
                    hi_dpi_capable: sess.hidpi_capable,
                    signal_bars,
                    latency_ms: sess.lan_rtt_ms,
                    fps: sess.live_fps,
                    audio_enabled: audio_targets.contains(id.as_str()),
                    mic_enabled: sess.mic_enabled,
                    mic_muted: sess.mic_muted,
                    allowed: true,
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
                });
            }

            for pend in &snap.pending_devices {
                if active_ids.contains(&pend.id) {
                    continue;
                }
                pending_ids.insert(pend.id.clone());
                merged.push(DeviceCard {
                    id: pend.id.clone(),
                    link_id: None,
                    display_id: None,
                    mirror_source_display_id: None,
                    name: if pend.name.is_empty() {
                        pend.id.clone()
                    } else {
                        pend.name.clone()
                    },
                    platform: parse_platform(&pend.platform),
                    transport: DeviceTransport::UsbAoa,
                    transport_kind: "usb_aoa".to_string(),
                    available_transports: vec![],
                    video_enabled: true,
                    input_enabled: true,
                    lifecycle: DeviceLifecycle::Pending,
                    resolution: String::new(),
                    work_mode: 1,
                    scale_preset: DisplayScalePreset::Default,
                    hi_dpi_capable: false,
                    signal_bars: 3,
                    latency_ms: 0.0,
                    fps: 0.0,
                    audio_enabled: audio_targets.contains(pend.id.as_str()),
                    mic_enabled: false,
                    mic_muted: false,
                    allowed: true,
                    manual_connect_only: paired_manual_only
                        .get(pend.id.as_str())
                        .copied()
                        .unwrap_or(pend.manual_only),
                    preferred_position: None,
                    last_seen_label: "USB 已接入".to_string(),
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
                merged.push(DeviceCard {
                    id: pd.id.clone(),
                    link_id: None,
                    display_id: None,
                    mirror_source_display_id: None,
                    name: display_name,
                    platform: parse_platform(&pd.platform),
                    transport: DeviceTransport::UsbAoa,
                    transport_kind: "usb_aoa".to_string(),
                    available_transports: vec![],
                    video_enabled: true,
                    input_enabled: true,
                    lifecycle: DeviceLifecycle::Offline,
                    resolution: pd.last_resolution.clone(),
                    work_mode: 1,
                    scale_preset: parse_scale(&pd.scale_preset),
                    hi_dpi_capable: false,
                    signal_bars: 0,
                    latency_ms: 0.0,
                    fps: 0.0,
                    audio_enabled: audio_targets.contains(pd.id.as_str()),
                    mic_enabled: false,
                    mic_muted: false,
                    allowed: pd.allowed,
                    manual_connect_only: pd.manual_connect_only,
                    preferred_position: Some(parse_pos(&pd.preferred_position)),
                    last_seen_label: if !pd.allowed {
                        "已屏蔽".to_string()
                    } else if pd.manually_disconnected {
                        "已手动断开".to_string()
                    } else if pd.passively_disconnected {
                        "连接中断".to_string()
                    } else {
                        "离线".to_string()
                    },
                });
            }

            self.devices = merged;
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
            if !snap.lan.local_ip.is_empty() {
                self.lan_local_ip = snap.lan.local_ip.clone();
            }
            if !snap.lan.local_ips.is_empty() {
                self.lan_local_ips = snap.lan.local_ips.clone();
            }
            if !snap.lan.pin.is_empty() {
                self.lan_pin = snap.lan.pin.clone();
            }
            if snap.lan.qr_remaining_seconds > 0 {
                self.lan_qr_remaining_s = snap.lan.qr_remaining_seconds;
            }
            if !snap.lan.qr_uri.is_empty() {
                self.lan_qr_uri = snap.lan.qr_uri.clone();
            }
            if !snap.lan.mdns_status.is_empty() {
                self.lan_bonjour_status = snap.lan.mdns_status.clone();
            }
        }
        self.lan_trusted_count = snap.lan.trusted_count;
        self.lan_firewall_hint.clone_from(&snap.lan.firewall_hint);
        self.lan_firewall_public_missing = snap.lan.firewall_public_missing;
        self.lan_firewall_fixing = snap.lan.firewall_fixing;
        self.lan_firewall_fix_message
            .clone_from(&snap.lan.firewall_fix_message);

        if !snap.update.current_version.is_empty() {
            self.app_version = snap.update.current_version.clone();
        }
        self.auto_check_updates = snap.update.auto_check_updates;
        self.update_phase = snap.update.phase;
        self.host_restart_requested = snap.status.needs_restart || snap.update.restart_requested;
        self.update_available_version = snap.update.available_version.clone();
        self.update_skipped = snap.update.is_skipped;
        self.update_skipped_version
            .clone_from(&snap.update.skipped_version);
        if !snap.update.status_text.is_empty() {
            self.update_status_text = snap.update.status_text.clone();
        }
        if !snap.diagnostic_text.is_empty() {
            self.diagnostic_text = snap.diagnostic_text.clone();
        }
        if !snap.recent_logs.is_empty() {
            self.recent_logs = snap.recent_logs.clone();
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
    }

    pub fn perf_panel_size(&self) -> (f32, f32) {
        perf_panel_size(self.perf_mini_mode, self.perf_details_expanded)
    }

    pub fn online_devices(&self) -> Vec<&DeviceCard> {
        self.devices
            .iter()
            .filter(|d| d.lifecycle == DeviceLifecycle::Online)
            .collect()
    }

    pub fn pending_devices(&self) -> Vec<&DeviceCard> {
        self.devices
            .iter()
            .filter(|d| d.lifecycle == DeviceLifecycle::Pending)
            .collect()
    }

    pub fn offline_devices(&self) -> Vec<&DeviceCard> {
        self.devices
            .iter()
            .filter(|d| d.lifecycle == DeviceLifecycle::Offline)
            .collect()
    }

    pub fn active_perf_device(&self) -> Option<&DeviceCard> {
        let online = self.online_devices();
        if online.is_empty() {
            return None;
        }
        let selected = online[self.perf_device_index % online.len()];
        // Never stick on an idle 0-FPS device when another online device is actively streaming.
        if selected.fps > 0.05 {
            return Some(selected);
        }
        if let Some(streaming) = online.iter().copied().find(|d| d.fps > 0.05) {
            return Some(streaming);
        }
        Some(selected)
    }

    pub fn connect_device(&mut self, id: &str) {
        if let Some(dev) = self.devices.iter_mut().find(|d| d.id == id) {
            dev.lifecycle = DeviceLifecycle::Online;
            dev.signal_bars = 3;
            dev.fps = 60.0;
            dev.latency_ms = if dev.transport.is_lan() { 6.2 } else { 1.8 };
            dev.last_seen_label = "在线".to_string();
            self.toast_message = Some(format!("已连接 {}", dev.name));
        }
    }

    pub fn disconnect_device(&mut self, id: &str) {
        if let Some(dev) = self.devices.iter_mut().find(|d| d.id == id) {
            dev.lifecycle = DeviceLifecycle::Offline;
            dev.signal_bars = 0;
            dev.fps = 0.0;
            dev.last_seen_label = "已断开".to_string();
            self.toast_message = Some(format!("已断开 {}", dev.name));
        }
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
        self.devices.retain(|d| d.id != id);
        if self.selected_device_id.as_deref() == Some(id) {
            self.selected_device_id = None;
            self.local_host_selected = true;
        }
    }
}
