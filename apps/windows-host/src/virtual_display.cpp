#include "deskmate/windows/virtual_display.hpp"

#include "deskmate/windows/capture_encoder.hpp"
#include "deskmate/windows/display_path_planner.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <limits>
#include <unordered_set>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <setupapi.h>
#include <shellapi.h>
#endif

namespace deskmate::windows {
namespace {

std::string to_lower_ascii(std::string s) {
  for (char& ch : s) {
    ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
  }
  return s;
}

#ifdef _WIN32
// Parsec Virtual Display Adapter device interface GUID:
// {00b41627-04c4-429e-a26e-0265cf50c8fa}
constexpr GUID kParsecVddInterfaceGuid = {
    0x00b41627,
    0x04c4,
    0x429e,
    {0xa2, 0x6e, 0x02, 0x65, 0xcf, 0x50, 0xc8, 0xfa}};

constexpr DWORD kVddIoctlAdd = 0x0022e004;
constexpr DWORD kVddIoctlRemove = 0x0022a008;
constexpr DWORD kVddIoctlUpdate = 0x0022a00c;
constexpr DWORD kVddIoctlVersion = 0x0022e010;
constexpr wchar_t kMttVddPipeName[] = L"\\\\.\\pipe\\MTTVirtualDisplayPipe";

HANDLE open_parsec_vdd_handle() {
  HDEVINFO dev_info = SetupDiGetClassDevsW(
      &kParsecVddInterfaceGuid, nullptr, nullptr,
      DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
  if (dev_info == INVALID_HANDLE_VALUE) {
    return INVALID_HANDLE_VALUE;
  }

  HANDLE opened = INVALID_HANDLE_VALUE;
  SP_DEVICE_INTERFACE_DATA if_data{};
  if_data.cbSize = sizeof(if_data);
  for (DWORD idx = 0; SetupDiEnumDeviceInterfaces(
           dev_info, nullptr, &kParsecVddInterfaceGuid, idx, &if_data);
       ++idx) {
    DWORD required = 0;
    SetupDiGetDeviceInterfaceDetailW(dev_info, &if_data, nullptr, 0, &required,
                                     nullptr);
    if (required == 0) {
      continue;
    }
    std::vector<BYTE> detail_buf(required, 0);
    auto* detail =
        reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(detail_buf.data());
    detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
    if (!SetupDiGetDeviceInterfaceDetailW(dev_info, &if_data, detail, required,
                                          nullptr, nullptr)) {
      continue;
    }
    HANDLE h = CreateFileW(
        detail->DevicePath, GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OVERLAPPED | FILE_FLAG_NO_BUFFERING,
        nullptr);
    if (h != INVALID_HANDLE_VALUE) {
      opened = h;
      break;
    }
  }
  SetupDiDestroyDeviceInfoList(dev_info);
  return opened;
}

bool parsec_vdd_ioctl(HANDLE handle, DWORD code, const void* data,
                      DWORD data_size, int* out_value) {
  if (handle == nullptr || handle == INVALID_HANDLE_VALUE) {
    return false;
  }
  BYTE in_buf[32]{};
  if (data != nullptr && data_size > 0) {
    std::memcpy(in_buf, data,
                std::min<DWORD>(data_size, static_cast<DWORD>(sizeof(in_buf))));
  }
  OVERLAPPED ov{};
  ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if (ov.hEvent == nullptr) {
    return false;
  }
  int out_buf = 0;
  DWORD bytes_ret = 0;
  BOOL ok = DeviceIoControl(handle, code, in_buf, sizeof(in_buf), &out_buf,
                            sizeof(out_buf), &bytes_ret, &ov);
  if (!ok) {
    const DWORD err = GetLastError();
    if (err == ERROR_IO_PENDING) {
      const DWORD wait = WaitForSingleObject(ov.hEvent, 1500);
      ok = (wait == WAIT_OBJECT_0) &&
           GetOverlappedResult(handle, &ov, &bytes_ret, FALSE);
    }
  }
  CloseHandle(ov.hEvent);
  if (ok && out_value != nullptr) {
    *out_value = out_buf;
  }
  return ok != FALSE;
}

// Writes one entry of the driver's custom-mode table. HKLM\SOFTWARE\Parsec\vdd
// holds 5 global mode slots (0..4). Multi-device sessions must allocate distinct
// slots so adding a second device with a different resolution does not overwrite
// the first device's custom mode and drop its virtual display back to 60 Hz.
constexpr int kParsecMaxModeSlots = 5;

std::wstring parsec_slot_reg_path(int slot) {
  const int clamped = std::clamp(slot, 0, kParsecMaxModeSlots - 1);
  return L"SOFTWARE\\Parsec\\vdd\\" + std::to_wstring(clamped);
}

bool read_parsec_slot(int slot, int& width_out, int& height_out, int& hz_out) {
  HKEY key = nullptr;
  const std::wstring path = parsec_slot_reg_path(slot);
  if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path.c_str(), 0, KEY_QUERY_VALUE,
                    &key) != ERROR_SUCCESS ||
      key == nullptr) {
    return false;
  }
  auto read_dword = [key](const wchar_t* name, DWORD& value) -> bool {
    DWORD type = 0;
    DWORD size = sizeof(value);
    return RegQueryValueExW(key, name, nullptr, &type,
                            reinterpret_cast<BYTE*>(&value), &size) ==
               ERROR_SUCCESS &&
           type == REG_DWORD && size == sizeof(value);
  };
  DWORD w = 0;
  DWORD h = 0;
  DWORD hz = 0;
  const bool ok = read_dword(L"width", w) && read_dword(L"height", h) &&
                  read_dword(L"hz", hz) && w > 0 && h > 0 && hz > 0;
  RegCloseKey(key);
  if (ok) {
    width_out = static_cast<int>(w);
    height_out = static_cast<int>(h);
    hz_out = static_cast<int>(hz);
  }
  return ok;
}

int find_parsec_custom_resolution_slot(int width, int height, int refresh_hz) {
  if (width <= 0 || height <= 0 || refresh_hz <= 0) {
    return -1;
  }
  for (int slot = 0; slot < kParsecMaxModeSlots; ++slot) {
    int w = 0;
    int h = 0;
    int hz = 0;
    if (read_parsec_slot(slot, w, h, hz) && w == width && h == height &&
        hz == refresh_hz) {
      return slot;
    }
  }
  return -1;
}

int choose_parsec_mode_slot(const std::unordered_set<int>& pinned_slots) {
  // Prefer an unpopulated slot that is not pinned by an active virtual display.
  for (int slot = 0; slot < kParsecMaxModeSlots; ++slot) {
    if (pinned_slots.count(slot) != 0) {
      continue;
    }
    int w = 0;
    int h = 0;
    int hz = 0;
    if (!read_parsec_slot(slot, w, h, hz)) {
      return slot;
    }
  }
  // Otherwise reuse any non-pinned slot so active displays keep their modes.
  for (int slot = 0; slot < kParsecMaxModeSlots; ++slot) {
    if (pinned_slots.count(slot) == 0) {
      return slot;
    }
  }
  return 0;
}

bool register_parsec_custom_resolution(int width, int height, int refresh_hz,
                                       const std::unordered_set<int>& pinned_slots,
                                       int& chosen_slot_out,
                                       std::string& error) {
  error.clear();
  chosen_slot_out = -1;
  if (width <= 0 || height <= 0 || refresh_hz <= 0) {
    error = "Parsec VDD 自定义分辨率参数无效";
    return false;
  }
  const int existing_slot =
      find_parsec_custom_resolution_slot(width, height, refresh_hz);
  if (existing_slot >= 0) {
    chosen_slot_out = existing_slot;
    return true;
  }
  const int target_slot = choose_parsec_mode_slot(pinned_slots);
  if (write_parsec_custom_mode_direct(width, height, refresh_hz, error,
                                      target_slot)) {
    chosen_slot_out = target_slot;
    return true;
  }

  struct ElevatedAttemptKey {
    int w{};
    int h{};
    int hz{};
    int slot{};
  };
  static std::mutex s_elevate_mutex;
  static ElevatedAttemptKey s_last_elevate_attempt{};
  {
    std::lock_guard elock(s_elevate_mutex);
    if (s_last_elevate_attempt.w == width &&
        s_last_elevate_attempt.h == height &&
        s_last_elevate_attempt.hz == refresh_hz &&
        s_last_elevate_attempt.slot == target_slot) {
      return false;
    }
    s_last_elevate_attempt = {width, height, refresh_hz, target_slot};
  }

  wchar_t exe_path[MAX_PATH]{};
  const DWORD exe_len = GetModuleFileNameW(
      nullptr, exe_path, static_cast<DWORD>(std::size(exe_path)));
  if (exe_len > 0 && exe_len < std::size(exe_path)) {
    wchar_t params[128]{};
    std::swprintf(params, std::size(params),
                  L"--register-parsec-mode %d %d %d %d", width, height,
                  refresh_hz, target_slot);
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.lpVerb = L"runas";
    sei.lpFile = exe_path;
    sei.lpParameters = params;
    sei.nShow = SW_HIDE;
    if (ShellExecuteExW(&sei)) {
      if (sei.hProcess != nullptr) {
        (void)WaitForSingleObject(sei.hProcess, 15000);
        CloseHandle(sei.hProcess);
      }
      const int verified =
          find_parsec_custom_resolution_slot(width, height, refresh_hz);
      if (verified >= 0) {
        chosen_slot_out = verified;
        error.clear();
        return true;
      }
    }
  }
  return false;
}

bool send_mtt_vdd_command(const std::string& command, std::string& response) {
  response.clear();
  HANDLE pipe = CreateFileW(kMttVddPipeName, GENERIC_READ | GENERIC_WRITE, 0,
                            nullptr, OPEN_EXISTING, 0, nullptr);
  if (pipe == INVALID_HANDLE_VALUE) {
    return false;
  }
  std::string payload = command;
  if (payload.empty() || payload.back() != '\n') {
    payload.push_back('\n');
  }
  DWORD written = 0;
  const BOOL w_ok = WriteFile(pipe, payload.data(),
                              static_cast<DWORD>(payload.size()), &written,
                              nullptr);
  if (w_ok) {
    char buf[512]{};
    DWORD read = 0;
    if (ReadFile(pipe, buf, sizeof(buf) - 1, &read, nullptr) && read > 0) {
      response.assign(buf, buf + read);
    }
  }
  CloseHandle(pipe);
  return w_ok != FALSE;
}

bool mtt_vdd_pipe_available() {
  return WaitNamedPipeW(kMttVddPipeName, 50) != FALSE;
}

std::wstring utf8_to_wide_local(const std::string& text) {
  if (text.empty()) {
    return {};
  }
  const int needed = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, nullptr,
                                         0);
  if (needed <= 1) {
    return {};
  }
  std::wstring out(static_cast<std::size_t>(needed - 1), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, out.data(), needed);
  return out;
}

