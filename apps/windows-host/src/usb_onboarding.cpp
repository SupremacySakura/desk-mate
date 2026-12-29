#include "deskmate/windows/usb_onboarding.hpp"

#include "deskmate/platform/aoa.hpp"
#include "deskmate/platform/update_crypto.hpp"
#include "host_util.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <thread>
#include <unordered_map>
#include <unordered_set>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#include <tlhelp32.h>
#endif

namespace deskmate::windows {
namespace {

std::string to_lower_ascii(std::string_view input) {
  std::string out;
  out.reserve(input.size());
  for (unsigned char ch : input) {
    out.push_back(static_cast<char>(std::tolower(ch)));
  }
  return out;
}

#ifdef _WIN32
std::string trim_ascii(std::string s) {
  while (!s.empty() &&
         std::isspace(static_cast<unsigned char>(s.front())) != 0) {
    s.erase(s.begin());
  }
  while (!s.empty() &&
         std::isspace(static_cast<unsigned char>(s.back())) != 0) {
    s.pop_back();
  }
  return s;
}

std::wstring utf8_to_wide_local(const std::string& text) {
  if (text.empty()) {
    return {};
  }
  const int needed = MultiByteToWideChar(
      CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
  if (needed <= 0) {
    return {};
  }
  std::wstring out(static_cast<std::size_t>(needed), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                      out.data(), needed);
  return out;
}

std::wstring quote_arg_w(const std::wstring& arg) {
  return quote_windows_cli_arg(arg);
}

std::wstring system_exe_path_w(const wchar_t* filename) {
  if (filename == nullptr || filename[0] == L'\0') {
    return {};
  }
  wchar_t sys_dir[MAX_PATH]{};
  const UINT len = GetSystemDirectoryW(sys_dir, MAX_PATH);
  if (len == 0 || len >= MAX_PATH) {
    return {};
  }
  std::wstring path(sys_dir, len);
  if (!path.empty() && path.back() != L'\\') {
    path.push_back(L'\\');
  }
  path += filename;
  return path;
}

std::string query_service_display_name(const std::string& service_name) {
  if (service_name.empty()) {
    return {};
  }
  SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
  if (scm == nullptr) {
    return {};
  }
  const std::wstring wname = utf8_to_wide_local(service_name);
  SC_HANDLE svc = OpenServiceW(scm, wname.c_str(), SERVICE_QUERY_CONFIG);
  std::string disp;
  if (svc != nullptr) {
    DWORD needed = 0;
    QueryServiceConfigW(svc, nullptr, 0, &needed);
    if (needed > 0 && needed <= 65536U && GetLastError() == ERROR_INSUFFICIENT_BUFFER) {
      std::vector<BYTE> buf(needed, 0);
      auto* cfg = reinterpret_cast<QUERY_SERVICE_CONFIGW*>(buf.data());
      if (QueryServiceConfigW(svc, cfg, needed, &needed) &&
          cfg->lpDisplayName != nullptr) {
        disp = host_util::wide_to_utf8_cstr(cfg->lpDisplayName);
      }
    }
    CloseServiceHandle(svc);
  }
  CloseServiceHandle(scm);
  return disp;
}

std::string extract_filename_utf8(const std::string& path) {
  const std::size_t pos = path.find_last_of("\\/");
  return pos == std::string::npos ? path : path.substr(pos + 1);
}

bool parse_strict_pid_arg(const char* raw, DWORD& pid_out) {
  pid_out = 0;
  if (raw == nullptr || raw[0] == '\0') {
    return false;
  }
  std::uint64_t val = 0;
  for (const char* p = raw; *p != '\0'; ++p) {
    if (*p < '0' || *p > '9') {
      return false;
    }
    val = val * 10ULL + static_cast<std::uint64_t>(*p - '0');
    if (val > 0xFFFFFFFFULL) {
      return false;
    }
  }
  if (val == 0) {
    return false;
  }
  pid_out = static_cast<DWORD>(val);
  return true;
}

std::filesystem::path current_exe_dir_local() {
  wchar_t buf[MAX_PATH]{};
  const DWORD len = GetModuleFileNameW(nullptr, buf, MAX_PATH);
  if (len == 0 || len >= MAX_PATH) {
    return {};
  }
  return std::filesystem::path(buf).parent_path();
}

std::string query_process_image_path(DWORD pid) {
  HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
  if (proc == nullptr) {
    return {};
  }
  wchar_t path_buf[1024]{};
  DWORD size = static_cast<DWORD>(std::size(path_buf));
  std::string out;
  if (QueryFullProcessImageNameW(proc, 0, path_buf, &size) && size > 0) {
    out = host_util::wide_to_utf8_cstr(path_buf);
  }
  CloseHandle(proc);
  return out;
}

bool run_silent_command(const std::wstring& exe_path,
                        const std::wstring& args, DWORD timeout_ms) {
  if (exe_path.empty()) {
    return false;
  }
  std::wstring cmdline = quote_arg_w(exe_path);
  if (!args.empty()) {
    cmdline += L" ";
    cmdline += args;
  }
  STARTUPINFOW si{};
  si.cb = sizeof(si);
  si.dwFlags = STARTF_USESHOWWINDOW;
  si.wShowWindow = SW_HIDE;
  PROCESS_INFORMATION pi{};
  std::vector<wchar_t> mutable_cmd(cmdline.begin(), cmdline.end());
  mutable_cmd.push_back(L'\0');
  const BOOL ok = CreateProcessW(exe_path.c_str(), mutable_cmd.data(), nullptr,
                                 nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                                 nullptr, &si, &pi);
  if (!ok) {
    return false;
  }
  const DWORD wait = WaitForSingleObject(pi.hProcess, timeout_ms);
  if (wait == WAIT_TIMEOUT) {
    TerminateProcess(pi.hProcess, 1);
  }
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  return wait == WAIT_OBJECT_0;
}

bool is_pid_alive(DWORD pid) {
  HANDLE proc = OpenProcess(SYNCHRONIZE, FALSE, pid);
  if (proc == nullptr) {
    return GetLastError() == ERROR_ACCESS_DENIED;
  }
  const DWORD wait = WaitForSingleObject(proc, 0);
  CloseHandle(proc);
  return wait == WAIT_TIMEOUT;
}

struct CloseWindowCtx {
  DWORD pid{};
  bool posted{false};
};

BOOL CALLBACK post_close_to_pid_windows(HWND hwnd, LPARAM lparam) {
  auto* ctx = reinterpret_cast<CloseWindowCtx*>(lparam);
  DWORD wpid = 0;
  GetWindowThreadProcessId(hwnd, &wpid);
  if (wpid == ctx->pid && IsWindowVisible(hwnd)) {
    PostMessageW(hwnd, WM_CLOSE, 0, 0);
    ctx->posted = true;
  }
  return TRUE;
}

bool terminate_pid_direct(DWORD pid, bool& access_denied_out) {
  access_denied_out = false;
  HANDLE proc = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pid);
  if (proc == nullptr) {
    if (GetLastError() == ERROR_ACCESS_DENIED) {
      access_denied_out = true;
      return false;
    }
    return true;  // Already exited.
  }
  const BOOL ok = TerminateProcess(proc, 1);
  if (ok) {
    (void)WaitForSingleObject(proc, 2000);
  } else if (GetLastError() == ERROR_ACCESS_DENIED) {
    access_denied_out = true;
  }
  CloseHandle(proc);
  return ok != FALSE;
}

bool stop_windows_service_direct(const std::string& service_name) {
  if (service_name.empty()) {
    return true;
  }
  SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
  if (scm == nullptr) {
    return false;
  }
  const std::wstring wname = utf8_to_wide_local(service_name);
  SC_HANDLE svc =
      OpenServiceW(scm, wname.c_str(), SERVICE_STOP | SERVICE_QUERY_STATUS);
  if (svc == nullptr) {
    CloseServiceHandle(scm);
    return false;
  }
  SERVICE_STATUS status{};
  bool stopped = false;
  if (QueryServiceStatus(svc, &status) &&
      status.dwCurrentState == SERVICE_STOPPED) {
    stopped = true;
  } else if (ControlService(svc, SERVICE_CONTROL_STOP, &status)) {
    for (int i = 0; i < 30; ++i) {
      if (status.dwCurrentState == SERVICE_STOPPED) {
        stopped = true;
        break;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(150));
      if (!QueryServiceStatus(svc, &status)) {
        break;
      }
    }
    if (status.dwCurrentState == SERVICE_STOPPED) {
      stopped = true;
    }
  }
  CloseServiceHandle(svc);
  CloseServiceHandle(scm);
  return stopped;
}
#endif  // _WIN32

}  // namespace

std::wstring quote_windows_cli_arg(std::wstring_view arg) {
  std::wstring out = L"\"";
  std::size_t pending_backslashes = 0;
  for (wchar_t ch : arg) {
    if (ch == L'\\') {
      ++pending_backslashes;
    } else if (ch == L'"') {
      out.append(pending_backslashes * 2U + 1U, L'\\');
      out.push_back(L'"');
      pending_backslashes = 0;
    } else {
      out.append(pending_backslashes, L'\\');
      out.push_back(ch);
      pending_backslashes = 0;
    }
  }
  out.append(pending_backslashes * 2U, L'\\');
  out.push_back(L'"');
  return out;
}

std::optional<UsbConflictInfo> classify_usb_conflict_process(
    std::string_view process_name) {
  const std::string low = to_lower_ascii(process_name);
  if (low.empty()) {
    return std::nullopt;
  }

  auto make_info = [&](std::string display, UsbConflictKind kind) {
    UsbConflictInfo info;
    info.process_name = std::string(process_name);
    info.display_name = std::move(display);
    info.kind = kind;
    return info;
  };

  if (low == "adb.exe") {
    return make_info("ADB 调试服务 (adb.exe)", UsbConflictKind::Adb);
  }
  if (low == "hdc.exe" || low == "hdc_std.exe") {
    return make_info("鸿蒙 HDC 调试服务 (hdc.exe)", UsbConflictKind::Hdc);
  }
  if (low == "hisuite.exe" || low == "hisuitedownloader.exe" ||
      low == "hisuitehelper.exe" || low == "hwos2ex.exe" ||
      low == "mobileassistant.exe" || low == "huaweishare.exe") {
    return make_info("华为手机助手 (" + std::string(process_name) + ")",
                     UsbConflictKind::HuaweiAssistant);
  }
  if (low == "miassistant.exe" || low == "mipcsuite.exe") {
    return make_info("小米手机助手 (" + std::string(process_name) + ")",
                     UsbConflictKind::VendorAssistant);
  }
  if (low == "vivoassistant.exe" || low == "oppoassistant.exe" ||
      low == "heytapassistant.exe") {
    return make_info("厂商手机助手 (" + std::string(process_name) + ")",
                     UsbConflictKind::VendorAssistant);
  }
  if (low == "smartswitch.exe" || low == "ssconnservice.exe" ||
      low == "ssconnservice2.exe") {
    return make_info("三星 Smart Switch (" + std::string(process_name) + ")",
                     UsbConflictKind::VendorAssistant);
  }
  if (low == "scrcpy.exe") {
    return make_info("scrcpy 投屏 (scrcpy.exe)",
                     UsbConflictKind::VendorAssistant);
  }
  return std::nullopt;
}

std::optional<UsbConflictInfo> classify_usb_conflict_service(
    std::string_view service_name, std::string_view display_name) {
  const std::string s_low = to_lower_ascii(service_name);
  const std::string d_low = to_lower_ascii(display_name);
  if (s_low.empty()) {
    return std::nullopt;
  }
  auto make_svc = [&](const std::string& label, UsbConflictKind kind) {
    UsbConflictInfo info;
    info.process_name = std::string(service_name);
    info.service_name = std::string(service_name);
    info.display_name = label;
    info.kind = kind;
    info.is_service = true;
    return info;
  };
  if (s_low.find("hisuite") != std::string::npos ||
      s_low.find("hwos2ex") != std::string::npos ||
      d_low.find("hisuite") != std::string::npos ||
      d_low.find("huawei mobile") != std::string::npos) {
    return make_svc("华为手机助手服务 (" + std::string(service_name) + ")",
                    UsbConflictKind::HuaweiAssistant);
  }
  if (s_low.find("ss_conn_service") != std::string::npos ||
      s_low.find("ssconnservice") != std::string::npos) {
    return make_svc("三星 USB 连接服务 (" + std::string(service_name) + ")",
                    UsbConflictKind::VendorAssistant);
  }
  return std::nullopt;
}

bool is_whitelisted_aoa_hardware_id(
    std::string_view hardware_or_instance_id) noexcept {
  const std::string low = to_lower_ascii(hardware_or_instance_id);
  const std::size_t vid_pos = low.find("vid_18d1&pid_2d0");
  if (vid_pos == std::string::npos || vid_pos + 16 >= low.size()) {
    return false;
  }
  const char pid_last = low[vid_pos + 16];
  if (pid_last < '0' || pid_last > '5') {
    return false;
  }
  // If this is a composite interface node, strictly allow MI_00 only.
  const std::size_t mi_pos = low.find("&mi_");
  if (mi_pos != std::string::npos) {
    return low.compare(mi_pos, 6, "&mi_00") == 0;
  }
  return true;
}

std::string format_usb_conflict_names(
    const std::vector<UsbConflictInfo>& conflicts) {
  std::string out;
  for (std::size_t i = 0; i < conflicts.size(); ++i) {
    if (i > 0) {
      out += "、";
    }
    out += conflicts[i].display_name.empty() ? conflicts[i].process_name
                                             : conflicts[i].display_name;
  }
  return out;
}

std::vector<UsbConflictInfo> filter_usb_conflicts_for_busy_devices(
    const std::vector<UsbConflictInfo>& conflicts,
    const std::vector<std::uint16_t>& busy_vendor_ids) {
  if (conflicts.empty() || busy_vendor_ids.empty()) {
    return conflicts;
  }
  bool has_aoa_or_unknown = false;
  bool has_huawei = false;
  bool has_non_huawei = false;
  for (std::uint16_t vid : busy_vendor_ids) {
    if (vid == 0 || vid == 0x18D1) {
      has_aoa_or_unknown = true;
    } else if (vid == deskmate::platform::kHdcVendorId) {
      has_huawei = true;
    } else {
      has_non_huawei = true;
    }
  }
  if (has_aoa_or_unknown) {
    return conflicts;
  }
  std::vector<UsbConflictInfo> out;
  out.reserve(conflicts.size());
  for (const auto& info : conflicts) {
    const std::string low = to_lower_ascii(info.process_name);
    if (!has_huawei && (info.kind == UsbConflictKind::Hdc ||
                        info.kind == UsbConflictKind::HuaweiAssistant)) {
      continue;
    }
    if (!has_non_huawei && info.kind == UsbConflictKind::VendorAssistant &&
        low != "scrcpy.exe") {
      continue;
    }
    out.push_back(info);
  }
  return out;
}

std::vector<UsbConflictInfo> scan_usb_conflicts() {
  std::vector<UsbConflictInfo> results;
#ifdef _WIN32
  std::unordered_map<std::string, std::size_t> by_key;

  // 1. Enumerate running processes (standard non-elevated Toolhelp32 API).
  HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if (snap != INVALID_HANDLE_VALUE) {
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
      do {
        const std::string name = host_util::wide_to_utf8_cstr(pe.szExeFile);
        auto classified = classify_usb_conflict_process(name);
        if (!classified.has_value()) {
          continue;
        }
        const std::string key = "proc:" + to_lower_ascii(name);
        auto it = by_key.find(key);
        if (it == by_key.end()) {
          classified->pids.push_back(static_cast<std::uint32_t>(pe.th32ProcessID));
          classified->executable_path =
              query_process_image_path(pe.th32ProcessID);
          by_key[key] = results.size();
          results.push_back(std::move(*classified));
        } else {
          auto& existing = results[it->second];
          existing.pids.push_back(static_cast<std::uint32_t>(pe.th32ProcessID));
          if (existing.executable_path.empty()) {
            existing.executable_path =
                query_process_image_path(pe.th32ProcessID);
          }
        }
      } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
  }

  // 2. Enumerate active Windows services (read-only SCM access, no UAC needed).
  SC_HANDLE scm =
      OpenSCManagerW(nullptr, nullptr, SC_MANAGER_ENUMERATE_SERVICE);
  if (scm != nullptr) {
    DWORD bytes_needed = 0;
    DWORD services_returned = 0;
    DWORD resume_handle = 0;
    EnumServicesStatusExW(scm, SC_ENUM_PROCESS_INFO, SERVICE_WIN32,
                          SERVICE_ACTIVE, nullptr, 0, &bytes_needed,
                          &services_returned, &resume_handle, nullptr);
    if (bytes_needed > 0 && GetLastError() == ERROR_MORE_DATA) {
      std::vector<BYTE> buf(bytes_needed, 0);
      if (EnumServicesStatusExW(scm, SC_ENUM_PROCESS_INFO, SERVICE_WIN32,
                                SERVICE_ACTIVE, buf.data(), bytes_needed,
                                &bytes_needed, &services_returned,
                                &resume_handle, nullptr)) {
        const auto* entries =
            reinterpret_cast<const ENUM_SERVICE_STATUS_PROCESSW*>(buf.data());
        for (DWORD i = 0; i < services_returned; ++i) {
          const std::string svc_name =
              host_util::wide_to_utf8_cstr(entries[i].lpServiceName);
          const std::string disp_name =
              host_util::wide_to_utf8_cstr(entries[i].lpDisplayName);
          auto classified = classify_usb_conflict_service(svc_name, disp_name);
          if (!classified.has_value()) {
            continue;
          }
          const std::string key = "svc:" + to_lower_ascii(svc_name);
          if (by_key.count(key) == 0) {
            if (entries[i].ServiceStatusProcess.dwProcessId != 0) {
              classified->pids.push_back(static_cast<std::uint32_t>(
                  entries[i].ServiceStatusProcess.dwProcessId));
            }
            by_key[key] = results.size();
            results.push_back(std::move(*classified));
          }
        }
      }
    }
    CloseServiceHandle(scm);
  }
#endif
  return results;
}

ConflictResolveResult resolve_usb_conflicts(
    const std::vector<UsbConflictInfo>& conflicts) {
  ConflictResolveResult out;
  if (conflicts.empty()) {
    out.ok = true;
    out.message = "当前未检测到冲突进程。";
    return out;
  }
#ifdef _WIN32
  std::vector<std::string> elevated_services;
  std::vector<std::uint32_t> elevated_pids;
  std::unordered_set<std::string> attempted_lower_names;

  for (const auto& c : conflicts) {
    attempted_lower_names.insert(to_lower_ascii(c.process_name));
    if (c.is_service && !c.service_name.empty()) {
      if (!stop_windows_service_direct(c.service_name)) {
        elevated_services.push_back(c.service_name);
      }
      continue;
    }

    // 1. Try graceful shutdown first (adb kill-server / hdc kill / WM_CLOSE).
    if (c.kind == UsbConflictKind::Adb && !c.executable_path.empty()) {
      (void)run_silent_command(utf8_to_wide_local(c.executable_path),
                               L"kill-server", 3000);
    } else if (c.kind == UsbConflictKind::Hdc && !c.executable_path.empty()) {
      (void)run_silent_command(utf8_to_wide_local(c.executable_path), L"kill",
                               3000);
    } else if (c.kind == UsbConflictKind::HuaweiAssistant ||
               c.kind == UsbConflictKind::VendorAssistant) {
      bool any_posted = false;
      for (std::uint32_t pid : c.pids) {
        CloseWindowCtx ctx{static_cast<DWORD>(pid), false};
        EnumWindows(post_close_to_pid_windows,
                    reinterpret_cast<LPARAM>(&ctx));
        if (ctx.posted) {
          any_posted = true;
        }
      }
      if (any_posted) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1200));
      }
    }

    // 2. Terminate any remaining PIDs of this conflict entry.
    for (std::uint32_t pid : c.pids) {
      if (!is_pid_alive(static_cast<DWORD>(pid))) {
        continue;
      }
      bool access_denied = false;
      if (!terminate_pid_direct(static_cast<DWORD>(pid), access_denied) &&
          access_denied) {
        elevated_pids.push_back(pid);
      }
    }
  }

  // 3. If any service or elevated process required UAC, invoke ourselves once
  //    with --stop-usb-conflicts via runas.
  if (!elevated_services.empty() || !elevated_pids.empty()) {
    wchar_t exe_path[MAX_PATH]{};
    const DWORD exe_len = GetModuleFileNameW(
        nullptr, exe_path, static_cast<DWORD>(std::size(exe_path)));
    if (exe_len > 0 && exe_len < std::size(exe_path)) {
      std::wstring params = L"--stop-usb-conflicts";
      for (const auto& svc : elevated_services) {
        params += L" --service " + quote_arg_w(utf8_to_wide_local(svc));
      }
      for (std::uint32_t pid : elevated_pids) {
        params += L" --pid " + std::to_wstring(pid);
      }
      SHELLEXECUTEINFOW sei{};
      sei.cbSize = sizeof(sei);
      sei.fMask = SEE_MASK_NOCLOSEPROCESS;
      sei.lpVerb = L"runas";
      sei.lpFile = exe_path;
      sei.lpParameters = params.c_str();
      sei.nShow = SW_HIDE;
      if (ShellExecuteExW(&sei)) {
        if (sei.hProcess != nullptr) {
          (void)WaitForSingleObject(sei.hProcess, 15000);
          CloseHandle(sei.hProcess);
        }
      } else if (GetLastError() == ERROR_CANCELLED) {
        out.cancelled = true;
        out.message = "已取消管理员授权，部分后台服务未能停止。";
        return out;
      }
    }
  }

  // 4. Re-check after a short settle window to catch IDE auto-respawn
  //    (DevEco Studio / Android Studio restarting hdc.exe / adb.exe).
  std::this_thread::sleep_for(std::chrono::milliseconds(2200));
  const auto remaining = scan_usb_conflicts();
  bool ide_respawn = false;
  std::unordered_set<std::string> remaining_lower;
  for (const auto& r : remaining) {
    const std::string low = to_lower_ascii(r.process_name);
    remaining_lower.insert(low);
    out.remaining_names.push_back(r.display_name.empty() ? r.process_name
                                                         : r.display_name);
    if (attempted_lower_names.count(low) != 0 &&
        (r.kind == UsbConflictKind::Adb || r.kind == UsbConflictKind::Hdc)) {
      ide_respawn = true;
    }
  }
  for (const auto& c : conflicts) {
    const std::string low = to_lower_ascii(c.process_name);
    if (remaining_lower.count(low) == 0) {
      out.closed_names.push_back(c.display_name.empty() ? c.process_name
                                                        : c.display_name);
    }
  }

  out.respawned_by_ide = ide_respawn;
  if (remaining.empty()) {
    out.ok = true;
    out.message = "已关闭冲突进程，正在重新连接 USB 设备…";
  } else if (ide_respawn) {
    out.ok = false;
    out.message = "检测到开发工具（如 DevEco Studio / Android Studio）自动重启了 " +
                  format_usb_conflict_names(remaining) +
                  "，请先暂时关闭对应 IDE 后再点击重试。";
  } else {
    out.ok = false;
    out.message = "以下进程仍在运行：" + format_usb_conflict_names(remaining) +
                  "，请手动退出后重试。";
  }
