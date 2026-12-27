//! Unified connection fault attribution, health evaluation, and structured
//! diagnostic summary builder for Android and HarmonyOS clients.
//!
//! Aligned with Android `ConnectionDiagnostics.java` and HarmonyOS
//! `ConnectionDiagnostics.ets`.

use std::fmt::Write as _;

use crate::default_connect_mode::{
    diagnostic_last_work_mode_label, diagnostic_preference_label, MODE_STAY_HOME,
};

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum FaultKind {
    #[default]
    None,
    DeviceAuthPending,
    CableOrHostUnready,
    PortOccupiedOrBusy,
    WindowsWinUsb,
    SuspectedNonAoa,
    HostSleepRecovery,
}

impl FaultKind {
    pub const fn id(self) -> &'static str {
        match self {
            Self::None => "none",
            Self::DeviceAuthPending => "device_auth_pending",
            Self::CableOrHostUnready => "cable_or_host_unready",
            Self::PortOccupiedOrBusy => "port_occupied_or_busy",
            Self::WindowsWinUsb => "windows_winusb",
            Self::SuspectedNonAoa => "suspected_non_aoa",
            Self::HostSleepRecovery => "host_sleep_recovery",
        }
    }
}

#[derive(Debug, Clone, PartialEq, Eq, Default)]
pub struct FaultAttribution {
    pub kind: FaultKind,
    pub is_warning: bool,
    pub badge_text: String,
    pub title: String,
    pub detail: String,
}

impl FaultAttribution {
    pub fn none() -> Self {
        Self::default()
    }
}

#[derive(Debug, Clone, PartialEq)]
pub struct DiagnosticSignals {
    pub client_platform: String,
    pub link_state: String,
    pub link_message: String,
    pub frame_ready: bool,
    pub disconnected: bool,
    pub peer_disconnected: bool,
    pub user_disconnected: bool,
    pub session_stage: String,
    pub engine_failure: String,
    pub engine_error: String,
    pub authorizing_elapsed_ms: i64,
    pub waiting_elapsed_ms: i64,
    pub is_phone: bool,
    pub host_label: String,
    pub active_transport: String,
    pub lan_is_usb_ip: bool,
    pub client_supports_hevc444: bool,
    pub active_codec: String,
    pub active_resolution: String,
    pub fps: i32,
    pub bitrate_mbps: f64,
    pub link_rtt_ms: f64,
    pub decode_avg_ms: f64,
    pub app_version_name: String,
    pub device_model: String,
    pub default_connect_mode: String,
    pub last_work_mode: String,
    pub measured_bitrate_kbps: f64,
    pub target_bitrate_kbps: i64,
    pub client_receive_window_fps: f64,
    pub client_submit_window_fps: f64,
    pub client_render_window_fps: f64,
    pub keyframe_count: i64,
    pub keyframe_window: i64,
    pub mft_congestion: i64,
    pub mft_congestion_window: i64,
    pub mft_congestion_applicable: Option<bool>,
    pub idr_reject: i64,
    pub idr_reject_window: i64,
    pub unrecoverable: i64,
    pub unrecoverable_window: i64,
    pub udp_bytes_received: i64,
    pub udp_data_bytes_received: i64,
    pub udp_fec_bytes_received: i64,
    pub udp_bytes_window: i64,
    pub udp_data_bytes_window: i64,
    pub udp_fec_bytes_window: i64,
    pub tcp_bytes_received: i64,
    pub tcp_bytes_sent: i64,
    pub tcp_bytes_window: i64,
    pub tcp_fallback_frames: i64,
    pub tcp_video_frames: i64,
    pub recovery_requests: i64,
    pub recovery_peer_requests: i64,
    pub recovery_congestion_requests: i64,
    pub recovery_client_requests: i64,
    pub recovery_completed: i64,
    pub recovery_superseded: i64,
    pub recovery_pending: i64,
    pub recovery_last_wait_ns: i64,
    pub recovery_max_wait_ns: i64,
    pub recovery_last_source: String,
    pub last_disconnect_valid: bool,
    pub last_disconnect_reason: String,
    pub last_disconnect_generation: i64,
    pub last_disconnect_link_id: i64,
    pub last_disconnect_at_unix_ms: i64,
    pub reconnect_attempts: i64,
    pub reconnect_completed: i64,
    pub reconnect_last_duration_ms: i64,
    pub reconnect_max_duration_ms: i64,
    pub reconnect_last_source: String,
    pub decoder_push_jitter_3x: i64,
    pub decoder_out_jitter_3x: i64,
    pub decoder_win_push_jitter_3x: i64,
    pub decoder_win_out_jitter_3x: i64,
}

