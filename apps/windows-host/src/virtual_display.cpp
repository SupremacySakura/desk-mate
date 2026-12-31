#include "deskmate/windows/virtual_display.hpp"

#include "deskmate/windows/capture_encoder.hpp"
#include "deskmate/windows/display_path_planner.hpp"
#include "host_util.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cctype>
#include <cstdio>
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

ParsecElevationRetryGuard& parsec_elevation_retry_guard() {
  static ParsecElevationRetryGuard guard;
  return guard;
}

std::int64_t steady_now_ms_for_elevation() {
  return static_cast<std::int64_t>(
      std::chrono::duration_cast<std::chrono::milliseconds>(
          std::chrono::steady_clock::now().time_since_epoch())
          .count());
}

std::string_view trim_ascii_local(std::string_view s) noexcept {
  while (!s.empty() &&
         std::isspace(static_cast<unsigned char>(s.front())) != 0) {
    s.remove_prefix(1);
  }
  while (!s.empty() &&
         std::isspace(static_cast<unsigned char>(s.back())) != 0) {
    s.remove_suffix(1);
  }
  return s;
}

std::string normalize_device_scope_local(std::string_view device_scope) {
  const std::string_view trimmed = trim_ascii_local(device_scope);
  return trimmed.empty() ? std::string("default") : std::string(trimmed);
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
                      DWORD data_size, int* out_value,
                      DWORD* out_error = nullptr) {
  if (out_error != nullptr) {
    *out_error = ERROR_SUCCESS;
  }
  if (handle == nullptr || handle == INVALID_HANDLE_VALUE) {
    if (out_error != nullptr) {
      *out_error = ERROR_INVALID_HANDLE;
    }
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
    if (out_error != nullptr) {
      *out_error = GetLastError();
    }
    return false;
  }
  int out_buf = 0;
  DWORD bytes_ret = 0;
  const DWORD timeout_ms =
      (code == kVddIoctlAdd || code == kVddIoctlRemove) ? 5000U : 1500U;
  BOOL ok = DeviceIoControl(handle, code, in_buf, sizeof(in_buf), &out_buf,
                            sizeof(out_buf), &bytes_ret, &ov);
  DWORD last_error = ERROR_SUCCESS;
  if (!ok) {
    last_error = GetLastError();
    if (last_error == ERROR_IO_PENDING) {
      const DWORD wait = WaitForSingleObject(ov.hEvent, timeout_ms);
      if (wait == WAIT_OBJECT_0) {
        ok = GetOverlappedResult(handle, &ov, &bytes_ret, FALSE);
        if (!ok) {
          last_error = GetLastError();
        }
      } else {
        const DWORD wait_error =
            (wait == WAIT_TIMEOUT) ? ERROR_TIMEOUT : GetLastError();
        // Cancel and drain the pending overlapped I/O before stack-allocated
        // OVERLAPPED and output buffers go out of scope.
        (void)CancelIoEx(handle, &ov);
        if (GetOverlappedResult(handle, &ov, &bytes_ret, TRUE)) {
          ok = TRUE;
          last_error = ERROR_SUCCESS;
        } else {
          last_error = wait_error;
        }
      }
    }
  }
  CloseHandle(ov.hEvent);
  if (ok && out_value != nullptr) {
    *out_value = out_buf;
  }
  if (!ok && out_error != nullptr) {
    *out_error = last_error;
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
    parsec_elevation_retry_guard().record_result(
        width, height, refresh_hz, target_slot, true,
        steady_now_ms_for_elevation());
    return true;
  }

  auto& elevate_guard = parsec_elevation_retry_guard();
  if (!elevate_guard.try_begin_attempt(width, height, refresh_hz, target_slot,
                                       steady_now_ms_for_elevation())) {
    return false;
  }

  bool succeeded = false;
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
        succeeded = true;
      }
    } else if (GetLastError() == ERROR_CANCELLED) {
      error = "已取消管理员授权，未能注册 Parsec 自定义分辨率（稍后可重试）";
    }
  }
  elevate_guard.record_result(width, height, refresh_hz, target_slot,
                              succeeded, steady_now_ms_for_elevation());
  return succeeded;
}

bool send_mtt_vdd_command(const std::string& command, std::string& response,
                          DWORD* out_error = nullptr) {
  if (out_error != nullptr) {
    *out_error = ERROR_SUCCESS;
  }
  response.clear();
  HANDLE pipe = CreateFileW(kMttVddPipeName, GENERIC_READ | GENERIC_WRITE, 0,
                            nullptr, OPEN_EXISTING, 0, nullptr);
  if (pipe == INVALID_HANDLE_VALUE) {
    if (out_error != nullptr) {
      *out_error = GetLastError();
    }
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
  if (!w_ok && out_error != nullptr) {
    *out_error = GetLastError();
  }
  bool read_ok = false;
  if (w_ok) {
    char buf[512]{};
    DWORD read = 0;
    const BOOL r_ok = ReadFile(pipe, buf, sizeof(buf) - 1, &read, nullptr);
    read_ok = r_ok != FALSE;
    if (r_ok && read > 0) {
      response.assign(buf, buf + read);
    } else if (out_error != nullptr) {
      *out_error = r_ok ? ERROR_NO_DATA : GetLastError();
    }
  }
  CloseHandle(pipe);
  const auto result = evaluate_mtt_vdd_command_result(
      w_ok != FALSE, payload.size(), written, read_ok, response);
  if (out_error != nullptr && *out_error == ERROR_SUCCESS) {
    *out_error = result.error_code;
  }
  return result.succeeded;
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
              host_util::wide_to_utf8_cstr(adapter_dd.DeviceString)) ||
          is_virtual_display_adapter_name(
              host_util::wide_to_utf8_cstr(adapter_dd.DeviceID))) {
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
            host_util::wide_to_utf8_cstr(mon_dd.DeviceString)) ||
        is_virtual_display_adapter_name(host_util::wide_to_utf8_cstr(mon_dd.DeviceID))) {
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
            host_util::wide_to_utf8_cstr(target_name.monitorFriendlyDeviceName)) ||
        is_virtual_display_adapter_name(
            host_util::wide_to_utf8_cstr(target_name.monitorDevicePath))) {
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

DisplayPathState to_path_state(
    const DISPLAYCONFIG_PATH_INFO& path,
    const std::vector<DISPLAYCONFIG_MODE_INFO>& modes) {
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
  if (state.active &&
      path.sourceInfo.modeInfoIdx != DISPLAYCONFIG_PATH_MODE_IDX_INVALID &&
      path.sourceInfo.modeInfoIdx < modes.size() &&
      modes[path.sourceInfo.modeInfoIdx].infoType ==
          DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE) {
    const auto& sm = modes[path.sourceInfo.modeInfoIdx].sourceMode;
    state.source_mode.valid = true;
    state.source_mode.width = sm.width;
    state.source_mode.height = sm.height;
    state.source_mode.pos_x = sm.position.x;
    state.source_mode.pos_y = sm.position.y;
    state.source_mode.is_primary = (sm.position.x == 0 && sm.position.y == 0);
    state.source_mode.refresh_num = path.targetInfo.refreshRate.Numerator;
    state.source_mode.refresh_den =
        path.targetInfo.refreshRate.Denominator > 0
            ? path.targetInfo.refreshRate.Denominator
            : 1U;
    state.source_mode.rotation =
        static_cast<CcdRotation>(path.targetInfo.rotation);
  }
  return state;
}

void apply_path_state(const DisplayPathState& state,
                      DISPLAYCONFIG_PATH_INFO& path) {
  // Use the shared, unit-tested helper so sourceInfo.modeInfoIdx is never
  // corrupted by clearing the aliased sourceInfo.cloneGroupId bitfield.
  apply_display_path_state(state, path,
                           static_cast<std::uint32_t>(DISPLAYCONFIG_PATH_ACTIVE));
}

bool query_all_display_config(std::vector<DISPLAYCONFIG_PATH_INFO>& paths,
                              std::vector<DISPLAYCONFIG_MODE_INFO>& modes,
                              LONG& query_rc_out) {
  query_rc_out = ERROR_SUCCESS;
  for (int attempt = 0; attempt < 4; ++attempt) {
    UINT32 path_count = 0;
    UINT32 mode_count = 0;
    query_rc_out =
        GetDisplayConfigBufferSizes(QDC_ALL_PATHS, &path_count, &mode_count);
    if (query_rc_out != ERROR_SUCCESS) {
      return false;
    }
    if (path_count == 0) {
      paths.clear();
      modes.clear();
      return true;
    }
    paths.assign(path_count, DISPLAYCONFIG_PATH_INFO{});
    modes.assign(mode_count, DISPLAYCONFIG_MODE_INFO{});
    query_rc_out = QueryDisplayConfig(QDC_ALL_PATHS, &path_count, paths.data(),
                                      &mode_count, modes.data(), nullptr);
    if (query_rc_out == ERROR_SUCCESS) {
      paths.resize(path_count);
      modes.resize(mode_count);
      return true;
    }
    if (query_rc_out != ERROR_INSUFFICIENT_BUFFER) {
      return false;
    }
  }
  return false;
}

bool query_active_display_config(std::vector<DISPLAYCONFIG_PATH_INFO>& paths,
                                 std::vector<DISPLAYCONFIG_MODE_INFO>& modes,
                                 LONG& query_rc_out) {
  query_rc_out = ERROR_SUCCESS;
  for (int attempt = 0; attempt < 4; ++attempt) {
    UINT32 path_count = 0;
    UINT32 mode_count = 0;
    query_rc_out = GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS,
                                               &path_count, &mode_count);
    if (query_rc_out != ERROR_SUCCESS) {
      return false;
    }
    if (path_count == 0) {
      paths.clear();
      modes.clear();
      return true;
    }
    paths.assign(path_count, DISPLAYCONFIG_PATH_INFO{});
    modes.assign(mode_count, DISPLAYCONFIG_MODE_INFO{});
    query_rc_out = QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &path_count,
                                      paths.data(), &mode_count, modes.data(),
                                      nullptr);
    if (query_rc_out == ERROR_SUCCESS) {
      paths.resize(path_count);
      modes.resize(mode_count);
      return true;
    }
    if (query_rc_out != ERROR_INSUFFICIENT_BUFFER) {
      return false;
    }
  }
  return false;
}

bool persist_current_active_display_config(std::string& log_out) {
  std::vector<DISPLAYCONFIG_PATH_INFO> cur_paths;
  std::vector<DISPLAYCONFIG_MODE_INFO> cur_modes;
  LONG rc = ERROR_SUCCESS;
  if (!query_active_display_config(cur_paths, cur_modes, rc) ||
      cur_paths.empty()) {
    log_out += "；持久化查询警告 (Win32=" + std::to_string(rc) + ")";
    return false;
  }
  DisplayConfigApi save_api;
  save_api.set_display_config = [&](std::uint32_t flags) -> std::int32_t {
    return static_cast<std::int32_t>(SetDisplayConfig(
        static_cast<UINT32>(cur_paths.size()), cur_paths.data(),
        static_cast<UINT32>(cur_modes.size()),
        cur_modes.empty() ? nullptr : cur_modes.data(), flags));
  };
  const auto save_tx = run_display_config_transaction_strict_first(
      save_api, /*persist=*/true, /*allow_changes_fallback=*/true);
  if (save_tx.ok) {
    log_out += save_tx.used_allow_changes ? "；saved=1 allow_changes=1"
                                          : "；saved=1 strict=1";
    return true;
  }
  log_out += "；持久化警告 (stage=" + save_tx.stage +
             " Win32=" + std::to_string(save_tx.win32_error) + ")";
  return false;
}

struct PreAddPhysicalModeRecord {
  DisplayPathAddress target;
  bool has_source_mode{false};
  DISPLAYCONFIG_SOURCE_MODE source_mode{};
  bool has_target_mode{false};
  DISPLAYCONFIG_TARGET_MODE target_mode{};
  DISPLAYCONFIG_RATIONAL refresh_rate{};
  DISPLAYCONFIG_ROTATION rotation{DISPLAYCONFIG_ROTATION_IDENTITY};
};

std::vector<PreAddPhysicalModeRecord> capture_pre_add_physical_modes(
    const std::vector<DISPLAYCONFIG_PATH_INFO>& paths,
    const std::vector<DISPLAYCONFIG_MODE_INFO>& modes) {
  std::vector<PreAddPhysicalModeRecord> records;
  for (const auto& path : paths) {
    if ((path.flags & DISPLAYCONFIG_PATH_ACTIVE) == 0 ||
        display_target_is_virtual(path)) {
      continue;
    }
    PreAddPhysicalModeRecord rec;
    rec.target = DisplayPathAddress{path.targetInfo.adapterId.LowPart,
                                    path.targetInfo.adapterId.HighPart,
                                    path.targetInfo.id};
    rec.refresh_rate = path.targetInfo.refreshRate;
    rec.rotation = path.targetInfo.rotation;
    if (path.sourceInfo.modeInfoIdx != DISPLAYCONFIG_PATH_MODE_IDX_INVALID &&
        path.sourceInfo.modeInfoIdx < modes.size() &&
        modes[path.sourceInfo.modeInfoIdx].infoType ==
            DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE) {
      rec.has_source_mode = true;
      rec.source_mode = modes[path.sourceInfo.modeInfoIdx].sourceMode;
    }
    if (path.targetInfo.modeInfoIdx != DISPLAYCONFIG_PATH_MODE_IDX_INVALID &&
        path.targetInfo.modeInfoIdx < modes.size() &&
        modes[path.targetInfo.modeInfoIdx].infoType ==
            DISPLAYCONFIG_MODE_INFO_TYPE_TARGET) {
      rec.has_target_mode = true;
      rec.target_mode = modes[path.targetInfo.modeInfoIdx].targetMode;
    }
    records.push_back(rec);
  }
  return records;
}

