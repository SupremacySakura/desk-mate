#include "capture_encoder_internal.hpp"
#include "deskmate/windows/display_path_planner.hpp"
#include "deskmate/windows/virtual_display.hpp"

#include <algorithm>
#include <cstdio>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace deskmate::windows {

namespace {

std::string format_placement_target(const MonitorPlacementItemResult& item) {
  std::string target = item.device_name;
  if (target.empty()) {
    char buf[48]{};
    std::snprintf(buf, sizeof(buf), "handle=0x%llx",
                  static_cast<unsigned long long>(item.handle));
    target = buf;
  }
  char coord[64]{};
  std::snprintf(coord, sizeof(coord), "(%d,%d)", item.left, item.top);
  return target + " target=" + coord;
}

}  // namespace

std::vector<MonitorPlacement> normalize_monitor_placements_primary_origin(
    std::vector<MonitorPlacement> placements) {
  const MonitorPlacement* primary = nullptr;
  for (const auto& p : placements) {
    if (p.primary) {
      primary = &p;
      break;
    }
  }
  if (primary == nullptr || (primary->left == 0 && primary->top == 0)) {
    return placements;
  }
  const int dx = primary->left;
  const int dy = primary->top;
  for (auto& p : placements) {
    p.left -= dx;
    p.top -= dy;
  }
  return placements;
}

MonitorLayoutApplyResult summarize_monitor_layout_apply(
    const std::vector<MonitorPlacementItemResult>& item_results,
    bool global_apply_attempted, std::int32_t global_apply_code) {
  MonitorLayoutApplyResult result;
  result.global_apply_attempted = global_apply_attempted;
  result.global_apply_code = global_apply_code;

  for (const auto& item : item_results) {
    switch (item.status) {
      case MonitorPlacementStageStatus::Unchanged:
        ++result.unchanged_count;
        break;
      case MonitorPlacementStageStatus::Staged:
        ++result.staged_count;
        break;
      case MonitorPlacementStageStatus::ResolveFailed:
        ++result.failed_count;
        result.errors.push_back(format_placement_target(item) +
                                " reason=resolve_failed");
        break;
      case MonitorPlacementStageStatus::QuerySettingsFailed:
        ++result.failed_count;
        result.errors.push_back(format_placement_target(item) +
                                " reason=enum_settings_failed code=" +
                                std::to_string(item.win32_code));
        break;
      case MonitorPlacementStageStatus::StageFailed:
        ++result.failed_count;
        result.errors.push_back(format_placement_target(item) +
                                " reason=stage_failed code=" +
                                std::to_string(item.win32_code));
        break;
    }
  }

  bool global_ok = true;
  if (result.staged_count == 0) {
    if (global_apply_attempted && global_apply_code != 0) {
      global_ok = false;
      result.errors.push_back("global_apply_failed code=" +
                              std::to_string(global_apply_code));
    }
  } else {
    if (!global_apply_attempted) {
      global_ok = false;
      result.errors.push_back("global_apply_skipped");
    } else if (global_apply_code != 0) {
      global_ok = false;
      result.errors.push_back("global_apply_failed code=" +
                              std::to_string(global_apply_code));
    }
  }

  result.ok = (result.failed_count == 0) && global_ok;
  if (!result.errors.empty()) {
    result.summary = "staged=" + std::to_string(result.staged_count) +
                     " unchanged=" + std::to_string(result.unchanged_count) +
                     " failed=" + std::to_string(result.failed_count);
    for (const auto& err : result.errors) {
      result.summary += "; " + err;
    }
  }
  return result;
}

}  // namespace deskmate::windows

#ifdef _WIN32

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

  std::vector<MonitorPlacement> ccd_placements;
  ccd_placements.reserve(monitors.size());
  std::unordered_map<std::uintptr_t, std::pair<int, int>> overrides;
  for (const auto& item : placements) {
    overrides[item.info->handle] = {item.x, item.y};
  }
  for (const auto& m : monitors) {
    MonitorPlacement mp;
    mp.handle = m.handle;
    mp.device_name = m.name;
    mp.primary = m.primary;
    if (auto it = overrides.find(m.handle); it != overrides.end()) {
      mp.left = it->second.first;
      mp.top = it->second.second;
    } else {
      mp.left = m.left;
      mp.top = m.top;
    }
    if (m.is_virtual && m.target_id != 0) {
      mp.strict_virtual_target =
          DisplayPathAddress{m.adapter_low, m.adapter_high, m.target_id};
    }
    ccd_placements.push_back(std::move(mp));
  }
  return apply_monitor_layout(ccd_placements, nullptr);
}