impl Default for DiagnosticSignals {
    fn default() -> Self {
        Self {
            client_platform: "Android".to_owned(),
            link_state: "searching".to_owned(),
            link_message: String::new(),
            frame_ready: false,
            disconnected: false,
            peer_disconnected: false,
            user_disconnected: false,
            session_stage: String::new(),
            engine_failure: String::new(),
            engine_error: String::new(),
            authorizing_elapsed_ms: 0,
            waiting_elapsed_ms: 0,
            is_phone: false,
            host_label: "尚未连接".to_owned(),
            active_transport: String::new(),
            lan_is_usb_ip: false,
            client_supports_hevc444: false,
            active_codec: String::new(),
            active_resolution: String::new(),
            fps: 0,
            bitrate_mbps: 0.0,
            link_rtt_ms: -1.0,
            decode_avg_ms: -1.0,
            app_version_name: String::new(),
            device_model: String::new(),
            default_connect_mode: MODE_STAY_HOME.to_owned(),
            last_work_mode: String::new(),
            measured_bitrate_kbps: 0.0,
            target_bitrate_kbps: 0,
            client_receive_window_fps: 0.0,
            client_submit_window_fps: 0.0,
            client_render_window_fps: 0.0,
            keyframe_count: 0,
            keyframe_window: 0,
            mft_congestion: 0,
            mft_congestion_window: 0,
            mft_congestion_applicable: None,
            idr_reject: 0,
            idr_reject_window: 0,
            unrecoverable: 0,
            unrecoverable_window: 0,
            udp_bytes_received: 0,
            udp_data_bytes_received: 0,
            udp_fec_bytes_received: 0,
            udp_bytes_window: 0,
            udp_data_bytes_window: 0,
            udp_fec_bytes_window: 0,
            tcp_bytes_received: 0,
            tcp_bytes_sent: 0,
            tcp_bytes_window: 0,
            tcp_fallback_frames: 0,
            tcp_video_frames: 0,
            recovery_requests: 0,
            recovery_peer_requests: 0,
            recovery_congestion_requests: 0,
            recovery_client_requests: 0,
            recovery_completed: 0,
            recovery_superseded: 0,
            recovery_pending: 0,
            recovery_last_wait_ns: 0,
            recovery_max_wait_ns: 0,
            recovery_last_source: "none".to_owned(),
            last_disconnect_valid: false,
            last_disconnect_reason: String::new(),
            last_disconnect_generation: 0,
            last_disconnect_link_id: 0,
            last_disconnect_at_unix_ms: 0,
            reconnect_attempts: 0,
            reconnect_completed: 0,
            reconnect_last_duration_ms: 0,
            reconnect_max_duration_ms: 0,
            reconnect_last_source: String::new(),
            decoder_push_jitter_3x: 0,
            decoder_out_jitter_3x: 0,
            decoder_win_push_jitter_3x: 0,
            decoder_win_out_jitter_3x: 0,
        }
    }
}

#[derive(Debug, Clone, PartialEq)]
pub struct HealthInput {
    pub connected: bool,
    pub frame_ready: bool,
    pub channel_label: String,
    pub rtt_ms: f64,
    pub loss_pct: f64,
    pub fps: i32,
    pub target_refresh_hz: f64,
    pub decoder_out_max_gap_ms: f64,
    pub decoder_push_max_gap_ms: f64,
    pub decoder_out_jitter_3x: i64,
    pub decoder_push_jitter_3x: i64,
    pub waiting_for_keyframe: bool,
    pub recovering: bool,
}

impl Default for HealthInput {
    fn default() -> Self {
        Self {
            connected: false,
            frame_ready: false,
            channel_label: "USB".to_owned(),
            rtt_ms: -1.0,
            loss_pct: 0.0,
            fps: 0,
            target_refresh_hz: 60.0,
            decoder_out_max_gap_ms: 0.0,
            decoder_push_max_gap_ms: 0.0,
            decoder_out_jitter_3x: 0,
            decoder_push_jitter_3x: 0,
            waiting_for_keyframe: false,
            recovering: false,
        }
    }
}

