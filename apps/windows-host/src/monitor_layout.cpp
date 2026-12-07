#include "capture_encoder_internal.hpp"
#include "deskmate/windows/virtual_display.hpp"

#ifdef _WIN32

#include <algorithm>
#include <cstdio>

namespace deskmate::windows {

std::vector<MonitorInfo> enumerate_monitors() {
  std::vector<MonitorInfo> monitors;
  EnumDisplayMonitors(
      nullptr, nullptr,
      [](HMONITOR monitor, HDC, LPRECT, LPARAM context) -> BOOL {
        auto* out = reinterpret_cast<std::vector<MonitorInfo>*>(context);
        MONITORINFOEXW info{};
        info.cbSize = sizeof(info);
        if (GetMonitorInfoW(monitor, &info)) {
          MonitorInfo entry;
          entry.handle = reinterpret_cast<std::uintptr_t>(monitor);
          entry.name = capture_detail::wide_to_utf8(info.szDevice);
          entry.display_id = capture_detail::stable_display_id(
              entry.name, static_cast<std::uint32_t>(out->size() + 1));

          std::string adapter_name;
          std::string adapter_id;
          DISPLAY_DEVICEW adapter_dd{};
          adapter_dd.cb = sizeof(adapter_dd);
          for (DWORD dev_idx = 0;
               EnumDisplayDevicesW(nullptr, dev_idx, &adapter_dd, 0);
               ++dev_idx) {
            if (_wcsicmp(adapter_dd.DeviceName, info.szDevice) == 0) {
              adapter_name = capture_detail::wide_to_utf8(adapter_dd.DeviceString);
              adapter_id = capture_detail::wide_to_utf8(adapter_dd.DeviceID);
              break;
            }
            ZeroMemory(&adapter_dd, sizeof(adapter_dd));
            adapter_dd.cb = sizeof(adapter_dd);
          }

          std::string monitor_name;
          std::string monitor_id;
          DISPLAY_DEVICEW mon_dd{};
          mon_dd.cb = sizeof(mon_dd);
          if (EnumDisplayDevicesW(info.szDevice, 0, &mon_dd, 0)) {
            monitor_name = capture_detail::wide_to_utf8(mon_dd.DeviceString);
            monitor_id = capture_detail::wide_to_utf8(mon_dd.DeviceID);
          }

          entry.is_virtual = is_virtual_display_adapter_name(adapter_name) ||
                             is_virtual_display_adapter_name(adapter_id) ||
                             is_virtual_display_adapter_name(monitor_name) ||
                             is_virtual_display_adapter_name(monitor_id);
          if (entry.is_virtual && !adapter_name.empty()) {
            entry.friendly_name = adapter_name;
          } else if (!monitor_name.empty()) {
            entry.friendly_name = monitor_name;
          } else if (!adapter_name.empty()) {
            entry.friendly_name = adapter_name;
          } else {
            entry.friendly_name = entry.name;
          }

          entry.left = info.rcMonitor.left;
          entry.top = info.rcMonitor.top;
          entry.width = info.rcMonitor.right - info.rcMonitor.left;
          entry.height = info.rcMonitor.bottom - info.rcMonitor.top;
          DEVMODEW mode{};
          mode.dmSize = sizeof(mode);
          if (EnumDisplaySettingsW(info.szDevice, ENUM_CURRENT_SETTINGS,
                                   &mode) != 0 &&
              mode.dmDisplayFrequency > 1) {
            entry.refresh_hz = static_cast<int>(mode.dmDisplayFrequency);
          } else {
            entry.refresh_hz = 60;
          }
          entry.primary = (info.dwFlags & MONITORINFOF_PRIMARY) != 0;
          out->push_back(std::move(entry));
        }
        return TRUE;
      },
      reinterpret_cast<LPARAM>(&monitors));
  // Attach the stable DisplayConfig (adapterId, targetId) identity so callers
  // can re-resolve a monitor after HMONITOR / \\.\DISPLAYn churn.
  annotate_monitors_with_display_config(monitors);
  return monitors;
}

std::vector<std::string> list_monitors() {
  std::vector<std::string> monitors;
  std::size_t index = 0;
  for (const auto& monitor : enumerate_monitors()) {
    char line[512]{};
    std::snprintf(line, sizeof(line), "%zu|%s|%dx%d@%d%s", index++,
                  monitor.name.c_str(), monitor.width, monitor.height,
                  monitor.refresh_hz, monitor.primary ? "|primary" : "");
    monitors.emplace_back(line);
  }
  return monitors;
}

bool arrange_extended_monitors(
    const std::vector<std::pair<std::uintptr_t, int>>& monitor_positions) {
  if (monitor_positions.empty()) {
    return false;
  }
  const auto monitors = enumerate_monitors();
  const MonitorInfo* primary = nullptr;
  for (const auto& m : monitors) {
    if (m.primary) {
      primary = &m;
      break;
    }
  }
  if (primary == nullptr && !monitors.empty()) {
    primary = &monitors.front();
  }
  if (primary == nullptr) {
    return false;
  }

  auto find_monitor = [&](std::uintptr_t handle) -> const MonitorInfo* {
    for (const auto& m : monitors) {
      if (m.handle == handle && !m.primary) {
        return &m;
      }
    }
    return nullptr;
  };

  struct Placement {
    const MonitorInfo* info;
    int x;
    int y;
  };
  std::vector<Placement> placements;

  std::vector<const MonitorInfo*> right_list, left_list, top_list, bottom_list;
  for (const auto& [handle, pos] : monitor_positions) {
    const auto* info = find_monitor(handle);
    if (info == nullptr) {
      continue;
    }
    switch (pos) {
      case 0:
        right_list.push_back(info);
        break;
      case 1:
        left_list.push_back(info);
        break;
      case 2:
        top_list.push_back(info);
        break;
      case 3:
        bottom_list.push_back(info);
        break;
      default:
        right_list.push_back(info);
        break;
    }
  }

  // Compute the bounding box of all fixed monitors not managed by this
  // arrangement (primary + any existing physical secondary monitors) so new
  // virtual displays are placed outside them without overlapping.
  int fixed_left = primary->left;
  int fixed_top = primary->top;
  int fixed_right = primary->left + primary->width;
  int fixed_bottom = primary->top + primary->height;
  for (const auto& m : monitors) {
    bool managed = false;
    for (const auto& [handle, pos] : monitor_positions) {
      (void)pos;
      if (m.handle == handle && !m.primary) {
        managed = true;
        break;
      }
    }
    if (!managed) {
      fixed_left = std::min(fixed_left, m.left);
      fixed_top = std::min(fixed_top, m.top);
      fixed_right = std::max(fixed_right, m.left + m.width);
      fixed_bottom = std::max(fixed_bottom, m.top + m.height);
    }
  }

  const int p_top = primary->top;
  const int p_mid_x = fixed_left + (fixed_right - fixed_left) / 2;

  int cursor_x = fixed_right;
  for (const auto* info : right_list) {
    const int y = p_top + (primary->height - info->height) / 2;
    placements.push_back({info, cursor_x, y});
    cursor_x += info->width;
  }

  int left_edge = fixed_left;
  for (const auto* info : left_list) {
    const int x = left_edge - info->width;
    const int y = p_top + (primary->height - info->height) / 2;
    placements.push_back({info, x, y});
    left_edge = x;
  }

  if (!top_list.empty()) {
    int total_w = 0;
    for (const auto* info : top_list) {
      total_w += info->width;
    }
    int x = p_mid_x - total_w / 2;
    int top_edge = fixed_top;
    for (const auto* info : top_list) {
      placements.push_back({info, x, top_edge - info->height});
      x += info->width;
    }
  }

  if (!bottom_list.empty()) {
    int total_w = 0;
    for (const auto* info : bottom_list) {
      total_w += info->width;
    }
    int x = p_mid_x - total_w / 2;
    for (const auto* info : bottom_list) {
      placements.push_back({info, x, fixed_bottom});
      x += info->width;
    }
  }

  if (placements.empty()) {
    return false;
  }

  bool any_changed = false;
  for (const auto& item : placements) {
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(reinterpret_cast<HMONITOR>(item.info->handle), &mi)) {
      continue;
    }
    DEVMODEW dm{};
    dm.dmSize = sizeof(dm);
    if (!EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm)) {
      continue;
    }
    if (dm.dmPosition.x == item.x && dm.dmPosition.y == item.y) {
      continue;
    }
    dm.dmFields = DM_POSITION;
    dm.dmPosition.x = item.x;
    dm.dmPosition.y = item.y;
    const LONG res = ChangeDisplaySettingsExW(
        mi.szDevice, &dm, nullptr, CDS_UPDATEREGISTRY | CDS_NORESET, nullptr);
    if (res == DISP_CHANGE_SUCCESSFUL) {
      any_changed = true;
    }
  }
  if (!any_changed) {
    return true;
  }
  return ChangeDisplaySettingsExW(nullptr, nullptr, nullptr, 0, nullptr) ==
         DISP_CHANGE_SUCCESSFUL;
}

