use serde::{Deserialize, Serialize};

/// Strongly-typed Phase 1 ABI v2 state snapshot matching
/// `desktop/ffi/PHASE1_FFI_SPEC.md` (`schema_version = 2`).
/// All optional fields carry `#[serde(default)]` for seamless forward/backward
/// evolution across macOS and Windows shims.
#[derive(Debug, Clone, Default, PartialEq, Serialize, Deserialize)]
#[serde(default)]
pub struct HostStateSnapshot {
    pub schema_version: u32,
    pub revision: u64,
    pub platform: String,
    pub host_name: String,
    pub status: SnapshotStatus,
    pub selected_link_id: Option<u64>,
    pub active_sessions: Vec<SnapshotActiveSession>,
    pub pending_devices: Vec<SnapshotPendingDevice>,
    pub paired_devices: Vec<SnapshotPairedDevice>,
    pub topology_displays: Vec<SnapshotDisplay>,
    pub physical_displays: Vec<SnapshotPhysicalDisplay>,
    pub capture_and_input: SnapshotCaptureAndInput,
    pub permissions_and_drivers: SnapshotPermissions,
    pub audio_mic: SnapshotAudioMic,
    pub lan: SnapshotLan,
    pub usb_net: SnapshotUsbNet,
    pub update: SnapshotUpdate,
    pub power_thermal: SnapshotPowerThermal,
    pub diagnostic_text: String,
    pub recent_logs: Vec<String>,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(default)]
pub struct SnapshotPowerThermal {
    pub battery_percent: Option<u8>,
    pub is_charging: Option<bool>,
    /// `"nominal" | "fair" | "serious" | "critical" | "unknown"`
    pub thermal_pressure: String,
}

impl Default for SnapshotPowerThermal {
    fn default() -> Self {
        Self {
            battery_percent: None,
            is_charging: None,
            thermal_pressure: "unknown".to_string(),
        }
    }
}

#[derive(Debug, Clone, Default, PartialEq, Serialize, Deserialize)]
#[serde(default)]
pub struct SnapshotStatus {
    pub title: String,
    pub guidance: String,
    pub badge: String,
    pub linked: bool,
    pub service_running: bool,
    pub auto_start_service: bool,
    pub auto_connect_on_plug: bool,
    pub launch_at_login: bool,
    pub startup_summary: String,
    pub needs_restart: bool,
}

#[derive(Debug, Clone, Default, PartialEq, Serialize, Deserialize)]
#[serde(default)]
pub struct SnapshotTransportOption {
    pub kind: String,
    pub label: String,
    pub link_id: u64,
    pub active: bool,
}

fn default_true() -> bool {
    true
}

#[derive(Debug, Clone, Default, PartialEq, Serialize, Deserialize)]
#[serde(default)]
pub struct SnapshotActiveSession {
    pub link_id: u64,
    pub device_id: String,
    pub device_name: String,
    pub platform: String,
    pub state: String,
    pub badge: String,
    pub linked: bool,
    pub streaming: bool,
    pub stream_summary: String,
    pub position: String,
    pub work_mode: i32,
    pub scale_preset: String,
    pub hidpi_capable: bool,
    pub mic_enabled: bool,
    pub mic_muted: bool,
    pub live_fps: f32,
    pub live_bitrate_mbps: f32,
    pub display_id: Option<u32>,
    pub mirror_source_display_id: Option<u32>,
    pub is_lan: bool,
    pub transport_label: String,
    pub transport_kind: String,
    pub available_transports: Vec<SnapshotTransportOption>,
    #[serde(default = "default_true")]
    pub video_enabled: bool,
    #[serde(default = "default_true")]
    pub input_enabled: bool,
    pub lan_rtt_ms: f32,
    pub lan_loss_pct: f32,
    pub peer_protocol_caps: u16,
    pub peer_is_legacy: bool,
    pub readiness_stage: u8,
    pub surface_generation: u32,
    pub aoa_hid_verified: bool,
    pub performance_preset: String,
    pub priority_tier: String,
    pub capture_new_fps: Option<f32>,
    pub capture_idle_repeat_fps: Option<f32>,
    pub encode_fps: Option<f32>,
    pub send_fps: Option<f32>,
    pub receive_fps: Option<f32>,
    pub decode_fps: Option<f32>,
    pub commit_fps: Option<f32>,
    pub encode_ms: Option<f32>,
    pub send_queue_depth: Option<u32>,
    pub is_idle_paced: bool,
}