namespace {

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

std::string query_source_gdi_name(const DISPLAYCONFIG_PATH_INFO& path) {
  DISPLAYCONFIG_SOURCE_DEVICE_NAME src_name{};
  src_name.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
  src_name.header.size = sizeof(src_name);
  src_name.header.adapterId = path.sourceInfo.adapterId;
  src_name.header.id = path.sourceInfo.id;
  if (DisplayConfigGetDeviceInfo(&src_name.header) != ERROR_SUCCESS ||
      src_name.viewGdiDeviceName[0] == L'\0') {
    return {};
  }
  return capture_detail::wide_to_utf8(src_name.viewGdiDeviceName);
}

bool ccd_path_is_virtual(const DISPLAYCONFIG_PATH_INFO& path,
                         const std::string& gdi_name) {
  DISPLAYCONFIG_TARGET_DEVICE_NAME target_name{};
  target_name.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME;
  target_name.header.size = sizeof(target_name);
  target_name.header.adapterId = path.targetInfo.adapterId;
  target_name.header.id = path.targetInfo.id;
  if (DisplayConfigGetDeviceInfo(&target_name.header) == ERROR_SUCCESS) {
    if (is_virtual_display_adapter_name(capture_detail::wide_to_utf8(
            target_name.monitorFriendlyDeviceName)) ||
        is_virtual_display_adapter_name(
            capture_detail::wide_to_utf8(target_name.monitorDevicePath))) {
      return true;
    }
  }
  DISPLAYCONFIG_ADAPTER_NAME adapter_name{};
  adapter_name.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_ADAPTER_NAME;
  adapter_name.header.size = sizeof(adapter_name);
  adapter_name.header.adapterId = path.targetInfo.adapterId;
  if (DisplayConfigGetDeviceInfo(&adapter_name.header) == ERROR_SUCCESS &&
      is_virtual_display_adapter_name(
          capture_detail::wide_to_utf8(adapter_name.adapterDevicePath))) {
    return true;
  }
  if (!gdi_name.empty()) {
    const std::wstring wname = capture_detail::utf8_to_wide(gdi_name);
    DISPLAY_DEVICEW dd{};
    dd.cb = sizeof(dd);
    if (EnumDisplayDevicesW(nullptr, 0, &dd, 0)) {
      for (DWORD idx = 0; EnumDisplayDevicesW(nullptr, idx, &dd, 0); ++idx) {
        if (_wcsicmp(dd.DeviceName, wname.c_str()) == 0) {
          if (is_virtual_display_adapter_name(
                  capture_detail::wide_to_utf8(dd.DeviceString)) ||
              is_virtual_display_adapter_name(
                  capture_detail::wide_to_utf8(dd.DeviceID))) {
            return true;
          }
          break;
        }
        ZeroMemory(&dd, sizeof(dd));
        dd.cb = sizeof(dd);
      }
    }
  }
  return false;
}

std::vector<DisplayPathState> to_layout_path_states(
    const std::vector<DISPLAYCONFIG_PATH_INFO>& paths,
    const std::vector<DISPLAYCONFIG_MODE_INFO>& modes) {
  std::vector<DisplayPathState> out;
  out.reserve(paths.size());
  for (const auto& path : paths) {
    DisplayPathState state;
    state.address.adapter_low = path.targetInfo.adapterId.LowPart;
    state.address.adapter_high = path.targetInfo.adapterId.HighPart;
    state.address.target_id = path.targetInfo.id;
    state.source_adapter_low = path.sourceInfo.adapterId.LowPart;
    state.source_adapter_high = path.sourceInfo.adapterId.HighPart;
    state.source_id = path.sourceInfo.id;
    state.active = (path.flags & DISPLAYCONFIG_PATH_ACTIVE) != 0;
    state.target_available = path.targetInfo.targetAvailable != 0;
    state.kind = ccd_path_is_virtual(path, query_source_gdi_name(path))
                     ? DisplayPathKind::Virtual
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
    }
    out.push_back(state);
  }
  return out;
}

