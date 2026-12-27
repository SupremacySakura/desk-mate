use crate::state::AppState;
use crate::topology::{DisplayNode, TopologyState};
use std::net::IpAddr;

/// Official public download center URL matching `README.md` and `DesktopDownloadCard.java`.
pub const OFFICIAL_DOWNLOAD_URL: &str = "https://supremacysakura.github.io/desk-mate/#download";

/// Official public website root URL matching `DesktopDownloadCard.java`.
pub const OFFICIAL_WEBSITE_URL: &str = "https://supremacysakura.github.io/desk-mate/";

/// Official GitHub Releases latest page matching `README.md`.
pub const OFFICIAL_RELEASES_URL: &str =
    "https://github.com/SupremacySakura/desk-mate/releases/latest";

/// Segmented tab inside the desktop Add Device pane (T14).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum AddDeviceTab {
    #[default]
    Pairing,
    Download,
}

impl AddDeviceTab {
    pub const fn label(self) -> &'static str {
        match self {
            Self::Pairing => "无线配对这台电脑",
            Self::Download => "下载手机或平板客户端",
        }
    }
}

/// Mobile client platform selector for Download QR generation (T14).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum MobileDownloadPlatform {
    #[default]
    Android,
    HarmonyOsNext,
}

impl MobileDownloadPlatform {
    pub const fn label(self) -> &'static str {
        match self {
            Self::Android => "Android",
            Self::HarmonyOsNext => "HarmonyOS NEXT",
        }
    }

    pub const fn download_url(self) -> &'static str {
        // Both platforms use the official public download page (never local IP or pairing PIN).
        OFFICIAL_DOWNLOAD_URL
    }

    pub const fn install_channel_note(self) -> &'static str {
        match self {
            Self::Android => "打开官网下载官方 Android 安装包（.apk），支持 Android 8.0+",
            Self::HarmonyOsNext => {
                "可在华为应用市场直接搜索「桌伴副屏」安装，或打开官网查看下载与离线指引"
            }
        }
    }
}

/// Embedded onboarding display mode for the desktop topology stage (T13 / PRD 4.1).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum OnboardingMode {
    /// No historical paired/pending/online devices: embed first-time onboarding inside topology stage.
    FirstTimeEmbedded,
    /// Has historical offline/pending devices, zero online: preserve history + show light hint.
    ReturningNoOnline,
    /// At least one device is currently online.
    ActiveTopology,
}

/// Computes the onboarding mode strictly from real device presence in `AppState`.
pub fn compute_onboarding_mode(state: &AppState) -> OnboardingMode {
    if state.devices.iter().any(|d| d.is_online()) {
        OnboardingMode::ActiveTopology
    } else if state.devices.is_empty() {
        OnboardingMode::FirstTimeEmbedded
    } else {
        OnboardingMode::ReturningNoOnline
    }
}

/// Strict QR semantic separation (T14 / PRD 4.1 item 3).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum QrKind {
    Download,
    Pairing,
}

/// Whether a QR payload is safe and valid to render.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum QrAvailability {
    Ready {
        payload: String,
    },
    Unavailable {
        reason: String,
        can_refresh: bool,
    },
}

/// Model driving distinct Download QR vs Pairing QR cards.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct QrCodeCardModel {
    pub kind: QrKind,
    pub title: String,
    pub instruction_label: String,
    pub platform: Option<MobileDownloadPlatform>,
    pub availability: QrAvailability,
    pub remaining_seconds: Option<u32>,
    pub display_address: Option<String>,
}

/// Returns true if `ip` is empty or an unspecified address (`0.0.0.0`, `::`, etc.).
pub fn is_unspecified_ip(ip: &str) -> bool {
    let trimmed = ip.trim();
    if trimmed.is_empty() {
        return true;
    }
    if let Ok(parsed) = trimmed.parse::<IpAddr>() {
        return parsed.is_unspecified();
    }
    matches!(trimmed, "0.0.0.0" | "::" | "::0" | "0:0:0:0:0:0:0:0")
}

/// Builds the Download QR model containing ONLY the official public download URL.
pub fn download_qr_model(platform: MobileDownloadPlatform) -> QrCodeCardModel {
    QrCodeCardModel {
        kind: QrKind::Download,
        title: format!("下载 {} 客户端", platform.label()),
        instruction_label: "用系统相机打开下载页".to_string(),
        platform: Some(platform),
        availability: QrAvailability::Ready {
            payload: platform.download_url().to_string(),
        },
        remaining_seconds: None,
        display_address: None,
    }
}