bool apply_physical_mode_safe_recovery_win32(
    const PhysicalModeRecoveryPlan& plan,
    const std::vector<PreAddPhysicalModeRecord>& pre_add_modes,
    std::string& detail_out) {
  detail_out.clear();
  if (!plan.eligible || plan.items.empty()) {
    detail_out = "plan_not_eligible";
    return false;
  }
  std::vector<DISPLAYCONFIG_PATH_INFO> paths;
  std::vector<DISPLAYCONFIG_MODE_INFO> modes;
  LONG query_rc = ERROR_SUCCESS;
  if (!query_active_display_config(paths, modes, query_rc) || paths.empty()) {
    detail_out = "query_failed win32=" + std::to_string(query_rc);
    return false;
  }

  std::unordered_set<UINT32> virtual_source_mode_indices;
  std::unordered_set<UINT32> virtual_target_mode_indices;
  std::unordered_set<std::string> virtual_source_keys;
  for (const auto& path : paths) {
    if ((path.flags & DISPLAYCONFIG_PATH_ACTIVE) == 0 ||
        !display_target_is_virtual(path)) {
      continue;
    }
    if (path.sourceInfo.modeInfoIdx != DISPLAYCONFIG_PATH_MODE_IDX_INVALID) {
      virtual_source_mode_indices.insert(path.sourceInfo.modeInfoIdx);
    }
    if (path.targetInfo.modeInfoIdx != DISPLAYCONFIG_PATH_MODE_IDX_INVALID) {
      virtual_target_mode_indices.insert(path.targetInfo.modeInfoIdx);
    }
    virtual_source_keys.insert(
        std::to_string(path.sourceInfo.adapterId.LowPart) + ":" +
        std::to_string(path.sourceInfo.adapterId.HighPart) + "|" +
        std::to_string(path.sourceInfo.id));
  }

  std::unordered_set<UINT32> restored_source_modes;
  std::unordered_set<UINT32> restored_target_modes;
  for (const auto& item : plan.items) {
    std::size_t match_count = 0;
    DISPLAYCONFIG_PATH_INFO* matched_path = nullptr;
    for (auto& path : paths) {
      if ((path.flags & DISPLAYCONFIG_PATH_ACTIVE) == 0 ||
          display_target_is_virtual(path)) {
        continue;
      }
      const DisplayPathAddress addr{path.targetInfo.adapterId.LowPart,
                                    path.targetInfo.adapterId.HighPart,
                                    path.targetInfo.id};
      if (addr == item.target) {
        matched_path = &path;
        ++match_count;
      }
    }
    if (match_count != 1U || matched_path == nullptr) {
      detail_out = "physical_target_mismatch";
      return false;
    }
    const UINT32 src_idx = matched_path->sourceInfo.modeInfoIdx;
    if (src_idx == DISPLAYCONFIG_PATH_MODE_IDX_INVALID ||
        src_idx >= modes.size() ||
        modes[src_idx].infoType != DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE) {
      detail_out = "invalid_physical_source_mode_index";
      return false;
    }
    const std::string phys_src_key =
        std::to_string(matched_path->sourceInfo.adapterId.LowPart) + ":" +
        std::to_string(matched_path->sourceInfo.adapterId.HighPart) + "|" +
        std::to_string(matched_path->sourceInfo.id);
    if (virtual_source_mode_indices.count(src_idx) != 0 ||
        virtual_source_keys.count(phys_src_key) != 0) {
      detail_out = "physical_mode_shared_with_virtual";
      return false;
    }

    const PreAddPhysicalModeRecord* pre_rec = nullptr;
    for (const auto& rec : pre_add_modes) {
      if (rec.target == item.target) {
        pre_rec = &rec;
        break;
      }
    }

    if (restored_source_modes.insert(src_idx).second) {
      if (pre_rec != nullptr && pre_rec->has_source_mode) {
        modes[src_idx].sourceMode = pre_rec->source_mode;
      } else {
        modes[src_idx].sourceMode.width = item.restore_width;
        modes[src_idx].sourceMode.height = item.restore_height;
        modes[src_idx].sourceMode.position.x = item.restore_pos_x;
        modes[src_idx].sourceMode.position.y = item.restore_pos_y;
      }
    }
    matched_path->targetInfo.rotation =
        static_cast<DISPLAYCONFIG_ROTATION>(item.restore_rotation);
    if (item.restore_refresh_num > 0 && item.restore_refresh_den > 0) {
      matched_path->targetInfo.refreshRate.Numerator =
          item.restore_refresh_num;
      matched_path->targetInfo.refreshRate.Denominator =
          item.restore_refresh_den;
    } else if (pre_rec != nullptr && pre_rec->refresh_rate.Numerator > 0 &&
               pre_rec->refresh_rate.Denominator > 0) {
      matched_path->targetInfo.refreshRate = pre_rec->refresh_rate;
    }

    const UINT32 tgt_idx = matched_path->targetInfo.modeInfoIdx;
    if (pre_rec != nullptr && pre_rec->has_target_mode &&
        tgt_idx != DISPLAYCONFIG_PATH_MODE_IDX_INVALID &&
        tgt_idx < modes.size() &&
        modes[tgt_idx].infoType == DISPLAYCONFIG_MODE_INFO_TYPE_TARGET &&
        virtual_target_mode_indices.count(tgt_idx) == 0) {
      if (restored_target_modes.insert(tgt_idx).second) {
        modes[tgt_idx].targetMode = pre_rec->target_mode;
      }
    } else {
      matched_path->targetInfo.modeInfoIdx =
          DISPLAYCONFIG_PATH_MODE_IDX_INVALID;
    }
  }

  DisplayConfigApi api;
  api.set_display_config = [&](std::uint32_t flags) -> std::int32_t {
    return static_cast<std::int32_t>(SetDisplayConfig(
        static_cast<UINT32>(paths.size()), paths.data(),
        static_cast<UINT32>(modes.size()),
        modes.empty() ? nullptr : modes.data(), flags));
  };
  const auto tx = run_display_config_transaction_strict_first(
      api, /*persist=*/false, /*allow_changes_fallback=*/true);
  detail_out = tx.ok ? (tx.used_allow_changes ? "ok allow_changes=1"
                                              : "ok strict=1")
                     : ("stage=" + tx.stage +
                        " win32=" + std::to_string(tx.win32_error));
  return tx.ok;
}

std::vector<DisplayPathState> to_path_states(
    const std::vector<DISPLAYCONFIG_PATH_INFO>& paths,
    const std::vector<DISPLAYCONFIG_MODE_INFO>& modes) {
  std::vector<DisplayPathState> states;
  states.reserve(paths.size());
  for (const auto& path : paths) {
    states.push_back(to_path_state(path, modes));
  }
  return states;
}

std::string summarize_active_paths(
    const std::vector<DISPLAYCONFIG_PATH_INFO>& paths) {
  std::string out;
  std::size_t count = 0;
  for (const auto& p : paths) {
    if ((p.flags & DISPLAYCONFIG_PATH_ACTIVE) == 0) {
      continue;
    }
    if (!out.empty()) {
      out += ",";
    }
    out += (display_target_is_virtual(p) ? "V" : "P");
    out += "(" + std::to_string(p.targetInfo.adapterId.LowPart) + ":" +
           std::to_string(p.targetInfo.adapterId.HighPart) + "/" +
           std::to_string(p.targetInfo.id) + "<-" +
           std::to_string(p.sourceInfo.adapterId.LowPart) + ":" +
           std::to_string(p.sourceInfo.adapterId.HighPart) + "/s" +
           std::to_string(p.sourceInfo.id) + " sm=" +
           std::to_string(p.sourceInfo.modeInfoIdx) + " tm=" +
           std::to_string(p.targetInfo.modeInfoIdx) + " fl=0x";
    char hex_buf[16]{};
    std::snprintf(hex_buf, sizeof(hex_buf), "%x", p.flags);
    out += hex_buf;
    out += ")";
    ++count;
  }
  if (count == 0) {
    return "active=0";
  }
  return "active=" + std::to_string(count) + " [" + out + "]";
}

TopologyEnsureOutcome ensure_extended_topology_impl(
    std::string& log_out, bool activate_inactive_targets,
    DisplayPathSnapshot* before_snapshot,
    std::optional<DisplayPathAddress>& resolved_target_inout,
    std::uint32_t& win32_error_out, std::string& stage_out,
    bool persist_after_verify = true) {
  log_out.clear();
  win32_error_out = 0;
  stage_out.clear();

  if (before_snapshot != nullptr && !before_snapshot->valid) {
    stage_out = "pre_add_snapshot";
    log_out = "ADD 前显示拓扑快照无效，已中止自动修改拓扑";
    return TopologyEnsureOutcome::SnapshotInvalid;
  }
  if (before_snapshot == nullptr &&
      (!resolved_target_inout.has_value() ||
       resolved_target_inout->target_id == 0)) {
    stage_out = "resolve_target";
    log_out = "复用虚拟屏目标身份缺失，已拒绝修改任意虚拟屏";
    return TopologyEnsureOutcome::AmbiguousTarget;
  }

  std::vector<DISPLAYCONFIG_PATH_INFO> paths;
  std::vector<DISPLAYCONFIG_MODE_INFO> modes;
  LONG query_rc = ERROR_SUCCESS;
  if (!query_all_display_config(paths, modes, query_rc)) {
    stage_out = "query";
    win32_error_out = static_cast<std::uint32_t>(query_rc);
    log_out = "查询显示配置失败 (stage=query Win32=" +
              std::to_string(query_rc) + ")";
    return TopologyEnsureOutcome::QueryFailed;
  }
  if (paths.empty()) {
    stage_out = "query";
    log_out = "查询显示配置返回空路径，无法确认独立扩展拓扑";
    return TopologyEnsureOutcome::QueryFailed;
  }

  const std::vector<DisplayPathState> states = to_path_states(paths, modes);
  DisplayPathPlan plan;
  DisplayPathSnapshot verify_baseline;
  bool verify_required = false;

  if (before_snapshot != nullptr) {
    std::optional<DisplayPathAddress> target = resolved_target_inout;
    if (!target.has_value()) {
      const auto res = resolve_new_virtual_target(*before_snapshot, states);
      if (res.ambiguous) {
        stage_out = "resolve_target";
        log_out = "检测到多个新增虚拟屏目标，归属不明确，已停止自动激活";
        return TopologyEnsureOutcome::AmbiguousTarget;
      }
      target = res.target;
      if (target.has_value()) {
        resolved_target_inout = target;
      }
    }
    if (!target.has_value() || target->target_id == 0) {
      return TopologyEnsureOutcome::NoChange;
    }
    // If the user concurrently hot-plugged or unplugged a physical monitor,
    // re-sample the physical baseline instead of force-overwriting their new
    // physical layout with the stale pre-ADD snapshot.
    const bool concurrent_phys_change =
        has_concurrent_physical_topology_change(*before_snapshot, states);
    if (concurrent_phys_change) {
      *before_snapshot =
          resample_physical_snapshot_baseline(*before_snapshot, states);
      log_out = "检测到并发物理显示拓扑变化，已重新采样物理基线";
    }
    DisplayPathPlanOptions opts;
    opts.activate_inactive_virtuals = activate_inactive_targets;
    opts.restore_transient_physicals = !concurrent_phys_change;
    opts.strict_target_whitelist = true;
    opts.target_whitelist = {*target};
    opts.protected_targets = before_snapshot->active_targets;
    opts.protected_physical_bindings =
        before_snapshot->active_physical_bindings;
    opts.inactive_physical_to_restore =
        before_snapshot->inactive_physical_targets;
    plan = plan_display_path_activation(states, opts);
    verify_baseline = *before_snapshot;
    verify_required = true;
  } else {
    // Reuse path: require an explicit target identity and never interpret an
    // empty whitelist as permission to modify arbitrary virtual displays.
    if (!resolved_target_inout.has_value() ||
        resolved_target_inout->target_id == 0) {
      stage_out = "resolve_target";
      log_out = "复用虚拟屏目标身份缺失，已拒绝修改任意虚拟屏";
      return TopologyEnsureOutcome::AmbiguousTarget;
    }
    verify_baseline = build_display_path_snapshot(states);
    verify_required = true;
    DisplayPathPlanOptions opts;
    opts.activate_inactive_virtuals = activate_inactive_targets;
    opts.strict_target_whitelist = true;
    opts.target_whitelist = {*resolved_target_inout};
    for (const auto& active_addr : verify_baseline.active_targets) {
      if (!(active_addr == *resolved_target_inout)) {
        opts.protected_targets.push_back(active_addr);
      }
    }
    plan = plan_display_path_activation(states, opts);
  }

  if (!plan.changed) {
    if (before_snapshot == nullptr && verify_required &&
        resolved_target_inout.has_value()) {
      const auto verify = verify_extended_topology_result(
          verify_baseline, states, *resolved_target_inout);
      if (!verify.ok) {
        stage_out = "verify";
        log_out = "复用虚拟屏拓扑核验失败 (" + verify.reason + ")";
        return TopologyEnsureOutcome::VerifyFailed;
      }
    }
    return TopologyEnsureOutcome::NoChange;
  }

  for (std::size_t i = 0; i < paths.size() && i < plan.paths.size(); ++i) {
    apply_path_state(plan.paths[i], paths[i]);
  }

  for (const auto& line : plan.log) {
    if (!log_out.empty()) {
      log_out += "；";
    }
    log_out += line;
  }

  const std::string pre_validate_summary = summarize_active_paths(paths);
  bool split_from_clone = false;
  for (const auto& line : plan.log) {
    if (line.find("拆分复制路径") != std::string::npos) {
      split_from_clone = true;
      break;
    }
  }

  static_assert(kSdcValidate == SDC_VALIDATE);
  static_assert(kSdcApply == SDC_APPLY);
  static_assert(kSdcSaveToDatabase == SDC_SAVE_TO_DATABASE);
  static_assert(kSdcAllowChanges == SDC_ALLOW_CHANGES);
  static_assert(kSdcUseSuppliedDisplayConfig ==
                SDC_USE_SUPPLIED_DISPLAY_CONFIG);
  static_assert(kSdcTopologyInternal == SDC_TOPOLOGY_INTERNAL);
  static_assert(kSdcTopologyClone == SDC_TOPOLOGY_CLONE);
  static_assert(kSdcTopologyExtend == SDC_TOPOLOGY_EXTEND);
  static_assert(kSdcTopologyExternal == SDC_TOPOLOGY_EXTERNAL);
  static_assert(kSdcTopologySupplied == SDC_TOPOLOGY_SUPPLIED);

  // P1/P2: Never pass SDC_SAVE_TO_DATABASE before verification. Prefer strict
  // validate+apply without SDC_ALLOW_CHANGES first; fall back to compat only
  // when strict fails, and persist strictly after verification succeeds.
  DisplayConfigApi api;
  api.set_display_config = [&](std::uint32_t flags) -> std::int32_t {
    return static_cast<std::int32_t>(SetDisplayConfig(
        static_cast<UINT32>(paths.size()), paths.data(),
        static_cast<UINT32>(modes.size()),
        modes.empty() ? nullptr : modes.data(), flags));
  };
  const auto tx = run_display_config_transaction_strict_first(
      api, /*persist=*/false, /*allow_changes_fallback=*/true);
  if (!tx.ok) {
    stage_out = tx.stage;
    win32_error_out = tx.win32_error;
    log_out += "；验证前=" + pre_validate_summary +
               "；SetDisplayConfig " +
               (tx.stage == "validate" ? "校验" : "应用") +
               "失败 (stage=" + tx.stage + " Win32=" +
               std::to_string(tx.win32_error) +
               (tx.used_allow_changes ? " allow_changes=1" : " strict=1") +
               ")，已保持现有显示器拓扑不变";
    return tx.stage == "validate" ? TopologyEnsureOutcome::ValidateFailed
                                  : TopologyEnsureOutcome::ApplyFailed;
  }

  std::vector<DISPLAYCONFIG_PATH_INFO> after_paths;
  std::vector<DISPLAYCONFIG_MODE_INFO> after_modes;
  LONG after_rc = ERROR_SUCCESS;
  if (!query_all_display_config(after_paths, after_modes, after_rc) ||
      after_paths.empty()) {
    stage_out = "verify_query";
    win32_error_out = static_cast<std::uint32_t>(after_rc);
    log_out += "；validate=0 apply=0" +
               std::string(tx.used_allow_changes ? " allow_changes=1"
                                                 : " strict=1") +
               " saved=0；应用后重查询失败 "
               "(stage=verify_query Win32=" +
               std::to_string(after_rc) + ")";
    return TopologyEnsureOutcome::VerifyFailed;
  }
  const auto after_states = to_path_states(after_paths, after_modes);
  const std::string post_apply_summary = summarize_active_paths(after_paths);
  log_out +=
      "；" + format_display_config_snapshot("post_topology_apply", after_states);
  bool migrated_target = false;
  if (verify_required && resolved_target_inout.has_value()) {
    auto verify = verify_extended_topology_result(
        verify_baseline, after_states, *resolved_target_inout);
    if (!verify.ok && verify.reason == "target_not_active") {
      if (const auto migrated = resolve_migrated_virtual_target_after_apply(
              verify_baseline, states, after_states, *resolved_target_inout);
          migrated.has_value()) {
        const auto migrated_verify = verify_extended_topology_result(
            verify_baseline, after_states, *migrated);
        if (migrated_verify.ok) {
          const auto prev = *resolved_target_inout;
          *resolved_target_inout = *migrated;
          migrated_target = true;
          log_out += "；目标已迁移 " + std::to_string(prev.adapter_low) + ":" +
                     std::to_string(prev.adapter_high) + "/" +
                     std::to_string(prev.target_id) + " -> " +
                     std::to_string(migrated->adapter_low) + ":" +
                     std::to_string(migrated->adapter_high) + "/" +
                     std::to_string(migrated->target_id);
          verify = migrated_verify;
        }
      }
    }
    if (!verify.ok) {
      stage_out = "verify";
      const std::string mode_diff =
          format_physical_mode_change_detail(verify_baseline, after_states);
      log_out += "；validate=0 apply=0" +
                 std::string(tx.used_allow_changes ? " allow_changes=1"
                                                   : " strict=1") +
                 " saved=0；应用后=" + post_apply_summary +
                 "；拓扑核验失败 (" + verify.reason + ")";
      if (!mode_diff.empty()) {
        log_out += "；" + mode_diff;
      }
      return TopologyEnsureOutcome::VerifyFailed;
    }
  }
  log_out += "；validate=0 apply=0" +
             std::string(tx.used_allow_changes ? " allow_changes=1"
                                               : " strict=1") +
             " verify=ok；应用后=" + post_apply_summary;
  if (persist_after_verify) {
    (void)persist_current_active_display_config(log_out);
    if (migrated_target) {
      log_out += "；迁移后已持久化保存 (migration_saved=1)";
    }
  }
  if (split_from_clone) {
    log_out +=
        "；已将 Windows 多显示器模式由复制改为扩展（仅影响接入平板时的显示器组合）";
  }
  return TopologyEnsureOutcome::Applied;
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
    paths.resize(path_count);
    std::vector<unsigned> source_matches(monitors.size());
    bool all_names_resolved = true;
    for (const auto& path : paths) {
      DISPLAYCONFIG_SOURCE_DEVICE_NAME src_name{};
      src_name.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
      src_name.header.size = sizeof(src_name);
      src_name.header.adapterId = path.sourceInfo.adapterId;
      src_name.header.id = path.sourceInfo.id;
      if (DisplayConfigGetDeviceInfo(&src_name.header) != ERROR_SUCCESS ||
          src_name.viewGdiDeviceName[0] == L'\0') {
        all_names_resolved = false;
        continue;
      }
      for (std::size_t i = 0; i < monitors.size(); ++i) {
        auto& monitor = monitors[i];
        if (monitor.name.empty() ||
            _wcsicmp(src_name.viewGdiDeviceName,
                     utf8_to_wide_local(monitor.name).c_str()) != 0) {
          continue;
        }
        ++source_matches[i];
        monitor.adapter_low = path.targetInfo.adapterId.LowPart;
        monitor.adapter_high = path.targetInfo.adapterId.HighPart;
        monitor.target_id = path.targetInfo.id;
        monitor.independent_virtual_source =
            monitor.is_virtual && path.targetInfo.targetAvailable &&
            display_target_is_virtual(path) &&
            std::none_of(paths.begin(), paths.end(), [&](const auto& other) {
              if (&other == &path) {
                return false;
              }
              const bool same_target =
                  other.targetInfo.id == path.targetInfo.id &&
                  other.targetInfo.adapterId.LowPart ==
                      path.targetInfo.adapterId.LowPart &&
                  other.targetInfo.adapterId.HighPart ==
                      path.targetInfo.adapterId.HighPart;
              const bool same_source =
                  other.sourceInfo.id == path.sourceInfo.id &&
                  other.sourceInfo.adapterId.LowPart ==
                      path.sourceInfo.adapterId.LowPart &&
                  other.sourceInfo.adapterId.HighPart ==
                      path.sourceInfo.adapterId.HighPart;
              return same_target || same_source;
            });
      }
    }
    for (std::size_t i = 0; i < monitors.size(); ++i) {
      monitors[i].independent_virtual_source =
          monitors[i].independent_virtual_source && all_names_resolved &&
          source_matches[i] == 1;
    }
    return;
  }
}