bool apply_monitor_layout(const std::vector<MonitorPlacement>& placements) {
  if (placements.empty()) {
    return false;
  }
  const auto monitors = enumerate_monitors();
  bool any_changed = false;
  for (const auto& p : placements) {
    std::wstring dev_name_w;
    if (!p.device_name.empty()) {
      dev_name_w = capture_detail::utf8_to_wide(p.device_name);
    } else if (p.handle != 0) {
      MONITORINFOEXW mi{};
      mi.cbSize = sizeof(mi);
      if (GetMonitorInfoW(reinterpret_cast<HMONITOR>(p.handle), &mi)) {
        dev_name_w = mi.szDevice;
      }
    }
    if (dev_name_w.empty()) {
      for (const auto& m : monitors) {
        if (m.handle == p.handle && !m.name.empty()) {
          dev_name_w = capture_detail::utf8_to_wide(m.name);
          break;
        }
      }
    }
    if (dev_name_w.empty()) {
      continue;
    }
    DEVMODEW dm{};
    dm.dmSize = sizeof(dm);
    if (!EnumDisplaySettingsW(dev_name_w.c_str(), ENUM_CURRENT_SETTINGS, &dm)) {
      continue;
    }
    if (dm.dmPosition.x == p.left && dm.dmPosition.y == p.top) {
      continue;
    }
    dm.dmFields = DM_POSITION;
    dm.dmPosition.x = p.left;
    dm.dmPosition.y = p.top;
    const LONG res = ChangeDisplaySettingsExW(
        dev_name_w.c_str(), &dm, nullptr, CDS_UPDATEREGISTRY | CDS_NORESET,
        nullptr);
    if (res == DISP_CHANGE_SUCCESSFUL) {
      any_changed = true;
    }
  }
  if (!any_changed) {
    return true;
  }
  return ChangeDisplaySettingsExW(nullptr, nullptr, nullptr, 0, nullptr) ==
         DISP_CHANGE_SUCCESSFUL;
}

}  // namespace deskmate::windows

#else

namespace deskmate::windows {

std::vector<MonitorInfo> enumerate_monitors() { return {}; }

std::vector<std::string> list_monitors() { return {}; }

bool arrange_extended_monitors(
    const std::vector<std::pair<std::uintptr_t, int>>&) {
  return false;
}

bool apply_monitor_layout(const std::vector<MonitorPlacement>&) {
  return false;
}

}  // namespace deskmate::windows

#endif