/// Builds the Pairing QR model with strict guards against stopped service, unspecified IPs,
/// empty PINs, and expired pairing codes.
pub fn pairing_qr_model(state: &AppState) -> QrCodeCardModel {
    let title = "无线配对这台电脑".to_string();
    let instruction_label = "用桌伴扫码连接这台电脑".to_string();
    let clean_pin: String = state.lan_pin.chars().filter(|c| !c.is_whitespace()).collect();
    let ip = state.lan_local_ip.trim();

    if !state.lan_enabled {
        return QrCodeCardModel {
            kind: QrKind::Pairing,
            title,
            instruction_label,
            platform: None,
            availability: QrAvailability::Unavailable {
                reason: "请先开启局域网无线连接".to_string(),
                can_refresh: false,
            },
            remaining_seconds: None,
            display_address: None,
        };
    }

    if !state.lan_running {
        return QrCodeCardModel {
            kind: QrKind::Pairing,
            title,
            instruction_label,
            platform: None,
            availability: QrAvailability::Unavailable {
                reason: "无线配对服务尚未启动".to_string(),
                can_refresh: true,
            },
            remaining_seconds: None,
            display_address: None,
        };
    }

    if ip.is_empty() || is_unspecified_ip(ip) {
        return QrCodeCardModel {
            kind: QrKind::Pairing,
            title,
            instruction_label,
            platform: None,
            availability: QrAvailability::Unavailable {
                reason: "暂无可用的局域网地址，请检查网络或改用数据线".to_string(),
                can_refresh: true,
            },
            remaining_seconds: None,
            display_address: None,
        };
    }

    if clean_pin.is_empty() {
        return QrCodeCardModel {
            kind: QrKind::Pairing,
            title,
            instruction_label,
            platform: None,
            availability: QrAvailability::Unavailable {
                reason: "当前暂无有效配对码，请刷新后重试".to_string(),
                can_refresh: true,
            },
            remaining_seconds: Some(0),
            display_address: Some(format!("{ip}:{}", state.lan_tcp_port)),
        };
    }

    if state.lan_qr_remaining_s == 0 {
        return QrCodeCardModel {
            kind: QrKind::Pairing,
            title,
            instruction_label,
            platform: None,
            availability: QrAvailability::Unavailable {
                reason: "配对码已过期，请刷新后重新扫码".to_string(),
                can_refresh: true,
            },
            remaining_seconds: Some(0),
            display_address: Some(format!("{ip}:{}", state.lan_tcp_port)),
        };
    }

    let candidate_uri = state.lan_qr_uri.trim();
    let payload = if !candidate_uri.is_empty() {
        if !is_valid_pairing_uri(candidate_uri) {
            return QrCodeCardModel {
                kind: QrKind::Pairing,
                title,
                instruction_label,
                platform: None,
                availability: QrAvailability::Unavailable {
                    reason: "配对链接地址无效，请刷新配对码".to_string(),
                    can_refresh: true,
                },
                remaining_seconds: Some(state.lan_qr_remaining_s),
                display_address: Some(format!("{ip}:{}", state.lan_tcp_port)),
            };
        }
        candidate_uri.to_string()
    } else {
        format!("deskmate://pair?ip={ip}&port={}&pin={clean_pin}", state.lan_tcp_port)
    };

    QrCodeCardModel {
        kind: QrKind::Pairing,
        title,
        instruction_label,
        platform: None,
        availability: QrAvailability::Ready { payload },
        remaining_seconds: Some(state.lan_qr_remaining_s),
        display_address: Some(format!("{ip}:{}", state.lan_tcp_port)),
    }
}

fn is_valid_pairing_uri(uri: &str) -> bool {
    let lower = uri.to_ascii_lowercase();
    if !lower.starts_with("deskmate://pair?") {
        return false;
    }
    let query = &uri["deskmate://pair?".len()..];
    let mut has_valid_ip = false;
    let mut has_non_empty_pin = false;
    let mut has_non_empty_tok = false;
    let mut port_valid = true;
    for pair in query.split('&') {
        if let Some((k, v)) = pair.split_once('=') {
            match k {
                "ip" => has_valid_ip = !is_unspecified_ip(v),
                "pin" => has_non_empty_pin = !v.trim().is_empty(),
                "tok" => has_non_empty_tok = !v.trim().is_empty(),
                "port" => port_valid = matches!(v.trim().parse::<u16>(), Ok(p) if p > 0),
                _ => {}
            }
        }
    }
    has_valid_ip && port_valid && (has_non_empty_pin || has_non_empty_tok)
}