// Returns the refresh rate actually applied, or 0 when nothing changed.
// P3: Commits virtual display resolution, refresh rate, and orientation via
// CCD SetDisplayConfig (strict-first, never saving before verification) and
// never falls back to ChangeDisplaySettingsExW on automatic virtual display
// paths.
int apply_best_mode_for_monitor(
    std::uintptr_t monitor_handle, int target_w, int target_h, int target_hz,
    std::string& log_out,
    const DisplayPathAddress* expected_target = nullptr,
    bool persist_after_verify = true) {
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

  // Query active DisplayConfig paths so we commit resolution, refresh rate, and
  // rotation atomically via CCD.
  std::vector<DISPLAYCONFIG_PATH_INFO> paths;
  std::vector<DISPLAYCONFIG_MODE_INFO> modes;
  LONG query_rc = ERROR_SUCCESS;
  if (!query_active_display_config(paths, modes, query_rc) || paths.empty()) {
    log_out += " mode=" + std::to_string(chosen.width) + "x" +
               std::to_string(chosen.height) + "@" +
               std::to_string(chosen.refresh_hz) +
               " [CCD 查询失败 Win32=" + std::to_string(query_rc) + "]";
    return 0;
  }

  const auto pre_mode_states = to_path_states(paths, modes);
  const auto pre_mode_snapshot = build_display_path_snapshot(pre_mode_states);
  log_out += " " + format_display_config_snapshot("pre_mode_apply",
                                                  pre_mode_states);

  DisplayPathAddress target_addr{};
  if (expected_target != nullptr && expected_target->target_id != 0) {
    target_addr = *expected_target;
  } else {
    for (const auto& path : paths) {
      DISPLAYCONFIG_SOURCE_DEVICE_NAME src_name{};
      src_name.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
      src_name.header.size = sizeof(src_name);
      src_name.header.adapterId = path.sourceInfo.adapterId;
      src_name.header.id = path.sourceInfo.id;
      if (DisplayConfigGetDeviceInfo(&src_name.header) == ERROR_SUCCESS &&
          _wcsicmp(src_name.viewGdiDeviceName, mi.szDevice) == 0) {
        target_addr = DisplayPathAddress{path.targetInfo.adapterId.LowPart,
                                         path.targetInfo.adapterId.HighPart,
                                         path.targetInfo.id};
        break;
      }
    }
  }

  static_assert(static_cast<std::uint32_t>(CcdRotation::Identity) ==
                static_cast<std::uint32_t>(DISPLAYCONFIG_ROTATION_IDENTITY));
  static_assert(static_cast<std::uint32_t>(CcdRotation::Rotate90) ==
                static_cast<std::uint32_t>(DISPLAYCONFIG_ROTATION_ROTATE90));
  static_assert(static_cast<std::uint32_t>(CcdRotation::Rotate180) ==
                static_cast<std::uint32_t>(DISPLAYCONFIG_ROTATION_ROTATE180));
  static_assert(static_cast<std::uint32_t>(CcdRotation::Rotate270) ==
                static_cast<std::uint32_t>(DISPLAYCONFIG_ROTATION_ROTATE270));

  std::vector<CcdModePathInfo> mode_paths;
  mode_paths.reserve(paths.size());
  for (const auto& p : paths) {
    CcdModePathInfo mp;
    mp.target = DisplayPathAddress{p.targetInfo.adapterId.LowPart,
                                   p.targetInfo.adapterId.HighPart,
                                   p.targetInfo.id};
    mp.active = (p.flags & DISPLAYCONFIG_PATH_ACTIVE) != 0;
    mp.kind = display_target_is_virtual(p) ? DisplayPathKind::Virtual
                                           : DisplayPathKind::Physical;
    mp.source_mode_index = p.sourceInfo.modeInfoIdx;
    mp.target_mode_index = p.targetInfo.modeInfoIdx;
    mp.cur_refresh_num = p.targetInfo.refreshRate.Numerator;
    mp.cur_refresh_den = p.targetInfo.refreshRate.Denominator > 0
                             ? p.targetInfo.refreshRate.Denominator
                             : 1U;
    mp.cur_rotation = static_cast<CcdRotation>(p.targetInfo.rotation);
    mp.source = CcdSourceIdentity{p.sourceInfo.adapterId.LowPart,
                                  p.sourceInfo.adapterId.HighPart,
                                  p.sourceInfo.id};
    mp.has_source_identity = true;
    if (p.sourceInfo.modeInfoIdx != DISPLAYCONFIG_PATH_MODE_IDX_INVALID &&
        p.sourceInfo.modeInfoIdx < modes.size() &&
        modes[p.sourceInfo.modeInfoIdx].infoType ==
            DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE) {
      mp.has_source_mode = true;
      mp.cur_width = modes[p.sourceInfo.modeInfoIdx].sourceMode.width;
      mp.cur_height = modes[p.sourceInfo.modeInfoIdx].sourceMode.height;
    }
    mode_paths.push_back(mp);
  }

  const auto mode_plan = plan_ccd_virtual_display_mode(
      mode_paths, target_addr, chosen.width, chosen.height, chosen.refresh_hz,
      want_portrait);
  if (!mode_plan.ok) {
    log_out += " mode=" + std::to_string(chosen.width) + "x" +
               std::to_string(chosen.height) + "@" +
               std::to_string(chosen.refresh_hz) + " [CCD 模式规划失败: " +
               mode_plan.reason + "]";
    return 0;
  }
  if (!mode_plan.changed) {
    return static_cast<int>(mode_plan.refresh_hz);
  }

  auto& src_mode = modes[mode_plan.source_mode_index].sourceMode;
  src_mode.width = mode_plan.width;
  src_mode.height = mode_plan.height;
  auto& dst_path = paths[mode_plan.path_index];
  dst_path.targetInfo.rotation =
      static_cast<DISPLAYCONFIG_ROTATION>(mode_plan.rotation);
  dst_path.targetInfo.refreshRate.Numerator = mode_plan.refresh_hz;
  dst_path.targetInfo.refreshRate.Denominator = 1U;
  dst_path.targetInfo.modeInfoIdx = mode_plan.new_target_mode_index;

  DisplayConfigApi api;
  api.set_display_config = [&](std::uint32_t flags) -> std::int32_t {
    return static_cast<std::int32_t>(SetDisplayConfig(
        static_cast<UINT32>(paths.size()), paths.data(),
        static_cast<UINT32>(modes.size()),
        modes.empty() ? nullptr : modes.data(), flags));
  };
  const auto tx = run_display_config_transaction_strict_first(
      api, /*persist=*/false, /*allow_changes_fallback=*/true);
  log_out += " mode=" + std::to_string(mode_plan.width) + "x" +
             std::to_string(mode_plan.height) + "@" +
             std::to_string(mode_plan.refresh_hz) +
             (mode_plan.rotation == CcdRotation::Rotate90
                  ? " [CCD ROTATE90]"
                  : " [CCD IDENTITY]") +
             (tx.ok ? (tx.used_allow_changes ? " (ccd=0 allow_changes=1)"
                                             : " (ccd=0 strict=1)")
                    : (" (stage=" + tx.stage + " Win32=" +
                       std::to_string(tx.win32_error) + ")"));
  if (!tx.ok) {
    log_out += " [模式切换失败]";
    return 0;
  }

  std::vector<DISPLAYCONFIG_PATH_INFO> post_paths;
  std::vector<DISPLAYCONFIG_MODE_INFO> post_modes;
  LONG post_rc = ERROR_SUCCESS;
  if (query_active_display_config(post_paths, post_modes, post_rc) &&
      !post_paths.empty()) {
    const auto post_mode_states = to_path_states(post_paths, post_modes);
    log_out += " " + format_display_config_snapshot("post_mode_apply",
                                                    post_mode_states);
    const std::string mode_diff =
        format_physical_mode_change_detail(pre_mode_snapshot, post_mode_states);
    if (!mode_diff.empty()) {
      log_out += " " + mode_diff;
    }
    if (persist_after_verify) {
      const auto post_verify = verify_extended_topology_result(
          pre_mode_snapshot, post_mode_states, target_addr);
      if (post_verify.ok) {
        (void)persist_current_active_display_config(log_out);
      } else {
        log_out += "；跳过持久化保存 (verify_failed=" + post_verify.reason +
                   ")";
      }
    }
  } else if (persist_after_verify) {
    log_out += "；跳过持久化保存 (post_mode_query_err=" +
               std::to_string(post_rc) + ")";
  }

  if (static_cast<int>(mode_plan.refresh_hz) < target_hz) {
    log_out += " [驱动不支持 " + std::to_string(target_hz) + "Hz，实际 " +
               std::to_string(mode_plan.refresh_hz) + "Hz]";
  }
  return static_cast<int>(mode_plan.refresh_hz);
}
#endif

#ifdef _WIN32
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

bool query_monitor_source_dpi_scale(
    HMONITOR monitor, DisplayConfigSourceDpiScaleGet& scale_out,
    LUID& source_adapter_id, UINT32& source_id, bool& query_failed) {
  query_failed = false;
  MONITORINFOEXW mi{};
  mi.cbSize = sizeof(mi);
  if (!GetMonitorInfoW(monitor, &mi)) {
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
  for (UINT32 i = 0; i < path_count; ++i) {
    DISPLAYCONFIG_SOURCE_DEVICE_NAME src_name{};
    src_name.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
    src_name.header.size = sizeof(src_name);
    src_name.header.adapterId = paths[i].sourceInfo.adapterId;
    src_name.header.id = paths[i].sourceInfo.id;
    if (DisplayConfigGetDeviceInfo(&src_name.header) != ERROR_SUCCESS ||
        _wcsicmp(src_name.viewGdiDeviceName, mi.szDevice) != 0) {
      continue;
    }
    scale_out = DisplayConfigSourceDpiScaleGet{};
    scale_out.header.type = kGetDpiScaleType;
    scale_out.header.size = sizeof(scale_out);
    scale_out.header.adapterId = paths[i].sourceInfo.adapterId;
    scale_out.header.id = paths[i].sourceInfo.id;
    source_adapter_id = paths[i].sourceInfo.adapterId;
    source_id = paths[i].sourceInfo.id;
    if (DisplayConfigGetDeviceInfo(&scale_out.header) != ERROR_SUCCESS) {
      query_failed = true;
      return false;
    }
    return true;
  }
  return false;
}
#endif

}  // namespace

std::string ParsecElevationRetryGuard::make_key(int width, int height,
                                                int refresh_hz, int slot) {
  return std::to_string(width) + "x" + std::to_string(height) + "@" +
         std::to_string(refresh_hz) + "#" + std::to_string(slot);
}

bool ParsecElevationRetryGuard::try_begin_attempt(int width, int height,
                                                  int refresh_hz, int slot,
                                                  std::int64_t now_ms,
                                                  bool explicit_retry) {
  std::lock_guard lock(mutex_);
  const std::string key = make_key(width, height, refresh_hz, slot);
  auto it = entries_.find(key);
  if (it != entries_.end()) {
    auto& entry = it->second;
    if (entry.in_flight) {
      return false;
    }
    if (!explicit_retry) {
      if (entry.succeeded) {
        return false;
      }
      if (now_ms >= entry.last_failure_ms &&
          (now_ms - entry.last_failure_ms) < kFailureCooldownMs) {
        return false;
      }
    }
    entry.in_flight = true;
    return true;
  }
  if (entries_.size() >= kMaxTrackedEntries) {
    for (auto erase_it = entries_.begin(); erase_it != entries_.end();) {
      if (!erase_it->second.in_flight && !erase_it->second.succeeded &&
          now_ms >= erase_it->second.last_failure_ms &&
          (now_ms - erase_it->second.last_failure_ms) >= kFailureCooldownMs) {
        erase_it = entries_.erase(erase_it);
      } else {
        ++erase_it;
      }
    }
    if (entries_.size() >= kMaxTrackedEntries) {
      for (auto erase_it = entries_.begin(); erase_it != entries_.end();
           ++erase_it) {
        if (!erase_it->second.in_flight) {
          entries_.erase(erase_it);
          break;
        }
      }
    }
  }
  Entry entry;
  entry.in_flight = true;
  entries_.emplace(key, entry);
  return true;
}

void ParsecElevationRetryGuard::record_result(int width, int height,
                                              int refresh_hz, int slot,
                                              bool succeeded,
                                              std::int64_t now_ms) {
  std::lock_guard lock(mutex_);
  auto& entry = entries_[make_key(width, height, refresh_hz, slot)];
  entry.in_flight = false;
  if (succeeded) {
    entry.succeeded = true;
    entry.last_failure_ms = 0;
  } else {
    entry.succeeded = false;
    entry.last_failure_ms = now_ms;
  }
}

