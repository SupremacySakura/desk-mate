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
    pub capture_and_input: SnapshotCaptureAndInput,
    pub permissions_and_drivers: SnapshotPermissions,
    pub audio_mic: SnapshotAudioMic,
    pub lan: SnapshotLan,
    pub usb_net: SnapshotUsbNet,
    pub update: SnapshotUpdate,
    pub diagnostic_text: String,
    pub recent_logs: Vec<String>,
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

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
#[serde(default)]
pub struct SnapshotIdleFpsPolicy {
    pub enabled: bool,
    pub idle_fps: i32,
    pub active_fps: i32,
}

impl Default for SnapshotIdleFpsPolicy {
    fn default() -> Self {
        Self {
            enabled: true,
            idle_fps: 60,
            active_fps: 60,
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
}

impl Default for SnapshotPermissions {
    fn default() -> Self {
        Self {
            screen_permission: true,
            input_permission: true,
        }
    }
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
        }
    }
}

#[derive(Debug, Clone, Default, PartialEq, Serialize, Deserialize)]
#[serde(default)]
pub struct SnapshotUsbNet {
    pub supported: bool,
    pub installed: bool,
    pub enabled: bool,
    pub routing_mode: String,
    pub status: String,
}

#[derive(Debug, Clone, Default, PartialEq, Serialize, Deserialize)]
#[serde(default)]
pub struct SnapshotUpdate {
    pub current_version: String,
    pub phase: String,
    pub available_version: Option<String>,
    pub status_text: String,
    pub auto_check_updates: bool,
    pub is_skipped: bool,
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
                "pin": "123 456", "trusted_count": 4, "qr_uri": "deskmate://pair"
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
        assert!(snap.audio_mic.virtual_mic_installed);
        assert!(snap.usb_net.installed);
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
}