#[derive(Debug, Clone, PartialEq)]
pub struct HealthResult {
    pub stability_pct: i32,
    pub title: String,
    pub subtitle: String,
    pub is_unstable: bool,
    pub has_severe_jitter: bool,
    pub has_moderate_jitter: bool,
    pub single_idle_wake_spike: bool,
    pub worst_gap_ms: f64,
}

pub fn evaluate_connection_health(input: &HealthInput) -> HealthResult {
    if !input.connected {
        return HealthResult {
            stability_pct: -1,
            title: "● 等待连接".to_owned(),
            subtitle: "请使用 USB 数据线直连，或在首页通过局域网配对电脑".to_owned(),
            is_unstable: false,
            has_severe_jitter: false,
            has_moderate_jitter: false,
            single_idle_wake_spike: false,
            worst_gap_ms: 0.0,
        };
    }

    let raw_hz = if input.target_refresh_hz.is_finite() && input.target_refresh_hz > 0.0 {
        input.target_refresh_hz
    } else {
        60.0
    };
    let effective_hz = (if raw_hz >= 1000.0 {
        raw_hz / 100.0
    } else {
        raw_hz
    })
    .clamp(24.0, 240.0);
    let ideal_interval_ms = 1000.0 / effective_hz;
    let out_max = if input.decoder_out_max_gap_ms.is_finite() {
        input.decoder_out_max_gap_ms.max(0.0)
    } else {
        0.0
    };
    let push_max = if input.decoder_push_max_gap_ms.is_finite() {
        input.decoder_push_max_gap_ms.max(0.0)
    } else {
        0.0
    };
    let worst_gap_ms = out_max.max(push_max);
    let out_jitter_3x = input.decoder_out_jitter_3x.max(0);
    let push_jitter_3x = input.decoder_push_jitter_3x.max(0);
    let max_jitter_3x = out_jitter_3x.max(push_jitter_3x);
    let loss = if input.loss_pct.is_finite() {
        input.loss_pct.max(0.0)
    } else {
        0.0
    };

    let active_dynamic_stream = input.frame_ready && input.fps >= 15;
    let single_idle_wake_spike = worst_gap_ms >= 500.0 && loss < 0.5 && max_jitter_3x <= 1;
    let severe_jitter = active_dynamic_stream
        && worst_gap_ms >= 35.0_f64.max(ideal_interval_ms * 3.0)
        && !single_idle_wake_spike;
    let moderate_jitter = active_dynamic_stream
        && !severe_jitter
        && !single_idle_wake_spike
        && worst_gap_ms >= 26.0_f64.max(ideal_interval_ms * 2.2);

    let mut stability_pct = ((100.0 - loss).round() as i32).clamp(0, 100);
    if input.recovering || input.waiting_for_keyframe {
        stability_pct = stability_pct.min(70);
    } else if severe_jitter {
        let excess_penalty =
            (((worst_gap_ms / ideal_interval_ms - 2.0) * 5.0).round() as i32).min(25);
        stability_pct = stability_pct.min((85 - excess_penalty).max(40));
    } else if moderate_jitter {
        stability_pct = stability_pct.min(91);
    }

    let ch = if input.channel_label.is_empty() {
        "USB"
    } else {
        input.channel_label.as_str()
    };

    if input.waiting_for_keyframe || input.recovering {
        let subtitle = if input.waiting_for_keyframe {
            format!("{ch} · 正在等待关键帧恢复画面")
        } else {
            format!("{ch} · 正在恢复画面连接")
        };
        return HealthResult {
            stability_pct,
            title: "● 存在波动".to_owned(),
            subtitle,
            is_unstable: true,
            has_severe_jitter: severe_jitter,
            has_moderate_jitter: moderate_jitter,
            single_idle_wake_spike,
            worst_gap_ms,
        };
    }

    if severe_jitter {
        return HealthResult {
            stability_pct,
            title: "● 存在波动".to_owned(),
            subtitle: format!("{ch} · 帧间隔波动较大（峰值 {worst_gap_ms:.1} ms）"),
            is_unstable: true,
            has_severe_jitter: true,
            has_moderate_jitter: false,
            single_idle_wake_spike,
            worst_gap_ms,
        };
    }

    if input.frame_ready
        && !moderate_jitter
        && (input.rtt_ms < 0.0 || input.rtt_ms <= 15.0)
        && stability_pct >= 98
    {
        let subtitle = if input.fps > 0 {
            format!("{ch} · {} FPS 流畅运行", input.fps)
        } else {
            format!("{ch} · 正在同步画面参数")
        };
        return HealthResult {
            stability_pct,
            title: "● 连接非常稳定".to_owned(),
            subtitle,
            is_unstable: false,
            has_severe_jitter: false,
            has_moderate_jitter: false,
            single_idle_wake_spike,
            worst_gap_ms,
        };
    }

    if input.frame_ready && (input.rtt_ms < 0.0 || input.rtt_ms <= 35.0) && stability_pct >= 91 {
        let subtitle = if moderate_jitter {
            let fps_part = if input.fps > 0 {
                format!("{} FPS · ", input.fps)
            } else {
                String::new()
            };
            format!("{ch} · {fps_part}帧间隔偶有波动（峰值 {worst_gap_ms:.1} ms）")
        } else if input.fps > 0 {
            format!("{ch} · {} FPS 稳定运行", input.fps)
        } else {
            format!("{ch} · 正在同步画面参数")
        };
        return HealthResult {
            stability_pct,
            title: "● 连接良好".to_owned(),
            subtitle,
            is_unstable: false,
            has_severe_jitter: false,
            has_moderate_jitter: moderate_jitter,
            single_idle_wake_spike,
            worst_gap_ms,
        };
    }

    let subtitle = if input.frame_ready && input.fps > 0 {
        format!("{ch} · {} FPS · 链路存在波动", input.fps)
    } else {
        format!("{ch} · 正在同步画面参数")
    };
    HealthResult {
        stability_pct,
        title: "● 存在波动".to_owned(),
        subtitle,
        is_unstable: true,
        has_severe_jitter: false,
        has_moderate_jitter: moderate_jitter,
        single_idle_wake_spike,
        worst_gap_ms,
    }
}