std::string wide_to_utf8_local(const wchar_t* text) {
  if (text == nullptr || text[0] == L'\0') {
    return {};
  }
  const int needed =
      WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
  if (needed <= 1) {
    return {};
  }
  std::string out(static_cast<std::size_t>(needed - 1), '\0');
  WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), needed, nullptr,
                      nullptr);
  return out;
}

bool is_display_device_virtual(const wchar_t* device_name) {
  if (device_name == nullptr || device_name[0] == L'\0') {
    return false;
  }
  DISPLAY_DEVICEW adapter_dd{};
  adapter_dd.cb = sizeof(adapter_dd);
  for (DWORD idx = 0; EnumDisplayDevicesW(nullptr, idx, &adapter_dd, 0);
       ++idx) {
    if (_wcsicmp(adapter_dd.DeviceName, device_name) == 0) {
      if (is_virtual_display_adapter_name(
              wide_to_utf8_local(adapter_dd.DeviceString)) ||
          is_virtual_display_adapter_name(
              wide_to_utf8_local(adapter_dd.DeviceID))) {
        return true;
      }
      break;
    }
    ZeroMemory(&adapter_dd, sizeof(adapter_dd));
    adapter_dd.cb = sizeof(adapter_dd);
  }
  DISPLAY_DEVICEW mon_dd{};
  mon_dd.cb = sizeof(mon_dd);
  if (EnumDisplayDevicesW(device_name, 0, &mon_dd, 0)) {
    if (is_virtual_display_adapter_name(
            wide_to_utf8_local(mon_dd.DeviceString)) ||
        is_virtual_display_adapter_name(wide_to_utf8_local(mon_dd.DeviceID))) {
      return true;
    }
  }
  return false;
}

// True when the DisplayConfig target belongs to a virtual display driver. The
// target device path (e.g. \\?\DISPLAY#PSCN0001#...) and the friendly name are
// checked against the same token list used for GDI adapters, so Parsec VDD,
// MttVDD, IddSampleDriver, SudoMaker etc. are recognised without enumerating
// every inactive physical panel's friendly name as a virtual one.
bool display_target_is_virtual(const DISPLAYCONFIG_PATH_INFO& path) {
  DISPLAYCONFIG_TARGET_DEVICE_NAME target_name{};
  target_name.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME;
  target_name.header.size = sizeof(target_name);
  target_name.header.adapterId = path.targetInfo.adapterId;
  target_name.header.id = path.targetInfo.id;
  if (DisplayConfigGetDeviceInfo(&target_name.header) == ERROR_SUCCESS) {
    if (is_virtual_display_adapter_name(
            wide_to_utf8_local(target_name.monitorFriendlyDeviceName)) ||
        is_virtual_display_adapter_name(
            wide_to_utf8_local(target_name.monitorDevicePath))) {
      return true;
    }
  }
  // Only *active* paths have a trustworthy GDI source name. Inactive paths
  // report an arbitrary/zero source id, so resolving that id to \\.\DISPLAYn
  // would happily return an unrelated virtual adapter and misclassify a
  // disabled laptop panel as virtual.
  if ((path.flags & DISPLAYCONFIG_PATH_ACTIVE) == 0) {
    return false;
  }
  DISPLAYCONFIG_SOURCE_DEVICE_NAME src_name{};
  src_name.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
  src_name.header.size = sizeof(src_name);
  src_name.header.adapterId = path.sourceInfo.adapterId;
  src_name.header.id = path.sourceInfo.id;
  if (DisplayConfigGetDeviceInfo(&src_name.header) == ERROR_SUCCESS) {
    if (is_display_device_virtual(src_name.viewGdiDeviceName)) {
      return true;
    }
  }
  return false;
}

DisplayPathState to_path_state(const DISPLAYCONFIG_PATH_INFO& path) {
  DisplayPathState state;
  state.address.adapter_low = path.targetInfo.adapterId.LowPart;
  state.address.adapter_high = path.targetInfo.adapterId.HighPart;
  state.address.target_id = path.targetInfo.id;
  state.source_adapter_low = path.sourceInfo.adapterId.LowPart;
  state.source_adapter_high = path.sourceInfo.adapterId.HighPart;
  state.source_id = path.sourceInfo.id;
  state.active = (path.flags & DISPLAYCONFIG_PATH_ACTIVE) != 0;
  state.target_available = path.targetInfo.targetAvailable != 0;
  state.kind = display_target_is_virtual(path) ? DisplayPathKind::Virtual
                                               : DisplayPathKind::Physical;
  state.source_mode_index = path.sourceInfo.modeInfoIdx;
  state.target_mode_index = path.targetInfo.modeInfoIdx;
  return state;
}

void apply_path_state(const DisplayPathState& state, DISPLAYCONFIG_PATH_INFO& path) {
  // Only the ACTIVE bit is ours to change; BOOT_PERSISTENT and other flags
  // come from the driver/database and must survive a supplied-config apply.
  if (state.active) {
    path.flags |= DISPLAYCONFIG_PATH_ACTIVE;
  } else {
    path.flags &= ~static_cast<UINT32>(DISPLAYCONFIG_PATH_ACTIVE);
  }
  // The planner re-points newly activated paths at their target adapter
  // (inactive paths report an arbitrary source adapter), and leaves the
  // queried source adapter of already-active paths untouched. Inactive paths
  // keep the adapter the driver reported so validation never sees a
  // half-rewritten path.
  if (state.active) {
    path.sourceInfo.adapterId.LowPart = state.source_adapter_low;
    path.sourceInfo.adapterId.HighPart = state.source_adapter_high;
  }
  path.sourceInfo.id = state.source_id;
  path.sourceInfo.modeInfoIdx = state.source_mode_index;
  path.targetInfo.modeInfoIdx = state.target_mode_index;
  // Supplied paths are validated against the mode database; clearing clone
  // group ids avoids Windows refusing the array with ERROR_INVALID_PARAMETER.
  path.sourceInfo.cloneGroupId = 0;
}

void annotate_monitors_with_display_config_impl(
    std::vector<MonitorInfo>& monitors) {
  if (monitors.empty()) {
    return;
  }
  for (int attempt = 0; attempt < 4; ++attempt) {
    UINT32 path_count = 0;
    UINT32 mode_count = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &path_count,
                                    &mode_count) != ERROR_SUCCESS) {
      return;
    }
    if (path_count == 0) {
      return;
    }
    std::vector<DISPLAYCONFIG_PATH_INFO> paths(path_count);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(mode_count);
    const LONG rc = QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &path_count,
                                       paths.data(), &mode_count, modes.data(),
                                       nullptr);
    if (rc == ERROR_INSUFFICIENT_BUFFER) {
      continue;
    }
    if (rc != ERROR_SUCCESS) {
      return;
    }
    for (UINT32 i = 0; i < path_count; ++i) {
      DISPLAYCONFIG_SOURCE_DEVICE_NAME src_name{};
      src_name.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
      src_name.header.size = sizeof(src_name);
      src_name.header.adapterId = paths[i].sourceInfo.adapterId;
      src_name.header.id = paths[i].sourceInfo.id;
      if (DisplayConfigGetDeviceInfo(&src_name.header) != ERROR_SUCCESS) {
        continue;
      }
      for (auto& monitor : monitors) {
        if (monitor.name.empty() ||
            _wcsicmp(src_name.viewGdiDeviceName,
                     utf8_to_wide_local(monitor.name).c_str()) != 0) {
          continue;
        }
        monitor.adapter_low = paths[i].targetInfo.adapterId.LowPart;
        monitor.adapter_high = paths[i].targetInfo.adapterId.HighPart;
        monitor.target_id = paths[i].targetInfo.id;
        break;
      }
    }
    return;
  }
}