#[derive(Debug, Clone, Default, PartialEq, Serialize, Deserialize)]
#[serde(default)]
pub struct SnapshotPendingDevice {
    pub id: String,
    pub name: String,
    pub manufacturer: String,
    pub serial: String,
    pub platform: String,
    pub in_accessory_mode: bool,
    pub manual_only: bool,
}

#[derive(Debug, Clone, Default, PartialEq, Serialize, Deserialize)]
#[serde(default)]
pub struct SnapshotPairedDevice {
    pub id: String,
    pub default_name: String,
    pub custom_name: String,
    pub serial: String,
    pub manufacturer: String,
    pub platform: String,
    pub allowed: bool,
    pub manual_connect_only: bool,
    pub online: bool,
    pub connected: bool,
    pub manually_disconnected: bool,
    pub passively_disconnected: bool,
    pub last_connected_epoch_s: i64,
    pub last_resolution: String,
    pub preferred_position: String,
    pub scale_preset: String,
}

#[derive(Debug, Clone, Default, PartialEq, Serialize, Deserialize)]
#[serde(default)]
pub struct SnapshotDisplay {
    pub id: u32,
    pub name: String,
    pub is_primary: bool,
    pub is_virtual: bool,
    pub is_deskmate_virtual: bool,
    pub x: f64,
    pub y: f64,
    pub width: f64,
    pub height: f64,
    pub scale: f64,
    pub refresh_hz: u32,
    pub linked_link_id: Option<u64>,
}

#[derive(Debug, Clone, Default, PartialEq, Serialize, Deserialize)]
#[serde(default)]
pub struct SnapshotPhysicalDisplay {
    pub id: u32,
    pub name: String,
}

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
#[serde(default)]
pub struct SnapshotIdleFpsPolicy {
    pub enabled: bool,
    pub idle_fps: i32,
    pub active_fps: i32,
    pub mode: String,
}

impl Default for SnapshotIdleFpsPolicy {
    fn default() -> Self {
        Self {
            enabled: true,
            idle_fps: 60,
            active_fps: 60,
            mode: String::new(),
        }
    }
}

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
#[serde(default)]
pub struct SnapshotCaptureAndInput {
    pub video_enabled: bool,
    pub input_enabled: bool,
    pub clipboard_sync_enabled: bool,
    pub auto_virtual_display: bool,
    pub window_snapback_enabled: bool,
    pub default_position: String,
    pub idle_fps_policy: SnapshotIdleFpsPolicy,
    pub touch_input_mode: String,
    pub multi_finger_gesture_mode: String,
    pub pointer_speed_gain: f32,
    pub hardware_hdr10_supported: bool,
}

impl Default for SnapshotCaptureAndInput {
    fn default() -> Self {
        Self {
            video_enabled: true,
            input_enabled: true,
            clipboard_sync_enabled: true,
            auto_virtual_display: true,
            window_snapback_enabled: true,
            default_position: "right".to_string(),
            idle_fps_policy: SnapshotIdleFpsPolicy::default(),
            touch_input_mode: String::new(),
            multi_finger_gesture_mode: String::new(),
            pointer_speed_gain: 1.0,
            hardware_hdr10_supported: false,
        }
    }
}

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
#[serde(default)]
pub struct SnapshotPermissions {
    pub screen_permission: bool,
    pub input_permission: bool,
    pub uipi_prompt_visible: bool,
    pub uipi_prompt_detail: String,
    pub driver_hint: String,
    pub has_wdi_bind_helper: bool,
    pub winusb_binding: bool,
    pub winusb_bind_message: String,
    pub usbdk_installed: bool,
    pub usbdk_installing: bool,
    pub usbdk_install_message: String,
    pub usb_conflicts_message: String,
    pub usb_conflicts_resolving: bool,
    pub usb_conflicts: Vec<SnapshotUsbConflict>,
    pub vdd_installed: bool,
    pub vdd_status_detail: String,
}

impl Default for SnapshotPermissions {
    fn default() -> Self {
        Self {
            screen_permission: true,
            input_permission: true,
            uipi_prompt_visible: false,
            uipi_prompt_detail: String::new(),
            driver_hint: String::new(),
            has_wdi_bind_helper: false,
            winusb_binding: false,
            winusb_bind_message: String::new(),
            usbdk_installed: false,
            usbdk_installing: false,
            usbdk_install_message: String::new(),
            usb_conflicts_message: String::new(),
            usb_conflicts_resolving: false,
            usb_conflicts: Vec::new(),
            vdd_installed: false,
            vdd_status_detail: String::new(),
        }
    }
}