#else
  out.ok = false;
  out.message = "non-Windows stub";
#endif
  return out;
}

int run_elevated_stop_conflicts_cli(int argc, char** argv) {
#ifdef _WIN32
  bool all_ok = true;
  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--service" && i + 1 < argc) {
      const std::string svc_name = argv[++i];
      const std::string disp_name = query_service_display_name(svc_name);
      if (!classify_usb_conflict_service(svc_name, disp_name).has_value()) {
        all_ok = false;
        continue;
      }
      if (!stop_windows_service_direct(svc_name)) {
        all_ok = false;
      }
    } else if (arg == "--pid" && i + 1 < argc) {
      DWORD pid = 0;
      if (!parse_strict_pid_arg(argv[++i], pid)) {
        all_ok = false;
        continue;
      }
      const std::string image_path = query_process_image_path(pid);
      const std::string image_name = extract_filename_utf8(image_path);
      if (image_name.empty() ||
          !classify_usb_conflict_process(image_name).has_value()) {
        all_ok = false;
        continue;
      }
      bool denied = false;
      if (!terminate_pid_direct(pid, denied)) {
        all_ok = false;
      }
    }
  }
  return all_ok ? 0 : 1;
#else
  (void)argc;
  (void)argv;
  return 1;
#endif
}

std::string find_wdi_bind_helper_path() {
#ifdef _WIN32
  const std::filesystem::path base = current_exe_dir_local();
  if (base.empty()) {
    return {};
  }
  std::error_code ec;
  const std::filesystem::path candidates[2]{
      base / L"drivers" / L"wdi-bind.exe",
      base / L"wdi-bind.exe",
  };
  for (const auto& p : candidates) {
    if (std::filesystem::is_regular_file(p, ec)) {
      return host_util::wide_to_utf8_cstr(p.wstring().c_str());
    }
  }
#endif
  return {};
}