// Returns the refresh rate actually applied, or 0 when nothing changed.
int apply_best_mode_for_monitor(std::uintptr_t monitor_handle, int target_w,
                                int target_h, int target_hz,
                                std::string& log_out) {
  if (monitor_handle == 0) {
    return 0;
  }
  MONITORINFOEXW mi{};
  mi.cbSize = sizeof(mi);
  if (!GetMonitorInfoW(reinterpret_cast<HMONITOR>(monitor_handle), &mi)) {
    return 0;
  }
  if (!is_display_device_virtual(mi.szDevice)) {
    log_out += " [已拒绝修改物理显示器分辨率]";
    return 0;
  }
  const bool want_portrait = target_h > target_w;
  const DWORD desired_orientation = want_portrait ? DMDO_90 : DMDO_DEFAULT;

  // EnumDisplaySettingsExW with EDS_ROTATEDMODE enumerates modes across all
  // orientations, so switching from DMDO_90 back to DMDO_DEFAULT (or vice
  // versa) always finds the target orientation's modes.
  std::vector<DisplayModeCandidate> oriented_candidates;
  std::vector<DisplayModeCandidate> landscape_candidates;
  std::vector<DisplayModeCandidate> all_candidates;
  DEVMODEW dm{};
  dm.dmSize = sizeof(dm);
  for (DWORD idx = 0;
       EnumDisplaySettingsExW(mi.szDevice, idx, &dm, EDS_ROTATEDMODE);
       ++idx) {
    if (dm.dmPelsWidth > 0 && dm.dmPelsHeight > 0) {
      const DisplayModeCandidate cand{
          static_cast<int>(dm.dmPelsWidth), static_cast<int>(dm.dmPelsHeight),
          dm.dmDisplayFrequency > 1 ? static_cast<int>(dm.dmDisplayFrequency)
                                    : 60};
      all_candidates.push_back(cand);
      if (dm.dmDisplayOrientation == desired_orientation) {
        oriented_candidates.push_back(cand);
      }
      if (dm.dmDisplayOrientation == DMDO_DEFAULT &&
          cand.width >= cand.height) {
        landscape_candidates.push_back(cand);
      }
    }
    ZeroMemory(&dm, sizeof(dm));
    dm.dmSize = sizeof(dm);
  }
  if (all_candidates.empty()) {
    ZeroMemory(&dm, sizeof(dm));
    dm.dmSize = sizeof(dm);
    for (DWORD idx = 0; EnumDisplaySettingsW(mi.szDevice, idx, &dm); ++idx) {
      if (dm.dmPelsWidth > 0 && dm.dmPelsHeight > 0) {
        const DisplayModeCandidate cand{
            static_cast<int>(dm.dmPelsWidth), static_cast<int>(dm.dmPelsHeight),
            dm.dmDisplayFrequency > 1 ? static_cast<int>(dm.dmDisplayFrequency)
                                      : 60};
        all_candidates.push_back(cand);
        if (cand.width >= cand.height) {
          landscape_candidates.push_back(cand);
        }
      }
      ZeroMemory(&dm, sizeof(dm));
      dm.dmSize = sizeof(dm);
    }
  }

  std::optional<DisplayModeCandidate> picked =
      pick_best_display_mode(oriented_candidates, target_w, target_h, target_hz);
  DWORD target_orientation = desired_orientation;
  if (!picked.has_value()) {
    const int land_w = std::max(target_w, target_h);
    const int land_h = std::min(target_w, target_h);
    const auto& fallback_pool =
        !landscape_candidates.empty() ? landscape_candidates : all_candidates;
    const auto land_pick =
        pick_best_display_mode(fallback_pool, land_w, land_h, target_hz);
    if (!land_pick.has_value()) {
      return 0;
    }
    const int mode_long = std::max(land_pick->width, land_pick->height);
    const int mode_short = std::min(land_pick->width, land_pick->height);
    picked = DisplayModeCandidate{
        want_portrait ? mode_short : mode_long,
        want_portrait ? mode_long : mode_short,
        land_pick->refresh_hz};
  }
  const DisplayModeCandidate chosen = *picked;

  DEVMODEW cur{};
  cur.dmSize = sizeof(cur);
  const bool has_cur =
      EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &cur) != FALSE;
  if (has_cur &&
      static_cast<int>(cur.dmPelsWidth) == chosen.width &&
      static_cast<int>(cur.dmPelsHeight) == chosen.height &&
      static_cast<int>(cur.dmDisplayFrequency) == chosen.refresh_hz &&
      cur.dmDisplayOrientation == target_orientation) {
    return chosen.refresh_hz;
  }
  DEVMODEW apply{};
  if (has_cur) {
    apply = cur;
  }
  apply.dmSize = sizeof(apply);
  apply.dmDriverExtra = 0;
  apply.dmPelsWidth = static_cast<DWORD>(chosen.width);
  apply.dmPelsHeight = static_cast<DWORD>(chosen.height);
  apply.dmDisplayFrequency = static_cast<DWORD>(chosen.refresh_hz);
  apply.dmDisplayOrientation = target_orientation;
  apply.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_DISPLAYFREQUENCY |
                   DM_DISPLAYORIENTATION;
  const LONG chg =
      ChangeDisplaySettingsExW(mi.szDevice, &apply, nullptr, CDS_UPDATEREGISTRY,
                               nullptr);
  log_out += " mode=" + std::to_string(chosen.width) + "x" +
             std::to_string(chosen.height) + "@" +
             std::to_string(chosen.refresh_hz) +
             (target_orientation == DMDO_90 ? " [DMDO_90]" : " [DMDO_DEFAULT]") +
             " (rc=" + std::to_string(chg) + ")";
  if (chg != DISP_CHANGE_SUCCESSFUL) {
    log_out += " [模式切换失败]";
    return 0;
  }
  if (chosen.refresh_hz < target_hz) {
    log_out += " [驱动不支持 " + std::to_string(target_hz) + "Hz，实际 " +
               std::to_string(chosen.refresh_hz) + "Hz]";
  }
  return chosen.refresh_hz;
}
#endif

}  // namespace

bool write_parsec_custom_mode_direct(int width, int height, int refresh_hz,
                                     std::string& error, int slot) {
  error.clear();
  if (width <= 0 || height <= 0 || refresh_hz <= 0) {
    error = "Parsec VDD 自定义分辨率参数无效";
    return false;
  }
#ifdef _WIN32
  const int clamped_slot = std::clamp(slot, 0, kParsecMaxModeSlots - 1);
  const std::wstring path = parsec_slot_reg_path(clamped_slot);
  HKEY key = nullptr;
  const LONG rc = RegCreateKeyExW(HKEY_LOCAL_MACHINE, path.c_str(), 0, nullptr,
                                  REG_OPTION_NON_VOLATILE, KEY_SET_VALUE,
                                  nullptr, &key, nullptr);
  if (rc != ERROR_SUCCESS || key == nullptr) {
    error = "无法写入 HKLM\\SOFTWARE\\Parsec\\vdd\\" +
            std::to_string(clamped_slot) +
            "（需要管理员权限），当前刷新率可能未被虚拟屏驱动接受";
    return false;
  }
  const DWORD w = static_cast<DWORD>(width);
  const DWORD h = static_cast<DWORD>(height);
  const DWORD hz = static_cast<DWORD>(refresh_hz);
  const LONG w_rc = RegSetValueExW(key, L"width", 0, REG_DWORD,
                                   reinterpret_cast<const BYTE*>(&w), sizeof(w));
  const LONG h_rc =
      RegSetValueExW(key, L"height", 0, REG_DWORD,
                     reinterpret_cast<const BYTE*>(&h), sizeof(h));
  const LONG hz_rc =
      RegSetValueExW(key, L"hz", 0, REG_DWORD,
                     reinterpret_cast<const BYTE*>(&hz), sizeof(hz));
  RegCloseKey(key);
  if (w_rc != ERROR_SUCCESS || h_rc != ERROR_SUCCESS ||
      hz_rc != ERROR_SUCCESS) {
    error = "写入 Parsec VDD 自定义分辨率失败（需要管理员权限）";
    return false;
  }
  return true;
#else
  (void)slot;
  error = "non-Windows stub";
  return false;
#endif
}

const char* display_scale_preset_id(DisplayScalePreset preset) noexcept {
  switch (preset) {
    case DisplayScalePreset::LargerText:
      return "larger_text";
    case DisplayScalePreset::Standard:
      return "standard";
    case DisplayScalePreset::MoreSpace:
      return "more_space";
  }
  return "standard";
}

std::optional<DisplayScalePreset> display_scale_preset_from_id(
    const std::string& id) noexcept {
  if (id == "larger_text") return DisplayScalePreset::LargerText;
  if (id == "standard") return DisplayScalePreset::Standard;
  if (id == "more_space") return DisplayScalePreset::MoreSpace;
  return std::nullopt;
}

std::string display_scale_preset_label(DisplayScalePreset preset) {
  switch (preset) {
    case DisplayScalePreset::LargerText:
      return "较大文字";
    case DisplayScalePreset::Standard:
      return "默认";
    case DisplayScalePreset::MoreSpace:
      return "更多空间";
  }
  return "默认";
}