#[derive(Debug, Clone, Default, PartialEq, Serialize, Deserialize)]
#[serde(default)]
pub struct SnapshotUsbConflict {
    pub process_name: String,
    pub display_name: String,
}

#[derive(Debug, Clone, Default, PartialEq, Serialize, Deserialize)]
#[serde(default)]
pub struct SnapshotAudioMic {
    pub audio_target_device_ids: Vec<String>,
    pub audio_mute_host: bool,
    pub audio_active: bool,
    pub virtual_mic_installed: bool,
    pub virtual_mic_busy: bool,
    pub auto_switch_default_input_for_virtual_mic: bool,
}

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
#[serde(default)]
pub struct SnapshotLan {
    pub enabled: bool,
    pub running: bool,
    pub tcp_port: u16,
    pub local_ip: String,
    pub local_ips: Vec<String>,
    pub pin: String,
    pub qr_remaining_seconds: u32,
    pub qr_uri: String,
    pub mdns_status: String,
    pub trusted_count: usize,
    pub firewall_hint: String,
    pub firewall_public_missing: bool,
    pub firewall_fixing: bool,
    pub firewall_fix_message: String,
}

impl Default for SnapshotLan {
    fn default() -> Self {
        Self {
            enabled: true,
            running: false,
            tcp_port: 19820,
            local_ip: String::new(),
            local_ips: Vec::new(),
            pin: String::new(),
            qr_remaining_seconds: 0,
            qr_uri: String::new(),
            mdns_status: String::new(),
            trusted_count: 0,
            firewall_hint: String::new(),
            firewall_public_missing: false,
            firewall_fixing: false,
            firewall_fix_message: String::new(),
        }
    }
}

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
#[serde(default)]
pub struct SnapshotUsbNet {
    pub supported: bool,
    pub installed: bool,
    pub enabled: bool,
    pub routing_mode: String,
    #[serde(default = "default_true")]
    pub config_persisted: bool,
    #[serde(default)]
    pub config_persist_error: String,
    pub status: String,
}

impl Default for SnapshotUsbNet {
    fn default() -> Self {
        Self {
            supported: false,
            installed: false,
            enabled: false,
            routing_mode: String::new(),
            config_persisted: true,
            config_persist_error: String::new(),
            status: String::new(),
        }
    }
}

#[derive(Debug, Clone, Default, PartialEq, Serialize, Deserialize)]
#[serde(default)]
pub struct SnapshotUpdate {
    pub current_version: String,
    pub phase: UpdatePhase,
    pub available_version: Option<String>,
    pub status_text: String,
    pub auto_check_updates: bool,
    pub is_skipped: bool,
    pub skipped_version: Option<String>,
    pub restart_requested: bool,
}

#[derive(Debug, Clone, Copy, Default, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub enum UpdatePhase {
    #[default]
    Idle,
    Checking,
    UpToDate,
    Available,
    Downloading,
    Verifying,
    Installing,
    Failed,
    #[serde(other)]
    Unknown,
}

impl HostStateSnapshot {
    pub fn from_json(json: &str) -> Result<Self, serde_json::Error> {
        serde_json::from_str(json)
    }

