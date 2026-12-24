#include "deskmate/platform/connection_diagnostics.hpp"

#include <algorithm>
#include <cctype>
#include <sstream>

namespace deskmate::platform {

namespace {

std::string to_lower_ascii(std::string value) {
  std::transform(value.begin(), value.end(), value.begin(),
                 [](unsigned char ch) {
                   return static_cast<char>(std::tolower(ch));
                 });
  return value;
}

std::string join_processes(const std::vector<std::string>& processes) {
  std::string joined;
  for (const auto& name : processes) {
    if (name.empty()) {
      continue;
    }
    if (!joined.empty()) {
      joined += "、";
    }
    joined += name;
  }
  return joined;
}

std::string build_macos_stop_command(const std::vector<std::string>& processes) {
  bool has_adb = false;
  bool has_hdc = false;
  bool has_aft = false;
  bool has_hisuite = false;
  bool has_scrcpy = false;
  for (const auto& raw : processes) {
    const std::string lower = to_lower_ascii(raw);
    if (lower.find("adb") != std::string::npos) {
      has_adb = true;
    } else if (lower.find("hdc") != std::string::npos) {
      has_hdc = true;
    } else if (lower.find("android file transfer") != std::string::npos) {
      has_aft = true;
    } else if (lower.find("hisuite") != std::string::npos) {
      has_hisuite = true;
    } else if (lower.find("scrcpy") != std::string::npos) {
      has_scrcpy = true;
    }
  }

  std::vector<std::string> cmds;
  if (has_adb) {
    cmds.emplace_back("adb kill-server");
  }
  if (has_hdc) {
    cmds.emplace_back("hdc kill");
  }
  if (has_scrcpy) {
    cmds.emplace_back("pkill -x scrcpy");
  }
  if (has_aft) {
    cmds.emplace_back("pkill -f \"Android File Transfer\"");
  }
  if (has_hisuite) {
    cmds.emplace_back("pkill -fi hisuite");
  }
  if (cmds.empty()) {
    return "";
  }
  std::string out;
  for (const auto& cmd : cmds) {
    if (!out.empty()) {
      out += " && ";
    }
    out += cmd;
  }
  return out;
}

const char* platform_label(DiagnosticHostPlatform platform) noexcept {
  return platform == DiagnosticHostPlatform::Windows ? "Windows Host" : "macOS Host";
}

}  // namespace

const char* connection_fault_kind_id(ConnectionFaultKind kind) noexcept {
  switch (kind) {
    case ConnectionFaultKind::None:
      return "none";
    case ConnectionFaultKind::ChargingOnlyCable:
      return "charging_only_cable";
    case ConnectionFaultKind::DeviceAuthPending:
      return "device_auth_pending";
    case ConnectionFaultKind::PortOccupied:
      return "port_occupied";
    case ConnectionFaultKind::WindowsMissingWinUsb:
      return "windows_missing_winusb";
    case ConnectionFaultKind::SuspectedNonAoa:
      return "suspected_non_aoa";
  }
  return "none";
}

std::string format_connection_diagnostic_summary(
    const ConnectionDiagnosticSignals& signals,
    const ConnectionFaultAttribution& attribution) {
  std::ostringstream out;
  out << "[DeskMate Connection Diagnostics]\n";
  out << "Host: " << platform_label(signals.platform);
  if (!signals.app_version.empty()) {
    out << " v" << signals.app_version;
  }
  if (!signals.host_os_version.empty()) {
    out << " (" << signals.host_os_version << ")";
  }
  out << "\n";
  out << "FaultKind: " << connection_fault_kind_id(attribution.kind) << "\n";
  if (!attribution.title.empty()) {
    out << "FaultTitle: " << attribution.title << "\n";
  }
  out << "ServiceRunning: " << (signals.service_running ? "true" : "false")
      << ", DryRun: " << (signals.dry_run ? "true" : "false")
      << ", Sleeping: " << (signals.system_sleeping ? "true" : "false") << "\n";
  out << "Streaming: " << (signals.has_active_streaming_session ? "true" : "false")
      << ", HealthySession: " << (signals.has_healthy_active_session ? "true" : "false")
      << ", AwaitingHello: " << (signals.in_awaiting_client_hello ? "true" : "false")
      << " (" << signals.awaiting_client_hello_ms << " ms)\n";
  out << "WaitingElapsedMs: " << signals.waiting_elapsed_ms
      << ", EnumeratedMobileOrAoa: "
      << (signals.has_enumerated_mobile_or_accessory ? "true" : "false")
      << ", PnpAoaNode: " << (signals.has_pnp_aoa_node ? "true" : "false") << "\n";
  out << "WindowsMissingWinUsb: " << (signals.windows_missing_winusb ? "true" : "false")
      << ", PortBusyError: " << (signals.port_busy_error ? "true" : "false")
      << ", ConsecutiveAoaProtocolFailures: "
      << signals.consecutive_aoa_protocol_failures << "\n";
  if (!signals.occupying_processes.empty()) {
    out << "OccupyingProcesses: " << join_processes(signals.occupying_processes) << "\n";
  }
  if (!signals.active_device_label.empty()) {
    out << "ActiveDevice: " << signals.active_device_label << "\n";
  }
  if (!signals.suspected_device_label.empty()) {
    out << "SuspectedDevice: " << signals.suspected_device_label << "\n";
  }
  if (!signals.last_usb_error.empty()) {
    out << "LastUsbError: " << signals.last_usb_error << "\n";
  }
  return out.str();
}

ConnectionFaultAttribution classify_connection_fault(
    const ConnectionDiagnosticSignals& signals) {
  ConnectionFaultAttribution result;

  if (!signals.service_running || signals.dry_run || signals.system_sleeping ||
      signals.has_active_streaming_session || signals.has_healthy_active_session) {
    result.kind = ConnectionFaultKind::None;
    result.kind_id = connection_fault_kind_id(result.kind);
    result.diagnostic_summary = format_connection_diagnostic_summary(signals, result);
    return result;
  }

  // Priority 1 (Windows): 18D1:2D0x present without WinUSB/UsbDk driver.
  if (signals.platform == DiagnosticHostPlatform::Windows &&
      signals.windows_missing_winusb) {
    result.kind = ConnectionFaultKind::WindowsMissingWinUsb;
    result.kind_id = connection_fault_kind_id(result.kind);
    result.is_warning = true;
    result.action = ConnectionFaultAction::BindWinUsb;
    result.action_label = "可选：绑定 WinUSB";
    result.title = "未安装 USB AOA 驱动（可选，推荐免驱 USB 共享网络）";
    result.message =
        "Windows 不再强制安装 AOA / WinUSB / UsbDk 驱动。"
        "推荐在手机/平板中开启「USB 网络共享」，Windows 原生免驱即可高速直连；"
        "仅在希望使用传统 USB AOA 通道时，才需点击「可选：绑定 WinUSB」或安装 UsbDk。";
    result.diagnostic_summary = format_connection_diagnostic_summary(signals, result);
    return result;
  }

  // Priority 2: Port occupied — strictly gated on a real USB busy/exclusive
  // access error so running adb/hdc never causes false positives when AOA
  // coexists cleanly on its own interface.
  if (signals.port_busy_error) {
    result.kind = ConnectionFaultKind::PortOccupied;
    result.kind_id = connection_fault_kind_id(result.kind);
    result.is_warning = true;
    const std::string proc_names = join_processes(signals.occupying_processes);
    result.title = "USB 接口访问受阻";
    if (!proc_names.empty()) {
      if (signals.platform == DiagnosticHostPlatform::Windows) {
        result.action = ConnectionFaultAction::KillOccupiedProcess;
        result.action_label = "一键关闭占用进程";
        result.message =
            "USB 接口返回占用错误，检测到后台正在运行 " + proc_names +
            "，可能是导致访问受阻的原因。可点击「一键关闭占用进程」尝试释放，"
            "或确认无其他程序独占该设备后重试。";
      } else {
        result.stop_command = build_macos_stop_command(signals.occupying_processes);
        if (!result.stop_command.empty()) {
          result.action = ConnectionFaultAction::CopyStopCommand;
          result.action_label = "复制停服命令";
          result.message =
              "USB 接口返回占用错误，检测到后台正在运行 " + proc_names +
              "，可能是导致访问受阻的原因。可点击「复制停服命令」在终端执行 `" +
              result.stop_command + "`，或退出可能独占该设备的程序后重试。";
        } else {
          result.action = ConnectionFaultAction::RetryReconnect;
          result.action_label = "重新扫描";
          result.message =
              "USB 接口返回占用错误，检测到后台正在运行 " + proc_names +
              "，可能是导致访问受阻的原因。请退出可能独占该设备的程序后点击「重新扫描」。";
        }
      }
    } else {
      result.stop_command.clear();
      result.action = ConnectionFaultAction::RetryReconnect;
      result.action_label = "重新扫描";
      result.message =
          "USB 接口访问受阻，可能正被其他程序占用。"
          "请关闭其他设备管理或调试工具，或重新插拔数据线后点击「重新扫描」。";
    }
    result.diagnostic_summary = format_connection_diagnostic_summary(signals, result);
    return result;
  }

  // Priority 3: Device switched to AOA and waiting for user consent in awaiting_client_hello >= 8s.
  if (signals.in_awaiting_client_hello && signals.awaiting_client_hello_ms >= 8000) {
    result.kind = ConnectionFaultKind::DeviceAuthPending;
    result.kind_id = connection_fault_kind_id(result.kind);
    result.is_warning = true;
    result.action = ConnectionFaultAction::RetryReconnect;
    result.action_label = "重新握手";
    const long long waited_sec = signals.awaiting_client_hello_ms / 1000;
    result.title = "请在手机或平板上点击「允许访问」";
    result.message =
        "有线配件通道已建立，正在等待移动设备确认 USB 配件授权并启动桌伴副屏"
        "（已等待 " + std::to_string(waited_sec) +
        " 秒）。请解锁设备并在弹窗中点击「允许」或「确定」。";
    result.diagnostic_summary = format_connection_diagnostic_summary(signals, result);
    return result;
  }

  // Priority 4: Mobile/candidate device repeatedly rejects AOA GET_PROTOCOL (51) >= 2 times.
  if (signals.has_enumerated_mobile_or_accessory && !signals.port_busy_error &&
      !signals.windows_missing_winusb &&
      signals.consecutive_aoa_protocol_failures >= 2) {
    result.kind = ConnectionFaultKind::SuspectedNonAoa;
    result.kind_id = connection_fault_kind_id(result.kind);
    result.is_warning = true;
    result.action = ConnectionFaultAction::CopyDiagnostic;
    result.action_label = "复制诊断摘要";
    const std::string device_label =
        signals.suspected_device_label.empty()
            ? (signals.active_device_label.empty() ? "当前移动设备"
                                                   : signals.active_device_label)
            : signals.suspected_device_label;
    result.title = "疑似设备不支持 AOA 有线副屏协议";
    result.message =
        "已识别到「" + device_label +
        "」，但连续 " + std::to_string(signals.consecutive_aoa_protocol_failures) +
        " 次请求 AOA 配件协议（GET_PROTOCOL 51）均被设备拒绝。"
        "部分系统精简了 AOA 配件支持；可复制诊断摘要用于排查反馈。";
    result.diagnostic_summary = format_connection_diagnostic_summary(signals, result);
    return result;
  }

  // Priority 5: Gentle hint after grace period >= 6s when no mobile data path is present.
  if (!signals.has_blocked_device && !signals.has_manually_disconnected_device &&
      !signals.in_awaiting_client_hello && !signals.has_enumerated_mobile_or_accessory &&
      !signals.has_pnp_aoa_node && signals.waiting_elapsed_ms >= 6000) {
    result.kind = ConnectionFaultKind::ChargingOnlyCable;
    result.kind_id = connection_fault_kind_id(result.kind);
    result.is_warning = false;
    result.action = ConnectionFaultAction::RetryReconnect;
    result.action_label = "重新扫描";
    result.title = "暂未发现设备数据通道（请检查是否使用仅充电线）";
    result.message =
        "服务已在监听 USB 连接，但未识别到支持数据传输的手机或平板。"
        "请确认使用支持数据传输的 USB 线缆、重新插拔接头，并在手机通知栏切换为文件传输或 MIDI 模式。";
    result.diagnostic_summary = format_connection_diagnostic_summary(signals, result);
    return result;
  }

  result.kind = ConnectionFaultKind::None;
  result.kind_id = connection_fault_kind_id(result.kind);
  result.diagnostic_summary = format_connection_diagnostic_summary(signals, result);
  return result;
}

}  // namespace deskmate::platform