namespace {
constexpr int kWindowsDpiScaleValues[] = {
    100, 125, 150, 175, 200, 225, 250, 300, 350, 400, 450, 500};
constexpr int kWindowsDpiScaleCount =
    static_cast<int>(sizeof(kWindowsDpiScaleValues) /
                     sizeof(kWindowsDpiScaleValues[0]));
}  // namespace

int compute_dpi_relative_step(DisplayScalePreset preset, int min_relative,
                              int max_relative) noexcept {
  const int lo = std::min(min_relative, max_relative);
  const int hi = std::max(min_relative, max_relative);
  int desired = 0;
  if (preset == DisplayScalePreset::LargerText) {
    desired = 1;
  } else if (preset == DisplayScalePreset::MoreSpace) {
    desired = -1;
  }
  return std::clamp(desired, lo, hi);
}

int normalize_dpi_scale_percent(int percent) noexcept {
  if (percent <= 0) {
    return 0;
  }
  int best = kWindowsDpiScaleValues[0];
  int best_diff = std::abs(percent - best);
  for (int i = 1; i < kWindowsDpiScaleCount; ++i) {
    const int v = kWindowsDpiScaleValues[i];
    const int diff = std::abs(percent - v);
    if (diff < best_diff) {
      best = v;
      best_diff = diff;
    }
  }
  return best;
}

MonitorDpiScaleInfo build_monitor_dpi_scale_info(int min_relative,
                                                 int current_relative,
                                                 int max_relative) {
  MonitorDpiScaleInfo info;
  const int lo = std::min(min_relative, max_relative);
  const int hi = std::max(min_relative, max_relative);
  // In Windows DisplayConfig (-3), index 0 in kWindowsDpiScaleValues (100%)
  // corresponds to `lo` (minScaleRel <= 0), and recommended scale is rel == 0.
  const int base_idx = std::clamp(-lo, 0, kWindowsDpiScaleCount - 1);
  const int min_idx = std::clamp(base_idx + lo, 0, kWindowsDpiScaleCount - 1);
  const int max_idx = std::clamp(base_idx + hi, min_idx, kWindowsDpiScaleCount - 1);
  const int cur_idx = std::clamp(base_idx + std::clamp(current_relative, lo, hi),
                                 min_idx, max_idx);
  info.min_percent = kWindowsDpiScaleValues[min_idx];
  info.max_percent = kWindowsDpiScaleValues[max_idx];
  info.recommended_percent = kWindowsDpiScaleValues[base_idx];
  info.current_percent = kWindowsDpiScaleValues[cur_idx];
  info.available_percents.reserve(static_cast<std::size_t>(max_idx - min_idx + 1));
  for (int i = min_idx; i <= max_idx; ++i) {
    info.available_percents.push_back(kWindowsDpiScaleValues[i]);
  }
  return info;
}

int compute_dpi_relative_for_percent(int target_percent, int min_relative,
                                     int max_relative) noexcept {
  const int lo = std::min(min_relative, max_relative);
  const int hi = std::max(min_relative, max_relative);
  if (target_percent <= 0) {
    return std::clamp(0, lo, hi);
  }
  const int base_idx = std::clamp(-lo, 0, kWindowsDpiScaleCount - 1);
  const int min_idx = std::clamp(base_idx + lo, 0, kWindowsDpiScaleCount - 1);
  const int max_idx = std::clamp(base_idx + hi, min_idx, kWindowsDpiScaleCount - 1);
  int best_idx = min_idx;
  int best_diff = std::abs(target_percent - kWindowsDpiScaleValues[min_idx]);
  for (int i = min_idx + 1; i <= max_idx; ++i) {
    const int diff = std::abs(target_percent - kWindowsDpiScaleValues[i]);
    if (diff < best_diff) {
      best_diff = diff;
      best_idx = i;
    }
  }
  return std::clamp(best_idx - base_idx, lo, hi);
}

bool is_virtual_display_adapter_name(const std::string& friendly_name) {
  const std::string low = to_lower_ascii(friendly_name);
  if (low.empty()) {
    return false;
  }
  static constexpr const char* kTokens[] = {
      "parsec",       "pscn",         "virtual display", "iddsample",
      "mttvdd",       "sudomaker",    "indirect display", "spacedesk",
      "amyuni",       "luminoncore",  "vdd",
  };
  for (const char* token : kTokens) {
    if (low.find(token) != std::string::npos) {
      return true;
    }
  }
  return false;
}

std::optional<MonitorInfo> find_newly_created_virtual_monitor(
    const std::vector<MonitorInfo>& current_monitors,
    const std::unordered_set<std::string>& before_device_names) {
  std::optional<MonitorInfo> primary_fallback;
  for (const auto& m : current_monitors) {
    if (!m.is_virtual) {
      continue;
    }
    if (!m.name.empty() && before_device_names.count(m.name) != 0) {
      continue;
    }
    if (!m.primary) {
      return m;
    }
    if (!primary_fallback.has_value()) {
      primary_fallback = m;
    }
  }
  return primary_fallback;
}

const MonitorInfo* pick_unused_virtual_monitor(
    const std::vector<MonitorInfo>& monitors,
    const std::unordered_set<std::uintptr_t>& used_handles) {
  const MonitorInfo* primary_fallback = nullptr;
  for (const auto& m : monitors) {
    if (!m.is_virtual) {
      continue;
    }
    if (m.handle != 0 && used_handles.count(m.handle) != 0) {
      continue;
    }
    if (!m.primary) {
      return &m;
    }
    if (primary_fallback == nullptr) {
      primary_fallback = &m;
    }
  }
  return primary_fallback;
}

void annotate_monitors_with_display_config(
    std::vector<MonitorInfo>& monitors) {
#ifdef _WIN32
  annotate_monitors_with_display_config_impl(monitors);
#else
  (void)monitors;
#endif
}

const MonitorInfo* find_monitor_by_identity(
    const std::vector<MonitorInfo>& monitors, std::uint32_t adapter_low,
    std::int32_t adapter_high, std::uint32_t target_id,
    const std::string& device_name, std::uintptr_t handle) {
  // Resolution order: stable DisplayConfig identity, then the (possibly
  // refreshed) GDI device name, then the (possibly stale) HMONITOR.
  if (target_id != 0) {
    for (const auto& m : monitors) {
      if (m.target_id == target_id && m.adapter_low == adapter_low &&
          m.adapter_high == adapter_high) {
        return &m;
      }
    }
  }
  if (!device_name.empty()) {
    const std::string wanted = to_lower_ascii(device_name);
    for (const auto& m : monitors) {
      if (to_lower_ascii(m.name) == wanted) {
        return &m;
      }
    }
  }
  if (handle != 0) {
    for (const auto& m : monitors) {
      if (m.handle == handle) {
        return &m;
      }
    }
  }
  return nullptr;
}

void clear_mirror_source_identity_cache(
    std::uintptr_t& monitor_handle, std::uint32_t& monitor_adapter_low,
    std::int32_t& monitor_adapter_high,
    std::uint32_t& monitor_target_id) noexcept {
  monitor_handle = 0;
  monitor_adapter_low = 0;
  monitor_adapter_high = 0;
  monitor_target_id = 0;
}

const MonitorInfo* select_physical_mirror_monitor(
    const std::vector<MonitorInfo>& monitors,
    const std::string& mirror_source_device_name,
    std::uint32_t cached_adapter_low, std::int32_t cached_adapter_high,
    std::uint32_t cached_target_id, std::uintptr_t cached_handle) {
  if (monitors.empty()) {
    return nullptr;
  }
  if (!mirror_source_device_name.empty()) {
    if (const MonitorInfo* matched = find_monitor_by_identity(
            monitors, cached_adapter_low, cached_adapter_high,
            cached_target_id, mirror_source_device_name, cached_handle);
        matched != nullptr && !matched->is_virtual) {
      return matched;
    }
  }
  for (const auto& m : monitors) {
    if (!m.is_virtual && m.primary) {
      return &m;
    }
  }
  for (const auto& m : monitors) {
    if (!m.is_virtual) {
      return &m;
    }
  }
  return nullptr;
}

bool should_apply_virtual_display_mode(bool monitor_is_virtual,
                                       bool newly_created, int current_w,
                                       int current_h, int target_w,
                                       int target_h, int current_hz,
                                       int target_hz, double prev_hz,
                                       double target_hz_exact) noexcept {
  if (!monitor_is_virtual || newly_created) {
    return false;
  }
  const bool size_mismatch =
      (target_w > 0 && target_h > 0) &&
      (current_w != target_w || current_h != target_h);
  return size_mismatch || (current_hz != target_hz) ||
         (prev_hz > 0.0 && std::abs(prev_hz - target_hz_exact) >= 0.02);
}