pub fn classify_client_connection_fault(signals: &DiagnosticSignals) -> FaultAttribution {
    if signals.frame_ready || signals.session_stage == "streaming" {
        return FaultAttribution::none();
    }

    let msg_lower = signals.link_message.to_lowercase();
    let fail_lower = signals.engine_failure.to_lowercase();
    let err_lower = signals.engine_error.to_lowercase();
    let state_lower = if signals.link_state.is_empty() {
        "searching".to_owned()
    } else {
        signals.link_state.to_lowercase()
    };

    if signals.disconnected
        && (fail_lower == "system_sleep"
            || msg_lower.contains("system_sleep")
            || err_lower.contains("system_sleep"))
    {
        return FaultAttribution {
            kind: FaultKind::HostSleepRecovery,
            is_warning: false,
            badge_text: "主机休眠".to_owned(),
            title: "电脑已进入休眠或锁屏".to_owned(),
            detail: "电脑唤醒后将自动重连并恢复画面，无需拔插 USB 数据线。".to_owned(),
        };
    }

    if state_lower == "error" {
        if msg_lower.contains("permission") || msg_lower.contains("授权") {
            return FaultAttribution {
                kind: FaultKind::DeviceAuthPending,
                is_warning: true,
                badge_text: "待授权".to_owned(),
                title: "需要 USB 配件授权".to_owned(),
                detail: "请点按「重试连接」，并在系统提示弹窗中勾选允许访问 USB 配件。".to_owned(),
            };
        }
        if msg_lower.contains("busy")
            || msg_lower.contains("claim")
            || msg_lower.contains("occupied")
        {
            return FaultAttribution {
                kind: FaultKind::PortOccupiedOrBusy,
                is_warning: true,
                badge_text: "端口占用".to_owned(),
                title: "USB 配件接口暂时被占用".to_owned(),
                detail: "请检查电脑端是否有 adb、hdc 或手机助手占用 USB 通道，关闭冲突进程后重试；Windows 端请确认已绑定 WinUSB。".to_owned(),
            };
        }
        return FaultAttribution {
            kind: FaultKind::CableOrHostUnready,
            is_warning: true,
            badge_text: "连接异常".to_owned(),
            title: "暂未建立 USB 扩展连接".to_owned(),
            detail: "请确认电脑端已启动「桌伴副屏」（Windows 若提示缺驱动请一键绑定 WinUSB），并使用支持数据传输的 USB 数据线重试。".to_owned(),
        };
    }

    if state_lower == "authorizing" {
        if signals.authorizing_elapsed_ms >= 8000 {
            let sec = signals.authorizing_elapsed_ms / 1000;
            return FaultAttribution {
                kind: FaultKind::DeviceAuthPending,
                is_warning: true,
                badge_text: "待授权".to_owned(),
                title: "请在系统弹窗中点击「允许访问」".to_owned(),
                detail: format!(
                    "已等待 USB 配件权限确认 {sec} 秒；请确认解锁设备并在系统授权框中点击「允许」。"
                ),
            };
        }
        return FaultAttribution {
            kind: FaultKind::DeviceAuthPending,
            is_warning: false,
            badge_text: "待授权".to_owned(),
            title: "正在等待 USB 配件授权".to_owned(),
            detail: "请在系统提示弹窗中点击允许，建立高速 USB 配件通信通道。".to_owned(),
        };
    }

    if signals.disconnected {
        if signals.user_disconnected {
            return FaultAttribution {
                kind: FaultKind::None,
                is_warning: false,
                badge_text: "已断开".to_owned(),
                title: "连接已断开".to_owned(),
                detail: "已手动断开 USB 会话。无需拔插数据线，点击「重新连接」即可恢复。"
                    .to_owned(),
            };
        }
        if signals.peer_disconnected {
            return FaultAttribution {
                kind: FaultKind::None,
                is_warning: false,
                badge_text: "已断开".to_owned(),
                title: "连接已断开".to_owned(),
                detail: "电脑端已主动断开连接。无需拔插数据线，点击「重新连接」即可直接恢复。"
                    .to_owned(),
            };
        }
        if fail_lower == "hello_timeout" || err_lower.contains("hello") {
            return FaultAttribution {
                kind: FaultKind::DeviceAuthPending,
                is_warning: true,
                badge_text: "握手超时".to_owned(),
                title: "桌面端握手响应超时".to_owned(),
                detail: "USB 配件已连接但尚未收到电脑端响应。请确认电脑端「桌伴副屏」处于监听状态；Windows 若持续卡住，请排查 adb/hdc 占用或绑定 WinUSB。".to_owned(),
            };
        }
        return FaultAttribution {
            kind: FaultKind::CableOrHostUnready,
            is_warning: true,
            badge_text: "连接中断".to_owned(),
            title: "有线投屏会话已中断".to_owned(),
            detail: "与电脑端的 USB 会话意外中断（如电脑休眠、拔线或进程占用）。请检查线缆或点击「重新连接」恢复。".to_owned(),
        };
    }

    if state_lower == "searching" && signals.waiting_elapsed_ms >= 6000 {
        let sec = signals.waiting_elapsed_ms / 1000;
        return FaultAttribution {
            kind: FaultKind::CableOrHostUnready,
            is_warning: false,
            badge_text: "待就绪".to_owned(),
            title: "暂未检测到电脑端数据通道".to_owned(),
            detail: format!(
                "已等待 {sec} 秒仍未收到桌面端握手。请确认：① 电脑端「桌伴副屏」已启动；② 使用非仅充电的 USB 数据线；③ 未被 adb / hdc / 手机助手独占接口（Windows 需绑定 WinUSB）。"
            ),
        };
    }

    FaultAttribution::none()
}