    /// Returns true when the snapshot originates from a real macOS/Windows backend engine
    /// (as opposed to the lightweight mock/lite dev shim).
    pub fn is_from_real_backend(&self) -> bool {
        !self.active_sessions.is_empty()
            || !self.pending_devices.is_empty()
            || !self.paired_devices.is_empty()
            || !self.status.guidance.is_empty()
            || !self.diagnostic_text.is_empty()
            || !self.lan.local_ip.is_empty()
            || self.lan.trusted_count > 0
            || !self.lan.qr_uri.is_empty()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn update_actions_require_an_available_unskipped_package() {
        let mut app = crate::AppState::new(Vec::new());
        for (revision, (phase, skipped, available, expected)) in [
            ("available", false, Some("2.4.0"), Some("2.4.0")),
            ("available", true, Some("2.4.0"), None),
            ("available", false, Some("2.4.0"), Some("2.4.0")),
            ("upToDate", false, Some("2.4.1"), None),
            ("checking", false, Some("2.4.1"), None),
            ("downloading", false, Some("2.4.1"), None),
            ("verifying", false, Some("2.4.1"), None),
            ("installing", false, Some("2.4.1"), None),
            ("failed", false, Some("2.4.1"), None),
            ("futurePhase", false, Some("2.4.1"), None),
            ("available", false, None, None),
        ]
        .into_iter()
        .enumerate()
        {
            let snapshot = serde_json::json!({
                "revision": revision,
                "update": {
                    "phase": phase,
                    "is_skipped": skipped,
                    "available_version": available,
                    "skipped_version": "2.4.0",
                },
            });
            app.apply_host_snapshot(&HostStateSnapshot::from_json(&snapshot.to_string()).unwrap());
            assert_eq!(app.update_skipped, skipped);
            assert_eq!(app.update_skipped_version.as_deref(), Some("2.4.0"));
            assert_eq!(app.actionable_update_version(), expected, "{phase}");
        }
    }

    #[test]
    fn applies_windows_drivers_and_restart_requests() {
        let mut app = crate::AppState::new(Vec::new());
        for (revision, elevated_restart, update_restart) in
            [(1, true, false), (2, false, true), (3, false, false)]
        {
            let snapshot = serde_json::json!({
                "revision": revision,
                "platform": "windows",
                "status": { "needs_restart": elevated_restart },
                "update": { "restart_requested": update_restart },
                "permissions_and_drivers": {
                    "has_wdi_bind_helper": true,
                    "vdd_installed": true,
                    "usb_conflicts": [{ "process_name": "adb.exe" }],
                },
            });
            app.apply_host_snapshot(&HostStateSnapshot::from_json(&snapshot.to_string()).unwrap());
            assert!(app.windows_drivers.has_wdi_bind_helper);
            assert!(app.windows_drivers.vdd_installed);
            assert_eq!(app.windows_drivers.usb_conflicts[0].process_name, "adb.exe");
            assert_eq!(
                app.host_restart_requested,
                elevated_restart || update_restart
            );
        }
    }

    #[test]
    fn parses_partial_and_full_v2_snapshot_json() {
        let json = r#"{
            "schema_version": 2,
            "revision": 7,
            "platform": "macos",
            "host_name": "Mac-Studio.local",
            "status": {
                "service_running": false,
                "auto_start_service": true,
                "guidance": "打开设备上的桌伴副屏"
            },
            "paired_devices": [{
                "id": "dev-1", "default_name": "MatePad Pro", "platform": "harmonyos",
                "allowed": true, "last_resolution": "2880x1800"
            }],
            "topology_displays": [{
                "id": 1, "name": "HAIER TV", "is_primary": true,
                "x": 0.0, "y": 0.0, "width": 1920.0, "height": 1080.0, "scale": 2.0
            }],
            "lan": {
                "enabled": true, "running": false, "tcp_port": 19820,
                "pin": "123 456", "trusted_count": 4, "qr_uri": "deskmate://pair",
                "firewall_public_missing": true, "firewall_fixing": true,
                "firewall_fix_message": "正在更新防火墙规则"
            },
            "audio_mic": { "audio_mute_host": true, "virtual_mic_installed": true },
            "usb_net": { "supported": true, "installed": true, "enabled": true, "routing_mode": "auto" }
        }"#;
        let snap = HostStateSnapshot::from_json(json).unwrap();
        assert_eq!(snap.schema_version, 2);
        assert_eq!(snap.revision, 7);
        assert_eq!(snap.host_name, "Mac-Studio.local");
        assert!(!snap.status.service_running);
        assert!(snap.is_from_real_backend());
        assert_eq!(snap.paired_devices.len(), 1);
        assert_eq!(snap.topology_displays.len(), 1);
        assert_eq!(snap.lan.pin, "123 456");
        assert_eq!(snap.lan.trusted_count, 4);
        assert!(snap.lan.firewall_public_missing);
        assert!(snap.lan.firewall_fixing);
        assert_eq!(snap.lan.firewall_fix_message, "正在更新防火墙规则");
        assert!(snap.audio_mic.virtual_mic_installed);
        assert!(snap.usb_net.installed);
        assert!(snap.usb_net.config_persisted);
        assert!(snap.usb_net.config_persist_error.is_empty());
    }