std::optional<DisplayModeCandidate> pick_best_display_mode(
    const std::vector<DisplayModeCandidate>& modes, int target_w, int target_h,
    int target_hz) {
  if (modes.empty() || target_w <= 0 || target_h <= 0) {
    return std::nullopt;
  }
  const int want_hz = std::max(1, target_hz);
  const double target_aspect =
      static_cast<double>(target_w) / static_cast<double>(target_h);
  const double target_area =
      static_cast<double>(target_w) * static_cast<double>(target_h);

  const DisplayModeCandidate* best = nullptr;
  double best_score = std::numeric_limits<double>::max();

  for (const auto& m : modes) {
    if (m.width <= 0 || m.height <= 0) {
      continue;
    }
    const int hz = std::max(1, m.refresh_hz);
    double score = 0.0;
    if (m.width == target_w && m.height == target_h) {
      score = static_cast<double>(std::abs(hz - want_hz)) * 0.001 +
              (hz < want_hz ? 0.0005 : 0.0);
    } else {
      const double aspect =
          static_cast<double>(m.width) / static_cast<double>(m.height);
      const double area =
          static_cast<double>(m.width) * static_cast<double>(m.height);
      const double aspect_diff = std::abs(aspect - target_aspect);
      const double area_diff =
          std::abs(area - target_area) / std::max(1.0, target_area);
      const double hz_diff = static_cast<double>(std::abs(hz - want_hz)) / 60.0;
      score = 100.0 + aspect_diff * 500.0 + area_diff * 50.0 + hz_diff * 2.0;
    }
    if (score < best_score) {
      best_score = score;
      best = &m;
    }
  }
  if (best == nullptr) {
    return std::nullopt;
  }
  return *best;
}

VirtualDisplayManager::~VirtualDisplayManager() { destroy_all(); }

VirtualDisplayStatus VirtualDisplayManager::probe_status() const {
  VirtualDisplayStatus status;
#ifdef _WIN32
  bool any_active_vdd = false;
  std::string active_name;
  const auto monitors = enumerate_monitors();
  if (const auto* active_vdd = pick_unused_virtual_monitor(monitors, {});
      active_vdd != nullptr) {
    any_active_vdd = true;
    active_name = active_vdd->friendly_name;
  }

  HANDLE parsec = open_parsec_vdd_handle();
  if (parsec != INVALID_HANDLE_VALUE) {
    int ver = 0;
    (void)parsec_vdd_ioctl(parsec, kVddIoctlVersion, nullptr, 0, &ver);
    CloseHandle(parsec);
    status.backend = VirtualDisplayBackend::ParsecVdd;
    status.driver_installed = true;
    status.active_virtual_display = any_active_vdd;
    status.backend_name = "Parsec VDD";
    status.detail = "已就绪（Parsec Virtual Display Driver v" +
                    std::to_string(ver) + "，可自动创建独立虚拟扩展屏）";
    return status;
  }

  if (mtt_vdd_pipe_available()) {
    status.backend = VirtualDisplayBackend::MttVdd;
    status.driver_installed = true;
    status.active_virtual_display = any_active_vdd;
    status.backend_name = "MttVDD";
    status.detail = "已就绪（Virtual Display Driver 管道已运行）";
    return status;
  }

  if (any_active_vdd) {
    status.backend = VirtualDisplayBackend::ExistingExtended;
    status.driver_installed = true;
    status.active_virtual_display = true;
    status.backend_name = active_name;
    status.detail = "检测到系统已有虚拟扩展显示器，将自动独立分配副屏输出";
    return status;
  }

  status.backend = VirtualDisplayBackend::None;
  status.driver_installed = false;
  status.active_virtual_display = false;
  status.backend_name = "未安装";
  status.detail =
      "未检测到虚拟屏驱动（Parsec VDD / MttVDD）：Windows 需要安装 IddCx 虚拟屏驱动才能新增独立虚拟扩展屏，不会占用您现有的物理副屏";
#else
  status.backend = VirtualDisplayBackend::None;
  status.backend_name = "非 Windows 环境";
#endif
  return status;
}

bool VirtualDisplayManager::ensure_extended_topology(
    std::string& log_out, bool activate_inactive_targets) {
  log_out.clear();
#ifdef _WIN32
  // Everything below operates on an explicit path array. SDC_TOPOLOGY_EXTEND
  // would light up *every* available display, which silently overrides the
  // user's "Second screen only" setup by re-enabling e.g. the disabled laptop
  // panel. Only inactive targets that belong to a virtual display driver are
  // ever activated here.
  std::vector<DISPLAYCONFIG_PATH_INFO> paths;
  std::vector<DISPLAYCONFIG_MODE_INFO> modes;
  LONG query_rc = ERROR_SUCCESS;
  for (int attempt = 0; attempt < 4; ++attempt) {
    UINT32 path_count = 0;
    UINT32 mode_count = 0;
    query_rc =
        GetDisplayConfigBufferSizes(QDC_ALL_PATHS, &path_count, &mode_count);
    if (query_rc != ERROR_SUCCESS) {
      break;
    }
    if (path_count == 0) {
      return false;
    }
    paths.assign(path_count, DISPLAYCONFIG_PATH_INFO{});
    modes.assign(mode_count, DISPLAYCONFIG_MODE_INFO{});
    query_rc = QueryDisplayConfig(QDC_ALL_PATHS, &path_count, paths.data(),
                                  &mode_count, modes.data(), nullptr);
    if (query_rc == ERROR_SUCCESS) {
      paths.resize(path_count);
      modes.resize(mode_count);
      break;
    }
    // The display database changes underneath us while a VDD attaches.
    if (query_rc != ERROR_INSUFFICIENT_BUFFER) {
      break;
    }
  }
  if (query_rc != ERROR_SUCCESS) {
    log_out = "查询显示配置失败 (Win32=" + std::to_string(query_rc) + ")";
    return false;
  }

  std::vector<DisplayPathState> states;
  states.reserve(paths.size());
  for (const auto& path : paths) {
    states.push_back(to_path_state(path));
  }

  const DisplayPathPlan plan =
      plan_display_path_activation(states, activate_inactive_targets);
  if (!plan.changed) {
    // Nothing to do; keep callers' logs quiet instead of reporting the
    // "N active paths" summary on every capture restart.
    log_out.clear();
    return false;
  }

  // The planner preserves order and size; write the planned flags/source ids
  // back onto the queried paths and keep the queried mode database so the
  // untouched active paths still resolve their existing modes.
  for (std::size_t i = 0; i < paths.size() && i < plan.paths.size(); ++i) {
    apply_path_state(plan.paths[i], paths[i]);
  }

  const LONG rc = SetDisplayConfig(
      static_cast<UINT32>(paths.size()), paths.data(),
      static_cast<UINT32>(modes.size()), modes.empty() ? nullptr : modes.data(),
      SDC_APPLY | SDC_USE_SUPPLIED_DISPLAY_CONFIG | SDC_ALLOW_CHANGES |
          SDC_SAVE_TO_DATABASE);
  for (const auto& line : plan.log) {
    if (!log_out.empty()) {
      log_out += "；";
    }
    log_out += line;
  }
  if (rc != ERROR_SUCCESS) {
    // Never fall back to a blind topology call: the only safe outcome of a
    // rejected explicit configuration is "leave the user's displays alone".
    log_out += "；显式激活显示路径失败 (Win32=" + std::to_string(rc) +
               ")，已保持现有显示器拓扑不变";
    return false;
  }
  log_out += "；已按显式路径应用扩展拓扑";
  return true;
#else
  (void)activate_inactive_targets;
  return false;
#endif
}