/// Offline installation instructions shown when internet access is unavailable (T14 / C01).
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct OfflineInstallGuidance {
    pub title: &'static str,
    pub summary: &'static str,
    pub steps: Vec<&'static str>,
}

impl OfflineInstallGuidance {
    pub fn default_guidance() -> Self {
        Self {
            title: "离线环境安装指引",
            summary: "无需联网或账号，可直接拷贝已有安装包并使用数据线连接：",
            steps: vec![
                "在有网设备提前获取对应安装包（Android .apk、HarmonyOS 已签名 .hap 或电脑端安装器）。",
                "通过 U 盘、本地共享或数据线将安装包传输到目标设备并完成安装。",
                "打开双端「桌伴副屏」，插入支持数据传输的 USB 线即可直接连接使用。",
            ],
        }
    }
}

/// Edge of an adjacent display where the pointer exits into the extended tablet.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum AdjacentEdge {
    Left,
    Right,
    Top,
    Bottom,
}

/// Structured directional hint computed from real display topology (T32 / PRD 4.1 item 6).
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct FirstExtensionDirectionHint {
    pub extended_display_id: u32,
    pub edge: Option<AdjacentEdge>,
    pub adjacent_display_name: Option<String>,
    pub message: String,
}

const EDGE_TOUCH_TOLERANCE: f64 = 2.5;
const FALLBACK_DIRECTION_HINT: &str = "在电脑端查看屏幕排列";

fn overlap_len(a_start: f64, a_end: f64, b_start: f64, b_end: f64) -> f64 {
    a_end.min(b_end) - a_start.max(b_start)
}

fn touching_edge(ext: &DisplayNode, neighbor: &DisplayNode) -> Option<AdjacentEdge> {
    let ext_r = ext.x + ext.width;
    let ext_b = ext.y + ext.height;
    let nb_r = neighbor.x + neighbor.width;
    let nb_b = neighbor.y + neighbor.height;

    let v_overlap = overlap_len(ext.y, ext_b, neighbor.y, nb_b);
    let h_overlap = overlap_len(ext.x, ext_r, neighbor.x, nb_r);

    let mut matched = None;
    let mut hits = 0usize;

    if v_overlap > 1.0 && (ext.x - nb_r).abs() <= EDGE_TOUCH_TOLERANCE {
        matched = Some(AdjacentEdge::Right);
        hits += 1;
    }
    if v_overlap > 1.0 && (ext_r - neighbor.x).abs() <= EDGE_TOUCH_TOLERANCE {
        matched = Some(AdjacentEdge::Left);
        hits += 1;
    }
    if h_overlap > 1.0 && (ext.y - nb_b).abs() <= EDGE_TOUCH_TOLERANCE {
        matched = Some(AdjacentEdge::Bottom);
        hits += 1;
    }
    if h_overlap > 1.0 && (ext_b - neighbor.y).abs() <= EDGE_TOUCH_TOLERANCE {
        matched = Some(AdjacentEdge::Top);
        hits += 1;
    }

    if hits == 1 {
        matched
    } else {
        None
    }
}

