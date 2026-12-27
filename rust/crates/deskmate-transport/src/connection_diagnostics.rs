//! Rule-based USB/AOA connection fault attribution and diagnostic summaries.

use std::fmt::Write as _;

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
#[repr(u8)]
pub enum DiagnosticHostPlatform {
    #[default]
    MacOS = 0,
    Windows = 1,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
#[repr(u8)]
pub enum ConnectionFaultKind {
    #[default]
    None = 0,
    ChargingOnlyCable = 1,
    DeviceAuthPending = 2,
    PortOccupied = 3,
    WindowsMissingWinUsb = 4,
    SuspectedNonAoa = 5,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
#[repr(u8)]
pub enum ConnectionFaultAction {
    #[default]
    None = 0,
    RetryReconnect = 1,
    CopyStopCommand = 2,
    KillOccupiedProcess = 3,
    BindWinUsb = 4,
    CopyDiagnostic = 5,
}

#[derive(Debug, Clone, PartialEq, Eq, Default)]
pub struct ConnectionDiagnosticSignals {
    pub platform: DiagnosticHostPlatform,
    pub service_running: bool,
    pub dry_run: bool,
    pub system_sleeping: bool,

    pub has_active_streaming_session: bool,
    pub has_healthy_active_session: bool,
    pub has_blocked_device: bool,
    pub has_manually_disconnected_device: bool,

    pub in_awaiting_client_hello: bool,
    pub awaiting_client_hello_ms: i64,
    pub waiting_elapsed_ms: i64,

    pub has_enumerated_mobile_or_accessory: bool,
    pub has_pnp_aoa_node: bool,
    pub windows_missing_winusb: bool,
    pub port_busy_error: bool,
    pub occupying_processes: Vec<String>,