bool has_wdi_bind_helper() { return !find_wdi_bind_helper_path().empty(); }

WinUsbBindResult run_wdi_bind_helper() {
  WinUsbBindResult out;
#ifdef _WIN32
  const std::string helper_utf8 = find_wdi_bind_helper_path();
  if (helper_utf8.empty()) {
    out.helper_missing = true;
    out.message =
        "未找到内置驱动助手 drivers\\wdi-bind.exe，请改用 Zadig 手动绑定 WinUSB。";
    return out;
  }

  wchar_t temp_dir[MAX_PATH]{};
  const DWORD tlen = GetTempPathW(MAX_PATH, temp_dir);
  std::filesystem::path result_path =
      (tlen > 0 && tlen < MAX_PATH)
          ? (std::filesystem::path(temp_dir) /
             (L"deskmate-wdi-result-" + std::to_wstring(GetCurrentProcessId()) +
              L".txt"))
          : std::filesystem::path(L"deskmate-wdi-result.txt");
  std::error_code ec;
  std::filesystem::remove(result_path, ec);

  const std::wstring helper_w = utf8_to_wide_local(helper_utf8);
  const std::wstring dir_w =
      std::filesystem::path(helper_w).parent_path().wstring();
  const std::wstring params =
      L"--auto-aoa --timeout-ms 45000 --result-file " +
      quote_arg_w(result_path.wstring());

  SHELLEXECUTEINFOW sei{};
  sei.cbSize = sizeof(sei);
  sei.fMask = SEE_MASK_NOCLOSEPROCESS;
  sei.lpVerb = L"runas";
  sei.lpFile = helper_w.c_str();
  sei.lpParameters = params.c_str();
  sei.lpDirectory = dir_w.c_str();
  sei.nShow = SW_HIDE;

  if (!ShellExecuteExW(&sei)) {
    const DWORD err = GetLastError();
    if (err == ERROR_CANCELLED) {
      out.cancelled = true;
      out.message = "已取消管理员授权，未修改 USB 驱动。";
    } else {
      out.message = "无法启动驱动助手（错误码 " + std::to_string(err) + "）。";
    }
    return out;
  }

  DWORD exit_code = 1;
  if (sei.hProcess != nullptr) {
    const DWORD wait = WaitForSingleObject(sei.hProcess, 60000);
    if (wait == WAIT_TIMEOUT) {
      TerminateProcess(sei.hProcess, 1);
      CloseHandle(sei.hProcess);
      std::filesystem::remove(result_path, ec);
      out.message = "绑定 WinUSB 驱动超时（60 秒），请拔插数据线后重试或改用 Zadig。";
      return out;
    }
    (void)GetExitCodeProcess(sei.hProcess, &exit_code);
    CloseHandle(sei.hProcess);
  }

  std::string result_text;
  {
    std::ifstream in(result_path, std::ios::binary);
    if (in) {
      std::ostringstream ss;
      ss << in.rdbuf();
      result_text = trim_ascii(ss.str());
    }
  }
  std::filesystem::remove(result_path, ec);

  if (exit_code == 0) {
    out.ok = true;
    out.message = result_text.empty()
                      ? "已成功为 AOA 配件绑定 WinUSB 驱动，正在自动重连…"
                      : result_text;
  } else if (exit_code == 2) {
    out.no_device_found = true;
    out.message =
        result_text.empty()
            ? "未检测到处于 AOA 配件模式（18D1:2D0x）的设备；请确认数据线已连接并在平板上点击「允许访问 USB 配件」。"
            : result_text;
  } else {
    out.message = result_text.empty()
                      ? ("WinUSB 驱动绑定失败（退出码 " +
                         std::to_string(exit_code) + "），可改用 Zadig 手动绑定。")
                      : result_text;
  }
#else
  out.helper_missing = true;
  out.message = "non-Windows stub";
#endif
  return out;
}