/// Computes the real-topology mouse movement hint shown the first time an extended display
/// becomes ready. Returns `None` for non-ready sessions, Mirror mode, or non-video modes.
pub fn compute_first_extension_hint(
    topology: &TopologyState,
    extended_display_id: u32,
    work_mode: i32,
    ready: bool,
) -> Option<String> {
    if !ready || work_mode != 1 {
        return None;
    }
    let displays = topology.displays();
    let Some(ext) = displays.iter().find(|d| d.id == extended_display_id) else {
        return Some(FALLBACK_DIRECTION_HINT.to_string());
    };

    let mut candidates: Vec<(&DisplayNode, AdjacentEdge)> = Vec::new();
    for other in displays {
        if other.id == ext.id {
            continue;
        }
        if let Some(edge) = touching_edge(ext, other) {
            candidates.push((other, edge));
        }
    }

    if candidates.is_empty() {
        return Some(FALLBACK_DIRECTION_HINT.to_string());
    }

    // Multiple touching neighbors on different edges or multiple displays is ambiguous unless
    // there is a single unambiguous touching neighbor.
    let (adj, edge) = if candidates.len() == 1 {
        candidates[0]
    } else {
        return Some(FALLBACK_DIRECTION_HINT.to_string());
    };

    let physical_count = displays.iter().filter(|d| !d.is_deskmate_virtual).count();
    let message = if physical_count == 1 && !adj.is_deskmate_virtual {
        match edge {
            AdjacentEdge::Right => "将电脑鼠标移向右侧，即可进入这台平板".to_string(),
            AdjacentEdge::Left => "将电脑鼠标移向左侧，即可进入这台平板".to_string(),
            AdjacentEdge::Top => "将电脑鼠标移向上方，即可进入这台平板".to_string(),
            AdjacentEdge::Bottom => "将电脑鼠标移向下方，即可进入这台平板".to_string(),
        }
    } else {
        let edge_label = match edge {
            AdjacentEdge::Right => "右边缘",
            AdjacentEdge::Left => "左边缘",
            AdjacentEdge::Top => "上边缘",
            AdjacentEdge::Bottom => "下边缘",
        };
        format!("从「{}」{edge_label}移出鼠标，即可进入这台平板", adj.name)
    };

    Some(message)
}

/// Resolves the active first-extension directional hint banner for the current `AppState`.
pub fn active_first_extension_hint(state: &AppState) -> Option<String> {
    if state.first_extension_hint_dismissed {
        return None;
    }
    let target = state
        .selected_device()
        .filter(|d| d.is_online() && d.work_mode == 1 && d.ready && d.display_id.is_some())
        .or_else(|| {
            state
                .devices
                .iter()
                .find(|d| d.is_online() && d.work_mode == 1 && d.ready && d.display_id.is_some())
        })?;
    let display_id = target.display_id?;
    compute_first_extension_hint(&state.topology, display_id, target.work_mode, target.ready)
}