    pub consecutive_aoa_protocol_failures: u32,
    pub suspected_device_label: String,
    pub active_device_label: String,
    pub last_usb_error: String,
    pub host_os_version: String,
    pub app_version: String,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct ConnectionFaultAttribution {
    pub kind: ConnectionFaultKind,
    pub action: ConnectionFaultAction,
    pub is_warning: bool,
    pub kind_id: String,
    pub title: String,
    pub message: String,
    pub action_label: String,
    pub stop_command: String,
    pub diagnostic_summary: String,
}

impl Default for ConnectionFaultAttribution {
    fn default() -> Self {
        Self {
            kind: ConnectionFaultKind::None,
            action: ConnectionFaultAction::None,
            is_warning: false,
            kind_id: "none".to_string(),
            title: String::new(),
            message: String::new(),
            action_label: String::new(),
            stop_command: String::new(),
            diagnostic_summary: String::new(),
        }
    }
}

#[must_use]
pub const fn connection_fault_kind_id(kind: ConnectionFaultKind) -> &'static str {
    match kind {
        ConnectionFaultKind::None => "none",
        ConnectionFaultKind::ChargingOnlyCable => "charging_only_cable",
        ConnectionFaultKind::DeviceAuthPending => "device_auth_pending",
        ConnectionFaultKind::PortOccupied => "port_occupied",
        ConnectionFaultKind::WindowsMissingWinUsb => "windows_missing_winusb",
        ConnectionFaultKind::SuspectedNonAoa => "suspected_non_aoa",
    }
}

fn join_processes(processes: &[String]) -> String {
    let mut joined = String::new();
    for name in processes {
        if name.is_empty() {
            continue;
        }
        if !joined.is_empty() {
            joined.push('、');
        }
        joined.push_str(name);
    }
    joined
}

fn build_macos_stop_command(processes: &[String]) -> String {
    let mut has_adb = false;
    let mut has_hdc = false;
    let mut has_aft = false;
    let mut has_hisuite = false;
    let mut has_scrcpy = false;
    for raw in processes {
        let lower = raw.to_ascii_lowercase();
        if lower.contains("adb") {
            has_adb = true;
        } else if lower.contains("hdc") {
            has_hdc = true;
        } else if lower.contains("android file transfer") {
            has_aft = true;
        } else if lower.contains("hisuite") {
            has_hisuite = true;
        } else if lower.contains("scrcpy") {
            has_scrcpy = true;
        }
    }

    let mut cmds = Vec::new();
    if has_adb {
        cmds.push("adb kill-server");
    }
    if has_hdc {
        cmds.push("hdc kill");
    }
    if has_scrcpy {
        cmds.push("pkill -x scrcpy");
    }
    if has_aft {
        cmds.push("pkill -f \"Android File Transfer\"");
    }
    if has_hisuite {
        cmds.push("pkill -fi hisuite");
    }
    cmds.join(" && ")
}

const fn platform_label(platform: DiagnosticHostPlatform) -> &'static str {
    match platform {
        DiagnosticHostPlatform::Windows => "Windows Host",
        DiagnosticHostPlatform::MacOS => "macOS Host",
    }
}

#[must_use]
pub fn format_connection_diagnostic_summary(
    signals: &ConnectionDiagnosticSignals,
    attribution: &ConnectionFaultAttribution,
) -> String {
    let mut out = String::new();
    out.push_str("[DeskMate Connection Diagnostics]\n");
    let _ = write!(out, "Host: {}", platform_label(signals.platform));
    if !signals.app_version.is_empty() {
        let _ = write!(out, " v{}", signals.app_version);
    }
    if !signals.host_os_version.is_empty() {
        let _ = write!(out, " ({})", signals.host_os_version);
    }
    out.push('\n');
    let _ = writeln!(
        out,
        "FaultKind: {}",
        connection_fault_kind_id(attribution.kind)
    );
    if !attribution.title.is_empty() {
        let _ = writeln!(out, "FaultTitle: {}", attribution.title);
    }
    let _ = writeln!(
        out,
        "ServiceRunning: {}, DryRun: {}, Sleeping: {}",
        signals.service_running, signals.dry_run, signals.system_sleeping
    );
    let _ = writeln!(
        out,
        "Streaming: {}, HealthySession: {}, AwaitingHello: {} ({} ms)",
        signals.has_active_streaming_session,
        signals.has_healthy_active_session,
        signals.in_awaiting_client_hello,
        signals.awaiting_client_hello_ms
    );
    let _ = writeln!(
        out,
        "WaitingElapsedMs: {}, EnumeratedMobileOrAoa: {}, PnpAoaNode: {}",
        signals.waiting_elapsed_ms,
        signals.has_enumerated_mobile_or_accessory,
        signals.has_pnp_aoa_node
    );
    let _ = writeln!(
        out,
        "WindowsMissingWinUsb: {}, PortBusyError: {}, ConsecutiveAoaProtocolFailures: {}",
        signals.windows_missing_winusb,
        signals.port_busy_error,
        signals.consecutive_aoa_protocol_failures
    );
    if !signals.occupying_processes.is_empty() {
        let _ = writeln!(
            out,
            "OccupyingProcesses: {}",
            join_processes(&signals.occupying_processes)
        );
    }
    if !signals.active_device_label.is_empty() {
        let _ = writeln!(out, "ActiveDevice: {}", signals.active_device_label);
    }
    if !signals.suspected_device_label.is_empty() {
        let _ = writeln!(out, "SuspectedDevice: {}", signals.suspected_device_label);
    }
    if !signals.last_usb_error.is_empty() {
        let _ = writeln!(out, "LastUsbError: {}", signals.last_usb_error);
    }
    out
}

#[must_use]
pub fn classify_connection_fault(
    signals: &ConnectionDiagnosticSignals,
) -> ConnectionFaultAttribution {
    let mut result = ConnectionFaultAttribution::default();

    if !signals.service_running
        || signals.dry_run
        || signals.system_sleeping
        || signals.has_active_streaming_session
        || signals.has_healthy_active_session
    {
        result.kind = ConnectionFaultKind::None;
        result.kind_id = connection_fault_kind_id(result.kind).to_string();
        result.diagnostic_summary = format_connection_diagnostic_summary(signals, &result);
        return result;
    }

    // Priority 1 (Windows): 18D1:2D0x present without WinUSB/UsbDk driver.
    if signals.platform == DiagnosticHostPlatform::Windows && signals.windows_missing_winusb {
        result.kind = ConnectionFaultKind::WindowsMissingWinUsb;
        result.kind_id = connection_fault_kind_id(result.kind).to_string();
        result.is_warning = true;
        result.action = ConnectionFaultAction::BindWinUsb;
        result.action_label = "可选：绑定 WinUSB".to_string();
        result.title = "未安装 USB AOA 驱动（可选，推荐免驱 USB 共享网络）".to_string();
        result.message = "Windows 不再强制安装 AOA / WinUSB / UsbDk 驱动。\
推荐在手机/平板中开启「USB 网络共享」，Windows 原生免驱即可高速直连；\
仅在希望使用传统 USB AOA 通道时，才需点击「可选：绑定 WinUSB」或安装 UsbDk。"
            .to_string();
        result.diagnostic_summary = format_connection_diagnostic_summary(signals, &result);
        return result;
    }

    // Priority 2: Port occupied — strictly gated on a real USB busy/exclusive
    // access error so running adb/hdc never causes false positives when AOA
    // coexists cleanly on its own interface.
    if signals.port_busy_error {
        result.kind = ConnectionFaultKind::PortOccupied;
        result.kind_id = connection_fault_kind_id(result.kind).to_string();
        result.is_warning = true;
        let proc_names = join_processes(&signals.occupying_processes);
        result.title = "USB 接口访问受阻".to_string();
        if !proc_names.is_empty() {
            if signals.platform == DiagnosticHostPlatform::Windows {
                result.action = ConnectionFaultAction::KillOccupiedProcess;
                result.action_label = "一键关闭占用进程".to_string();
                result.message = format!(
                    "USB 接口返回占用错误，检测到后台正在运行 {proc_names}，可能是导致访问受阻的原因。\
可点击「一键关闭占用进程」尝试释放，或确认无其他程序独占该设备后重试。"
                );
            } else {
                result.stop_command = build_macos_stop_command(&signals.occupying_processes);
                if !result.stop_command.is_empty() {
                    result.action = ConnectionFaultAction::CopyStopCommand;
                    result.action_label = "复制停服命令".to_string();
                    result.message = format!(
                        "USB 接口返回占用错误，检测到后台正在运行 {proc_names}，可能是导致访问受阻的原因。\
可点击「复制停服命令」在终端执行 `{}`，或退出可能独占该设备的程序后重试。",
                        result.stop_command
                    );
                } else {
                    result.action = ConnectionFaultAction::RetryReconnect;
                    result.action_label = "重新扫描".to_string();
                    result.message = format!(
                        "USB 接口返回占用错误，检测到后台正在运行 {proc_names}，可能是导致访问受阻的原因。\
请退出可能独占该设备的程序后点击「重新扫描」。"
                    );
                }
            }
        } else {
            result.stop_command.clear();
            result.action = ConnectionFaultAction::RetryReconnect;
            result.action_label = "重新扫描".to_string();
            result.message = "USB 接口访问受阻，可能正被其他程序占用。\
请关闭其他设备管理或调试工具，或重新插拔数据线后点击「重新扫描」。"
                .to_string();
        }
        result.diagnostic_summary = format_connection_diagnostic_summary(signals, &result);
        return result;
    }

    // Priority 3: Device switched to AOA and waiting for user consent >= 8s.
    if signals.in_awaiting_client_hello && signals.awaiting_client_hello_ms >= 8000 {
        result.kind = ConnectionFaultKind::DeviceAuthPending;
        result.kind_id = connection_fault_kind_id(result.kind).to_string();
        result.is_warning = true;
        result.action = ConnectionFaultAction::RetryReconnect;
        result.action_label = "重新握手".to_string();
        let waited_sec = signals.awaiting_client_hello_ms / 1000;
        result.title = "请在手机或平板上点击「允许访问」".to_string();
        result.message = format!(
            "有线配件通道已建立，正在等待移动设备确认 USB 配件授权并启动桌伴副屏（已等待 {waited_sec} 秒）。\
请解锁设备并在弹窗中点击「允许」或「确定」。"
        );
        result.diagnostic_summary = format_connection_diagnostic_summary(signals, &result);
        return result;
    }

    // Priority 4: Mobile/candidate device repeatedly rejects AOA GET_PROTOCOL (51) >= 2 times.
    if signals.has_enumerated_mobile_or_accessory
        && !signals.port_busy_error
        && !signals.windows_missing_winusb
        && signals.consecutive_aoa_protocol_failures >= 2
    {
        result.kind = ConnectionFaultKind::SuspectedNonAoa;
        result.kind_id = connection_fault_kind_id(result.kind).to_string();
        result.is_warning = true;
        result.action = ConnectionFaultAction::CopyDiagnostic;
        result.action_label = "复制诊断摘要".to_string();
        let device_label = if !signals.suspected_device_label.is_empty() {
            signals.suspected_device_label.as_str()
        } else if !signals.active_device_label.is_empty() {
            signals.active_device_label.as_str()
        } else {
            "当前移动设备"
        };
        result.title = "疑似设备不支持 AOA 有线副屏协议".to_string();
        result.message = format!(
            "已识别到「{device_label}」，但连续 {} 次请求 AOA 配件协议（GET_PROTOCOL 51）均被设备拒绝。\
部分系统精简了 AOA 配件支持；可复制诊断摘要用于排查反馈。",
            signals.consecutive_aoa_protocol_failures
        );
        result.diagnostic_summary = format_connection_diagnostic_summary(signals, &result);
        return result;
    }

    // Priority 5: Gentle hint after grace period >= 6s when no mobile data path is present.
    if !signals.has_blocked_device
        && !signals.has_manually_disconnected_device
        && !signals.in_awaiting_client_hello
        && !signals.has_enumerated_mobile_or_accessory
        && !signals.has_pnp_aoa_node
        && signals.waiting_elapsed_ms >= 6000
    {
        result.kind = ConnectionFaultKind::ChargingOnlyCable;
        result.kind_id = connection_fault_kind_id(result.kind).to_string();
        result.is_warning = false;
        result.action = ConnectionFaultAction::RetryReconnect;
        result.action_label = "重新扫描".to_string();
        result.title = "暂未发现设备数据通道（请检查是否使用仅充电线）".to_string();
        result.message = "服务已在监听 USB 连接，但未识别到支持数据传输的手机或平板。\
请确认使用支持数据传输的 USB 线缆、重新插拔接头，并在手机通知栏切换为文件传输或 MIDI 模式。"
            .to_string();
        result.diagnostic_summary = format_connection_diagnostic_summary(signals, &result);
        return result;
    }

    result.kind = ConnectionFaultKind::None;
    result.kind_id = connection_fault_kind_id(result.kind).to_string();
    result.diagnostic_summary = format_connection_diagnostic_summary(signals, &result);
    result
}