bool is_usbdk_installed() {
#ifdef _WIN32
  // 1. Check if UsbDkHelper.dll is present and loadable (fast, no UAC).
  HMODULE helper = LoadLibraryExW(L"UsbDkHelper.dll", nullptr,
                                  LOAD_LIBRARY_SEARCH_SYSTEM32);
  if (helper != nullptr) {
    FreeLibrary(helper);
    return true;
  }
  // 2. Fallback: check whether the UsbDk kernel service is registered in SCM.
  SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
  if (scm != nullptr) {
    SC_HANDLE svc = OpenServiceW(scm, L"UsbDk", SERVICE_QUERY_STATUS);
    const bool exists = (svc != nullptr);
    if (svc != nullptr) {
      CloseServiceHandle(svc);
    }
    CloseServiceHandle(scm);
    if (exists) {
      return true;
    }
  }
#endif
  return false;
}

std::string find_bundled_usbdk_installer_path() {
#ifdef _WIN32
  const std::filesystem::path base = current_exe_dir_local();
  if (base.empty()) {
    return {};
  }
  std::error_code ec;
  const std::filesystem::path dirs[2]{base / L"drivers", base};
  for (const auto& dir : dirs) {
    if (!std::filesystem::is_directory(dir, ec)) {
      continue;
    }
    const auto exact = dir / L"UsbDk_1.0.22_x64.msi";
    if (std::filesystem::is_regular_file(exact, ec)) {
      return host_util::wide_to_utf8_cstr(exact.wstring().c_str());
    }
  }
#endif
  return {};
}

bool has_bundled_usbdk_installer() {
  return !find_bundled_usbdk_installer_path().empty();
}

UsbDkInstallResult run_usbdk_installer() {
  UsbDkInstallResult out;
#ifdef _WIN32
  constexpr const char* kPinnedUsbDkSha256 =
      "91f6f695e1e13c656024e6d3b55620bf08d8835ef05ee0496935ba6bb62466a5";
  if (is_usbdk_installed()) {
    out.ok = true;
    out.message = "系统已安装 UsbDk 驱动，正在启用免调试 USB 通道…";
    return out;
  }
  const std::string msi_utf8 = find_bundled_usbdk_installer_path();
  if (msi_utf8.empty()) {
    out.installer_missing = true;
    out.message =
        "未找到随附安装包 drivers\\UsbDk_1.0.22_x64.msi，请从 GitHub 下载安装 UsbDk 后重试。";
    return out;
  }

  std::array<std::uint8_t, 32> actual_hash{};
  std::uint64_t actual_size = 0;
  if (!deskmate::platform::sha256_file(msi_utf8, actual_hash, actual_size) ||
      deskmate::platform::hex_encode(actual_hash) != kPinnedUsbDkSha256) {
    out.message =
        "随附 UsbDk 安装包 SHA-256 校验失败，已拒绝启动安装程序；请重新下载官方安装包。";
    return out;
  }

  const std::wstring msiexec_w = system_exe_path_w(L"msiexec.exe");
  if (msiexec_w.empty()) {
    out.message = "无法定位系统 msiexec.exe，已中止 UsbDk 安装。";
    return out;
  }

  const std::wstring msi_w = utf8_to_wide_local(msi_utf8);
  const std::wstring dir_w =
      std::filesystem::path(msi_w).parent_path().wstring();
  const std::wstring params =
      L"/i " + quote_arg_w(msi_w) + L" /passive /norestart";

  SHELLEXECUTEINFOW sei{};
  sei.cbSize = sizeof(sei);
  sei.fMask = SEE_MASK_NOCLOSEPROCESS;
  sei.lpVerb = L"runas";
  sei.lpFile = msiexec_w.c_str();
  sei.lpParameters = params.c_str();
  sei.lpDirectory = dir_w.c_str();
  sei.nShow = SW_SHOWNORMAL;

  if (!ShellExecuteExW(&sei)) {
    const DWORD err = GetLastError();
    if (err == ERROR_CANCELLED) {
      out.cancelled = true;
      out.message = "已取消管理员授权，未安装 UsbDk 驱动。";
    } else {
      out.message =
          "无法启动 UsbDk 安装程序（错误码 " + std::to_string(err) + "）。";
    }
    return out;
  }

  DWORD exit_code = 1;
  if (sei.hProcess != nullptr) {
    const DWORD wait = WaitForSingleObject(sei.hProcess, 120000);
    if (wait == WAIT_TIMEOUT) {
      CloseHandle(sei.hProcess);
      out.message = "UsbDk 安装超时（120 秒），请在完成系统安装向导后点击重试。";
      return out;
    }
    (void)GetExitCodeProcess(sei.hProcess, &exit_code);
    CloseHandle(sei.hProcess);
  }

  if (exit_code == 0 || exit_code == 3010) {
    out.ok = true;
    out.reboot_required = (exit_code == 3010);
    out.message =
        out.reboot_required
            ? "UsbDk 安装完成（部分系统可能需要重启生效），正在尝试自动连接…"
            : "已安装 UsbDk 驱动，正在切换至免调试 USB 通道并重连…";
  } else if (exit_code == 1602) {
    out.cancelled = true;
    out.message = "已取消 UsbDk 安装。";
  } else {
    out.message = "UsbDk 安装失败（msiexec 退出码 " +
                  std::to_string(exit_code) +
                  "），可从 GitHub 手动下载安装或开启手机 USB 调试。";
  }
#else
  out.installer_missing = true;
  out.message = "non-Windows stub";
#endif
  return out;
}

namespace {

std::string port_suffix_view(std::string_view path) {
  const auto pos = path.find(':');
  return (pos != std::string_view::npos) ? std::string(path.substr(pos + 1))
                                         : std::string{};
}

bool is_explicit_bt_or_wusb_triplet(std::uint8_t cls, std::uint8_t sub,
                                    std::uint8_t proto) noexcept {
  if (cls != 0xE0U) {
    return false;
  }
  // 0xE0/0x01/0x01: Bluetooth HCI, 0xE0/0x01/0x04: Bluetooth AMP,
  // 0xE0/0x02/*: Wireless USB controllers.
  // 0xE0/0x01/0x03 (RNDIS / Android USB tethering) is intentionally excluded.
  return (sub == 0x01U && (proto == 0x01U || proto == 0x04U)) || sub == 0x02U;
}

bool is_adb_hdc_fastboot_triplet(
    const UsbInterfaceDescriptorSummary& iface) noexcept {
  return iface.interface_class == 0xFFU &&
         ((iface.interface_subclass == 0x42U &&
           (iface.interface_protocol == 0x01U ||
            iface.interface_protocol == 0x03U)) ||
          (iface.interface_subclass == 0x50U &&
           iface.interface_protocol == 0x01U));
}

bool is_mtp_ptp_or_msc_triplet(
    const UsbInterfaceDescriptorSummary& iface) noexcept {
  return (iface.interface_class == 0x06U && iface.interface_subclass == 0x01U) ||
         iface.interface_class == 0x08U;
}

bool is_known_bluetooth_controller_vidpid(std::uint16_t vid,
                                          std::uint16_t pid) noexcept {
  // MediaTek RZ616 / MT7922 Bluetooth radio shares MediaTek's mobile VID
  // (0x0E8D) and must never be probed or redirected via UsbDk.
  return vid == 0x0E8DU && pid == 0x0616U;
}

}  // namespace

bool is_usb_network_triplet(
    const UsbInterfaceDescriptorSummary& iface) noexcept {
  const auto cls = iface.interface_class;
  const auto sub = iface.interface_subclass;
  const auto proto = iface.interface_protocol;
  // CDC NCM (02/0D), CDC ECM (02/06), CDC EEM (02/0C).
  if (cls == 0x02U && (sub == 0x0DU || sub == 0x06U || sub == 0x0CU)) {
    return true;
  }
  // RNDIS (02/02/FF, E0/01/03, EF/04/01).
  if ((cls == 0x02U && sub == 0x02U && proto == 0xFFU) ||
      (cls == 0xE0U && sub == 0x01U && proto == 0x03U) ||
      (cls == 0xEFU && sub == 0x04U && proto == 0x01U)) {
    return true;
  }
  // Huawei/HiSilicon vendor USB tethering (FF/01/03, FF/02/03, FF/02/16,
  // FF/03/16). Does not collide with ADB (FF/42/01), Fastboot (FF/42/03),
  // HDC (FF/50/01), or AOA (FF/FF/00).
  if (cls == 0xFFU && (((sub == 0x01U || sub == 0x02U) && proto == 0x03U) ||
                       ((sub == 0x02U || sub == 0x03U) && proto == 0x16U))) {
    return true;
  }
  return false;
}