/// Helper allowing help / tips entry to re-open the first-extension direction hint.
pub fn reopen_first_extension_hint(state: &mut AppState) {
    state.first_extension_hint_dismissed = false;
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::state::{ClientPlatform, DeviceCard, DeviceLifecycle, DeviceTransport};
    use crate::settings::DisplayScalePreset;

    fn node(id: u32, name: &str, x: f64, y: f64, w: f64, h: f64, virtual_dm: bool) -> DisplayNode {
        DisplayNode {
            id,
            name: name.to_string(),
            x,
            y,
            width: w,
            height: h,
            scale: 2.0,
            is_primary: !virtual_dm && id == 1,
            is_virtual: virtual_dm,
            is_deskmate_virtual: virtual_dm,
            anchor_key: if id == 1 {
                "primary".to_string()
            } else {
                format!("d:{id}")
            },
        }
    }

    fn minimal_device(id: &str, lifecycle: DeviceLifecycle) -> DeviceCard {
        DeviceCard {
            id: id.to_string(),
            link_id: (lifecycle == DeviceLifecycle::Online).then_some(1),
            display_id: None,
            mirror_source_display_id: None,
            name: id.to_string(),
            platform: ClientPlatform::Android,
            transport: DeviceTransport::UsbAoa,
            transport_kind: "usb_aoa".to_string(),
            available_transports: vec![],
            video_enabled: true,
            input_enabled: true,
            lifecycle,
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
            session_gen: 1,
            surface_gen: 1,
            video_stream_id: 1,
            in_flight_attempt_id: None,
            in_flight_status: None,
            pending_work_mode: None,
            last_confirmed_work_mode: 1,
            ready: lifecycle == DeviceLifecycle::Online,
            peer_protocol_caps: 0,
            peer_is_legacy: false,
            aoa_hid_verified: false,
        }
    }

    #[test]
    fn onboarding_mode_transitions_cleanly() {
        let mut state = AppState::new(Vec::new());
        assert_eq!(
            compute_onboarding_mode(&state),
            OnboardingMode::FirstTimeEmbedded
        );

        state
            .devices
            .push(minimal_device("old-pad", DeviceLifecycle::Offline));
        assert_eq!(
            compute_onboarding_mode(&state),
            OnboardingMode::ReturningNoOnline
        );

        state
            .devices
            .push(minimal_device("live-pad", DeviceLifecycle::Online));
        assert_eq!(
            compute_onboarding_mode(&state),
            OnboardingMode::ActiveTopology
        );
    }

    #[test]
    fn download_qr_is_distinct_from_pairing_qr_and_contains_no_ip_or_pin() {
        let android_qr = download_qr_model(MobileDownloadPlatform::Android);
        let harmony_qr = download_qr_model(MobileDownloadPlatform::HarmonyOsNext);
        assert_eq!(android_qr.kind, QrKind::Download);
        assert_eq!(android_qr.instruction_label, "用系统相机打开下载页");
        assert_eq!(harmony_qr.instruction_label, "用系统相机打开下载页");
        assert_eq!(
            android_qr.availability,
            QrAvailability::Ready {
                payload: OFFICIAL_DOWNLOAD_URL.to_string(),
            }
        );
        assert!(!OFFICIAL_DOWNLOAD_URL.contains("deskmate://"));
        assert!(!OFFICIAL_DOWNLOAD_URL.contains("pin="));
    }

    #[test]
    fn pairing_qr_rejects_stopped_unspecified_and_expired_states() {
        let mut state = AppState::new(Vec::new());
        state.lan_enabled = false;
        assert!(matches!(
            pairing_qr_model(&state).availability,
            QrAvailability::Unavailable {
                can_refresh: false,
                ..
            }
        ));

        state.lan_enabled = true;
        state.lan_running = false;
        assert!(matches!(
            pairing_qr_model(&state).availability,
            QrAvailability::Unavailable {
                can_refresh: true,
                ..
            }
        ));

        state.lan_running = true;
        state.lan_local_ip = "0.0.0.0".to_string();
        state.lan_pin = "123456".to_string();
        state.lan_qr_remaining_s = 90;
        assert!(matches!(
            pairing_qr_model(&state).availability,
            QrAvailability::Unavailable { .. }
        ));

        state.lan_local_ip = "::".to_string();
        assert!(matches!(
            pairing_qr_model(&state).availability,
            QrAvailability::Unavailable { .. }
        ));

        state.lan_local_ip = "192.168.101.10".to_string();
        state.lan_qr_remaining_s = 0;
        assert!(matches!(
            pairing_qr_model(&state).availability,
            QrAvailability::Unavailable {
                can_refresh: true,
                ..
            }
        ));

        // Bad explicit lan_qr_uri pointing to 0.0.0.0 must also be rejected!
        state.lan_qr_remaining_s = 60;
        state.lan_qr_uri = "deskmate://pair?ip=0.0.0.0&port=19820&pin=123456".to_string();
        assert!(matches!(
            pairing_qr_model(&state).availability,
            QrAvailability::Unavailable { .. }
        ));

        state.lan_qr_uri.clear();
        assert_eq!(
            pairing_qr_model(&state).availability,
            QrAvailability::Ready {
                payload: "deskmate://pair?ip=192.168.101.10&port=19820&pin=123456".to_string(),
            }
        );
    }

    #[test]
    fn pairing_qr_accepts_v2_tok_and_legacy_pin_and_rejects_invalid_uris() {
        let mut state = AppState::new(Vec::new());
        state.lan_enabled = true;
        state.lan_running = true;
        state.lan_local_ip = "192.168.101.105".to_string();
        state.lan_tcp_port = 19820;
        state.lan_pin = "654321".to_string();
        state.lan_qr_remaining_s = 120;

        // Real LAN v2 URI with ephemeral `tok=` instead of `pin=`.
        let v2_uri = "deskmate://pair?v=2&ip=192.168.101.105&port=19820&fp=abcdef0123456789&tok=0123456789abcdef&name=Mac%20Mini";
        state.lan_qr_uri = v2_uri.to_string();
        assert_eq!(
            pairing_qr_model(&state).availability,
            QrAvailability::Ready {
                payload: v2_uri.to_string(),
            }
        );

        // Legacy `pin=` URI remains supported.
        let legacy_uri = "deskmate://pair?ip=192.168.101.105&port=19820&pin=654321";
        state.lan_qr_uri = legacy_uri.to_string();
        assert_eq!(
            pairing_qr_model(&state).availability,
            QrAvailability::Ready {
                payload: legacy_uri.to_string(),
            }
        );

        // Missing both `pin` and `tok`.
        state.lan_qr_uri = "deskmate://pair?v=2&ip=192.168.101.105&port=19820&fp=abcdef".to_string();
        assert!(matches!(
            pairing_qr_model(&state).availability,
            QrAvailability::Unavailable { .. }
        ));

        // Invalid `port=0` and non-numeric port.
        state.lan_qr_uri = "deskmate://pair?v=2&ip=192.168.101.105&port=0&tok=0123456789abcdef".to_string();
        assert!(matches!(
            pairing_qr_model(&state).availability,
            QrAvailability::Unavailable { .. }
        ));
        state.lan_qr_uri = "deskmate://pair?v=2&ip=192.168.101.105&port=abc&tok=0123456789abcdef".to_string();
        assert!(matches!(
            pairing_qr_model(&state).availability,
            QrAvailability::Unavailable { .. }
        ));

        // Unspecified IP rejected even when `tok=` is present.
        state.lan_qr_uri = "deskmate://pair?v=2&ip=0.0.0.0&port=19820&tok=0123456789abcdef".to_string();
        assert!(matches!(
            pairing_qr_model(&state).availability,
            QrAvailability::Unavailable { .. }
        ));
    }

    #[test]
    fn first_extension_hint_covers_all_four_edges_multi_screen_and_non_extended() {
        let primary = node(1, "Mac 主屏", 0.0, 0.0, 1600.0, 1000.0, false);

        let right_topo = TopologyState::new(vec![
            primary.clone(),
            node(10, "Pad", 1600.0, 100.0, 1200.0, 800.0, true),
        ]);
        assert_eq!(
            compute_first_extension_hint(&right_topo, 10, 1, true).as_deref(),
            Some("将电脑鼠标移向右侧，即可进入这台平板")
        );
        // Never shown for not-ready, Mirror (3), or non-video modes (2, 4, 5).
        assert_eq!(compute_first_extension_hint(&right_topo, 10, 1, false), None);
        assert_eq!(compute_first_extension_hint(&right_topo, 10, 3, true), None);
        assert_eq!(compute_first_extension_hint(&right_topo, 10, 2, true), None);
        assert_eq!(compute_first_extension_hint(&right_topo, 10, 4, true), None);
        assert_eq!(compute_first_extension_hint(&right_topo, 10, 5, true), None);

        let left_topo = TopologyState::new(vec![
            primary.clone(),
            node(10, "Pad", -1200.0, 100.0, 1200.0, 800.0, true),
        ]);
        assert_eq!(
            compute_first_extension_hint(&left_topo, 10, 1, true).as_deref(),
            Some("将电脑鼠标移向左侧，即可进入这台平板")
        );

        let top_topo = TopologyState::new(vec![
            primary.clone(),
            node(10, "Pad", 200.0, -800.0, 1200.0, 800.0, true),
        ]);
        assert_eq!(
            compute_first_extension_hint(&top_topo, 10, 1, true).as_deref(),
            Some("将电脑鼠标移向上方，即可进入这台平板")
        );

        let bottom_topo = TopologyState::new(vec![
            primary.clone(),
            node(10, "Pad", 200.0, 1000.0, 1200.0, 800.0, true),
        ]);
        assert_eq!(
            compute_first_extension_hint(&bottom_topo, 10, 1, true).as_deref(),
            Some("将电脑鼠标移向下方，即可进入这台平板")
        );

        // Multi-physical-display names the adjacent screen and edge.
        let multi_topo = TopologyState::new(vec![
            primary.clone(),
            node(2, "Studio Display", 1600.0, 0.0, 1920.0, 1080.0, false),
            node(10, "Pad", 3520.0, 100.0, 1200.0, 800.0, true),
        ]);
        assert_eq!(
            compute_first_extension_hint(&multi_topo, 10, 1, true).as_deref(),
            Some("从「Studio Display」右边缘移出鼠标，即可进入这台平板")
        );

        // Disconnected gap or ambiguous dual-edge contact falls back safely.
        let gap_topo = TopologyState::new(vec![
            primary.clone(),
            node(10, "Pad", 2000.0, 100.0, 1200.0, 800.0, true),
        ]);
        assert_eq!(
            compute_first_extension_hint(&gap_topo, 10, 1, true).as_deref(),
            Some("在电脑端查看屏幕排列")
        );
    }
}