std::uintptr_t VirtualDisplayManager::create_display(std::uint64_t link_id,
                                                     int width, int height,
                                                     int refresh_hz,
                                                     std::string& log_out) {
  log_out.clear();
#ifdef _WIN32
  if (keepalive_stop_.load(std::memory_order_acquire)) {
    stop_keepalive();
  }
  std::unique_lock lock(mutex_);
  auto existing_it = managed_.find(link_id);
  if (existing_it != managed_.end() &&
      existing_it->second.monitor_handle != 0) {
    return existing_it->second.monitor_handle;
  }

  std::unordered_set<std::string> before_names;
  for (const auto& m : enumerate_monitors()) {
    if (!m.name.empty()) {
      before_names.insert(m.name);
    }
  }

  HANDLE parsec =
      parsec_handle_ != nullptr ? static_cast<HANDLE>(parsec_handle_)
                                : open_parsec_vdd_handle();
  if (parsec != INVALID_HANDLE_VALUE) {
    parsec_handle_ = parsec;
    // The driver snapshots the global custom-mode table when a display is
    // added, so the entry has to exist before VDD_IOCTL_ADD. Writing it after
    // the add only took effect on the next plug, which is why 90/120 Hz used
    // to fall back to the driver's default 60 Hz on the first attach.
    std::unordered_set<int> pinned_slots;
    for (const auto& [other_id, other_md] : managed_) {
      (void)other_id;
      if (other_md.backend == VirtualDisplayBackend::ParsecVdd &&
          other_md.parsec_mode_slot >= 0) {
        pinned_slots.insert(other_md.parsec_mode_slot);
      }
    }
    // Parsec VDD custom modes are landscape-native; portrait display is
    // applied via Windows' built-in DMDO_90 display orientation.
    const int reg_w = std::max(width, height);
    const int reg_h = std::min(width, height);
    int mode_slot = -1;
    std::string reg_error;
    const bool registered = register_parsec_custom_resolution(
        reg_w, reg_h, refresh_hz, pinned_slots, mode_slot, reg_error);
    int vdd_index = -1;
    if (!parsec_vdd_ioctl(parsec, kVddIoctlAdd, nullptr, 0, &vdd_index) ||
        vdd_index < 0) {
      log_out = "Parsec VDD VDD_IOCTL_ADD 失败";
      if (managed_.empty()) {
        CloseHandle(parsec);
        parsec_handle_ = nullptr;
      }
      return 0;
    }
    if (!registered) {
      log_out += reg_error + "；";
    }
    (void)parsec_vdd_ioctl(parsec, kVddIoctlUpdate, nullptr, 0, nullptr);
    ManagedDisplay md;
    md.backend = VirtualDisplayBackend::ParsecVdd;
    md.parsec_index = vdd_index;
    md.parsec_mode_slot = mode_slot;
    managed_[link_id] = md;
    ensure_keepalive_started_locked();

    // Release mutex during PnP wait so keepalive_loop() pings VDD_IOCTL_UPDATE
    // every 100ms uninterrupted (otherwise Parsec VDD unplugs after ~1s).
    lock.unlock();

    std::uintptr_t new_handle = 0;
    std::string new_name;
    MonitorInfo created_info;
    bool tried_extend = false;
    std::string topology_error;
    for (int step = 0; step < 20; ++step) {
      std::this_thread::sleep_for(std::chrono::milliseconds(150));
      if (const auto found = find_newly_created_virtual_monitor(
              enumerate_monitors(), before_names);
          found.has_value()) {
        new_handle = found->handle;
        new_name = found->name;
        created_info = *found;
        break;
      }
      if (!tried_extend && step >= 3) {
        tried_extend = true;
        std::string topo;
        if (!ensure_extended_topology(topo, true) && !topo.empty()) {
          topology_error = topo;
        }
      }
    }

    log_out += "已通过 Parsec VDD 创建虚拟显示器 (idx=" +
               std::to_string(vdd_index) + ")";
    if (!topology_error.empty()) {
      log_out += "；" + topology_error;
    }
    if (new_handle != 0) {
      if (enumerate_monitors().size() > 1) {
        std::string topo_post;
        if (ensure_extended_topology(topo_post, false) && !topo_post.empty()) {
          log_out += "；" + topo_post;
          if (!new_name.empty()) {
            for (const auto& m : enumerate_monitors()) {
              if (m.is_virtual && m.name == new_name) {
                new_handle = m.handle;
                break;
              }
            }
          }
        }
      }
      const int applied_hz = apply_best_mode_for_monitor(
          new_handle, width, height, refresh_hz, log_out);
      if (applied_hz == 0) {
        log_out += " [警告：虚拟屏未能应用 " + std::to_string(refresh_hz) +
                   "Hz 模式]";
      }
      // ChangeDisplaySettingsExW re-assigns both HMONITOR and \\.\DISPLAYn.
      // Re-resolve the same physical target through its stable DisplayConfig
      // identity (falling back to the refreshed GDI name) so the capture is
      // never pointed at the pre-mode handle.
      if (const auto refreshed = enumerate_monitors();
          !refreshed.empty()) {
        if (const MonitorInfo* resolved = find_monitor_by_identity(
                refreshed, created_info.adapter_low,
                created_info.adapter_high, created_info.target_id, new_name,
                new_handle);
            resolved != nullptr && resolved->is_virtual) {
          new_handle = resolved->handle;
          new_name = resolved->name;
          created_info = *resolved;
        }
      }
    } else {
      log_out += "，但系统暂未暴露新的扩展 HMONITOR";
    }

    lock.lock();
    auto it = managed_.find(link_id);
    if (it != managed_.end()) {
      it->second.monitor_handle = new_handle;
      it->second.adapter_low = created_info.adapter_low;
      it->second.adapter_high = created_info.adapter_high;
      it->second.target_id = created_info.target_id;
      it->second.device_name = created_info.name;
    }
    return new_handle;
  }

  if (mtt_vdd_pipe_available()) {
    const int target_count = mtt_managed_count_ + 1;
    std::string resp;
    if (!send_mtt_vdd_command(
            "SETDISPLAYCOUNT " + std::to_string(target_count), resp)) {
      log_out = "MttVDD 管道指令发送失败";
      return 0;
    }
    mtt_managed_count_ = target_count;
    ManagedDisplay md;
    md.backend = VirtualDisplayBackend::MttVdd;
    managed_[link_id] = md;
    lock.unlock();

    std::uintptr_t new_handle = 0;
    std::string new_name;
    MonitorInfo created_info;
    bool tried_extend = false;
    std::string topology_error;
    for (int step = 0; step < 20; ++step) {
      std::this_thread::sleep_for(std::chrono::milliseconds(150));
      if (const auto found = find_newly_created_virtual_monitor(
              enumerate_monitors(), before_names);
          found.has_value()) {
        new_handle = found->handle;
        new_name = found->name;
        created_info = *found;
        break;
      }
      if (!tried_extend && step >= 3) {
        tried_extend = true;
        std::string topo;
        if (!ensure_extended_topology(topo, true) && !topo.empty()) {
          topology_error = topo;
        }
      }
    }

    log_out = "已通过 MttVDD 创建虚拟显示器 (count=" +
              std::to_string(target_count) + ")";
    if (!topology_error.empty()) {
      log_out += "；" + topology_error;
    }
    if (new_handle != 0) {
      if (enumerate_monitors().size() > 1) {
        std::string topo_post;
        if (ensure_extended_topology(topo_post, false) && !topo_post.empty()) {
          log_out += "；" + topo_post;
          if (!new_name.empty()) {
            for (const auto& m : enumerate_monitors()) {
              if (m.is_virtual && m.name == new_name) {
                new_handle = m.handle;
                break;
              }
            }
          }
        }
      }
      const int applied_hz = apply_best_mode_for_monitor(
          new_handle, width, height, refresh_hz, log_out);
      if (applied_hz == 0) {
        log_out += " [警告：虚拟屏未能应用 " + std::to_string(refresh_hz) +
                   "Hz 模式]";
      }
      if (const auto refreshed = enumerate_monitors();
          !refreshed.empty()) {
        if (const MonitorInfo* resolved = find_monitor_by_identity(
                refreshed, created_info.adapter_low,
                created_info.adapter_high, created_info.target_id, new_name,
                new_handle);
            resolved != nullptr && resolved->is_virtual) {
          new_handle = resolved->handle;
          new_name = resolved->name;
          created_info = *resolved;
        }
      }
    }

    lock.lock();
    auto it = managed_.find(link_id);
    if (it != managed_.end()) {
      it->second.monitor_handle = new_handle;
      it->second.adapter_low = created_info.adapter_low;
      it->second.adapter_high = created_info.adapter_high;
      it->second.target_id = created_info.target_id;
      it->second.device_name = created_info.name;
    }
    return new_handle;
  }

  (void)width;
  (void)height;
  (void)refresh_hz;
  log_out = "未检测到 Parsec VDD 或 MttVDD 虚拟屏驱动";
  return 0;
#else
  (void)link_id;
  (void)width;
  (void)height;
  (void)refresh_hz;
  log_out = "non-Windows stub";
  return 0;
#endif
}

bool VirtualDisplayManager::apply_display_mode(std::uintptr_t monitor_handle,
                                                 int width, int height,
                                                 int refresh_hz,
                                                 std::string& log_out) {
  log_out.clear();
#ifdef _WIN32
  if (monitor_handle == 0 || width <= 0 || height <= 0 || refresh_hz <= 0) {
    return false;
  }
  if (parsec_handle_ != nullptr) {
    int vdd_index = -1;
    std::uint64_t matched_link_id = 0;
    std::unordered_set<int> pinned_slots;
    {
      std::lock_guard lock(mutex_);
      for (const auto& [id, md] : managed_) {
        if (md.backend == VirtualDisplayBackend::ParsecVdd &&
            md.monitor_handle == monitor_handle) {
          vdd_index = md.parsec_index;
          matched_link_id = id;
        } else if (md.backend == VirtualDisplayBackend::ParsecVdd &&
                   md.parsec_mode_slot >= 0) {
          pinned_slots.insert(md.parsec_mode_slot);
        }
      }
    }
    if (vdd_index >= 0) {
      // Always register landscape dimensions in Parsec VDD; orientation flips
      // reuse the existing mode slot and only rotate via ChangeDisplaySettingsExW.
      const int reg_w = std::max(width, height);
      const int reg_h = std::min(width, height);
      const int existing_slot =
          find_parsec_custom_resolution_slot(reg_w, reg_h, refresh_hz);
      if (existing_slot < 0) {
        int mode_slot = -1;
        std::string reg_error;
        if (!register_parsec_custom_resolution(reg_w, reg_h, refresh_hz,
                                               pinned_slots, mode_slot,
                                               reg_error)) {
          log_out = reg_error + "；";
        } else if (mode_slot >= 0 && matched_link_id != 0) {
          std::lock_guard lock(mutex_);
          auto it = managed_.find(matched_link_id);
          if (it != managed_.end()) {
            it->second.parsec_mode_slot = mode_slot;
          }
        }
        // The driver only re-reads the registry custom-mode table on
        // VDD_IOCTL_UPDATE, so a hot resolution/refresh change needs both calls.
        (void)parsec_vdd_ioctl(static_cast<HANDLE>(parsec_handle_),
                               kVddIoctlUpdate, nullptr, 0, nullptr);
      }
    }
  }
  const int applied_hz = apply_best_mode_for_monitor(
      monitor_handle, width, height, refresh_hz, log_out);
  if (applied_hz == 0) {
    return false;
  }
  return !log_out.empty();
#else
  (void)monitor_handle;
  (void)width;
  (void)height;
  (void)refresh_hz;
  return false;
#endif
}