AoaCandidateDecision evaluate_aoa_switch_candidate(
    const AoaCandidateDescriptor& descriptor) {
  AoaCandidateDecision decision;
  decision.is_known_mobile_vid =
      deskmate::platform::is_known_mobile_vendor(descriptor.vendor_id);

  // Check USB network / tethering interfaces BEFORE already_accessory,
  // adb_or_hdc, and known_mobile_vendor so composite USB-tethering devices are
  // never hijacked by AOA switch or AOA accessory claim.
  for (const auto& iface : descriptor.interfaces) {
    if (is_usb_network_triplet(iface)) {
      decision.is_usb_tether = true;
      decision.allow_probe = false;
      decision.allow_usbdk_takeover = false;
      decision.reason = "usb_tethering_active";
      return decision;
    }
  }

  if (deskmate::platform::is_aoa_accessory(descriptor.vendor_id,
                                           descriptor.product_id) ||
      (descriptor.vendor_id == deskmate::platform::kHdcVendorId &&
       descriptor.has_aoa_bulk_interface)) {
    decision.reason = "already_accessory";
    return decision;
  }

  bool has_explicit_bt = false;
  bool has_any_wireless_class = (descriptor.device_class == 0xE0U);
  bool has_mtp_or_msc = false;
  bool any_non_hid_or_hub = false;

  if (is_explicit_bt_or_wusb_triplet(descriptor.device_class,
                                     descriptor.device_subclass,
                                     descriptor.device_protocol)) {
    has_explicit_bt = true;
  }

  for (const auto& iface : descriptor.interfaces) {
    if (is_adb_hdc_fastboot_triplet(iface)) {
      decision.has_adb_or_hdc = true;
    }
    if (is_explicit_bt_or_wusb_triplet(iface.interface_class,
                                       iface.interface_subclass,
                                       iface.interface_protocol)) {
      has_explicit_bt = true;
    }
    if (iface.interface_class == 0xE0U) {
      has_any_wireless_class = true;
    }
    if (is_mtp_ptp_or_msc_triplet(iface)) {
      has_mtp_or_msc = true;
    }
    if (iface.interface_class != 0x03U && iface.interface_class != 0x09U) {
      any_non_hid_or_hub = true;
    }
  }

  // Exclude known Bluetooth adapters (e.g. MediaTek RZ616) and explicit
  // Bluetooth/Wireless USB controllers before any vendor or UsbDk fallback.
  if (is_known_bluetooth_controller_vidpid(descriptor.vendor_id,
                                           descriptor.product_id) ||
      has_explicit_bt) {
    decision.is_wireless_or_bt = true;
    decision.reason = "bluetooth_or_wireless_controller";
    return decision;
  }
  if (has_any_wireless_class && !decision.has_adb_or_hdc && !has_mtp_or_msc) {
    decision.is_wireless_or_bt = true;
    decision.reason = "wireless_controller_unverified";
    return decision;
  }

  // Pure USB hubs and HID-only peripherals are never AOA switch targets.
  if (descriptor.device_class == 0x09U ||
      (descriptor.config_descriptor_available &&
       !descriptor.interfaces.empty() && !any_non_hid_or_hub)) {
    decision.is_hid_or_hub_only = true;
    decision.reason = "hid_or_hub_only";
    return decision;
  }

  if (deskmate::platform::is_aoa_hdc_candidate(descriptor.vendor_id,
                                               descriptor.product_id) ||
      decision.has_adb_or_hdc) {
    decision.allow_probe = true;
    decision.allow_usbdk_takeover = true;
    decision.reason = "adb_or_hdc";
    return decision;
  }

  if (!decision.is_known_mobile_vid) {
    decision.reason = "unknown_vendor";
    return decision;
  }

  // Known mobile vendor without readable/complete config descriptor evidence:
  // allow normal WinUSB probing, but forbid automatic UsbDk takeover to avoid
  // resetting unrelated composite/wireless peripherals sharing the same VID.
  if (!descriptor.config_descriptor_available ||
      descriptor.interfaces.empty()) {
    decision.allow_probe = true;
    decision.allow_usbdk_takeover = false;
    decision.reason = "known_vid_missing_config_descriptor";
    return decision;
  }

  decision.allow_probe = true;
  decision.allow_usbdk_takeover = true;
  decision.reason = "known_mobile_vendor_with_descriptor";
  return decision;
}

AoaTargetMatchResult select_aoa_switch_target_index(
    const std::vector<AoaTargetMatchCandidate>& candidates,
    std::uint16_t expected_vid, std::uint16_t expected_pid,
    std::uint8_t expected_bus, std::uint8_t expected_address,
    std::string_view expected_port_path, bool allow_vidpid_fallback) {
  AoaTargetMatchResult result;
  const std::string expected_suffix = port_suffix_view(expected_port_path);

  std::vector<std::size_t> port_matches;
  std::vector<std::size_t> addr_no_conflict_matches;
  std::vector<std::size_t> addr_port_conflicts;
  std::vector<std::size_t> full_port_conflicts;
  std::vector<std::size_t> cross_backend_port_conflicts;
  std::vector<std::size_t> suffix_matches;
  std::vector<std::size_t> vidpid_matches;

  // Collect every candidate before deciding so enumeration order can never
  // cause a conflicting bus/address match to shadow an exact physical port.
  for (std::size_t i = 0; i < candidates.size(); ++i) {
    const auto& cand = candidates[i];
    if (cand.vendor_id != expected_vid || cand.product_id != expected_pid) {
      continue;
    }
    const bool match_port =
        (!expected_port_path.empty() && cand.port_path == expected_port_path);
    const bool match_addr =
        (cand.bus == expected_bus && cand.address == expected_address);
    const bool port_conflict =
        (!expected_port_path.empty() && !cand.port_path.empty() &&
         cand.port_path != expected_port_path);
    const std::string cand_suffix = port_suffix_view(cand.port_path);
    const bool match_suffix =
        (!expected_suffix.empty() && !cand_suffix.empty() &&
         cand_suffix == expected_suffix);
    const bool cross_port_conflict = (port_conflict && !match_suffix);

    if (match_port) {
      port_matches.push_back(i);
    }
    if (port_conflict) {
      full_port_conflicts.push_back(i);
    }
    if (match_addr) {
      if (port_conflict) {
        addr_port_conflicts.push_back(i);
      } else {
        addr_no_conflict_matches.push_back(i);
      }
    }
    if (allow_vidpid_fallback) {
      vidpid_matches.push_back(i);
      if (match_suffix) {
        suffix_matches.push_back(i);
      } else if (cross_port_conflict) {
        cross_backend_port_conflicts.push_back(i);
      }
    }
  }

  // 1. Unique exact full physical port match always wins over bus/addr.
  if (port_matches.size() == 1U) {
    result.index = port_matches.front();
    result.reason = "exact_port";
    return result;
  }
  if (port_matches.size() > 1U) {
    result.ambiguous = true;
    result.reason = "ambiguous_port";
    return result;
  }

  // 2. Exact bus/address only succeeds when unique and free of port conflicts.
  if (!addr_no_conflict_matches.empty()) {
    if (addr_no_conflict_matches.size() == 1U && addr_port_conflicts.empty()) {
      result.index = addr_no_conflict_matches.front();
      result.reason = "exact_bus_addr";
      return result;
    }
    result.ambiguous = true;
    result.reason = "ambiguous_bus_addr_conflict";
    return result;
  }

  if (!allow_vidpid_fallback) {
    if (!addr_port_conflicts.empty() || !full_port_conflicts.empty()) {
      result.ambiguous = true;
      result.reason = "port_conflict";
    } else {
      result.reason = "not_found";
    }
    return result;
  }

  // 3. Cross-backend fallback (e.g. WinUSB -> UsbDk): require a unique port
  //    suffix match; never fall back to VID/PID alone when any candidate has
  //    a known port conflict (even if bus/address also changed or only one
  //    candidate remains).
  if (!suffix_matches.empty()) {
    if (suffix_matches.size() == 1U) {
      result.index = suffix_matches.front();
      result.reason = "unique_port_suffix";
      return result;
    }
    result.ambiguous = true;
    result.reason = "ambiguous_port_suffix";
    return result;
  }
  if (!addr_port_conflicts.empty() || !cross_backend_port_conflicts.empty()) {
    result.ambiguous = true;
    result.reason = "port_conflict";
    return result;
  }

  if (vidpid_matches.size() == 1U) {
    result.index = vidpid_matches.front();
    result.reason = "unique_vid_pid";
    return result;
  }
  if (vidpid_matches.size() > 1U) {
    result.ambiguous = true;
    result.reason = "ambiguous_vid_pid";
    return result;
  }

  result.reason = "not_found";
  return result;
}

bool try_open_aoa_switch_target(
    const std::vector<AoaTargetMatchCandidate>& candidates,
    const std::vector<AoaCandidateDescriptor>& descriptors,
    std::uint16_t expected_vid, std::uint16_t expected_pid,
    std::uint8_t expected_bus, std::uint8_t expected_address,
    std::string_view expected_port_path, bool candidate_allow_usbdk,
    bool is_usbdk_backend, bool allow_vidpid_fallback,
    const std::function<bool(std::size_t index)>& open_fn,
    std::string& reason_out) {
  if (is_usbdk_backend && !candidate_allow_usbdk) {
    reason_out = "candidate_usbdk_forbidden";
    return false;
  }
  const auto match = select_aoa_switch_target_index(
      candidates, expected_vid, expected_pid, expected_bus, expected_address,
      expected_port_path, allow_vidpid_fallback);
  if (!match.index.has_value() || *match.index >= descriptors.size()) {
    reason_out = match.reason.empty() ? "not_found" : match.reason;
    return false;
  }
  const auto decision = evaluate_aoa_switch_candidate(descriptors[*match.index]);
  if (!decision.allow_probe ||
      (is_usbdk_backend && !decision.allow_usbdk_takeover)) {
    reason_out = decision.reason;
    return false;
  }
  if (!open_fn) {
    reason_out = "no_open_fn";
    return false;
  }
  reason_out = "ok";
  return open_fn(*match.index);
}

std::string make_aoa_cooldown_key(std::uint16_t vendor_id,
                                  std::uint16_t product_id,
                                  std::string_view serial,
                                  std::string_view port_path,
                                  std::uint8_t bus, std::uint8_t address) {
  constexpr auto trim_view = host_util::trim_sv;
  char vp[16]{};
  std::snprintf(vp, sizeof(vp), "%04x:%04x", vendor_id, product_id);
  const std::string_view trimmed_serial = trim_view(serial);
  if (!trimmed_serial.empty()) {
    return std::string("vp:") + vp + "|sn:" + std::string(trimmed_serial);
  }
  const std::string_view trimmed_port = trim_view(port_path);
  if (!trimmed_port.empty()) {
    return std::string("vp:") + vp + "|port:" + std::string(trimmed_port);
  }
  return std::string("vp:") + vp + "|busaddr:" + std::to_string(bus) + ":" +
         std::to_string(address);
}

bool AoaCooldownTracker::is_in_cooldown(const std::string& key,
                                        std::int64_t now_ms) const {
  const auto it = switch_cooldown_until_ms_.find(key);
  if (it != switch_cooldown_until_ms_.end() && now_ms < it->second) {
    return true;
  }
  const auto uit = unsupported_until_ms_.find(key);
  return uit != unsupported_until_ms_.end() && now_ms < uit->second;
}