void ParsecElevationRetryGuard::reset() {
  std::lock_guard lock(mutex_);
  entries_.clear();
}

std::string summarize_current_active_display_paths() {
#ifdef _WIN32
  for (int attempt = 0; attempt < 4; ++attempt) {
    UINT32 path_count = 0;
    UINT32 mode_count = 0;
    const LONG sz_rc = GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS,
                                                   &path_count, &mode_count);
    if (sz_rc != ERROR_SUCCESS) {
      return "active_paths_query_err=" + std::to_string(sz_rc);
    }
    if (path_count == 0) {
      return "active=0";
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
      return "active_paths_query_err=" + std::to_string(rc);
    }
    paths.resize(path_count);
    return summarize_active_paths(paths);
  }
  return "active_paths_query_err=insufficient_buffer";
#else
  return {};
#endif
}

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

void annotate_monitors_with_display_config(
    std::vector<MonitorInfo>& monitors) {
#ifdef _WIN32
  annotate_monitors_with_display_config_impl(monitors);
#else
  (void)monitors;
#endif
}

VirtualDisplayManager::~VirtualDisplayManager() {
  std::string ignored_log;
  destroy_all(ignored_log);
  stop_keepalive();
  std::lock_guard lock(mutex_);
  close_parsec_handle_locked();
}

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

TopologyEnsureOutcome VirtualDisplayManager::ensure_extended_topology_checked(
    std::string& log_out, bool activate_inactive_targets,
    std::optional<DisplayPathAddress> target_filter,
    std::optional<DisplayPathAddress>* updated_target_out) {
  log_out.clear();
  if (updated_target_out != nullptr) {
    *updated_target_out = target_filter;
  }
  if (driver_hooks_ != nullptr && driver_hooks_->ensure_reuse_topology) {
    return driver_hooks_->ensure_reuse_topology(
        log_out, activate_inactive_targets, target_filter);
  }
#ifdef _WIN32
  std::uint32_t win32_err = 0;
  std::string stage;
  const auto outcome = ensure_extended_topology_impl(
      log_out, activate_inactive_targets, nullptr, target_filter, win32_err,
      stage);
  if (updated_target_out != nullptr) {
    *updated_target_out = target_filter;
  }
  return outcome;
#else
  (void)activate_inactive_targets;
  if (!target_filter.has_value() || target_filter->target_id == 0) {
    log_out = "复用虚拟屏目标身份缺失，已拒绝修改任意虚拟屏";
    return TopologyEnsureOutcome::AmbiguousTarget;
  }
  return TopologyEnsureOutcome::NoChange;
#endif
}

bool VirtualDisplayManager::ensure_extended_topology(
    std::string& log_out, bool activate_inactive_targets,
    std::optional<DisplayPathAddress> target_filter) {
  return ensure_extended_topology_checked(log_out, activate_inactive_targets,
                                          target_filter) ==
         TopologyEnsureOutcome::Applied;
}

std::optional<int> VirtualDisplayManager::add_parsec_display_locked(
    int width, int height, int refresh_hz, int& mode_slot, std::string& log_out) {
  if (driver_hooks_ != nullptr) {
    return driver_hooks_->add_parsec();
  }
#ifdef _WIN32
  HANDLE parsec = parsec_handle_ != nullptr
                      ? static_cast<HANDLE>(parsec_handle_)
                      : open_parsec_vdd_handle();
  if (parsec == INVALID_HANDLE_VALUE) {
    return std::nullopt;
  }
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
  std::string reg_error;
  const bool registered = register_parsec_custom_resolution(
      reg_w, reg_h, refresh_hz, pinned_slots, mode_slot, reg_error);
  int vdd_index = -1;
  if (!parsec_vdd_ioctl(parsec, kVddIoctlAdd, nullptr, 0, &vdd_index) ||
      vdd_index < 0) {
    if (!has_parsec_displays_locked()) {
      close_parsec_handle_locked();
    }
    return -1;
  }
  if (!registered) {
    log_out += reg_error + "；";
  }
  return vdd_index;
#else
  (void)width;
  (void)height;
  (void)refresh_hz;
  (void)mode_slot;
  (void)log_out;
  return std::nullopt;
#endif
}