std::optional<MonitorDpiScaleInfo> VirtualDisplayManager::query_dpi_scale(
    std::uintptr_t monitor_handle) const {
#ifdef _WIN32
  if (monitor_handle == 0) {
    return std::nullopt;
  }
  MONITORINFOEXW mi{};
  mi.cbSize = sizeof(mi);
  if (!GetMonitorInfoW(reinterpret_cast<HMONITOR>(monitor_handle), &mi)) {
    return std::nullopt;
  }
  UINT32 path_count = 0;
  UINT32 mode_count = 0;
  if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &path_count,
                                  &mode_count) != ERROR_SUCCESS ||
      path_count == 0) {
    return std::nullopt;
  }
  std::vector<DISPLAYCONFIG_PATH_INFO> paths(path_count);
  std::vector<DISPLAYCONFIG_MODE_INFO> modes(mode_count);
  if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &path_count, paths.data(),
                         &mode_count, modes.data(), nullptr) != ERROR_SUCCESS) {
    return std::nullopt;
  }
  struct DisplayConfigSourceDpiScaleGet {
    DISPLAYCONFIG_DEVICE_INFO_HEADER header;
    std::int32_t minScaleRel;
    std::int32_t curScaleRel;
    std::int32_t maxScaleRel;
  };
  constexpr auto kGetDpiScaleType =
      static_cast<DISPLAYCONFIG_DEVICE_INFO_TYPE>(-3);
  for (UINT32 i = 0; i < path_count; ++i) {
    DISPLAYCONFIG_SOURCE_DEVICE_NAME src_name{};
    src_name.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
    src_name.header.size = sizeof(src_name);
    src_name.header.adapterId = paths[i].sourceInfo.adapterId;
    src_name.header.id = paths[i].sourceInfo.id;
    if (DisplayConfigGetDeviceInfo(&src_name.header) != ERROR_SUCCESS) {
      continue;
    }
    if (_wcsicmp(src_name.viewGdiDeviceName, mi.szDevice) != 0) {
      continue;
    }
    DisplayConfigSourceDpiScaleGet get_req{};
    get_req.header.type = kGetDpiScaleType;
    get_req.header.size = sizeof(get_req);
    get_req.header.adapterId = paths[i].sourceInfo.adapterId;
    get_req.header.id = paths[i].sourceInfo.id;
    if (DisplayConfigGetDeviceInfo(&get_req.header) != ERROR_SUCCESS) {
      return std::nullopt;
    }
    return build_monitor_dpi_scale_info(get_req.minScaleRel,
                                        get_req.curScaleRel,
                                        get_req.maxScaleRel);
  }
  return std::nullopt;
#else
  (void)monitor_handle;
  return std::nullopt;
#endif
}

bool VirtualDisplayManager::apply_dpi_scale_percent(
    std::uintptr_t monitor_handle, int target_percent, std::string& log_out) {
  log_out.clear();
#ifdef _WIN32
  if (monitor_handle == 0) {
    return false;
  }
  MONITORINFOEXW mi{};
  mi.cbSize = sizeof(mi);
  if (!GetMonitorInfoW(reinterpret_cast<HMONITOR>(monitor_handle), &mi)) {
    return false;
  }
  if (!is_display_device_virtual(mi.szDevice)) {
    log_out = "[已拒绝修改物理显示器 DPI 缩放]";
    return false;
  }
  UINT32 path_count = 0;
  UINT32 mode_count = 0;
  if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &path_count,
                                  &mode_count) != ERROR_SUCCESS ||
      path_count == 0) {
    return false;
  }
  std::vector<DISPLAYCONFIG_PATH_INFO> paths(path_count);
  std::vector<DISPLAYCONFIG_MODE_INFO> modes(mode_count);
  if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &path_count, paths.data(),
                         &mode_count, modes.data(), nullptr) != ERROR_SUCCESS) {
    return false;
  }

  struct DisplayConfigSourceDpiScaleGet {
    DISPLAYCONFIG_DEVICE_INFO_HEADER header;
    std::int32_t minScaleRel;
    std::int32_t curScaleRel;
    std::int32_t maxScaleRel;
  };
  struct DisplayConfigSourceDpiScaleSet {
    DISPLAYCONFIG_DEVICE_INFO_HEADER header;
    std::int32_t scaleRel;
  };
  constexpr auto kGetDpiScaleType =
      static_cast<DISPLAYCONFIG_DEVICE_INFO_TYPE>(-3);
  constexpr auto kSetDpiScaleType =
      static_cast<DISPLAYCONFIG_DEVICE_INFO_TYPE>(-4);

  for (UINT32 i = 0; i < path_count; ++i) {
    DISPLAYCONFIG_SOURCE_DEVICE_NAME src_name{};
    src_name.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
    src_name.header.size = sizeof(src_name);
    src_name.header.adapterId = paths[i].sourceInfo.adapterId;
    src_name.header.id = paths[i].sourceInfo.id;
    if (DisplayConfigGetDeviceInfo(&src_name.header) != ERROR_SUCCESS) {
      continue;
    }
    if (_wcsicmp(src_name.viewGdiDeviceName, mi.szDevice) != 0) {
      continue;
    }
    DisplayConfigSourceDpiScaleGet get_req{};
    get_req.header.type = kGetDpiScaleType;
    get_req.header.size = sizeof(get_req);
    get_req.header.adapterId = paths[i].sourceInfo.adapterId;
    get_req.header.id = paths[i].sourceInfo.id;
    if (DisplayConfigGetDeviceInfo(&get_req.header) != ERROR_SUCCESS) {
      log_out = "[查询虚拟屏 DPI 档位失败]";
      return false;
    }
    const int target_rel = compute_dpi_relative_for_percent(
        target_percent, get_req.minScaleRel, get_req.maxScaleRel);
    const auto applied_info = build_monitor_dpi_scale_info(
        get_req.minScaleRel, target_rel, get_req.maxScaleRel);
    if (target_rel == get_req.curScaleRel) {
      return true;
    }
    DisplayConfigSourceDpiScaleSet set_req{};
    set_req.header.type = kSetDpiScaleType;
    set_req.header.size = sizeof(set_req);
    set_req.header.adapterId = paths[i].sourceInfo.adapterId;
    set_req.header.id = paths[i].sourceInfo.id;
    set_req.scaleRel = target_rel;
    const LONG rc = DisplayConfigSetDeviceInfo(&set_req.header);
    log_out = "DPI 缩放=" + std::to_string(applied_info.current_percent) +
              "% (推荐 " + std::to_string(applied_info.recommended_percent) +
              "%, rel=" + std::to_string(target_rel) +
              ", rc=" + std::to_string(rc) + ")";
    return rc == ERROR_SUCCESS;
  }
  return false;
#else
  (void)monitor_handle;
  (void)target_percent;
  return false;
#endif
}

bool VirtualDisplayManager::apply_dpi_scale_preset(
    std::uintptr_t monitor_handle, DisplayScalePreset preset,
    std::string& log_out) {
  log_out.clear();
#ifdef _WIN32
  if (monitor_handle == 0) {
    return false;
  }
  MONITORINFOEXW mi{};
  mi.cbSize = sizeof(mi);
  if (!GetMonitorInfoW(reinterpret_cast<HMONITOR>(monitor_handle), &mi)) {
    return false;
  }
  if (!is_display_device_virtual(mi.szDevice)) {
    log_out = "[已拒绝修改物理显示器 DPI 缩放]";
    return false;
  }
  UINT32 path_count = 0;
  UINT32 mode_count = 0;
  if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &path_count,
                                  &mode_count) != ERROR_SUCCESS ||
      path_count == 0) {
    return false;
  }
  std::vector<DISPLAYCONFIG_PATH_INFO> paths(path_count);
  std::vector<DISPLAYCONFIG_MODE_INFO> modes(mode_count);
  if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &path_count, paths.data(),
                         &mode_count, modes.data(), nullptr) != ERROR_SUCCESS) {
    return false;
  }

  struct DisplayConfigSourceDpiScaleGet {
    DISPLAYCONFIG_DEVICE_INFO_HEADER header;
    std::int32_t minScaleRel;
    std::int32_t curScaleRel;
    std::int32_t maxScaleRel;
  };
  struct DisplayConfigSourceDpiScaleSet {
    DISPLAYCONFIG_DEVICE_INFO_HEADER header;
    std::int32_t scaleRel;
  };
  constexpr auto kGetDpiScaleType =
      static_cast<DISPLAYCONFIG_DEVICE_INFO_TYPE>(-3);
  constexpr auto kSetDpiScaleType =
      static_cast<DISPLAYCONFIG_DEVICE_INFO_TYPE>(-4);

  for (UINT32 i = 0; i < path_count; ++i) {
    DISPLAYCONFIG_SOURCE_DEVICE_NAME src_name{};
    src_name.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
    src_name.header.size = sizeof(src_name);
    src_name.header.adapterId = paths[i].sourceInfo.adapterId;
    src_name.header.id = paths[i].sourceInfo.id;
    if (DisplayConfigGetDeviceInfo(&src_name.header) != ERROR_SUCCESS) {
      continue;
    }
    if (_wcsicmp(src_name.viewGdiDeviceName, mi.szDevice) != 0) {
      continue;
    }
    DisplayConfigSourceDpiScaleGet get_req{};
    get_req.header.type = kGetDpiScaleType;
    get_req.header.size = sizeof(get_req);
    get_req.header.adapterId = paths[i].sourceInfo.adapterId;
    get_req.header.id = paths[i].sourceInfo.id;
    if (DisplayConfigGetDeviceInfo(&get_req.header) != ERROR_SUCCESS) {
      log_out = "[查询虚拟屏 DPI 档位失败]";
      return false;
    }
    const int target_rel = compute_dpi_relative_step(
        preset, get_req.minScaleRel, get_req.maxScaleRel);
    if (target_rel == get_req.curScaleRel) {
      return true;
    }
    DisplayConfigSourceDpiScaleSet set_req{};
    set_req.header.type = kSetDpiScaleType;
    set_req.header.size = sizeof(set_req);
    set_req.header.adapterId = paths[i].sourceInfo.adapterId;
    set_req.header.id = paths[i].sourceInfo.id;
    set_req.scaleRel = target_rel;
    const LONG rc = DisplayConfigSetDeviceInfo(&set_req.header);
    log_out = "DPI 缩放=" + display_scale_preset_label(preset) + " (rel=" +
              std::to_string(target_rel) + ", rc=" + std::to_string(rc) + ")";
    return rc == ERROR_SUCCESS;
  }
  return false;