void AoaCooldownTracker::record_switch_cooldown(const std::string& key,
                                                std::int64_t now_ms,
                                                std::int64_t duration_ms) {
  switch_cooldown_until_ms_[key] = now_ms + duration_ms;
  last_seen_ms_[key] = now_ms;
}

std::uint32_t AoaCooldownTracker::record_protocol_failure(
    const std::string& key, const std::string& label, std::int64_t now_ms,
    std::int64_t& backoff_ms_out) {
  const std::uint32_t failures = ++protocol_failure_counts_[key];
  suspected_labels_[key] = label;
  backoff_ms_out = (failures < 2U) ? kFirstUnsupportedBackoffMs
                                   : kRepeatedUnsupportedBackoffMs;
  unsupported_until_ms_[key] = now_ms + backoff_ms_out;
  last_seen_ms_[key] = now_ms;
  return failures;
}

void AoaCooldownTracker::clear_protocol_failure(const std::string& key) {
  unsupported_until_ms_.erase(key);
  protocol_failure_counts_.erase(key);
  suspected_labels_.erase(key);
  if (switch_cooldown_until_ms_.count(key) == 0) {
    last_seen_ms_.erase(key);
  }
}

void AoaCooldownTracker::record_success(const std::string& key) {
  clear_protocol_failure(key);
}

void AoaCooldownTracker::clear_switch_cooldown(const std::string& key) {
  switch_cooldown_until_ms_.erase(key);
  if (unsupported_until_ms_.count(key) == 0 &&
      protocol_failure_counts_.count(key) == 0) {
    last_seen_ms_.erase(key);
  }
}

void AoaCooldownTracker::record_switch_started(
    const std::string& key, std::int64_t now_ms, std::int64_t duration_ms,
    const std::string& secondary_key) {
  clear_protocol_failure(key);
  record_switch_cooldown(key, now_ms, duration_ms);
  if (!secondary_key.empty() && secondary_key != key) {
    clear_protocol_failure(secondary_key);
    record_switch_cooldown(secondary_key, now_ms, duration_ms);
  }
}

AoaSwitchOutcome execute_aoa_switch_flow(
    const AoaSwitchCandidateMeta& candidate, AoaCooldownTracker& tracker,
    const MonotonicClockMsFn& now_ms_fn, bool usbdk_available,
    const std::function<AoaSwitchBackendAttempt()>& try_winusb,
    const std::function<AoaSwitchBackendAttempt()>& try_usbdk,
    std::mutex* tracker_mutex) {
  AoaSwitchOutcome out;
  out.pre_key = make_aoa_cooldown_key(candidate.vendor_id, candidate.product_id,
                                      candidate.serial, candidate.port_path,
                                      candidate.bus, candidate.address);
  out.final_key = out.pre_key;
  if (candidate.in_accessory_mode) {
    return out;
  }

  auto read_now_ms = [&]() -> std::int64_t {
    return now_ms_fn ? now_ms_fn() : 0;
  };
  auto with_tracker = [&](const auto& fn) {
    if (tracker_mutex != nullptr) {
      std::lock_guard lock(*tracker_mutex);
      return fn(tracker);
    }
    return fn(tracker);
  };

  // Sample entry time once to check active cooldown without holding the mutex
  // across subsequent synchronous USB I/O.
  const std::int64_t entry_now_ms = read_now_ms();
  if (with_tracker([&](AoaCooldownTracker& t) {
        return t.is_in_cooldown(out.pre_key, entry_now_ms);
      })) {
    out.skipped_cooldown = true;
    return out;
  }

  auto finish_success = [&](const AoaSwitchBackendAttempt& attempt,
                            bool used_usbdk) -> AoaSwitchOutcome {
    const std::string final_serial = !attempt.enriched_serial.empty()
                                         ? attempt.enriched_serial
                                         : candidate.serial;
    out.final_key = make_aoa_cooldown_key(
        candidate.vendor_id, candidate.product_id, final_serial,
        candidate.port_path, candidate.bus, candidate.address);
    // Re-sample clock after synchronous START succeeds so slow USB I/O never
    // shortens the 8000 ms protection window, and apply the exact same
    // completion timestamp to both pre_key and enriched final_key.
    const std::int64_t completed_now_ms = read_now_ms();
    with_tracker([&](AoaCooldownTracker& t) {
      t.record_switch_started(out.pre_key, completed_now_ms,
                              AoaCooldownTracker::kSwitchSuccessCooldownMs,
                              out.final_key);
      return 0;
    });
    out.switched = true;
    out.used_usbdk = used_usbdk;
    return out;
  };

  AoaSwitchBackendAttempt winusb =
      try_winusb ? try_winusb() : AoaSwitchBackendAttempt{};
  if (winusb.switched) {
    return finish_success(winusb, false);
  }
  if (!winusb.found) {
    out.error = winusb.error;
    out.backoff_branch = "not_found";
    out.backoff_ms = 2000;
    const std::int64_t failed_now_ms = read_now_ms();
    with_tracker([&](AoaCooldownTracker& t) {
      t.record_switch_cooldown(out.pre_key, failed_now_ms, out.backoff_ms);
      return 0;
    });
    return out;
  }

  bool driver_open_error = winusb.driver_open_error;
  bool unsupported = winusb.unsupported;
  bool busy = winusb.busy;
  int final_open_rc = winusb.open_rc;
  std::string error = winusb.error;

  if (!busy && candidate.allow_usbdk_takeover &&
      (driver_open_error || unsupported) && usbdk_available && try_usbdk) {
    AoaSwitchBackendAttempt usbdk = try_usbdk();
    if (usbdk.switched) {
      return finish_success(usbdk, true);
    }
    if (!usbdk.error.empty()) {
      error = usbdk.error;
    }
    if (usbdk.found || !usbdk.error.empty()) {
      driver_open_error = usbdk.driver_open_error;
      unsupported = usbdk.unsupported;
      final_open_rc = usbdk.open_rc;
    }
    busy = busy || usbdk.busy;
  }

  out.error = error;
  out.final_open_rc = final_open_rc;
  const std::int64_t failed_now_ms = read_now_ms();

  if (busy) {
    out.port_busy = true;
    out.backoff_branch = "busy";
    out.backoff_ms = 2000;
    with_tracker([&](AoaCooldownTracker& t) {
      t.record_switch_cooldown(out.pre_key, failed_now_ms, out.backoff_ms);
      return 0;
    });
    return out;
  }

  if (driver_open_error) {
    out.driver_missing = true;
    out.backoff_branch = "driver_open_error";
    out.backoff_ms = 3000;
    with_tracker([&](AoaCooldownTracker& t) {
      t.record_switch_cooldown(out.pre_key, failed_now_ms, out.backoff_ms);
      return 0;
    });
    return out;
  }

  if (unsupported) {
    out.protocol_unsupported = true;
    out.backoff_branch = "protocol_unsupported";
    out.backoff_ms = AoaCooldownTracker::kFirstUnsupportedBackoffMs;
    out.protocol_failures = with_tracker([&](AoaCooldownTracker& t) {
      return t.record_protocol_failure(out.pre_key, candidate.display_label,
                                       failed_now_ms, out.backoff_ms);
    });
    return out;
  }

  out.backoff_branch = "generic";
  out.backoff_ms = 2000;
  with_tracker([&](AoaCooldownTracker& t) {
    t.record_switch_cooldown(out.pre_key, failed_now_ms, out.backoff_ms);
    return 0;
  });
  return out;
}

AoaSwitchOutcome execute_aoa_switch_flow(
    const AoaSwitchCandidateMeta& candidate, AoaCooldownTracker& tracker,
    std::int64_t now_ms, bool usbdk_available,
    const std::function<AoaSwitchBackendAttempt()>& try_winusb,
    const std::function<AoaSwitchBackendAttempt()>& try_usbdk,
    std::mutex* tracker_mutex) {
  return execute_aoa_switch_flow(
      candidate, tracker, [now_ms]() { return now_ms; }, usbdk_available,
      try_winusb, try_usbdk, tracker_mutex);
}

void AoaCooldownTracker::prune(
    const std::unordered_set<std::string>& active_keys, std::int64_t now_ms) {
  for (const auto& key : active_keys) {
    last_seen_ms_[key] = now_ms;
  }
  for (auto it = switch_cooldown_until_ms_.begin();
       it != switch_cooldown_until_ms_.end();) {
    if (now_ms >= it->second) {
      it = switch_cooldown_until_ms_.erase(it);
    } else {
      ++it;
    }
  }
  for (auto it = protocol_failure_counts_.begin();
       it != protocol_failure_counts_.end();) {
    if (active_keys.count(it->first) != 0) {
      ++it;
      continue;
    }
    const auto seen_it = last_seen_ms_.find(it->first);
    const auto until_it = unsupported_until_ms_.find(it->first);
    const bool recently_seen =
        seen_it != last_seen_ms_.end() &&
        (now_ms - seen_it->second) < kTransientAbsenceGraceMs;
    const bool backoff_active =
        until_it != unsupported_until_ms_.end() && now_ms < until_it->second;
    if (recently_seen || backoff_active) {
      ++it;
      continue;
    }
    unsupported_until_ms_.erase(it->first);
    suspected_labels_.erase(it->first);
    last_seen_ms_.erase(it->first);
    it = protocol_failure_counts_.erase(it);
  }
  // Evict orphaned last_seen timestamps for keys with no active cooldown or
  // protocol-failure tracking so long-running hosts do not leak memory.
  for (auto it = last_seen_ms_.begin(); it != last_seen_ms_.end();) {
    if (active_keys.count(it->first) != 0 ||
        switch_cooldown_until_ms_.count(it->first) != 0 ||
        unsupported_until_ms_.count(it->first) != 0 ||
        protocol_failure_counts_.count(it->first) != 0) {
      ++it;
    } else {
      it = last_seen_ms_.erase(it);
    }
  }
}