bool apply_monitor_layout_ccd(const std::vector<MonitorPlacement>& placements,
                              MonitorLayoutApplyResult* out_result) {
  static_assert(kSdcValidate == SDC_VALIDATE);
  static_assert(kSdcApply == SDC_APPLY);
  static_assert(kSdcSaveToDatabase == SDC_SAVE_TO_DATABASE);
  static_assert(kSdcAllowChanges == SDC_ALLOW_CHANGES);
  static_assert(kSdcUseSuppliedDisplayConfig ==
                SDC_USE_SUPPLIED_DISPLAY_CONFIG);

  if (placements.empty()) {
    const auto summary = summarize_monitor_layout_apply({}, false, 0);
    if (out_result != nullptr) {
      *out_result = summary;
    }
    return summary.ok;
  }

  const auto normalized =
      normalize_monitor_placements_primary_origin(placements);
  std::vector<DISPLAYCONFIG_PATH_INFO> paths;
  std::vector<DISPLAYCONFIG_MODE_INFO> modes;
  LONG query_rc = ERROR_SUCCESS;
  if (!query_active_display_config(paths, modes, query_rc) || paths.empty()) {
    MonitorLayoutApplyResult result;
    result.ok = false;
    result.failed_count = normalized.size();
    result.summary = "ccd_query_failed code=" + std::to_string(query_rc);
    result.errors.push_back(result.summary);
    if (out_result != nullptr) {
      *out_result = result;
    }
    return false;
  }

  const auto before_states = to_layout_path_states(paths, modes);
  const auto before_snapshot = build_display_path_snapshot(before_states);

  std::vector<CcdLayoutPathEntry> entries;
  entries.reserve(paths.size());
  for (std::size_t i = 0; i < paths.size(); ++i) {
    const auto& p = paths[i];
    CcdLayoutPathEntry e;
    e.target = DisplayPathAddress{p.targetInfo.adapterId.LowPart,
                                  p.targetInfo.adapterId.HighPart,
                                  p.targetInfo.id};
    e.source = CcdSourceIdentity{p.sourceInfo.adapterId.LowPart,
                                 p.sourceInfo.adapterId.HighPart,
                                 p.sourceInfo.id};
    e.source_device_name = query_source_gdi_name(p);
    e.active = (p.flags & DISPLAYCONFIG_PATH_ACTIVE) != 0;
    e.kind = before_states[i].kind;
    e.source_mode_index = p.sourceInfo.modeInfoIdx;
    if (before_states[i].source_mode.valid) {
      e.has_source_mode = true;
      e.pos_x = before_states[i].source_mode.pos_x;
      e.pos_y = before_states[i].source_mode.pos_y;
      e.width = before_states[i].source_mode.width;
      e.height = before_states[i].source_mode.height;
    }
    entries.push_back(std::move(e));
  }

  const auto monitors = enumerate_monitors();
  std::vector<CcdLayoutRequest> requests;
  requests.reserve(normalized.size());
  std::vector<DisplayPathAddress> strict_targets;
  for (const auto& p : normalized) {
    CcdLayoutRequest req;
    req.handle = p.handle;
    req.left = p.left;
    req.top = p.top;
    req.primary = p.primary;
    req.device_name = p.device_name;
    if (p.strict_virtual_target.has_value()) {
      req.has_strict_virtual_target = true;
      req.strict_virtual_target = *p.strict_virtual_target;
      strict_targets.push_back(*p.strict_virtual_target);
    } else if (req.device_name.empty() && p.handle != 0) {
      MONITORINFOEXW mi{};
      mi.cbSize = sizeof(mi);
      if (GetMonitorInfoW(reinterpret_cast<HMONITOR>(p.handle), &mi)) {
        req.device_name = capture_detail::wide_to_utf8(mi.szDevice);
      } else {
        for (const auto& m : monitors) {
          if (m.handle == p.handle && !m.name.empty()) {
            req.device_name = m.name;
            break;
          }
        }
      }
    }
    requests.push_back(std::move(req));
  }

  const auto plan = plan_ccd_monitor_layout(entries, requests);
  std::vector<MonitorPlacementItemResult> item_results;
  item_results.reserve(plan.item_results.size());
  for (const auto& ir : plan.item_results) {
    MonitorPlacementStageStatus status = MonitorPlacementStageStatus::Unchanged;
    switch (ir.status) {
      case CcdLayoutItemStatus::Unchanged:
        status = MonitorPlacementStageStatus::Unchanged;
        break;
      case CcdLayoutItemStatus::Staged:
        status = MonitorPlacementStageStatus::Staged;
        break;
      case CcdLayoutItemStatus::ResolveFailed:
        status = MonitorPlacementStageStatus::ResolveFailed;
        break;
      case CcdLayoutItemStatus::ModeMissing:
        status = MonitorPlacementStageStatus::QuerySettingsFailed;
        break;
      case CcdLayoutItemStatus::Conflict:
        status = MonitorPlacementStageStatus::StageFailed;
        break;
    }
    item_results.push_back(MonitorPlacementItemResult{
        ir.device_name, ir.handle, ir.left, ir.top, status, 0});
  }

  if (!plan.ok || !plan.changed) {
    const auto summary = summarize_monitor_layout_apply(item_results, false, 0);
    if (out_result != nullptr) {
      *out_result = summary;
    }
    return summary.ok;
  }

  for (const auto& upd : plan.source_updates) {
    if (upd.source_mode_index < modes.size() &&
        modes[upd.source_mode_index].infoType ==
            DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE) {
      modes[upd.source_mode_index].sourceMode.position.x = upd.pos_x;
      modes[upd.source_mode_index].sourceMode.position.y = upd.pos_y;
    }
  }

  DisplayConfigApi api;
  api.set_display_config = [&](std::uint32_t flags) -> std::int32_t {
    return static_cast<std::int32_t>(SetDisplayConfig(
        static_cast<UINT32>(paths.size()), paths.data(),
        static_cast<UINT32>(modes.size()), modes.empty() ? nullptr : modes.data(),
        flags));
  };
  const auto tx = run_display_config_transaction(api, true);
  MonitorLayoutApplyResult summary = summarize_monitor_layout_apply(
      item_results, tx.ok || tx.stage == "apply",
      static_cast<std::int32_t>(tx.win32_error));
  if (!tx.ok) {
    summary.ok = false;
    summary.errors.push_back("ccd_" + tx.stage + "_failed code=" +
                             std::to_string(tx.win32_error));
    summary.summary = "ccd_" + tx.stage + "_failed code=" +
                      std::to_string(tx.win32_error);
    if (out_result != nullptr) {
      *out_result = summary;
    }
    return false;
  }

  // Post-apply check: confirm strict virtual targets stay independently active
  // and physical active set / primary remain unchanged; log warnings without
  // rolling back a user-driven layout change.
  std::vector<DISPLAYCONFIG_PATH_INFO> after_paths;
  std::vector<DISPLAYCONFIG_MODE_INFO> after_modes;
  LONG after_rc = ERROR_SUCCESS;
  std::vector<std::string> warnings;
  if (!query_active_display_config(after_paths, after_modes, after_rc) ||
      after_paths.empty()) {
    warnings.push_back("post_layout_query_failed code=" +
                       std::to_string(after_rc));
  } else {
    const auto after_states = to_layout_path_states(after_paths, after_modes);
    for (const auto& vt : strict_targets) {
      const auto verify =
          verify_extended_topology_result(before_snapshot, after_states, vt);
      if (!verify.ok &&
          verify.reason.rfind("physical_position_changed:", 0) != 0) {
        warnings.push_back("post_layout_verify_warn target=" +
                           std::to_string(vt.target_id) +
                           " reason=" + verify.reason);
      }
    }
  }
  if (!warnings.empty()) {
    for (const auto& w : warnings) {
      if (!summary.summary.empty()) {
        summary.summary += "; ";
      }
      summary.summary += w;
    }
  }
  if (out_result != nullptr) {
    *out_result = summary;
  }
  return summary.ok;
}

}  // namespace

bool apply_monitor_layout(const std::vector<MonitorPlacement>& placements,
                          MonitorLayoutApplyResult* out_result) {
  return apply_monitor_layout_ccd(placements, out_result);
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

bool apply_monitor_layout(const std::vector<MonitorPlacement>& placements,
                          MonitorLayoutApplyResult* out_result) {
  if (placements.empty()) {
    const auto summary = summarize_monitor_layout_apply({}, false, 0);
    if (out_result != nullptr) {
      *out_result = summary;
    }
    return summary.ok;
  }
  const auto normalized =
      normalize_monitor_placements_primary_origin(placements);
  std::vector<MonitorPlacementItemResult> item_results;
  item_results.reserve(normalized.size());
  for (const auto& p : normalized) {
    item_results.push_back(MonitorPlacementItemResult{
        p.device_name, p.handle, p.left, p.top,
        MonitorPlacementStageStatus::ResolveFailed, 0});
  }
  const auto summary = summarize_monitor_layout_apply(item_results, false, 0);
  if (out_result != nullptr) {
    *out_result = summary;
  }
  return summary.ok;
}

}  // namespace deskmate::windows

#endif