std::uintptr_t VirtualDisplayManager::create_display(
    std::uint64_t link_id, int width, int height, int refresh_hz,
    std::string& log_out, std::string_view device_scope) {
  log_out.clear();
#ifndef _WIN32
  if (driver_hooks_ == nullptr) {
    log_out = "non-Windows stub";
    return 0;
  }
#endif
  if (keepalive_stop_.load(std::memory_order_acquire)) {
    stop_keepalive();
  }
  std::unique_lock lock(mutex_);
  for (const auto& [tracked_id, tracked] : managed_) {
    if (tracked_id != link_id &&
        (tracked.cleanup_pending || tracked.monitor_handle == 0)) {
      log_out = "存在其他连接遗留的未解决虚拟屏实例，阻止重复分配";
      return 0;
    }
  }
  if (borrowed_targets_.contains(link_id)) {
    log_out = "该连接仍绑定已有虚拟屏，阻止自动改选";
    return 0;
  }
  if (const auto existing = managed_.find(link_id); existing != managed_.end()) {
    if (existing->second.cleanup_pending ||
        virtual_display_retry_blocked(true, existing->second.monitor_handle)) {
      log_out = "该连接仍有未解决的虚拟屏托管实例，保留追踪并阻止重复分配；请先清理旧实例";
      return 0;
    }
    return existing->second.monitor_handle;
  }

  const auto now_ms = [this]() -> std::int64_t {
    if (driver_hooks_ != nullptr && driver_hooks_->now_ms) {
      return driver_hooks_->now_ms();
    }
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
  };
  const std::string dev_scope = normalize_device_scope_local(device_scope);
  const std::string request_scope =
      make_virtual_display_request_scope(device_scope, width, height,
                                         refresh_hz);

  auto make_failure_info = [](bool driver_installed, std::string_view stage,
                              std::string_view reason,
                              std::string_view fallback_detail) {
    VirtualDisplayFailureInfo info;
    info.category =
        classify_virtual_display_failure(driver_installed, stage, reason);
    info.code = !reason.empty()
                    ? std::string(reason)
                    : std::string(virtual_display_failure_category_name(
                          info.category));
    info.detail = std::string(fallback_detail);
    info.user_message =
        format_virtual_display_user_error(info.category, fallback_detail);
    return info;
  };
  auto record_global_failure = [&](bool driver_installed,
                                   std::string_view stage,
                                   std::string_view reason,
                                   const std::string& detail) {
    const auto info = make_failure_info(driver_installed, stage, reason, detail);
    create_backoff_.record_failure(now_ms(), driver_installed);
    create_backoff_.set_last_global_failure(info);
    last_failure_ = info;
    last_failures_by_scope_[dev_scope] = info;
  };

  DisplayPathSnapshot before_snapshot;
  std::string before_topology_fp;
  std::string before_paths_summary;
  std::unordered_set<std::string> before_names;
  std::uint32_t snapshot_err = 0;
  bool snapshot_required = false;
#ifdef _WIN32
  std::vector<PreAddPhysicalModeRecord> pre_add_physical_modes;
#endif

  if (driver_hooks_ != nullptr) {
    if (driver_hooks_->capture_snapshot) {
      snapshot_required = true;
      before_snapshot = driver_hooks_->capture_snapshot();
    } else if (driver_hooks_->query_paths) {
      snapshot_required = true;
      const auto initial_paths = driver_hooks_->query_paths();
      if (!initial_paths.empty()) {
        before_snapshot = build_display_path_snapshot(initial_paths);
        before_topology_fp =
            build_physical_topology_fingerprint(initial_paths);
      }
    }
    if (driver_hooks_->enumerate_monitors) {
      for (const auto& m : driver_hooks_->enumerate_monitors()) {
        if (!m.name.empty()) {
          before_names.insert(m.name);
        }
      }
    }
  }
#ifdef _WIN32
  if (driver_hooks_ == nullptr) {
    snapshot_required = true;
    for (const auto& m : enumerate_monitors()) {
      if (!m.name.empty()) {
        before_names.insert(m.name);
      }
    }
    for (int attempt = 0; attempt < 3; ++attempt) {
      std::vector<DISPLAYCONFIG_PATH_INFO> before_paths;
      std::vector<DISPLAYCONFIG_MODE_INFO> before_modes;
      LONG before_rc = ERROR_SUCCESS;
      if (query_all_display_config(before_paths, before_modes, before_rc)) {
        const auto before_states = to_path_states(before_paths, before_modes);
        before_snapshot = build_display_path_snapshot(before_states);
        before_topology_fp = build_physical_topology_fingerprint(before_states);
        before_paths_summary =
            format_display_config_snapshot("pre_add", before_states);
        pre_add_physical_modes =
            capture_pre_add_physical_modes(before_paths, before_modes);
        break;
      }
      snapshot_err = static_cast<std::uint32_t>(before_rc);
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
  }
#endif

  if (snapshot_required && !before_snapshot.valid) {
    log_out = "ADD 前显示拓扑快照查询失败 (stage=pre_add_snapshot Win32=" +
              std::to_string(snapshot_err) + ")，已放弃自动添加虚拟屏以保护原布局";
    record_global_failure(true, "pre_add_snapshot", "pre_add_snapshot_failed",
                          log_out);
    return 0;
  }
  if (before_snapshot.valid && before_topology_fp.empty()) {
    std::string fp;
    std::vector<std::string> entries;
    for (const auto& b : before_snapshot.active_physical_bindings) {
      entries.push_back(std::to_string(b.address.adapter_low) + ":" +
                        std::to_string(b.address.adapter_high) + "|" +
                        std::to_string(b.address.target_id) + "@" +
                        std::to_string(b.source_adapter_low) + ":" +
                        std::to_string(b.source_adapter_high) + ":" +
                        std::to_string(b.source_id));
    }
    std::sort(entries.begin(), entries.end());
    for (const auto& e : entries) {
      if (!fp.empty()) fp.push_back(';');
      fp += e;
    }
    before_topology_fp = std::move(fp);
  }

  const bool manual_override =
      create_backoff_.consume_manual_retry_once(request_scope);
  if (!manual_override &&
      !create_backoff_.allows_scoped(now_ms(), before_topology_fp,
                                     request_scope)) {
    auto prev_fail =
        create_backoff_.last_failure_for(before_topology_fp, request_scope);
    if (prev_fail.category == VirtualDisplayFailureCategory::None) {
      prev_fail = make_failure_info(
          create_backoff_.last_driver_installed, "backoff",
          create_backoff_.last_driver_installed ? "driver_operation_failed"
                                                : "driver_missing",
          virtual_display_create_failure_text(
              create_backoff_.last_driver_installed));
    }
    last_failure_ = prev_fail;
    last_failures_by_scope_[dev_scope] = prev_fail;
    const std::string skey = before_topology_fp + "|" + request_scope;
    const auto sit = create_backoff_.scoped_failures.find(skey);
    const bool paused =
        (sit != create_backoff_.scoped_failures.end() && sit->second.paused) ||
        create_backoff_.topology_paused;
    log_out = prev_fail.user_message + " [category=" +
              virtual_display_failure_category_name(prev_fail.category) +
              " code=" + prev_fail.code + "]";
    log_out += paused
                   ? "（相同显示拓扑与请求规格已连续配置失败，已暂停自动添加虚拟屏；请点击「重试」或变更显示器布局后再试）"
                   : "（退避冷却中，暂不重复创建虚拟屏实例）";
    return 0;
  }

  ManagedDisplay md;
  const auto parsec_index = add_parsec_display_locked(
      width, height, refresh_hz, md.parsec_mode_slot, log_out);
  int target_count = 0;
  if (parsec_index.has_value()) {
    if (*parsec_index < 0) {
      log_out = "Parsec VDD VDD_IOCTL_ADD 失败";
      record_global_failure(true, "parsec_add", "parsec_add_failed", log_out);
      return 0;
    }
    md.backend = VirtualDisplayBackend::ParsecVdd;
    md.parsec_index = *parsec_index;
    std::uint32_t ignored_error = 0;
    (void)update_parsec_locked(ignored_error);
    // Register the display before ensure_keepalive_started_locked() can unlock
    // mutex_ to join an exiting keepalive thread, preventing duplicate ADD or
    // orphaned displays under concurrent create_display() / destroy_all().
    managed_.emplace(link_id, md);
    ensure_keepalive_started_locked();
    const auto post_it = managed_.find(link_id);
    if (post_it == managed_.end() || post_it->second.backend != md.backend ||
        post_it->second.parsec_index != md.parsec_index ||
        post_it->second.cleanup_pending) {
      log_out = "虚拟屏创建期间实例已被并发清理或变更";
      return 0;
    }
  } else {
    const bool mtt_available = driver_hooks_ != nullptr
                                   ? driver_hooks_->mtt_available()
#ifdef _WIN32
                                   : mtt_vdd_pipe_available();
#else
                                   : false;
#endif
    if (!mtt_available) {
      log_out = "未检测到 Parsec VDD 或 MttVDD 虚拟屏驱动";
      record_global_failure(false, "driver_probe", "driver_missing", log_out);
      return 0;
    }
    target_count = mtt_managed_count_ + 1;
    std::string response;
    std::uint32_t error = 0;
    if (!set_mtt_display_count(target_count, response, error)) {
      log_out = "MttVDD 管道指令发送失败";
      record_global_failure(true, "mtt_pipe", "mtt_pipe_failed", log_out);
      return 0;
    }
    mtt_managed_count_ = target_count;
    md.backend = VirtualDisplayBackend::MttVdd;
    managed_.emplace(link_id, md);
  }

  // Parsec needs UPDATE every 100 ms during PnP exposure and mode changes.
  lock.unlock();
  MonitorInfo created_info;
  std::string topology_error;
  std::optional<DisplayPathAddress> resolved_target;
  TopologyEnsureOutcome last_topo_outcome = TopologyEnsureOutcome::NoChange;
  std::string fail_stage;
  std::string fail_reason;
  std::uint32_t fail_win32_error = 0;
  bool deterministic_config_failed = false;

  auto track_resolved_target = [&](const DisplayPathAddress& target) {
    std::lock_guard guard(mutex_);
    const auto it = managed_.find(link_id);
    if (it == managed_.end() || it->second.cleanup_pending ||
        target_owned_by_other_locked(link_id, target)) {
      return false;
    }
    it->second.adapter_low = target.adapter_low;
    it->second.adapter_high = target.adapter_high;
    it->second.target_id = target.target_id;
    return true;
  };

  auto is_fatal_outcome = [](TopologyEnsureOutcome o) {
    return !is_topology_ensure_success(o);
  };

  auto rollback_and_fail = [&](const std::string& reason_detail) -> std::uintptr_t {
    lock.lock();
    auto it = managed_.find(link_id);
    if (md.backend == VirtualDisplayBackend::ParsecVdd) {
      log_out = "Parsec VDD 已添加实例 (idx=" +
                std::to_string(md.parsec_index) + ")";
    } else {
      log_out = "MttVDD 已请求显示数 (count=" +
                std::to_string(target_count) + ")";
    }
    log_out += "，" + reason_detail;
    if (!before_paths_summary.empty()) {
      log_out += "；ADD前=" + before_paths_summary;
    }
    if (!topology_error.empty()) {
      log_out += "；" + topology_error;
    }
    const std::string classify_reason =
        !fail_reason.empty()
            ? fail_reason
            : (!topology_error.empty() ? topology_error : reason_detail);
    const auto finfo = make_failure_info(
        true, fail_stage, classify_reason,
        virtual_display_create_failure_text(true));
    log_out += "；" + finfo.user_message + " [category=" +
               virtual_display_failure_category_name(finfo.category) +
               " code=" + finfo.code + "]";
    if (it != managed_.end() && it->second.backend == md.backend &&
        it->second.parsec_index == md.parsec_index) {
      std::string cleanup_log;
      (void)cleanup_display_locked(it, cleanup_log, true);
      log_out += cleanup_log;
    } else {
      log_out += "；回滚失败，未找到对应的托管实例，无法执行回滚";
    }
#ifdef _WIN32
    if (driver_hooks_ == nullptr) {
      std::vector<DISPLAYCONFIG_PATH_INFO> rb_paths;
      std::vector<DISPLAYCONFIG_MODE_INFO> rb_modes;
      LONG rb_rc = ERROR_SUCCESS;
      if (query_all_display_config(rb_paths, rb_modes, rb_rc)) {
        const auto rb_states = to_path_states(rb_paths, rb_modes);
        log_out +=
            "；" + format_display_config_snapshot("post_rollback", rb_states);
      }
    }
#endif
    if (deterministic_config_failed) {
      create_backoff_.record_deterministic_failure_scoped(
          now_ms(), true, before_topology_fp, request_scope, fail_stage,
          fail_win32_error);
    } else {
      create_backoff_.record_transient_failure_scoped(
          now_ms(), true, before_topology_fp, request_scope);
    }
    create_backoff_.set_last_failure(before_topology_fp, request_scope, finfo);
    last_failure_ = finfo;
    last_failures_by_scope_[dev_scope] = finfo;
    return 0;
  };

  if (driver_hooks_ != nullptr) {
    const bool use_polling_hooks =
        static_cast<bool>(driver_hooks_->query_paths) ||
        static_cast<bool>(driver_hooks_->enumerate_monitors);
    if (use_polling_hooks) {
      const int max_steps = driver_hooks_->max_poll_steps
                                ? std::max(1, driver_hooks_->max_poll_steps())
                                : 6;
      bool tried_extend = false;
      for (int step = 0; step < max_steps; ++step) {
        if (!resolved_target.has_value() && driver_hooks_->query_paths) {
          const auto add_states = driver_hooks_->query_paths();
          if (!add_states.empty()) {
            const auto res =
                resolve_new_virtual_target(before_snapshot, add_states);
            if (res.ambiguous) {
              topology_error = "检测到多个新增虚拟屏目标，归属不明确";
              last_topo_outcome = TopologyEnsureOutcome::AmbiguousTarget;
              fail_stage = "resolve_target";
              fail_reason = "ambiguous_new_virtual_targets";
              break;
            }
            if (res.target.has_value()) {
              if (!track_resolved_target(*res.target)) {
                return rollback_and_fail("新增虚拟屏目标已有归属");
              }
              resolved_target = res.target;
            }
          }
        }
        // Only resolve monitor handle once target identity is confirmed when
        // DisplayConfig path queries are available (never grab an early
        // HMONITOR to bypass multi-target ambiguity checks).
        if (driver_hooks_->enumerate_monitors &&
            (resolved_target.has_value() || !driver_hooks_->query_paths)) {
          const auto cur_monitors = driver_hooks_->enumerate_monitors();
          if (const auto found = find_newly_created_virtual_monitor(
                  cur_monitors, before_names, resolved_target);
              found.has_value() && found->handle != 0) {
            created_info = *found;
            if (!resolved_target.has_value() && found->target_id != 0) {
              resolved_target = DisplayPathAddress{
                  found->adapter_low, found->adapter_high, found->target_id};
            }
            break;
          }
        }
        if (should_attempt_virtual_target_activation(
                step, tried_extend, resolved_target,
                created_info.handle != 0) &&
            driver_hooks_->ensure_topology) {
          tried_extend = true;
          const auto target_before_topo = resolved_target;
          std::string topo;
          std::uint32_t err = 0;
          last_topo_outcome = driver_hooks_->ensure_topology(
              before_snapshot, true, resolved_target, topo, err);
          if (!topo.empty()) {
            topology_error =
                topology_error.empty() ? topo : (topology_error + "；" + topo);
          }
          if (is_fatal_outcome(last_topo_outcome)) {
            fail_win32_error = err;
            fail_stage =
                (last_topo_outcome == TopologyEnsureOutcome::ValidateFailed)
                    ? "validate"
                    : (last_topo_outcome == TopologyEnsureOutcome::ApplyFailed
                           ? "apply"
                           : "topology");
            fail_reason = !topo.empty() ? topo : fail_stage;
            deterministic_config_failed = is_deterministic_display_config_error(
                last_topo_outcome, fail_win32_error);
            break;
          }
          if (resolved_target.has_value() &&
              (!target_before_topo.has_value() ||
               !(*resolved_target == *target_before_topo))) {
            if (!track_resolved_target(*resolved_target)) {
              return rollback_and_fail("迁移后的虚拟屏目标已有归属");
            }
          }
          if (last_topo_outcome == TopologyEnsureOutcome::Applied &&
              step + 1 == max_steps && driver_hooks_->enumerate_monitors) {
            if (const auto found = find_newly_created_virtual_monitor(
                    driver_hooks_->enumerate_monitors(), before_names,
                    resolved_target);
                found.has_value() && found->handle != 0) {
              created_info = *found;
              break;
            }
          }
        }
      }
      if (created_info.handle == 0) {
        return rollback_and_fail("但显示路径激活/新显示器暴露失败");
      }
      if (!resolved_target.has_value() || resolved_target->target_id == 0) {
        fail_stage = "verify_target";
        return rollback_and_fail("未能确认新增虚拟屏目标归属");
      }
      if (driver_hooks_->ensure_topology) {
        const auto target_before_post = resolved_target;
        std::string topo_post;
        std::uint32_t post_err = 0;
        const auto post_outcome = driver_hooks_->ensure_topology(
            before_snapshot, false, resolved_target, topo_post, post_err);
        if (!topo_post.empty()) {
          topology_error = topology_error.empty()
                               ? topo_post
                               : (topology_error + "；" + topo_post);
        }
        if (is_fatal_outcome(post_outcome)) {
          fail_win32_error = post_err;
          fail_stage =
              (post_outcome == TopologyEnsureOutcome::ValidateFailed)
                  ? "validate"
                  : (post_outcome == TopologyEnsureOutcome::ApplyFailed
                         ? "apply"
                         : "topology");
          fail_reason = !topo_post.empty() ? topo_post : fail_stage;
          deterministic_config_failed = is_deterministic_display_config_error(
              post_outcome, fail_win32_error);
          return rollback_and_fail("显示路径校正失败");
        }
        if (resolved_target.has_value() &&
            (!target_before_post.has_value() ||
             !(*resolved_target == *target_before_post))) {
          if (!track_resolved_target(*resolved_target)) {
            return rollback_and_fail("迁移后的虚拟屏目标已有归属");
          }
        }
      }
      if (driver_hooks_->apply_mode) {
        (void)driver_hooks_->apply_mode(created_info.handle, width, height,
                                        refresh_hz, log_out);
      }
      if (driver_hooks_->enumerate_monitors) {
        const auto refreshed = driver_hooks_->enumerate_monitors();
        if (refreshed.empty()) {
          fail_stage = "verify_monitor";
          return rollback_and_fail("模式切换后显示器枚举为空");
        }
        const auto matched = find_newly_created_virtual_monitor(
            refreshed, {}, resolved_target);
        if (!matched.has_value() || matched->handle == 0) {
          fail_stage = "verify_monitor";
          return rollback_and_fail("模式切换后句柄与目标身份不一致");
        }
        created_info = *matched;
      }
      if (driver_hooks_->query_paths) {
        const auto final_states = driver_hooks_->query_paths();
        if (final_states.empty()) {
          fail_stage = "verify_query";
          fail_reason = "verify_query_empty";
          return rollback_and_fail("最终显示拓扑校验查询返回空路径");
        }
        TopologySettleRecoveryOps settle_ops;
        settle_ops.query_paths = driver_hooks_->query_paths;
        settle_ops.sleep_ms = driver_hooks_->settle_sleep_ms;
        settle_ops.apply_physical_recovery =
            driver_hooks_->apply_physical_recovery;
        const auto settle_policy =
            driver_hooks_->settle_policy.value_or(
                TopologySettleRecoveryPolicy{});
        const auto settle_res = run_topology_settle_and_recovery(
            before_snapshot, final_states, *resolved_target, settle_ops,
            settle_policy);
        if (!settle_res.ok) {
          fail_stage =
              (settle_res.status ==
               TopologySettleRecoveryStatus::VerifyQueryFailed)
                  ? "verify_query"
                  : "verify";
          fail_reason = settle_res.reason;
          const std::string mode_detail = format_physical_mode_change_detail(
              before_snapshot, settle_res.final_states);
          std::string err_msg = "最终拓扑校验失败: " + settle_res.reason;
          if (settle_res.status ==
                  TopologySettleRecoveryStatus::ConcurrentTopologyChange &&
              !settle_res.final_states.empty()) {
            const auto underlying = verify_extended_topology_result(
                before_snapshot, settle_res.final_states, *resolved_target);
            if (!underlying.reason.empty() &&
                underlying.reason != settle_res.reason) {
              err_msg += " (" + underlying.reason + ")";
            }
          }
          if (!settle_res.detail.empty()) {
            err_msg += " (" + settle_res.detail + ")";
          }
          if (!mode_detail.empty()) {
            err_msg += "；" + mode_detail;
          }
          topology_error = topology_error.empty()
                               ? err_msg
                               : (topology_error + "；" + err_msg);
          return rollback_and_fail("最终显示拓扑核验未通过");
        }
        if (settle_res.status ==
            TopologySettleRecoveryStatus::RecoveredBySafeRestore) {
          log_out += "；" + format_display_config_snapshot(
                                "post_recovery", settle_res.final_states);
          if (!settle_res.detail.empty()) {
            log_out += " (" + settle_res.detail + ")";
          }
          if (driver_hooks_->enumerate_monitors) {
            const auto recovered_monitors = driver_hooks_->enumerate_monitors();
            const auto rematched = find_newly_created_virtual_monitor(
                recovered_monitors, {}, resolved_target);
            if (!rematched.has_value() || rematched->handle == 0) {
              fail_stage = "verify_monitor";
              fail_reason = "post_recovery_monitor_missing";
              return rollback_and_fail("恢复后无法按目标身份确认虚拟屏句柄");
            }
            created_info = *rematched;
          }
        }
        log_out += "；" + format_display_config_snapshot(
                              "final_verify", settle_res.final_states);
      }
      if (driver_hooks_->verify_topology) {
        std::string verify_reason;
        if (!driver_hooks_->verify_topology(before_snapshot, resolved_target,
                                            verify_reason)) {
          topology_error = topology_error.empty()
                               ? ("拓扑核验失败: " + verify_reason)
                               : (topology_error + "；拓扑核验失败: " +
                                  verify_reason);
          fail_stage = "verify";
          fail_reason = verify_reason;
          return rollback_and_fail("最终显示拓扑核验未通过");
        }
      }
    } else {
      created_info = driver_hooks_->expose_monitor();
      if (driver_hooks_->ensure_topology) {
        std::string topo;
        std::uint32_t err = 0;
        last_topo_outcome = driver_hooks_->ensure_topology(
            before_snapshot, created_info.handle == 0, resolved_target, topo,
            err);
        if (!topo.empty()) {
          topology_error = topo;
        }
        if (is_fatal_outcome(last_topo_outcome)) {
          fail_win32_error = err;
          fail_stage =
              (last_topo_outcome == TopologyEnsureOutcome::ValidateFailed)
                  ? "validate"
                  : (last_topo_outcome == TopologyEnsureOutcome::ApplyFailed
                         ? "apply"
                         : "topology");
          fail_reason = !topo.empty() ? topo : fail_stage;
          deterministic_config_failed = is_deterministic_display_config_error(
              last_topo_outcome, fail_win32_error);
          created_info.handle = 0;
        }
      }
      if (created_info.handle != 0 && driver_hooks_->verify_topology) {
        std::string verify_reason;
        if (!driver_hooks_->verify_topology(before_snapshot, resolved_target,
                                            verify_reason)) {
          topology_error = topology_error.empty()
                               ? ("拓扑核验失败: " + verify_reason)
                               : (topology_error + "；拓扑核验失败: " +
                                  verify_reason);
          last_topo_outcome = TopologyEnsureOutcome::VerifyFailed;
          fail_stage = "verify";
          fail_reason = verify_reason;
          created_info.handle = 0;
        }
      }
    }
  }
#ifdef _WIN32
  else {
    bool tried_extend = false;
    bool logged_after_add = false;
    for (int step = 0; step < 20; ++step) {
      std::this_thread::sleep_for(std::chrono::milliseconds(150));
      if (!resolved_target.has_value()) {
        std::vector<DISPLAYCONFIG_PATH_INFO> add_paths;
        std::vector<DISPLAYCONFIG_MODE_INFO> add_modes;
        LONG add_rc = ERROR_SUCCESS;
        if (query_all_display_config(add_paths, add_modes, add_rc) &&
            !add_paths.empty()) {
          const auto add_states = to_path_states(add_paths, add_modes);
          const auto res =
              resolve_new_virtual_target(before_snapshot, add_states);
          if (res.ambiguous) {
            topology_error =
                format_display_config_snapshot("post_add", add_states) +
                "；检测到多个新增虚拟屏目标，归属不明确";
            last_topo_outcome = TopologyEnsureOutcome::AmbiguousTarget;
            fail_stage = "resolve_target";
            fail_reason = "ambiguous_new_virtual_targets";
            break;
          }
          if (res.target.has_value()) {
            if (!track_resolved_target(*res.target)) {
              return rollback_and_fail("新增虚拟屏目标已有归属");
            }
            resolved_target = res.target;
            if (!logged_after_add) {
              logged_after_add = true;
              topology_error =
                  format_display_config_snapshot("post_add", add_states);
            }
          }
        }
      }
      // Strictly wait until DisplayConfig target ownership is uniquely
      // resolved before matching an HMONITOR so we never bypass multi-target
      // ambiguity checks or pick a sibling virtual screen by enumeration order.
      if (resolved_target.has_value()) {
        if (const auto found = find_newly_created_virtual_monitor(
                enumerate_monitors(), before_names, resolved_target);
            found.has_value() && found->handle != 0) {
          created_info = *found;
          break;
        }
      }
      if (should_attempt_virtual_target_activation(
              step, tried_extend, resolved_target, created_info.handle != 0)) {
        tried_extend = true;
        const auto target_before_topo = resolved_target;
        std::string topo;
        std::uint32_t err = 0;
        std::string stage;
        last_topo_outcome = ensure_extended_topology_impl(
            topo, true, &before_snapshot, resolved_target, err, stage,
            /*persist_after_verify=*/false);
        if (!topo.empty()) {
          topology_error =
              topology_error.empty() ? topo : (topology_error + "；" + topo);
        }
        if (is_fatal_outcome(last_topo_outcome)) {
          fail_stage = stage;
          fail_reason = !topo.empty() ? topo : stage;
          fail_win32_error = err;
          deterministic_config_failed = is_deterministic_display_config_error(
              last_topo_outcome, fail_win32_error);
          break;
        }
        if (resolved_target.has_value() &&
            (!target_before_topo.has_value() ||
             !(*resolved_target == *target_before_topo))) {
          if (!track_resolved_target(*resolved_target)) {
            return rollback_and_fail("迁移后的虚拟屏目标已有归属");
          }
        }
        if (last_topo_outcome == TopologyEnsureOutcome::Applied &&
            step + 1 == 20) {
          std::this_thread::sleep_for(std::chrono::milliseconds(150));
          if (const auto found = find_newly_created_virtual_monitor(
                  enumerate_monitors(), before_names, resolved_target);
              found.has_value() && found->handle != 0) {
            created_info = *found;
            break;
          }
        }
      }
    }
  }
#endif

  if (created_info.handle == 0) {
    return rollback_and_fail("但显示路径激活/新显示器暴露失败");
  }

  if (md.backend == VirtualDisplayBackend::ParsecVdd) {
    log_out += "已通过 Parsec VDD 创建虚拟显示器 (idx=" +
               std::to_string(md.parsec_index) + ")";
  } else {
    log_out = "已通过 MttVDD 创建虚拟显示器 (count=" +
              std::to_string(target_count) + ")";
  }
  if (!topology_error.empty()) {
    log_out += "；" + topology_error;
  }
#ifdef _WIN32
  if (driver_hooks_ == nullptr) {
    if (!resolved_target.has_value() || resolved_target->target_id == 0) {
      fail_stage = "verify_target";
      return rollback_and_fail("未能确认新增虚拟屏目标归属");
    }
    auto new_handle = created_info.handle;
    // Always verify/split extended topology before applying mode so even a
    // single-monitor clone state is detached prior to mode mutation.
    {
      const auto target_before_post = resolved_target;
      std::string topo_post;
      std::uint32_t post_err = 0;
      std::string post_stage;
      const auto post_outcome = ensure_extended_topology_impl(
          topo_post, false, &before_snapshot, resolved_target, post_err,
          post_stage, /*persist_after_verify=*/false);
      if (!topo_post.empty()) {
        topology_error =
            topology_error.empty() ? topo_post : (topology_error + "；" + topo_post);
        log_out += "；" + topo_post;
      }
      if (is_fatal_outcome(post_outcome)) {
        fail_stage = post_stage;
        fail_reason = !topo_post.empty() ? topo_post : post_stage;
        fail_win32_error = post_err;
        deterministic_config_failed = is_deterministic_display_config_error(
            post_outcome, fail_win32_error);
        return rollback_and_fail("显示路径校正失败");
      }
      if (resolved_target.has_value() &&
          (!target_before_post.has_value() ||
           !(*resolved_target == *target_before_post))) {
        if (!track_resolved_target(*resolved_target)) {
          return rollback_and_fail("迁移后的虚拟屏目标已有归属");
        }
      }
      if (post_outcome == TopologyEnsureOutcome::Applied) {
        const auto post_monitors = enumerate_monitors();
        const auto rematched = find_newly_created_virtual_monitor(
            post_monitors, {}, resolved_target);
        if (!rematched.has_value() || rematched->handle == 0) {
          fail_stage = "verify_monitor";
          return rollback_and_fail("路径校正后无法按目标身份定位虚拟屏句柄");
        }
        new_handle = rematched->handle;
        created_info = *rematched;
      }
    }
    const int applied_hz = apply_best_mode_for_monitor(
        new_handle, width, height, refresh_hz, log_out,
        resolved_target.has_value() ? &(*resolved_target) : nullptr,
        /*persist_after_verify=*/false);
    if (applied_hz == 0) {
      log_out += " [警告：虚拟屏未能应用 " + std::to_string(refresh_hz) +
                 "Hz 模式]";
    }
    // ChangeDisplaySettingsExW re-assigns both HMONITOR and \\.\DISPLAYn.
    // Strictly match the resolved target identity; empty enumeration or a
    // mismatched/missing target must roll back rather than register success.
    const auto refreshed = enumerate_monitors();
    if (refreshed.empty()) {
      fail_stage = "verify_monitor";
      return rollback_and_fail("模式切换后显示器枚举为空");
    }
    const auto resolved =
        find_newly_created_virtual_monitor(refreshed, {}, resolved_target);
    if (!resolved.has_value() || resolved->handle == 0) {
      fail_stage = "verify_monitor";
      return rollback_and_fail("模式切换后无法按已解析目标确认独立虚拟屏句柄");
    }
    new_handle = resolved->handle;
    created_info = *resolved;

    // Final verification: re-query DisplayConfig unconditionally and confirm
    // the target is active, virtual, independent, and pre-ADD physical screens
    // (active set, clone groups, primary/position/mode) remain intact. When
    // only physical resolution changed, allow bounded settle waiting and at
    // most one safe physical mode restore before rolling back.
    std::vector<DISPLAYCONFIG_PATH_INFO> final_paths;
    std::vector<DISPLAYCONFIG_MODE_INFO> final_modes;
    LONG final_rc = ERROR_SUCCESS;
    if (!query_all_display_config(final_paths, final_modes, final_rc) ||
        final_paths.empty()) {
      fail_stage = "verify_query";
      fail_reason = "verify_query_empty";
      fail_win32_error = static_cast<std::uint32_t>(final_rc);
      return rollback_and_fail("最终显示拓扑校验查询失败");
    }
    TopologySettleRecoveryOps settle_ops;
    settle_ops.query_paths = []() -> std::vector<DisplayPathState> {
      std::vector<DISPLAYCONFIG_PATH_INFO> p;
      std::vector<DISPLAYCONFIG_MODE_INFO> m;
      LONG rc = ERROR_SUCCESS;
      if (!query_all_display_config(p, m, rc) || p.empty()) {
        return {};
      }
      return to_path_states(p, m);
    };
    settle_ops.sleep_ms = [](int ms) {
      if (ms > 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(ms));
      }
    };
    settle_ops.apply_physical_recovery =
        [&pre_add_physical_modes](const PhysicalModeRecoveryPlan& plan,
                                  std::string& detail_out) -> bool {
      return apply_physical_mode_safe_recovery_win32(
          plan, pre_add_physical_modes, detail_out);
    };
    const TopologySettleRecoveryPolicy settle_policy{100, 800, 1};
    const auto settle_res = run_topology_settle_and_recovery(
        before_snapshot, to_path_states(final_paths, final_modes),
        *resolved_target, settle_ops, settle_policy);
    if (!settle_res.ok) {
      fail_stage =
          (settle_res.status == TopologySettleRecoveryStatus::VerifyQueryFailed)
              ? "verify_query"
              : "verify";
      fail_reason = settle_res.reason;
      const std::string mode_detail = format_physical_mode_change_detail(
          before_snapshot, settle_res.final_states);
      std::string err_msg = "最终拓扑校验失败: " + settle_res.reason;
      if (settle_res.status ==
              TopologySettleRecoveryStatus::ConcurrentTopologyChange &&
          !settle_res.final_states.empty()) {
        const auto underlying = verify_extended_topology_result(
            before_snapshot, settle_res.final_states, *resolved_target);
        if (!underlying.reason.empty() &&
            underlying.reason != settle_res.reason) {
          err_msg += " (" + underlying.reason + ")";
        }
      }
      if (!settle_res.detail.empty()) {
        err_msg += " (" + settle_res.detail + ")";
      }
      if (!mode_detail.empty()) {
        err_msg += "；" + mode_detail;
      }
      topology_error =
          topology_error.empty() ? err_msg : (topology_error + "；" + err_msg);
      return rollback_and_fail("最终显示拓扑核验未通过");
    }
    if (settle_res.status ==
        TopologySettleRecoveryStatus::RecoveredBySafeRestore) {
      log_out += "；" + format_display_config_snapshot(
                            "post_recovery", settle_res.final_states);
      if (!settle_res.detail.empty()) {
        log_out += " (" + settle_res.detail + ")";
      }
      const auto recovered_monitors = enumerate_monitors();
      const auto rematched = find_newly_created_virtual_monitor(
          recovered_monitors, {}, resolved_target);
      if (!rematched.has_value() || rematched->handle == 0) {
        fail_stage = "verify_monitor";
        fail_reason = "post_recovery_monitor_missing";
        return rollback_and_fail("恢复后无法按已解析目标确认独立虚拟屏句柄");
      }
      new_handle = rematched->handle;
      created_info = *rematched;
    }
    log_out += "；verify=ok；" + format_display_config_snapshot(
                                     "final_verify", settle_res.final_states);
    (void)persist_current_active_display_config(log_out);
    created_info.handle = new_handle;
  }
#endif

  if (created_info.target_id != 0 &&
      !track_resolved_target({created_info.adapter_low, created_info.adapter_high,
                              created_info.target_id})) {
    return rollback_and_fail("新增虚拟屏目标已有归属");
  }
  lock.lock();
  auto it = managed_.find(link_id);
  if (it == managed_.end() || it->second.cleanup_pending) {
    return 0;
  }
  it->second.monitor_handle = created_info.handle;
  it->second.adapter_low = created_info.adapter_low;
  it->second.adapter_high = created_info.adapter_high;
  it->second.target_id = created_info.target_id;
  it->second.device_name = created_info.name;
  create_backoff_.record_success_scoped(before_topology_fp, request_scope);
  if (const auto sit = last_failures_by_scope_.find(dev_scope);
      sit != last_failures_by_scope_.end()) {
    if (last_failure_.category == sit->second.category &&
        last_failure_.code == sit->second.code &&
        last_failure_.detail == sit->second.detail) {
      last_failure_ = {};
    }
    last_failures_by_scope_.erase(sit);
  }
  if (last_failures_by_scope_.empty()) {
    last_failure_ = {};
  }
  return created_info.handle;
}