std::pair<std::uint32_t, std::string>
AoaCooldownTracker::max_protocol_failure_info() const {
  std::uint32_t best_count = 0;
  std::string best_label;
  for (const auto& [key, count] : protocol_failure_counts_) {
    if (count > best_count) {
      best_count = count;
      const auto lit = suspected_labels_.find(key);
      if (lit != suspected_labels_.end()) {
        best_label = lit->second;
      }
    }
  }
  return {best_count, best_label};
}

void AoaCooldownTracker::clear() {
  switch_cooldown_until_ms_.clear();
  unsupported_until_ms_.clear();
  protocol_failure_counts_.clear();
  suspected_labels_.clear();
  last_seen_ms_.clear();
}

namespace {

using host_util::trim_sv;

std::string normalize_firewall_path(std::string_view path) {
  path = trim_sv(path);
  if (path.size() >= 2 && path.front() == '"' && path.back() == '"') {
    path.remove_prefix(1);
    path.remove_suffix(1);
  }
  if (path.rfind("\\\\?\\", 0) == 0 || path.rfind("//?/", 0) == 0) {
    path.remove_prefix(4);
  }
#ifdef _WIN32
  std::string expanded_utf8;
  if (path.find('%') != std::string_view::npos && !path.empty()) {
    const std::wstring wide = utf8_to_wide_local(std::string(path));
    if (!wide.empty()) {
      const DWORD needed = ExpandEnvironmentStringsW(wide.c_str(), nullptr, 0);
      if (needed > 1 && needed < 32768) {
        std::wstring buf(static_cast<std::size_t>(needed), L'\0');
        const DWORD written =
            ExpandEnvironmentStringsW(wide.c_str(), buf.data(), needed);
        if (written > 0 && written <= needed) {
          expanded_utf8 = host_util::wide_to_utf8_cstr(buf.c_str());
          path = expanded_utf8;
        }
      }
    }
  }
#endif
  std::string out;
  out.reserve(path.size());
  for (unsigned char ch : path) {
    if (ch == '/') {
      out.push_back('\\');
    } else if (ch >= 'A' && ch <= 'Z') {
      out.push_back(static_cast<char>(ch + ('a' - 'A')));
    } else {
      out.push_back(static_cast<char>(ch));
    }
  }
  return out;
}

bool parse_port_u16(std::string_view sv, std::uint16_t& out) {
  sv = trim_sv(sv);
  if (sv.empty() || sv.size() > 5) {
    return false;
  }
  std::uint32_t val = 0;
  for (char ch : sv) {
    if (ch < '0' || ch > '9') {
      return false;
    }
    val = val * 10U + static_cast<std::uint32_t>(ch - '0');
    if (val > 65535U) {
      return false;
    }
  }
  if (val == 0U) {
    return false;
  }
  out = static_cast<std::uint16_t>(val);
  return true;
}

bool lport_token_matches(std::string_view token, std::uint16_t target) {
  token = trim_sv(token);
  if (token.empty()) {
    return false;
  }
  const std::string low = to_lower_ascii(token);
  if (low == "*" || low == "any") {
    return true;
  }
  const std::size_t dash = token.find('-');
  if (dash != std::string_view::npos) {
    std::uint16_t lo = 0;
    std::uint16_t hi = 0;
    if (parse_port_u16(token.substr(0, dash), lo) &&
        parse_port_u16(token.substr(dash + 1), hi)) {
      return target >= lo && target <= hi;
    }
    return false;
  }
  std::uint16_t single = 0;
  return parse_port_u16(token, single) && single == target;
}

bool lport_list_matches(const std::vector<std::string_view>& lport_values,
                        std::uint16_t target) {
  if (lport_values.empty()) {
    return true;
  }
  for (std::string_view field : lport_values) {
    std::size_t start = 0;
    while (start <= field.size()) {
      const std::size_t comma = field.find(',', start);
      const std::string_view tok =
          comma == std::string_view::npos ? field.substr(start)
                                          : field.substr(start, comma - start);
      if (lport_token_matches(tok, target)) {
        return true;
      }
      if (comma == std::string_view::npos) {
        break;
      }
      start = comma + 1;
    }
  }
  return false;
}

#ifdef _WIN32
bool run_silent_command_checked(const std::wstring& exe_path,
                                const std::wstring& args, DWORD timeout_ms,
                                DWORD* exit_code_out = nullptr) {
  if (exe_path.empty()) {
    return false;
  }
  std::wstring cmdline = quote_arg_w(exe_path);
  if (!args.empty()) {
    cmdline += L" ";
    cmdline += args;
  }
  STARTUPINFOW si{};
  si.cb = sizeof(si);
  si.dwFlags = STARTF_USESHOWWINDOW;
  si.wShowWindow = SW_HIDE;
  PROCESS_INFORMATION pi{};
  std::vector<wchar_t> mutable_cmd(cmdline.begin(), cmdline.end());
  mutable_cmd.push_back(L'\0');
  const BOOL ok = CreateProcessW(exe_path.c_str(), mutable_cmd.data(), nullptr,
                                 nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                                 nullptr, &si, &pi);
  if (!ok) {
    return false;
  }
  const DWORD wait = WaitForSingleObject(pi.hProcess, timeout_ms);
  DWORD code = 1;
  if (wait == WAIT_OBJECT_0) {
    (void)GetExitCodeProcess(pi.hProcess, &code);
  } else if (wait == WAIT_TIMEOUT) {
    TerminateProcess(pi.hProcess, 1);
  }
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  if (exit_code_out != nullptr) {
    *exit_code_out = code;
  }
  return wait == WAIT_OBJECT_0 && code == 0;
}

std::wstring system_netsh_path_w() {
  return system_exe_path_w(L"netsh.exe");
}

bool parse_cli_port_u16(const char* raw, std::uint16_t& out) {
  if (raw == nullptr || raw[0] == '\0') {
    return false;
  }
  return parse_port_u16(std::string_view(raw), out);
}
#endif

}  // namespace

LanFirewallPublicCoverage evaluate_public_lan_firewall_rules(
    const std::vector<std::string>& raw_rule_values,
    std::string_view current_exe_path,
    std::uint16_t tcp_port,
    std::uint16_t udp_video_port,
    std::uint16_t udp_discovery_port) {
  LanFirewallPublicCoverage cov{};
  const std::string normalized_self = normalize_firewall_path(current_exe_path);

  for (const std::string& raw : raw_rule_values) {
    bool is_allow = false;
    bool is_active = false;
    bool is_in = false;
    bool has_profile = false;
    bool covers_public = false;
    bool has_protocol = false;
    bool matches_tcp = false;
    bool matches_udp = false;
    bool has_app = false;
    bool app_matches = false;
    bool has_svc = false;
    std::vector<std::string_view> lport_values;

    std::size_t pos = 0;
    const std::string_view sv(raw);
    while (pos < sv.size()) {
      const std::size_t sep = sv.find('|', pos);
      const std::string_view field =
          sep == std::string_view::npos ? sv.substr(pos)
                                        : sv.substr(pos, sep - pos);
      pos = (sep == std::string_view::npos) ? sv.size() : sep + 1;

      const std::size_t eq = field.find('=');
      if (eq == std::string_view::npos) {
        continue;
      }
      const std::string key = to_lower_ascii(trim_sv(field.substr(0, eq)));
      const std::string_view val = trim_sv(field.substr(eq + 1));

      if (key == "action") {
        is_allow = (to_lower_ascii(val) == "allow");
      } else if (key == "active") {
        is_active = (to_lower_ascii(val) == "true");
      } else if (key == "dir") {
        is_in = (to_lower_ascii(val) == "in");
      } else if (key == "profile") {
        has_profile = true;
        std::size_t p = 0;
        while (p <= val.size()) {
          const std::size_t comma = val.find(',', p);
          const std::string tok = to_lower_ascii(trim_sv(
              comma == std::string_view::npos ? val.substr(p)
                                              : val.substr(p, comma - p)));
          if (tok == "public" || tok == "any" || tok == "all") {
            covers_public = true;
          }
          if (comma == std::string_view::npos) {
            break;
          }
          p = comma + 1;
        }
      } else if (key == "protocol") {
        has_protocol = true;
        const std::string ptok = to_lower_ascii(val);
        if (ptok == "6" || ptok == "tcp") {
          matches_tcp = true;
        } else if (ptok == "17" || ptok == "udp") {
          matches_udp = true;
        } else if (ptok.empty() || ptok == "*" || ptok == "any" ||
                   ptok == "256") {
          matches_tcp = true;
          matches_udp = true;
        }
      } else if (key == "lport") {
        if (!val.empty()) {
          lport_values.push_back(val);
        }
      } else if (key == "app") {
        if (!val.empty()) {
          has_app = true;
          const std::string normalized_app = normalize_firewall_path(val);
          app_matches =
              (!normalized_self.empty() && normalized_app == normalized_self);
        }
      } else if (key == "svc") {
        if (!val.empty()) {
          has_svc = true;
        }
      }
    }

    if (!is_allow || !is_active || !is_in || has_svc) {
      continue;
    }
    if (has_profile && !covers_public) {
      continue;
    }
    if (has_app && !app_matches) {
      continue;
    }
    if (!has_protocol) {
      matches_tcp = true;
      matches_udp = true;
    }

    if (matches_tcp && lport_list_matches(lport_values, tcp_port)) {
      cov.tcp_19820 = true;
    }
    if (matches_udp && lport_list_matches(lport_values, udp_video_port)) {
      cov.udp_19821 = true;
    }
    if (matches_udp && lport_list_matches(lport_values, udp_discovery_port)) {
      cov.udp_19822 = true;
    }
    if (cov.all_covered()) {
      break;
    }
  }

  return cov;
}