pub fn format_transport_label(transport: &str) -> &'static str {
    match transport.trim() {
        "lan_usb_ip_udp_fec" | "usb_ip_udp_fec" => "USB 共享网络 (UDP+FEC)",
        "lan_usb_ip_tcp" | "usb_ip_tcp" => "USB 共享网络 (TCP)",
        "lan_usb_ip" | "usb_ip" => "USB 共享网络",
        "lan_udp_fec" | "lan_udp" => "局域网 (UDP+FEC)",
        "lan_tcp" => "局域网 (TCP)",
        "lan_connecting" => "局域网连接中",
        "lan" => "局域网",
        "usb" | "usb_aoa" => "USB 直连 (AOA)",
        _ => "未知链路",
    }
}

pub fn build_diagnostic_summary(
    signals: &DiagnosticSignals,
    attribution: &FaultAttribution,
) -> String {
    let platform = if signals.client_platform.trim().is_empty() {
        "Android"
    } else {
        signals.client_platform.trim()
    };
    let app_ver = if signals.app_version_name.is_empty() {
        "unknown".to_owned()
    } else {
        format!("v{}", signals.app_version_name)
    };
    let model = if signals.device_model.is_empty() {
        platform
    } else {
        signals.device_model.as_str()
    };
    let codec = if signals.active_codec.is_empty() {
        "none"
    } else {
        signals.active_codec.as_str()
    };
    let res = if signals.active_resolution.is_empty() {
        "none"
    } else {
        signals.active_resolution.as_str()
    };
    let rtt = if signals.link_rtt_ms.is_finite() && signals.link_rtt_ms >= 0.0 {
        format!("{:.1}ms", signals.link_rtt_ms)
    } else {
        "--".to_owned()
    };
    let dec = if signals.decode_avg_ms.is_finite() && signals.decode_avg_ms >= 0.0 {
        format!("{:.2}ms", signals.decode_avg_ms)
    } else {
        "--".to_owned()
    };
    let session_stage = if signals.session_stage.is_empty() {
        "none"
    } else {
        signals.session_stage.as_str()
    };
    let failure = if signals.engine_failure.is_empty() {
        "none"
    } else {
        signals.engine_failure.as_str()
    };
    let error = if signals.engine_error.is_empty() {
        "none"
    } else {
        signals.engine_error.as_str()
    };
    let disconnect_reason = if signals.last_disconnect_reason.is_empty() {
        "none"
    } else {
        signals.last_disconnect_reason.as_str()
    };
    let reconnect_source = if signals.reconnect_last_source.is_empty() {
        "none"
    } else {
        signals.reconnect_last_source.as_str()
    };
    let recovery_source = if signals.recovery_last_source.is_empty() {
        "none"
    } else {
        signals.recovery_last_source.as_str()
    };

    let mut out = String::with_capacity(1024);
    let _ = writeln!(out, "[DeskMate {platform} Client Diagnostics]");
    let _ = writeln!(out, "App: DeskMate {app_ver} ({model})");
    if attribution.title.is_empty() {
        let _ = writeln!(out, "FaultKind: {}", attribution.kind.id());
    } else {
        let _ = writeln!(
            out,
            "FaultKind: {} · {}",
            attribution.kind.id(),
            attribution.title
        );
    }
    let _ = writeln!(
        out,
        "LinkState: {} ({})",
        signals.link_state, signals.link_message
    );
    let _ = writeln!(
        out,
        "SessionStage: {session_stage}, FrameReady: {}",
        signals.frame_ready
    );
    let _ = writeln!(out, "Host: {}", signals.host_label);
    if !signals.active_transport.is_empty() {
        let label = format_transport_label(&signals.active_transport);
        if signals.lan_is_usb_ip {
            let _ = writeln!(
                out,
                "Transport: {label} ({}, usbIp=true)",
                signals.active_transport
            );
        } else {
            let _ = writeln!(out, "Transport: {label} ({})", signals.active_transport);
        }
    }
    let _ = writeln!(
        out,
        "Capabilities: hevc444={}",
        if signals.client_supports_hevc444 {
            "supported"
        } else {
            "unsupported"
        }
    );
    let _ = writeln!(
        out,
        "Stream: codec={codec}, res={res}, fps={}, bitrate={:.1}Mbps",
        signals.fps, signals.bitrate_mbps
    );
    let _ = writeln!(out, "Latency: usbRtt={rtt}, decode={dec}");
    let _ = writeln!(
        out,
        "AuthorizingElapsedMs: {}, WaitingElapsedMs: {}",
        signals.authorizing_elapsed_ms, signals.waiting_elapsed_ms
    );
    let _ = writeln!(
        out,
        "DefaultConnectMode: {}, LastWorkMode: {}",
        diagnostic_preference_label(&signals.default_connect_mode),
        diagnostic_last_work_mode_label(&signals.last_work_mode)
    );
    let _ = writeln!(out, "Failure: {failure}");
    let _ = writeln!(out, "Error: {error}");
    let _ = writeln!(
        out,
        "Bitrate: measured={:.1}kbps, targetCap={}kbps (client_max_cap; host ABR target unavailable)",
        signals.measured_bitrate_kbps, signals.target_bitrate_kbps
    );
    let _ = writeln!(
        out,
        "Stages: receive={:.1}fps, submit={:.1}fps, render={:.1}fps",
        signals.client_receive_window_fps,
        signals.client_submit_window_fps,
        signals.client_render_window_fps
    );
    let _ = writeln!(
        out,
        "TransportBytes: udp={} (data={}, fec={}), tcpRx={}, tcpTx={}, tcpFallback={}, tcpVideo={}",
        signals.udp_bytes_received,
        signals.udp_data_bytes_received,
        signals.udp_fec_bytes_received,
        signals.tcp_bytes_received,
        signals.tcp_bytes_sent,
        signals.tcp_fallback_frames,
        signals.tcp_video_frames
    );
    let mft_note = match signals.mft_congestion_applicable {
        Some(true) => "applicable=yes".to_owned(),
        Some(false) => "applicable=no".to_owned(),
        None => format!("n/a on {platform}"),
    };
    let _ = writeln!(
        out,
        "Counters: kf={}(win={}), mftCong={}(win={}, {mft_note}), idrReject={}(win={}), unrec={}(win={})",
        signals.keyframe_count,
        signals.keyframe_window,
        signals.mft_congestion,
        signals.mft_congestion_window,
        signals.idr_reject,
        signals.idr_reject_window,
        signals.unrecoverable,
        signals.unrecoverable_window
    );
    let _ = writeln!(
        out,
        "Recovery: requests={} peer={} congestion={} client={} completed={} superseded={} pending={} lastWaitNs={} maxWaitNs={} lastSource={recovery_source}",
        signals.recovery_requests,
        signals.recovery_peer_requests,
        signals.recovery_congestion_requests,
        signals.recovery_client_requests,
        signals.recovery_completed,
        signals.recovery_superseded,
        signals.recovery_pending,
        signals.recovery_last_wait_ns,
        signals.recovery_max_wait_ns
    );
    let _ = writeln!(
        out,
        "Disconnect: valid={} reason={disconnect_reason} generation={} linkId={} atUnixMs={}",
        signals.last_disconnect_valid,
        signals.last_disconnect_generation,
        signals.last_disconnect_link_id,
        signals.last_disconnect_at_unix_ms
    );
    let _ = writeln!(
        out,
        "Reconnect: attempts={} completed={} lastMs={} maxMs={} lastSource={reconnect_source}",
        signals.reconnect_attempts,
        signals.reconnect_completed,
        signals.reconnect_last_duration_ms,
        signals.reconnect_max_duration_ms
    );
    let _ = write!(
        out,
        "Jitter3x: out={}(win={}) push={}(win={})",
        signals.decoder_out_jitter_3x,
        signals.decoder_win_out_jitter_3x,
        signals.decoder_push_jitter_3x,
        signals.decoder_win_push_jitter_3x
    );
    out
}

#[cfg(test)]
mod tests {
    use super::format_transport_label;

    #[test]
    fn format_transport_label_handles_canonical_and_legacy_tags() {
        assert_eq!(
            format_transport_label("lan_usb_ip_udp_fec"),
            "USB 共享网络 (UDP+FEC)"
        );
        assert_eq!(
            format_transport_label("usb_ip_udp_fec"),
            "USB 共享网络 (UDP+FEC)"
        );
        assert_eq!(
            format_transport_label("lan_usb_ip_tcp"),
            "USB 共享网络 (TCP)"
        );
        assert_eq!(format_transport_label("usb_ip_tcp"), "USB 共享网络 (TCP)");
        assert_eq!(format_transport_label("lan_usb_ip"), "USB 共享网络");
        assert_eq!(format_transport_label("usb_ip"), "USB 共享网络");
        assert_eq!(format_transport_label("lan_udp_fec"), "局域网 (UDP+FEC)");
        assert_eq!(format_transport_label("lan_tcp"), "局域网 (TCP)");
        assert_eq!(format_transport_label("lan_connecting"), "局域网连接中");
        assert_eq!(format_transport_label("lan"), "局域网");
        assert_eq!(format_transport_label("usb"), "USB 直连 (AOA)");
    }
}