#else
  (void)monitor_handle;
  (void)preset;
  return false;
#endif
}

void VirtualDisplayManager::destroy_display(std::uint64_t link_id) {
#ifdef _WIN32
  std::lock_guard lock(mutex_);
  auto it = managed_.find(link_id);
  if (it == managed_.end()) {
    return;
  }
  const ManagedDisplay md = it->second;
  managed_.erase(it);

  if (md.backend == VirtualDisplayBackend::ParsecVdd &&
      parsec_handle_ != nullptr && md.parsec_index >= 0) {
    const std::uint16_t idx_val = static_cast<std::uint16_t>(md.parsec_index);
    const std::uint16_t be = static_cast<std::uint16_t>(
        ((idx_val & 0x00FFU) << 8U) | ((idx_val >> 8U) & 0x00FFU));
    (void)parsec_vdd_ioctl(static_cast<HANDLE>(parsec_handle_),
                           kVddIoctlRemove, &be, sizeof(be), nullptr);
    (void)parsec_vdd_ioctl(static_cast<HANDLE>(parsec_handle_),
                           kVddIoctlUpdate, nullptr, 0, nullptr);
  } else if (md.backend == VirtualDisplayBackend::MttVdd) {
    mtt_managed_count_ = std::max(0, mtt_managed_count_ - 1);
    std::string resp;
    (void)send_mtt_vdd_command(
        "SETDISPLAYCOUNT " + std::to_string(mtt_managed_count_), resp);
  }

  bool any_parsec = false;
  for (const auto& [id, item] : managed_) {
    (void)id;
    if (item.backend == VirtualDisplayBackend::ParsecVdd) {
      any_parsec = true;
      break;
    }
  }
  if (!any_parsec) {
    keepalive_stop_.store(true, std::memory_order_release);
  }
#else
  (void)link_id;
#endif
}

void VirtualDisplayManager::destroy_all() {
#ifdef _WIN32
  std::vector<std::uint64_t> ids;
  {
    std::lock_guard lock(mutex_);
    ids.reserve(managed_.size());
    for (const auto& [id, md] : managed_) {
      (void)md;
      ids.push_back(id);
    }
  }
  for (std::uint64_t id : ids) {
    destroy_display(id);
  }
  stop_keepalive();
  std::lock_guard lock(mutex_);
  if (parsec_handle_ != nullptr) {
    CloseHandle(static_cast<HANDLE>(parsec_handle_));
    parsec_handle_ = nullptr;
  }
#else
  std::lock_guard lock(mutex_);
  managed_.clear();
  mtt_managed_count_ = 0;
#endif
}

std::uintptr_t VirtualDisplayManager::monitor_for_link(
    std::uint64_t link_id) const {
  std::lock_guard lock(mutex_);
  const auto it = managed_.find(link_id);
  return it != managed_.end() ? it->second.monitor_handle : 0;
}

std::uintptr_t VirtualDisplayManager::refresh_link_monitor(
    std::uint64_t link_id, const std::vector<MonitorInfo>& monitors,
    std::string* out_device_name) const {
  std::lock_guard lock(mutex_);
  const auto it = managed_.find(link_id);
  if (it == managed_.end()) {
    return 0;
  }
  const ManagedDisplay& md = it->second;
  const MonitorInfo* matched =
      find_monitor_by_identity(monitors, md.adapter_low, md.adapter_high,
                               md.target_id, md.device_name, md.monitor_handle);
  if (matched == nullptr || !matched->is_virtual) {
    return md.monitor_handle;
  }
  md.monitor_handle = matched->handle;
  md.adapter_low = matched->adapter_low;
  md.adapter_high = matched->adapter_high;
  md.target_id = matched->target_id;
  md.device_name = matched->name;
  if (out_device_name != nullptr) {
    *out_device_name = matched->name;
  }
  return matched->handle;
}

bool VirtualDisplayManager::has_created_display(std::uint64_t link_id) const {
  std::lock_guard lock(mutex_);
  const auto it = managed_.find(link_id);
  return it != managed_.end() && it->second.monitor_handle != 0;
}

std::vector<std::uint64_t>
VirtualDisplayManager::verify_and_recover_after_resume(
    const std::vector<MonitorInfo>& monitors, std::string& log_out) {
  std::vector<std::uint64_t> dropped;
  std::lock_guard lock(mutex_);
#ifdef _WIN32
  bool parsec_handle_reopened = false;
  if (parsec_handle_ != nullptr) {
    int ver = 0;
    if (!parsec_vdd_ioctl(static_cast<HANDLE>(parsec_handle_), kVddIoctlVersion,
                          nullptr, 0, &ver)) {
      CloseHandle(static_cast<HANDLE>(parsec_handle_));
      parsec_handle_ = open_parsec_vdd_handle();
      parsec_handle_reopened = true;
      log_out += "parsec_handle_reopened; ";
    }
  }
  for (auto it = managed_.begin(); it != managed_.end();) {
    const ManagedDisplay& md = it->second;
    const MonitorInfo* matched =
        find_monitor_by_identity(monitors, md.adapter_low, md.adapter_high,
                                 md.target_id, md.device_name,
                                 md.monitor_handle);
    const bool still_valid =
        matched != nullptr && matched->is_virtual &&
        !(md.backend == VirtualDisplayBackend::ParsecVdd &&
          parsec_handle_reopened);
    if (!still_valid) {
      if (md.backend == VirtualDisplayBackend::MttVdd) {
        mtt_managed_count_ = std::max(0, mtt_managed_count_ - 1);
      }
      dropped.push_back(it->first);
      log_out += "dropped link=" + std::to_string(it->first) + "; ";
      it = managed_.erase(it);
    } else {
      md.monitor_handle = matched->handle;
      md.adapter_low = matched->adapter_low;
      md.adapter_high = matched->adapter_high;
      md.target_id = matched->target_id;
      md.device_name = matched->name;
      ++it;
    }
  }
  bool any_parsec = false;
  for (const auto& [id, md] : managed_) {
    (void)id;
    if (md.backend == VirtualDisplayBackend::ParsecVdd) {
      any_parsec = true;
      break;
    }
  }
  if (!any_parsec) {
    keepalive_stop_.store(true, std::memory_order_release);
  } else if (parsec_handle_ != nullptr) {
    ensure_keepalive_started_locked();
  }
#else
  (void)monitors;
  (void)log_out;
  for (const auto& [id, md] : managed_) {
    (void)id;
    (void)md;
  }
#endif
  return dropped;
}

#ifdef _WIN32
void VirtualDisplayManager::ensure_keepalive_started_locked() {
  if (keepalive_thread_.joinable()) {
    return;
  }
  keepalive_stop_.store(false, std::memory_order_release);
  keepalive_thread_ = std::thread([this] { keepalive_loop(); });
}

void VirtualDisplayManager::stop_keepalive() {
  std::thread to_join;
  {
    std::lock_guard lock(mutex_);
    keepalive_stop_.store(true, std::memory_order_release);
    if (keepalive_thread_.joinable()) {
      to_join = std::move(keepalive_thread_);
    }
  }
  if (to_join.joinable()) {
    to_join.join();
  }
}

void VirtualDisplayManager::keepalive_loop() {
  while (!keepalive_stop_.load(std::memory_order_acquire)) {
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    if (keepalive_stop_.load(std::memory_order_acquire)) {
      break;
    }
    std::lock_guard lock(mutex_);
    if (keepalive_stop_.load(std::memory_order_acquire) ||
        parsec_handle_ == nullptr) {
      break;
    }
    (void)parsec_vdd_ioctl(static_cast<HANDLE>(parsec_handle_),
                           kVddIoctlUpdate, nullptr, 0, nullptr);
  }
}
#endif

}  // namespace deskmate::windows