void VirtualDisplayManager::reset_create_backoff() {
  std::lock_guard lock(mutex_);
  create_backoff_.record_success();
  last_failure_ = {};
  last_failures_by_scope_.clear();
  parsec_elevation_retry_guard().reset();
}

void VirtualDisplayManager::grant_manual_retry_once(
    std::string_view device_scope) {
  std::lock_guard lock(mutex_);
  create_backoff_.grant_manual_retry_once(device_scope);
}

VirtualDisplayFailureInfo VirtualDisplayManager::last_create_failure(
    std::string_view device_scope) const {
  std::lock_guard lock(mutex_);
  const std::string_view trimmed = trim_ascii_local(device_scope);
  if (!trimmed.empty()) {
    if (const auto it = last_failures_by_scope_.find(std::string(trimmed));
        it != last_failures_by_scope_.end()) {
      return it->second;
    }
    if (create_backoff_.last_global_failure.category !=
        VirtualDisplayFailureCategory::None) {
      return create_backoff_.last_global_failure;
    }
    return {};
  }
  if (last_failure_.category != VirtualDisplayFailureCategory::None) {
    return last_failure_;
  }
  return create_backoff_.last_global_failure;
}

bool VirtualDisplayManager::apply_display_mode(
    std::uintptr_t monitor_handle, int width, int height, int refresh_hz,
    std::string& log_out,
    std::optional<DisplayPathAddress> target_override) {
  log_out.clear();
#ifdef _WIN32
  if (monitor_handle == 0 || width <= 0 || height <= 0 || refresh_hz <= 0) {
    return false;
  }
  std::optional<DisplayPathAddress> resolved_target = target_override;
  {
    std::lock_guard lock(mutex_);
    if (!resolved_target.has_value()) {
      for (const auto& [id, md] : managed_) {
        (void)id;
        if (md.monitor_handle == monitor_handle && md.target_id != 0) {
          resolved_target = DisplayPathAddress{md.adapter_low, md.adapter_high,
                                               md.target_id};
          break;
        }
      }
    }
    if (parsec_handle_ != nullptr) {
      int vdd_index = -1;
      std::uint64_t matched_link_id = 0;
      std::unordered_set<int> pinned_slots;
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
      if (vdd_index >= 0) {
        // Always register landscape dimensions in Parsec VDD; orientation flips
        // reuse the existing mode slot and only rotate via CCD SetDisplayConfig.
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
            auto it = managed_.find(matched_link_id);
            if (it != managed_.end()) {
              it->second.parsec_mode_slot = mode_slot;
            }
          }
          // The driver only re-reads the registry custom-mode table on
          // VDD_IOCTL_UPDATE, so a hot resolution/refresh change needs both calls.
          std::uint32_t ignored_error = 0;
          (void)update_parsec_locked(ignored_error);
        }
      }
    }
  }
  const int applied_hz = apply_best_mode_for_monitor(
      monitor_handle, width, height, refresh_hz, log_out,
      resolved_target.has_value() ? &(*resolved_target) : nullptr);
  if (applied_hz == 0) {
    return false;
  }
  return !log_out.empty();
#else
  (void)monitor_handle;
  (void)width;
  (void)height;
  (void)refresh_hz;
  (void)target_override;
  return false;
#endif
}