    #[test]
    fn usb_net_config_persistence_fields_round_trip_and_default_persisted() {
        let legacy = HostStateSnapshot::from_json(
            r#"{
                "schema_version": 2,
                "platform": "windows",
                "usb_net": { "supported": false, "installed": false, "enabled": false, "routing_mode": "auto" }
            }"#,
        )
        .unwrap();
        assert!(legacy.usb_net.config_persisted);
        assert!(legacy.usb_net.config_persist_error.is_empty());

        let unpersisted = HostStateSnapshot::from_json(
            r#"{
                "schema_version": 2,
                "platform": "macos",
                "usb_net": {
                    "supported": true,
                    "installed": true,
                    "enabled": true,
                    "routing_mode": "share_internet",
                    "config_persisted": false,
                    "config_persist_error": "EACCES: permission denied"
                }
            }"#,
        )
        .unwrap();
        assert!(unpersisted.usb_net.installed);
        assert!(!unpersisted.usb_net.config_persisted);
        assert_eq!(
            unpersisted.usb_net.config_persist_error,
            "EACCES: permission denied"
        );
    }

    #[test]
    fn macos_mirror_and_tablet_targets_follow_the_session_and_physical_inventory() {
        let mut snapshot = HostStateSnapshot::from_json(
            r#"{
                "schema_version": 2,
                "platform": "macos",
                "active_sessions": [
                    {"link_id": 7, "device_id": "mirror", "work_mode": 3,
                     "display_id": 42, "mirror_source_display_id": 42},
                    {"link_id": 8, "device_id": "tablet", "work_mode": 4,
                     "mirror_source_display_id": null}
                ],
                "topology_displays": [
                    {"id": 43, "name": "DeskMate", "is_deskmate_virtual": true}
                ],
                "physical_displays": [
                    {"id": 41, "name": "Mac 主屏", "is_primary": true},
                    {"id": 42, "name": "外接显示器", "is_primary": false}
                ]
            }"#,
        )
        .unwrap();
        let mut app = crate::AppState::new(Vec::new());
        app.apply_host_snapshot(&snapshot);
        assert_eq!(app.physical_displays, snapshot.physical_displays);
        assert_eq!(app.devices[0].mirror_source_display_id, Some(42));
        assert_eq!(app.devices[1].mirror_source_display_id, None);

        snapshot.revision += 1;
        snapshot.active_sessions[0].mirror_source_display_id = None;
        snapshot.active_sessions[1].mirror_source_display_id = Some(41);
        snapshot.physical_displays.pop();
        app.apply_host_snapshot(&snapshot);
        assert_eq!(app.physical_displays.len(), 1);
        assert_eq!(app.devices[0].mirror_source_display_id, None);
        assert_eq!(app.devices[1].mirror_source_display_id, Some(41));
    }

    #[test]
    fn paired_manual_policy_follows_devices_across_connection_states() {
        let mut snapshot = HostStateSnapshot::from_json(
            r#"{
                "platform": "macos",
                "active_sessions": [{"link_id": 7, "device_id": "online"}],
                "pending_devices": [
                    {"id": "pending", "manual_only": false},
                    {"id": "unpaired", "manual_only": true}
                ],
                "paired_devices": [
                    {"id": "online", "manual_connect_only": true},
                    {"id": "pending", "manual_connect_only": true},
                    {"id": "offline", "manual_connect_only": true}
                ]
            }"#,
        )
        .unwrap();
        let mut app = crate::AppState::new(Vec::new());
        app.apply_host_snapshot(&snapshot);
        assert_eq!(app.devices.len(), 4);
        assert!(app.devices.iter().all(|device| device.manual_connect_only));

        snapshot.revision += 1;
        snapshot.active_sessions[0].device_id = "pending".to_owned();
        snapshot.pending_devices[0].id = "online".to_owned();
        snapshot.pending_devices[0].manual_only = true;
        for paired in &mut snapshot.paired_devices {
            paired.manual_connect_only = false;
        }
        app.apply_host_snapshot(&snapshot);
        assert_eq!(app.devices.len(), 4);
        for device in &app.devices {
            assert_eq!(device.manual_connect_only, device.id == "unpaired");
        }
    }

    #[test]
    fn per_device_toggles_and_available_transports_are_isolated() {
        let json = r#"{
            "schema_version": 2,
            "revision": 12,
            "platform": "macos",
            "capture_and_input": { "video_enabled": true, "input_enabled": true },
            "active_sessions": [
                {
                    "link_id": 1,
                    "device_id": "tab-a",
                    "device_name": "MatePad A",
                    "platform": "harmonyos",
                    "linked": true,
                    "streaming": true,
                    "video_enabled": false,
                    "input_enabled": true,
                    "transport_kind": "usb_aoa",
                    "available_transports": [
                        { "kind": "usb_aoa", "label": "USB 有线", "link_id": 1, "active": true },
                        { "kind": "lan", "label": "局域网", "link_id": 2, "active": false }
                    ]
                },
                {
                    "link_id": 3,
                    "device_id": "tab-b",
                    "device_name": "MatePad B",
                    "platform": "android",
                    "linked": true,
                    "streaming": true,
                    "video_enabled": true,
                    "input_enabled": false,
                    "transport_kind": "lan"
                }
            ]
        }"#;
        let snap = HostStateSnapshot::from_json(json).unwrap();
        let mut state = crate::AppState::new(Vec::new());
        state.apply_host_snapshot(&snap);

        assert!(state.video_enabled, "global video must stay enabled");
        assert!(state.input_enabled, "global input must stay enabled");
        assert_eq!(state.devices.len(), 2);
        let a = &state.devices[0];
        let b = &state.devices[1];
        assert!(!a.video_enabled);
        assert!(a.input_enabled);
        assert_eq!(a.transport_kind, "usb_aoa");
        assert_eq!(a.available_transports.len(), 2);
        assert!(b.video_enabled);
        assert!(!b.input_enabled);
        assert!(b.available_transports.is_empty());
    }

    #[test]
    fn windows_lan_pairing_snapshot_drives_ready_v2_qr_model() {
        let json = r#"{
            "schema_version": 2,
            "revision": 7,
            "platform": "windows",
            "host_name": "DESKTOP-WIN11",
            "lan": {
                "enabled": true,
                "running": true,
                "tcp_port": 19820,
                "local_ip": "192.168.101.76",
                "local_ips": ["192.168.101.76"],
                "host_fingerprint": "0123456789abcdef",
                "pin": "482910",
                "pin_locked": false,
                "qr_remaining_seconds": 115,
                "qr_uri": "deskmate://pair?v=2&ip=192.168.101.76&port=19820&fp=0123456789abcdef&tok=00112233445566778899aabbccddeeff&name=DESKTOP-WIN11",
                "trusted_count": 1,
                "mdns_status": "mDNS (_deskmate._tcp.local) + UDP 19822"
            }
        }"#;
        let snap = HostStateSnapshot::from_json(json).unwrap();
        assert_eq!(snap.lan.qr_remaining_seconds, 115);
        assert_eq!(snap.lan.tcp_port, 19820);
        assert_eq!(snap.lan.local_ip, "192.168.101.76");

        let mut state = crate::AppState::new(Vec::new());
        state.apply_host_snapshot(&snap);
        assert_eq!(state.lan_qr_remaining_s, 115);
        let qr = crate::onboarding::pairing_qr_model(&state);
        assert_eq!(
            qr.availability,
            crate::onboarding::QrAvailability::Ready {
                payload: snap.lan.qr_uri.clone(),
            }
        );
        assert_eq!(qr.remaining_seconds, Some(115));

        // Refreshed pairing code with a new token and reset countdown must update cleanly.
        let refreshed_json = r#"{
            "schema_version": 2,
            "revision": 8,
            "platform": "windows",
            "host_name": "DESKTOP-WIN11",
            "lan": {
                "enabled": true,
                "running": true,
                "tcp_port": 19820,
                "local_ip": "192.168.101.76",
                "local_ips": ["192.168.101.76"],
                "host_fingerprint": "0123456789abcdef",
                "pin": "903412",
                "pin_locked": false,
                "qr_remaining_seconds": 120,
                "qr_uri": "deskmate://pair?v=2&ip=192.168.101.76&port=19820&fp=0123456789abcdef&tok=ffeeddccbbaa99887766554433221100&name=DESKTOP-WIN11"
            }
        }"#;
        let refreshed = HostStateSnapshot::from_json(refreshed_json).unwrap();
        state.apply_host_snapshot(&refreshed);
        assert_eq!(state.lan_pin, "903412");
        assert_eq!(state.lan_qr_remaining_s, 120);
        assert_eq!(
            crate::onboarding::pairing_qr_model(&state).availability,
            crate::onboarding::QrAvailability::Ready {
                payload: refreshed.lan.qr_uri.clone(),
            }
        );
    }
}