LanFirewallPublicCoverage query_public_lan_firewall_coverage(
    std::uint16_t tcp_port,
    std::uint16_t udp_video_port,
    std::uint16_t udp_discovery_port) {
#ifdef _WIN32
  // If Windows Firewall Public profile itself is disabled, do not false-alarm.
  {
    HKEY pub_key = nullptr;
    if (RegOpenKeyExW(
            HKEY_LOCAL_MACHINE,
            L"SYSTEM\\CurrentControlSet\\Services\\SharedAccess\\Parameters\\"
            L"FirewallPolicy\\PublicProfile",
            0, KEY_READ, &pub_key) == ERROR_SUCCESS) {
      DWORD enable_fw = 1;
      DWORD type = 0;
      DWORD size = sizeof(enable_fw);
      const LONG qrc =
          RegQueryValueExW(pub_key, L"EnableFirewall", nullptr, &type,
                           reinterpret_cast<LPBYTE>(&enable_fw), &size);
      RegCloseKey(pub_key);
      if (qrc == ERROR_SUCCESS && type == REG_DWORD && enable_fw == 0) {
        return LanFirewallPublicCoverage{true, true, true};
      }
    }
  }

  wchar_t exe_buf[MAX_PATH]{};
  const DWORD exe_len = GetModuleFileNameW(
      nullptr, exe_buf, static_cast<DWORD>(std::size(exe_buf)));
  const std::string current_exe =
      (exe_len > 0 && exe_len < std::size(exe_buf))
          ? host_util::wide_to_utf8_cstr(exe_buf)
          : std::string{};

  HKEY rules_key = nullptr;
  if (RegOpenKeyExW(
          HKEY_LOCAL_MACHINE,
          L"SYSTEM\\CurrentControlSet\\Services\\SharedAccess\\Parameters\\"
          L"FirewallPolicy\\FirewallRules",
          0, KEY_READ, &rules_key) != ERROR_SUCCESS) {
    return LanFirewallPublicCoverage{true, true, true};
  }

  std::vector<std::string> rules;
  std::vector<wchar_t> name_buf(512);
  std::vector<BYTE> data_buf(4096);
  DWORD index = 0;
  for (;;) {
    DWORD name_len = static_cast<DWORD>(name_buf.size());
    DWORD data_len = static_cast<DWORD>(data_buf.size());
    DWORD type = 0;
    const LONG rc = RegEnumValueW(rules_key, index, name_buf.data(), &name_len,
                                  nullptr, &type, data_buf.data(), &data_len);
    if (rc == ERROR_NO_MORE_ITEMS) {
      break;
    }
    if (rc == ERROR_MORE_DATA) {
      if (name_len + 1 > name_buf.size()) {
        name_buf.resize(static_cast<std::size_t>(name_len) + 64);
      }
      if (data_len + sizeof(wchar_t) > data_buf.size()) {
        data_buf.resize(static_cast<std::size_t>(data_len) + 1024);
      }
      continue;
    }
    ++index;
    if (rc != ERROR_SUCCESS) {
      continue;
    }
    if ((type == REG_SZ || type == REG_EXPAND_SZ) && data_len >= sizeof(wchar_t)) {
      const std::size_t wchar_count = data_len / sizeof(wchar_t);
      std::wstring val(reinterpret_cast<const wchar_t*>(data_buf.data()),
                       wchar_count);
      while (!val.empty() && val.back() == L'\0') {
        val.pop_back();
      }
      if (!val.empty()) {
        rules.push_back(host_util::wide_to_utf8_cstr(val.c_str()));
      }
    }
  }
  RegCloseKey(rules_key);

  return evaluate_public_lan_firewall_rules(rules, current_exe, tcp_port,
                                            udp_video_port,
                                            udp_discovery_port);
#else
  (void)tcp_port;
  (void)udp_video_port;
  (void)udp_discovery_port;
  return LanFirewallPublicCoverage{true, true, true};
#endif
}

bool apply_lan_firewall_rules_direct(
    std::uint16_t tcp_port, std::uint16_t udp_video_port,
    std::uint16_t udp_discovery_port, std::string& message_out) {
#ifdef _WIN32
  wchar_t exe_buf[MAX_PATH]{};
  const DWORD exe_len = GetModuleFileNameW(
      nullptr, exe_buf, static_cast<DWORD>(std::size(exe_buf)));
  if (exe_len == 0 || exe_len >= std::size(exe_buf)) {
    message_out = "无法获取当前程序路径，防火墙规则未更新。";
    return false;
  }
  const std::wstring exe_path(exe_buf, exe_len);
  const std::wstring netsh = system_netsh_path_w();
  if (netsh.empty()) {
    message_out = "无法定位系统 netsh.exe，防火墙规则未更新。";
    return false;
  }

  struct FirewallRuleSpec {
    const wchar_t* name;
    const wchar_t* protocol;
    std::uint16_t port;
  };
  const FirewallRuleSpec specs[3]{
      {L"DeskMate LAN Control (TCP 19820)", L"TCP", tcp_port},
      {L"DeskMate LAN Video (UDP 19821)", L"UDP", udp_video_port},
      {L"DeskMate LAN Discovery (UDP 19822)", L"UDP", udp_discovery_port},
  };

  bool all_ok = true;
  for (const auto& spec : specs) {
    // Delete any stale rule with this name first (including old Private-only
    // rules or rules pointing at a different exe path).
    const std::wstring del_args =
        std::wstring(L"advfirewall firewall delete rule name=") +
        quote_arg_w(spec.name);
    (void)run_silent_command_checked(netsh, del_args, 10000);

    const std::wstring add_args =
        std::wstring(L"advfirewall firewall add rule name=") +
        quote_arg_w(spec.name) + L" dir=in action=allow program=" +
        quote_arg_w(exe_path) + L" protocol=" + spec.protocol +
        L" localport=" + std::to_wstring(spec.port) +
        L" profile=any enable=yes";
    DWORD add_rc = 1;
    if (!run_silent_command_checked(netsh, add_args, 10000, &add_rc)) {
      all_ok = false;
    }
  }

  if (all_ok) {
    message_out = "已在 Windows 防火墙（含公用网络/USB 共享网络）放行本程序端口。";
  } else {
    message_out = "添加 Windows 防火墙规则失败，请确认管理员权限或安全软件拦截。";
  }
  return all_ok;
#else
  (void)tcp_port;
  (void)udp_video_port;
  (void)udp_discovery_port;
  message_out = "non-Windows stub";
  return false;
#endif
}

bool ensure_lan_firewall_rules_elevated(
    std::uint16_t tcp_port, std::uint16_t udp_video_port,
    std::uint16_t udp_discovery_port, std::string& message_out) {
#ifdef _WIN32
  wchar_t exe_path[MAX_PATH]{};
  const DWORD exe_len = GetModuleFileNameW(
      nullptr, exe_path, static_cast<DWORD>(std::size(exe_path)));
  if (exe_len == 0 || exe_len >= std::size(exe_path)) {
    message_out = "无法获取当前程序路径，无法发起提权放行。";
    return false;
  }

  const std::wstring params =
      L"--ensure-lan-firewall --tcp-port " + std::to_wstring(tcp_port) +
      L" --udp-video-port " + std::to_wstring(udp_video_port) +
      L" --udp-discovery-port " + std::to_wstring(udp_discovery_port);

  SHELLEXECUTEINFOW sei{};
  sei.cbSize = sizeof(sei);
  sei.fMask = SEE_MASK_NOCLOSEPROCESS;
  sei.lpVerb = L"runas";
  sei.lpFile = exe_path;
  sei.lpParameters = params.c_str();
  sei.nShow = SW_HIDE;
  if (!ShellExecuteExW(&sei)) {
    if (GetLastError() == ERROR_CANCELLED) {
      message_out = "已取消管理员授权，防火墙规则未更新。";
    } else {
      message_out = "请求管理员权限失败，防火墙规则未更新。";
    }
    return false;
  }

  DWORD exit_code = 1;
  if (sei.hProcess != nullptr) {
    const DWORD wait = WaitForSingleObject(sei.hProcess, 20000);
    if (wait == WAIT_OBJECT_0) {
      (void)GetExitCodeProcess(sei.hProcess, &exit_code);
    } else if (wait == WAIT_TIMEOUT) {
      exit_code = 1;
    }
    CloseHandle(sei.hProcess);
  }

  if (exit_code == 0) {
    const auto cov = query_public_lan_firewall_coverage(
        tcp_port, udp_video_port, udp_discovery_port);
    if (cov.all_covered()) {
      message_out = "已放行公用网络防火墙入站规则（TCP " +
                    std::to_string(tcp_port) + " / UDP " +
                    std::to_string(udp_video_port) + "、" +
                    std::to_string(udp_discovery_port) + "）。";
      return true;
    }
    message_out = "防火墙规则已写入，但自检仍未全部生效，请检查第三方安全软件。";
    return false;
  }

  message_out = "写入 Windows 防火墙规则失败，请重试或手动放行。";
  return false;
#else
  (void)tcp_port;
  (void)udp_video_port;
  (void)udp_discovery_port;
  message_out = "non-Windows stub";
  return false;
#endif
}

int run_elevated_ensure_lan_firewall_cli(int argc, char** argv) {
#ifdef _WIN32
  std::uint16_t tcp_port = 19820;
  std::uint16_t udp_video_port = 19821;
  std::uint16_t udp_discovery_port = 19822;
  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--tcp-port" && i + 1 < argc) {
      (void)parse_cli_port_u16(argv[++i], tcp_port);
    } else if (arg == "--udp-video-port" && i + 1 < argc) {
      (void)parse_cli_port_u16(argv[++i], udp_video_port);
    } else if (arg == "--udp-discovery-port" && i + 1 < argc) {
      (void)parse_cli_port_u16(argv[++i], udp_discovery_port);
    }
  }
  std::string msg;
  return apply_lan_firewall_rules_direct(tcp_port, udp_video_port,
                                         udp_discovery_port, msg)
             ? 0
             : 1;
#else
  (void)argc;
  (void)argv;
  return 1;
#endif
}

}  // namespace deskmate::windows