std::optional<MonitorDpiScaleInfo> VirtualDisplayManager::query_dpi_scale(
    std::uintptr_t monitor_handle) const {
#ifdef _WIN32
  if (monitor_handle == 0) {
    return std::nullopt;
  }
  DisplayConfigSourceDpiScaleGet get_req{};
  LUID source_adapter_id{};
  UINT32 source_id = 0;
  bool query_failed = false;
  if (!query_monitor_source_dpi_scale(
          reinterpret_cast<HMONITOR>(monitor_handle), get_req, source_adapter_id,
          source_id, query_failed)) {
    return std::nullopt;
  }
  return build_monitor_dpi_scale_info(get_req.minScaleRel, get_req.curScaleRel,
                                      get_req.maxScaleRel);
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
  DisplayConfigSourceDpiScaleGet get_req{};
  LUID source_adapter_id{};
  UINT32 source_id = 0;
  bool query_failed = false;
  if (!query_monitor_source_dpi_scale(
          reinterpret_cast<HMONITOR>(monitor_handle), get_req, source_adapter_id,
          source_id, query_failed)) {
    if (query_failed) {
      log_out = "[查询虚拟屏 DPI 档位失败]";
    }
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
  set_req.header.adapterId = source_adapter_id;
  set_req.header.id = source_id;
  set_req.scaleRel = target_rel;
  const LONG rc = DisplayConfigSetDeviceInfo(&set_req.header);
  log_out = "DPI 缩放=" + std::to_string(applied_info.current_percent) +
            "% (推荐 " + std::to_string(applied_info.recommended_percent) +
            "%, rel=" + std::to_string(target_rel) +
            ", rc=" + std::to_string(rc) + ")";
  return rc == ERROR_SUCCESS;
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
  DisplayConfigSourceDpiScaleGet get_req{};
  LUID source_adapter_id{};
  UINT32 source_id = 0;
  bool query_failed = false;
  if (!query_monitor_source_dpi_scale(
          reinterpret_cast<HMONITOR>(monitor_handle), get_req, source_adapter_id,
          source_id, query_failed)) {
    if (query_failed) {
      log_out = "[查询虚拟屏 DPI 档位失败]";
    }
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
  set_req.header.adapterId = source_adapter_id;
  set_req.header.id = source_id;
  set_req.scaleRel = target_rel;
  const LONG rc = DisplayConfigSetDeviceInfo(&set_req.header);
  log_out = "DPI 缩放=" + display_scale_preset_label(preset) + " (rel=" +
            std::to_string(target_rel) + ", rc=" + std::to_string(rc) + ")";
  return rc == ERROR_SUCCESS;
#else
  (void)monitor_handle;
  (void)preset;
  return false;
#endif
}

bool VirtualDisplayManager::set_mtt_display_count(
    int count, std::string& response, std::uint32_t& error) {
  if (driver_hooks_ != nullptr) {
    return driver_hooks_->set_mtt_count(count, response, error);
  }
#ifdef _WIN32
  DWORD win32_error = ERROR_SUCCESS;
  const bool ok = send_mtt_vdd_command(
      "SETDISPLAYCOUNT " + std::to_string(count), response, &win32_error);
  error = win32_error;
  return ok;
#else
  return false;
#endif
}

bool VirtualDisplayManager::update_parsec_locked(std::uint32_t& error) {
  if (driver_hooks_ != nullptr) {
    return driver_hooks_->update_parsec(error);
  }
#ifdef _WIN32
  DWORD win32_error = ERROR_SUCCESS;
  const bool ok = parsec_vdd_ioctl(static_cast<HANDLE>(parsec_handle_),
                                   kVddIoctlUpdate, nullptr, 0, nullptr,
                                   &win32_error);
  error = win32_error;
  return ok;
#else
  return false;
#endif
}

bool VirtualDisplayManager::has_parsec_displays_locked() const {
  return std::any_of(managed_.begin(), managed_.end(), [](const auto& entry) {
    return entry.second.backend == VirtualDisplayBackend::ParsecVdd;
  });
}

void VirtualDisplayManager::close_parsec_handle_locked() {
#ifdef _WIN32
  if (parsec_handle_ != nullptr) {
    CloseHandle(static_cast<HANDLE>(parsec_handle_));
    parsec_handle_ = nullptr;
  }
#endif
}

VirtualDisplayDestroyResult VirtualDisplayManager::cleanup_display_locked(
    ManagedDisplays::iterator it, std::string& log_out, bool rolling_back) {
  ManagedDisplay& md = it->second;
  VirtualDisplayRollbackInput input;
  input.backend = md.backend;
  input.instance_tracked = true;
  input.parsec_index = md.parsec_index;
  input.mtt_count_before = mtt_managed_count_;
  if (md.backend == VirtualDisplayBackend::ParsecVdd) {
    input.handle_available = driver_hooks_ != nullptr;
#ifdef _WIN32
    input.handle_available = input.handle_available || parsec_handle_ != nullptr;
#endif
    if (input.handle_available && md.parsec_index >= 0) {
      // REMOVE and UPDATE are separate operations. Retry only UPDATE if
      // REMOVE already succeeded, so a reused index cannot be removed twice.
      if (!md.parsec_remove_confirmed) {
        const auto wire = parsec_vdd_index_wire(
            static_cast<std::uint16_t>(md.parsec_index));
        if (driver_hooks_ != nullptr) {
          md.parsec_remove_confirmed =
              driver_hooks_->remove_parsec(wire, input.remove_error_code);
        }
#ifdef _WIN32
        else {
          DWORD error = ERROR_SUCCESS;
          md.parsec_remove_confirmed =
              parsec_vdd_ioctl(static_cast<HANDLE>(parsec_handle_),
                               kVddIoctlRemove, &wire, sizeof(wire), nullptr,
                               &error);
          input.remove_error_code = error;
        }
#endif
      }
      input.remove_ok = md.parsec_remove_confirmed;
      if (input.remove_ok) {
        input.update_ok = update_parsec_locked(input.update_error_code);
      }
    }
  } else if (md.backend == VirtualDisplayBackend::MttVdd) {
    input.mtt_command_ok = set_mtt_display_count(
        std::max(0, mtt_managed_count_ - 1), input.mtt_response,
        input.mtt_error_code);
  }

  const auto decision = decide_virtual_display_rollback(input, rolling_back);
  log_out = decision.log_suffix;
  if (!decision.erase_managed) {
    md.cleanup_pending = true;
    return VirtualDisplayDestroyResult::Retained;
  }
  if (decision.decrement_mtt_count) {
    mtt_managed_count_ = decision.mtt_count_after;
  }
  managed_.erase(it);
  if (!has_parsec_displays_locked()) {
    keepalive_stop_.store(true, std::memory_order_release);
    keepalive_generation_.fetch_add(1, std::memory_order_release);
  }
  return VirtualDisplayDestroyResult::Removed;
}

VirtualDisplayDestroyResult VirtualDisplayManager::destroy_display(
    std::uint64_t link_id, std::string& log_out) {
  log_out.clear();
  std::lock_guard lock(mutex_);
  borrowed_targets_.erase(link_id);
  const auto it = managed_.find(link_id);
  if (it == managed_.end()) {
    return VirtualDisplayDestroyResult::NotManaged;
  }
  return cleanup_display_locked(it, log_out, false);
}

void VirtualDisplayManager::destroy_all(std::string& log_out) {
  log_out.clear();
  {
    std::lock_guard lock(mutex_);
    borrowed_targets_.clear();
    for (auto it = managed_.begin(); it != managed_.end();) {
      const auto current = it++;
      const auto link_id = current->first;
      std::string cleanup_log;
      if (cleanup_display_locked(current, cleanup_log, false) ==
          VirtualDisplayDestroyResult::Retained) {
        log_out += "[link " + std::to_string(link_id) + "] " + cleanup_log + "\n";
      }
    }
    if (has_parsec_displays_locked()) {
      return;
    }
    close_parsec_handle_locked();
  }
  stop_keepalive();
}

void VirtualDisplayManager::release_borrowed_target(std::uint64_t link_id) {
  std::lock_guard lock(mutex_);
  borrowed_targets_.erase(link_id);
}

void VirtualDisplayManager::retry_pending_cleanup(std::string& log_out) {
  log_out.clear();
  std::lock_guard lock(mutex_);
  for (auto it = managed_.begin(); it != managed_.end();) {
    const auto current = it++;
    if (current->second.cleanup_pending) {
      const auto link_id = current->first;
      std::string detail;
      (void)cleanup_display_locked(current, detail, false);
      log_out += "[link " + std::to_string(link_id) + "] " + detail + "\n";
    }
  }
}

bool VirtualDisplayManager::target_owned_by_other_locked(
    std::uint64_t link_id, const DisplayPathAddress& target) const {
  for (const auto& [id, address] : borrowed_targets_) {
    if (id != link_id && address == target) {
      return true;
    }
  }
  for (const auto& [id, display] : managed_) {
    if (id != link_id &&
        DisplayPathAddress{display.adapter_low, display.adapter_high,
                           display.target_id} == target) {
      return true;
    }
  }
  return false;
}

std::optional<DisplayPathAddress> VirtualDisplayManager::capture_target_for_link(
    std::uint64_t link_id) const {
  std::lock_guard lock(mutex_);
  if (const auto it = managed_.find(link_id); it != managed_.end()) {
    const auto& display = it->second;
    if (display.cleanup_pending || display.monitor_handle == 0 ||
        display.target_id == 0) {
      return std::nullopt;
    }
    return DisplayPathAddress{display.adapter_low, display.adapter_high,
                              display.target_id};
  }
  if (const auto it = borrowed_targets_.find(link_id);
      it != borrowed_targets_.end()) {
    return it->second;
  }
  return std::nullopt;
}

bool VirtualDisplayManager::update_link_target(
    std::uint64_t link_id, const DisplayPathAddress& target) {
  if (target.target_id == 0) {
    return false;
  }
  std::lock_guard lock(mutex_);
  if (target_owned_by_other_locked(link_id, target)) {
    return false;
  }
  if (auto it = managed_.find(link_id); it != managed_.end()) {
    if (it->second.cleanup_pending) {
      return false;
    }
    it->second.adapter_low = target.adapter_low;
    it->second.adapter_high = target.adapter_high;
    it->second.target_id = target.target_id;
    return true;
  }
  if (auto it = borrowed_targets_.find(link_id);
      it != borrowed_targets_.end()) {
    it->second = target;
    return true;
  }
  return false;
}

std::optional<DisplayPathAddress> VirtualDisplayManager::reserve_existing_target(
    std::uint64_t link_id, const std::vector<MonitorInfo>& monitors) {
  std::lock_guard lock(mutex_);
  if (const auto it = borrowed_targets_.find(link_id);
      it != borrowed_targets_.end()) {
    return it->second;
  }
  if (managed_.contains(link_id)) {
    return std::nullopt;
  }
  for (const auto& [id, display] : managed_) {
    (void)id;
    // Until the ADD or cleanup is resolved, any unclaimed screen may be
    // the corresponding driver instance.
    if (display.target_id == 0) {
      return std::nullopt;
    }
  }
  std::optional<DisplayPathAddress> candidate;
  for (const auto& monitor : monitors) {
    const DisplayPathAddress target{monitor.adapter_low, monitor.adapter_high,
                                    monitor.target_id};
    if (&monitor != find_virtual_monitor_by_target(monitors, target) ||
        target_owned_by_other_locked(link_id, target)) {
      continue;
    }
    if (!monitor.primary) {
      candidate = target;
      break;
    }
    if (!candidate.has_value()) {
      candidate = target;
    }
  }
  if (candidate.has_value()) {
    borrowed_targets_.emplace(link_id, *candidate);
  }
  return candidate;
}

std::uintptr_t VirtualDisplayManager::monitor_for_link(
    std::uint64_t link_id) const {
  std::lock_guard lock(mutex_);
  const auto it = managed_.find(link_id);
  return it != managed_.end() && !it->second.cleanup_pending
             ? it->second.monitor_handle
             : 0;
}

std::optional<DisplayPathAddress> VirtualDisplayManager::target_for_link(
    std::uint64_t link_id) const {
  std::lock_guard lock(mutex_);
  const auto it = managed_.find(link_id);
  if (it == managed_.end() || it->second.cleanup_pending ||
      it->second.target_id == 0) {
    return std::nullopt;
  }
  return DisplayPathAddress{it->second.adapter_low, it->second.adapter_high,
                            it->second.target_id};
}

std::uintptr_t VirtualDisplayManager::refresh_link_monitor(
    std::uint64_t link_id, const std::vector<MonitorInfo>& monitors,
    std::string* out_device_name) const {
  std::lock_guard lock(mutex_);
  const auto it = managed_.find(link_id);
  if (it == managed_.end() || it->second.cleanup_pending) {
    if (out_device_name != nullptr) {
      out_device_name->clear();
    }
    return 0;
  }
  const ManagedDisplay& md = it->second;
  const MonitorInfo* matched = nullptr;
  if (md.target_id != 0) {
    // Strictly match by the verified DisplayConfig target address so a
    // vanished virtual display never rebinds to a same-name physical screen,
    // a same-handle physical screen, or a sibling virtual display.
    matched = find_virtual_monitor_by_target(
        monitors, DisplayPathAddress{md.adapter_low, md.adapter_high,
                                     md.target_id});
  } else if (md.monitor_handle != 0) {
    for (const auto& m : monitors) {
      if (m.is_virtual && m.handle == md.monitor_handle) {
        matched = &m;
        break;
      }
    }
  }
  if (matched == nullptr || !matched->is_virtual || matched->handle == 0) {
    if (out_device_name != nullptr) {
      out_device_name->clear();
    }
    return 0;
  }
  md.monitor_handle = matched->handle;
  if (md.target_id == 0 && matched->target_id != 0) {
    md.adapter_low = matched->adapter_low;
    md.adapter_high = matched->adapter_high;
    md.target_id = matched->target_id;
  }
  md.device_name = matched->name;
  if (out_device_name != nullptr) {
    *out_device_name = matched->name;
  }
  return matched->handle;
}

bool VirtualDisplayManager::has_created_display(std::uint64_t link_id) const {
  return monitor_for_link(link_id) != 0;
}

bool VirtualDisplayManager::has_managed_display(std::uint64_t link_id) const {
  std::lock_guard lock(mutex_);
  return managed_.find(link_id) != managed_.end();
}

bool VirtualDisplayManager::is_cleanup_pending(std::uint64_t link_id) const {
  std::lock_guard lock(mutex_);
  const auto it = managed_.find(link_id);
  if (it == managed_.end()) {
    return false;
  }
  return it->second.cleanup_pending || it->second.monitor_handle == 0;
}

std::vector<std::uint64_t>
VirtualDisplayManager::verify_and_recover_after_resume(
    const std::vector<MonitorInfo>& monitors, std::string& log_out) {
  std::vector<std::uint64_t> dropped;
  std::lock_guard lock(mutex_);
  bool parsec_handle_reopened = false;
#ifdef _WIN32
  if (driver_hooks_ == nullptr && has_parsec_displays_locked()) {
    int ver = 0;
    if (!parsec_vdd_ioctl(static_cast<HANDLE>(parsec_handle_), kVddIoctlVersion,
                          nullptr, 0, &ver)) {
      close_parsec_handle_locked();
      HANDLE reopened = open_parsec_vdd_handle();
      if (reopened != INVALID_HANDLE_VALUE) {
        parsec_handle_ = reopened;
        log_out += "parsec_handle_reopened; ";
      } else {
        log_out += "parsec_handle_reopen_failed; ";
      }
      parsec_handle_reopened = true;
    }
  }
#endif
  for (auto it = managed_.begin(); it != managed_.end();) {
    const auto current = it++;
    const auto link_id = current->first;
    const ManagedDisplay& md = current->second;
    const MonitorInfo* matched = nullptr;
    if (md.target_id != 0) {
      matched = find_virtual_monitor_by_target(
          monitors, DisplayPathAddress{md.adapter_low, md.adapter_high,
                                       md.target_id});
    } else if (md.monitor_handle != 0) {
      for (const auto& m : monitors) {
        if (m.is_virtual && m.handle == md.monitor_handle) {
          matched = &m;
          break;
        }
      }
    }
    const bool still_valid =
        !md.cleanup_pending && matched != nullptr && matched->is_virtual &&
        matched->handle != 0 &&
        !(md.backend == VirtualDisplayBackend::ParsecVdd &&
          parsec_handle_reopened);
    if (still_valid) {
      md.monitor_handle = matched->handle;
      if (md.target_id == 0 && matched->target_id != 0) {
        md.adapter_low = matched->adapter_low;
        md.adapter_high = matched->adapter_high;
        md.target_id = matched->target_id;
      }
      md.device_name = matched->name;
      continue;
    }
    std::string cleanup_log;
    if (cleanup_display_locked(current, cleanup_log, false) ==
        VirtualDisplayDestroyResult::Removed) {
      dropped.push_back(link_id);
      log_out += "cleaned link=" + std::to_string(link_id) + "; ";
    } else {
      log_out += "resume cleanup failed; retained link=" +
                 std::to_string(link_id) + " " + cleanup_log + "; ";
    }
  }
  if (has_parsec_displays_locked()) {
    ensure_keepalive_started_locked();
  }
  return dropped;
}

std::optional<MonitorInfo> prepare_manual_capture_monitor(
    VirtualDisplayManager& vdd, const MonitorInfo& selected,
    bool& dpi_scale_applied, const AutoVirtualDisplayPrepareParams& params,
    const AutoVirtualDisplayPrepareCallbacks& cb) {
  if (!selected.is_virtual) {
    return selected;
  }
  if (!cb.enumerate_monitors) {
    return std::nullopt;
  }
  const DisplayPathAddress address{selected.adapter_low, selected.adapter_high,
                                   selected.target_id};
  auto refresh = [&]() -> std::optional<MonitorInfo> {
    const auto monitors = cb.enumerate_monitors();
    if (address.target_id != 0) {
      if (const auto* current = find_virtual_monitor_by_target(monitors, address)) {
        return *current;
      }
    } else {
      const MonitorInfo* unique_name_match = nullptr;
      bool ambiguous_name = false;
      for (const auto& monitor : monitors) {
        if (!monitor.is_virtual || monitor.name != selected.name) {
          continue;
        }
        if (monitor.handle == selected.handle) {
          return monitor;
        }
        if (unique_name_match != nullptr) {
          ambiguous_name = true;
        } else {
          unique_name_match = &monitor;
        }
      }
      if (!ambiguous_name && unique_name_match != nullptr) {
        return *unique_name_match;
      }
    }
    return std::nullopt;
  };

  auto current = refresh();
  if (!current.has_value()) {
    return std::nullopt;
  }
  if (should_apply_virtual_display_mode(
          true, false, current->width, current->height, params.width,
          params.height, current->refresh_hz, params.target_hz_int,
          0.0, params.target_hz)) {
    std::string log;
    if (cb.apply_mode) {
      (void)cb.apply_mode(current->handle, params.width, params.height,
                          params.target_hz_int, log);
    } else {
      (void)vdd.apply_display_mode(current->handle, params.width, params.height,
                                   params.target_hz_int, log);
    }
    if (cb.log && !log.empty()) {
      cb.log("切换虚拟屏模式" + log);
    }
    current = refresh();
    if (!current.has_value()) {
      return std::nullopt;
    }
  }
  if (!dpi_scale_applied) {
    std::string log;
    if (cb.apply_dpi) {
      dpi_scale_applied = cb.apply_dpi(current->handle, params.desired_scale,
                                      params.desired_scale_percent, log);
    } else if (params.desired_scale_percent > 0) {
      dpi_scale_applied = vdd.apply_dpi_scale_percent(
          current->handle, params.desired_scale_percent, log);
    } else if (params.desired_scale != DisplayScalePreset::Standard) {
      dpi_scale_applied =
          vdd.apply_dpi_scale_preset(current->handle, params.desired_scale, log);
    } else {
      dpi_scale_applied = true;
    }
    if (cb.log && !log.empty()) {
      cb.log("屏幕缩放: " + log);
    }
    current = refresh();
  }
  return current;
}

AutoVirtualDisplayPrepareResult prepare_auto_virtual_display_for_capture(
    VirtualDisplayManager& vdd, AutoVirtualDisplayChannelState& ch_state,
    const AutoVirtualDisplayPrepareParams& params,
    const AutoVirtualDisplayPrepareCallbacks& cb) {
  AutoVirtualDisplayPrepareResult out;
  auto emit = [&](const std::string& msg) {
    if (cb.log && !msg.empty()) {
      cb.log(msg);
    }
  };
  auto now_ns = []() -> std::uint64_t {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count());
  };
  auto format_target = [](const DisplayPathAddress& addr) {
    return std::to_string(addr.adapter_low) + ":" +
           std::to_string(addr.adapter_high) + "/" +
           std::to_string(addr.target_id);
  };

  if (!cb.enumerate_monitors) {
    out.failure_stage = "enumerate_unavailable";
    out.error_detail = "显示器枚举回调不可用";
    ch_state.monitor_handle = 0;
    return out;
  }

  // 1. Separate cleanup ownership from usable display state: any managed
  //    entry that is pending cleanup (or has handle == 0) must block both
  //    reusing an unrelated screen and re-issuing VDD ADD until cleaned up.
  const bool has_managed = vdd.has_managed_display(ch_state.link_id);
  const bool cleanup_pending = vdd.is_cleanup_pending(ch_state.link_id);
  const std::uintptr_t managed_handle = vdd.monitor_for_link(ch_state.link_id);
  if (cleanup_pending || (has_managed && managed_handle == 0)) {
    ch_state.owns_virtual_display = true;  // retain teardown cleanup duty
    ch_state.monitor_handle = 0;
    out.failure_stage = "cleanup_pending";
    out.failure_category = VirtualDisplayFailureCategory::TopologyConflict;
    out.failure_code = "cleanup_pending";
    out.error_detail =
        "该连接存在待清理的异常虚拟屏实例，已阻止借用其他屏幕或重复创建；"
        "请先完成旧实例清理后重试";
    out.user_error_message = out.error_detail;
    return out;
  }

  const bool reuse_managed_vdd = has_managed;
  ch_state.owns_virtual_display = has_managed;
  auto verified_target = vdd.capture_target_for_link(ch_state.link_id);
  if (!has_managed && !verified_target.has_value()) {
    ch_state.dpi_scale_applied = false;
    verified_target = vdd.reserve_existing_target(ch_state.link_id,
                                                  cb.enumerate_monitors());
  }

  if (!has_managed && !verified_target.has_value()) {
    std::string vdd_log;
    const std::uint64_t create_begin = now_ns();
    const std::uintptr_t created = vdd.create_display(
        ch_state.link_id, params.width, params.height, params.target_hz_int,
        vdd_log, ch_state.stable_device_scope);
    out.vdd_create_ns += now_ns() - create_begin;
    if (cb.on_vdd_mutated) {
      cb.on_vdd_mutated();
    }
    emit(vdd_log);
    if (created == 0) {
      // Keep teardown responsibility if driver rollback failed, but NEVER
      // treat a failed create as a usable display or fall back to unused screens.
      ch_state.owns_virtual_display = vdd.has_managed_display(ch_state.link_id);
      ch_state.monitor_handle = 0;
      out.failure_stage = "create_failed";
      const auto finfo = vdd.last_create_failure(ch_state.stable_device_scope);
      if (finfo.category != VirtualDisplayFailureCategory::None) {
        out.failure_category = finfo.category;
        out.failure_code = finfo.code;
        out.user_error_message = finfo.user_message;
      } else {
        out.failure_category =
            classify_virtual_display_failure(true, "create_failed", vdd_log);
        out.failure_code =
            virtual_display_failure_category_name(out.failure_category);
        out.user_error_message =
            format_virtual_display_user_error(out.failure_category, vdd_log);
      }
      if (!vdd_log.empty()) {
        if (!out.user_error_message.empty() &&
            vdd_log.find(out.user_error_message) == std::string::npos) {
          out.error_detail = out.user_error_message + "；" + vdd_log;
        } else {
          out.error_detail = vdd_log;
        }
      } else if (!out.user_error_message.empty()) {
        out.error_detail = out.user_error_message;
      } else {
        out.error_detail =
            "未能创建或暴露新的虚拟显示器，请点击「重试」，或切换到"
            "手动选择已有物理显示器。";
        out.user_error_message = out.error_detail;
      }
      return out;
    }
    out.newly_created = true;
    ch_state.owns_virtual_display = true;
    ch_state.dpi_scale_applied = false;
    verified_target = vdd.target_for_link(ch_state.link_id);
  }

  if (!verified_target.has_value() || verified_target->target_id == 0) {
    ch_state.monitor_handle = 0;
    out.failure_stage = "target_identity_missing";
    out.error_detail = "虚拟屏目标地址缺失，拒绝按名称或旧句柄回退绑定";
    out.failure_category = classify_virtual_display_failure(
        true, "resolve_target", "target_identity_missing");
    out.failure_code = "target_identity_missing";
    out.user_error_message =
        format_virtual_display_user_error(out.failure_category, out.error_detail);
    return out;
  }
  out.verified_target = *verified_target;
  ch_state.monitor_adapter_low = verified_target->adapter_low;
  ch_state.monitor_adapter_high = verified_target->adapter_high;
  ch_state.monitor_target_id = verified_target->target_id;


  // Strict target rebind with bounded retry for transient OS churn. Never
  // falls back to GDI name or stale HMONITOR, and never overwrites the
  // expected target address with another display's identity.
  auto resolve_strict_target =
      [&](const char* stage) -> std::optional<MonitorInfo> {
    const int max_attempts = std::max(1, params.max_rebind_attempts);
    for (int attempt = 0; attempt < max_attempts; ++attempt) {
      const auto mons = cb.enumerate_monitors();
      if (ch_state.owns_virtual_display &&
          vdd.has_managed_display(ch_state.link_id)) {
        (void)vdd.refresh_link_monitor(ch_state.link_id, mons);
      }
      if (const MonitorInfo* matched =
              find_virtual_monitor_by_target(mons, *verified_target);
          matched != nullptr) {
        return *matched;
      }
      if (attempt + 1 < max_attempts && params.rebind_retry_delay_ms > 0) {
        std::this_thread::sleep_for(
            std::chrono::milliseconds(params.rebind_retry_delay_ms));
      }
    }
    ch_state.monitor_handle = 0;
    out.failure_stage = stage;
    const std::string active_summary = summarize_current_active_display_paths();
    out.error_detail = "期望虚拟屏目标 " + format_target(*verified_target) +
                       " 在阶段 " + stage +
                       " 不可用或已消失，已拒绝回退到同名/同句柄的其他显示器" +
                       (active_summary.empty()
                            ? std::string{}
                            : ("（当前活动路径=" + active_summary + "）"));
    out.failure_category =
        classify_virtual_display_failure(true, stage, out.error_detail);
    out.failure_code = stage;
    out.user_error_message =
        format_virtual_display_user_error(out.failure_category, out.error_detail);
    return std::nullopt;
  };

  auto current = resolve_strict_target("initial_bind");
  if (!current.has_value()) {
    return out;
  }
  auto sync_verified_channel = [&](const MonitorInfo& m) {
    ch_state.monitor_handle = m.handle;
    ch_state.monitor_device_name = m.name;
    ch_state.monitor_display_id = m.display_id;
    ch_state.monitor_adapter_low = m.adapter_low;
    ch_state.monitor_adapter_high = m.adapter_high;
    ch_state.monitor_target_id = m.target_id;
  };
  sync_verified_channel(*current);

  auto adopt_migrated_target =
      [&](const std::optional<DisplayPathAddress>& updated,
          const char* stage) -> bool {
    if (!updated.has_value() || updated->target_id == 0 ||
        *updated == *verified_target) {
      return true;
    }
    if (!vdd.update_link_target(ch_state.link_id, *updated)) {
      ch_state.monitor_handle = 0;
      out.failure_stage = stage;
      out.error_detail = "迁移后的虚拟屏目标 " + format_target(*updated) +
                         " 已有其他连接归属或无法更新";
      out.failure_category = VirtualDisplayFailureCategory::TopologyConflict;
      out.failure_code = stage;
      out.user_error_message = format_virtual_display_user_error(
          out.failure_category, out.error_detail);
      return false;
    }
    verified_target = *updated;
    out.verified_target = *verified_target;
    ch_state.monitor_adapter_low = verified_target->adapter_low;
    ch_state.monitor_adapter_high = verified_target->adapter_high;
    ch_state.monitor_target_id = verified_target->target_id;
    return true;
  };

  if (!out.newly_created) {
    std::string topo_log;
    std::optional<DisplayPathAddress> updated_target;
    const auto topo_begin = now_ns();
    const auto outcome = vdd.ensure_extended_topology_checked(
        topo_log, false, verified_target, &updated_target);
    out.vdd_topology_ns += now_ns() - topo_begin;
    emit(topo_log);
    if (!is_topology_ensure_success(outcome)) {
      ch_state.monitor_handle = 0;
      out.failure_stage = "reuse_topology_verify";
      out.error_detail = !topo_log.empty() ? topo_log
                                          : "复用虚拟屏未通过独立扩展拓扑核验";
      out.failure_category = classify_virtual_display_failure(
          true, "reuse_topology_verify", topo_log);
      out.failure_code = "reuse_topology_verify";
      out.user_error_message = format_virtual_display_user_error(
          out.failure_category, out.error_detail);
      return out;
    }
    if (!adopt_migrated_target(updated_target, "reuse_topology_verify")) {
      return out;
    }
    current = resolve_strict_target("reuse_topology_rebind");
    if (!current.has_value()) {
      return out;
    }
    sync_verified_channel(*current);
  }

  if (should_apply_virtual_display_mode(
          true, out.newly_created, current->width, current->height,
          params.width, params.height, current->refresh_hz,
          params.target_hz_int, params.prev_hz, params.target_hz)) {
    std::string mode_log;
    const bool mode_ok =
        cb.apply_mode
            ? cb.apply_mode(current->handle, params.width, params.height,
                            params.target_hz_int, mode_log)
            : vdd.apply_display_mode(current->handle, params.width,
                                     params.height, params.target_hz_int,
                                     mode_log, verified_target);
    out.mode_applied = mode_ok;
    if (!mode_log.empty()) {
      emit("切换虚拟屏模式" + mode_log);
    }
    current = resolve_strict_target("post_mode_rebind");
    if (!current.has_value()) {
      return out;
    }

    // Driver updates can change the topology even when the mode request fails.
    std::string post_topo_log;
    std::optional<DisplayPathAddress> post_updated_target;
    const std::uint64_t post_topo_begin = now_ns();
    const TopologyEnsureOutcome post_topo_outcome =
        vdd.ensure_extended_topology_checked(post_topo_log, false,
                                             verified_target,
                                             &post_updated_target);
    out.vdd_topology_ns += now_ns() - post_topo_begin;
    emit(post_topo_log);
    if (!is_topology_ensure_success(post_topo_outcome)) {
      ch_state.monitor_handle = 0;
      out.failure_stage = "post_mode_topology";
      out.error_detail =
          "模式切换后虚拟屏目标 " + format_target(*verified_target) +
          " 未能确认保持独立扩展" +
          (!post_topo_log.empty() ? ("：" + post_topo_log) : "");
      out.failure_category = classify_virtual_display_failure(
          true, "post_mode_topology", post_topo_log);
      out.failure_code = "post_mode_topology";
      out.user_error_message = format_virtual_display_user_error(
          out.failure_category, out.error_detail);
      return out;
    }
    if (!adopt_migrated_target(post_updated_target, "post_mode_topology")) {
      return out;
    }
    current = resolve_strict_target("post_mode_topology_rebind");
    if (!current.has_value()) {
      return out;
    }
    sync_verified_channel(*current);
  }

  const bool need_dpi_scale =
      (!ch_state.dpi_scale_applied || out.newly_created);
  if (need_dpi_scale) {
    std::string scale_log;
    bool applied = false;
    if (cb.apply_dpi) {
      applied = cb.apply_dpi(current->handle, params.desired_scale,
                             params.desired_scale_percent, scale_log);
    } else if (params.desired_scale_percent > 0) {
      applied = vdd.apply_dpi_scale_percent(
          current->handle, params.desired_scale_percent, scale_log);
    } else if (params.desired_scale != DisplayScalePreset::Standard) {
      applied = vdd.apply_dpi_scale_preset(current->handle,
                                           params.desired_scale, scale_log);
    } else {
      applied = true;
    }
    if (applied) {
      ch_state.dpi_scale_applied = true;
      if (params.desired_scale_percent > 0 ||
          params.desired_scale != DisplayScalePreset::Standard) {
        out.dpi_applied = true;
      }
    }
    if (!scale_log.empty()) {
      emit("屏幕缩放: " + scale_log);
    }
  }

  const bool skip_rearrange =
      (reuse_managed_vdd && !params.entering_extended_mode &&
       !out.mode_applied && !out.dpi_applied);
  out.reused_existing_unchanged = skip_rearrange;
  if (!skip_rearrange && cb.rearrange_monitors) {
    cb.rearrange_monitors(*verified_target, *current);
  }

  // Final strict verification right before touch binding and capture start:
  // guarantees stale handles or disappeared targets after rearrange/DPI never
  // reach capture->start() or bind touch to a wrong monitor.
  current = resolve_strict_target("post_rearrange_verify");
  if (!current.has_value()) {
    return out;
  }
  sync_verified_channel(*current);
  if (cb.bind_touch_target) {
    cb.bind_touch_target(*current);
  }
  out.resolved_monitor = *current;
  out.ready = true;
  return out;
}

void VirtualDisplayManager::ensure_keepalive_started_locked() {
  if (!has_parsec_displays_locked()) {
    return;
  }
  if (keepalive_thread_.joinable()) {
    if (!keepalive_stop_.load(std::memory_order_acquire)) {
      return;
    }
    std::thread exiting = std::move(keepalive_thread_);
    keepalive_generation_.fetch_add(1, std::memory_order_release);
    {
      mutex_.unlock();
      struct RelockGuard {
        std::mutex& m;
        ~RelockGuard() { m.lock(); }
      } relock{mutex_};
      exiting.join();
    }
    if (keepalive_thread_.joinable() || !has_parsec_displays_locked()) {
      return;
    }
  }
  keepalive_stop_.store(false, std::memory_order_release);
  const std::uint64_t gen =
      keepalive_generation_.fetch_add(1, std::memory_order_acq_rel) + 1;
  keepalive_thread_ = std::thread([this, gen] { keepalive_loop(gen); });
}

void VirtualDisplayManager::stop_keepalive() {
  std::thread to_join;
  {
    std::lock_guard lock(mutex_);
    keepalive_stop_.store(true, std::memory_order_release);
    keepalive_generation_.fetch_add(1, std::memory_order_release);
    if (keepalive_thread_.joinable()) {
      to_join = std::move(keepalive_thread_);
    }
  }
  if (to_join.joinable()) {
    to_join.join();
  }
}

void VirtualDisplayManager::keepalive_loop(std::uint64_t generation) {
  while (!keepalive_stop_.load(std::memory_order_acquire) &&
         keepalive_generation_.load(std::memory_order_acquire) == generation) {
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    if (keepalive_stop_.load(std::memory_order_acquire) ||
        keepalive_generation_.load(std::memory_order_acquire) != generation) {
      break;
    }
    std::lock_guard lock(mutex_);
    if (keepalive_stop_.load(std::memory_order_acquire) ||
        keepalive_generation_.load(std::memory_order_acquire) != generation) {
      break;
    }
    std::uint32_t ignored_error = 0;
    (void)update_parsec_locked(ignored_error);
  }
}

}  // namespace deskmate::windows
