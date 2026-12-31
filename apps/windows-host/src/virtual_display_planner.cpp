#include "deskmate/windows/virtual_display.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

namespace deskmate::windows {
namespace {

std::string to_lower_ascii(std::string s) {
  for (char& ch : s) {
    ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
  }
  return s;
}

std::string_view trim_ascii_view(std::string_view s) noexcept {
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

bool contains_ci(std::string_view haystack, std::string_view needle) {
  if (needle.empty()) {
    return true;
  }
  return to_lower_ascii(std::string(haystack))
             .find(to_lower_ascii(std::string(needle))) != std::string::npos;
}

constexpr int kWindowsDpiScaleValues[] = {
    100, 125, 150, 175, 200, 225, 250, 300, 350, 400, 450, 500};
constexpr int kWindowsDpiScaleCount =
    static_cast<int>(sizeof(kWindowsDpiScaleValues) /
                     sizeof(kWindowsDpiScaleValues[0]));

}  // namespace

std::uint16_t parsec_vdd_index_wire(std::uint16_t index) noexcept {
  return static_cast<std::uint16_t>(((index & 0x00FFU) << 8U) |
                                    ((index >> 8U) & 0x00FFU));
}

std::string virtual_display_create_failure_text(bool driver_installed) {
  if (!driver_installed) {
    return "未检测到 Parsec VDD 或 MttVDD 虚拟屏驱动。请安装驱动后点击"
           "「重试」，或切换到手动选择已有物理显示器。";
  }
  return "虚拟屏驱动已安装，但显示路径激活或新显示器暴露失败（未获得新的"
         "扩展 HMONITOR）。创建失败的虚拟屏实例将按回滚结果处理，请点击「重试」，"
         "或切换到手动选择已有物理显示器。";
}

const char* virtual_display_failure_category_name(
    VirtualDisplayFailureCategory category) noexcept {
  switch (category) {
    case VirtualDisplayFailureCategory::None:
      return "none";
    case VirtualDisplayFailureCategory::DriverMissing:
      return "driver_missing";
    case VirtualDisplayFailureCategory::TopologyConflict:
      return "topology_conflict";
    case VirtualDisplayFailureCategory::ResolutionConflict:
      return "resolution_conflict";
    case VirtualDisplayFailureCategory::CaptureFailure:
      return "capture_failure";
    case VirtualDisplayFailureCategory::DriverOperationFailed:
      return "driver_operation_failed";
  }
  return "driver_operation_failed";
}

VirtualDisplayFailureCategory classify_virtual_display_failure(
    bool driver_installed, std::string_view stage,
    std::string_view reason) noexcept {
  try {
    if (!driver_installed || contains_ci(reason, "driver_missing")) {
      return VirtualDisplayFailureCategory::DriverMissing;
    }
    if (contains_ci(reason, "physical_mode_changed") ||
        contains_ci(reason, "recovery_apply_failed") ||
        contains_ci(reason, "shared_source_mode_index") ||
        contains_ci(reason, "resolution_conflict")) {
      return VirtualDisplayFailureCategory::ResolutionConflict;
    }
    if (contains_ci(stage, "capture") || contains_ci(reason, "capture")) {
      return VirtualDisplayFailureCategory::CaptureFailure;
    }
    const std::string stage_low = to_lower_ascii(std::string(stage));
    if (contains_ci(reason, "shared_source") ||
        contains_ci(reason, "target_still_cloned") ||
        contains_ci(reason, "physical_primary_changed") ||
        contains_ci(reason, "physical_position_changed") ||
        contains_ci(reason, "physical_clone_group") ||
        contains_ci(reason, "protected_physical_missing") ||
        contains_ci(reason, "unexpected_physical_activated") ||
        contains_ci(reason, "concurrent_physical_topology_change") ||
        contains_ci(reason, "ambiguous") || stage_low == "validate" ||
        stage_low == "apply" || stage_low == "topology" ||
        stage_low == "reuse_topology_verify" ||
        stage_low == "post_mode_topology" || stage_low == "resolve_target") {
      return VirtualDisplayFailureCategory::TopologyConflict;
    }
  } catch (...) {
    return VirtualDisplayFailureCategory::DriverOperationFailed;
  }
  return VirtualDisplayFailureCategory::DriverOperationFailed;
}

std::string format_virtual_display_user_error(
    VirtualDisplayFailureCategory category, std::string_view fallback_detail) {
  switch (category) {
    case VirtualDisplayFailureCategory::ResolutionConflict:
      return "创建扩展屏时检测到电脑主屏分辨率发生变化，已停止扩展以保护原有显示设置。请重试，或切换至镜像主屏。";
    case VirtualDisplayFailureCategory::DriverMissing:
      return virtual_display_create_failure_text(false);
    case VirtualDisplayFailureCategory::TopologyConflict:
      return "创建扩展屏时检测到显示器拓扑冲突，已停止扩展以保护原有显示设置。请重试，或切换至镜像主屏。";
    case VirtualDisplayFailureCategory::CaptureFailure:
      return "虚拟扩展屏已创建，但画面采集或编码启动失败。请重试，或切换至镜像主屏。";
    case VirtualDisplayFailureCategory::None:
    case VirtualDisplayFailureCategory::DriverOperationFailed:
    default:
      return !fallback_detail.empty()
                 ? std::string(fallback_detail)
                 : virtual_display_create_failure_text(true);
  }
}

std::int64_t virtual_display_create_backoff_ms(
    int consecutive_failures) noexcept {
  if (consecutive_failures <= 0) {
    return 0;
  }
  // The base delay intentionally exceeds the controller's 5s auto-retry so a
  // broken attach cannot re-issue VDD_IOCTL_ADD on every automatic retry.
  const int shift = std::min(consecutive_failures - 1, 4);
  const std::int64_t delay = std::int64_t{10000} << shift;
  return std::min<std::int64_t>(delay, 120000);
}

bool mtt_vdd_response_succeeded(const std::string& response,
                                std::uint32_t& error_code,
                                bool read_succeeded) {
  error_code = 0;
  if (!read_succeeded) {
    error_code = 232;  // transport did not return a response
    return false;
  }
  const auto first = response.find_first_not_of(" \t\r\n");
  if (first == std::string::npos) {
    error_code = 232;  // ERROR_NO_DATA
    return false;
  }
  const std::string normalized = to_lower_ascii(response.substr(first));
  if (normalized.rfind("err", 0) == 0) {
    error_code = 13;  // ERROR_INVALID_DATA
    return false;
  }
  if (normalized.rfind("ok", 0) != 0) {
    error_code = 13;  // ERROR_INVALID_DATA
    return false;
  }
  return true;
}

MttVddCommandResult evaluate_mtt_vdd_command_result(
    bool write_succeeded, std::size_t expected_bytes, std::size_t written_bytes,
    bool read_succeeded, const std::string& response) {
  MttVddCommandResult result;
  if (!write_succeeded || written_bytes != expected_bytes) {
    result.error_code = 29; // ERROR_WRITE_FAULT
    return result;
  }
  result.succeeded = mtt_vdd_response_succeeded(response, result.error_code,
                                                read_succeeded);
  return result;
}

bool virtual_display_retry_blocked(bool managed_entry_exists,
                                   std::uintptr_t monitor_handle) noexcept {
  return managed_entry_exists && monitor_handle == 0;
}

bool VirtualDisplayCreateBackoff::allows(std::int64_t now_ms) const noexcept {
  if (topology_paused) {
    return false;
  }
  return retry_after_ms <= 0 || now_ms >= retry_after_ms;
}

bool VirtualDisplayCreateBackoff::allows(
    std::int64_t now_ms, const std::string& topology_fingerprint) noexcept {
  if (topology_paused) {
    // Only a genuine change in external physical display topology clears a
    // deterministic failure pause automatically; our own VDD add/remove does
    // not change the physical fingerprint.
    if (!topology_fingerprint.empty() &&
        topology_fingerprint != paused_topology_fingerprint) {
      record_success();
      return true;
    }
    return false;
  }
  return retry_after_ms <= 0 || now_ms >= retry_after_ms;
}

std::string make_virtual_display_request_scope(std::string_view device_scope,
                                               int width, int height,
                                               int refresh_hz) {
  device_scope = trim_ascii_view(device_scope);
  const std::string dev =
      device_scope.empty() ? std::string("default") : std::string(device_scope);
  return dev + "|" + std::to_string(width) + "x" + std::to_string(height) +
         "@" + std::to_string(refresh_hz);
}

bool VirtualDisplayCreateBackoff::allows_scoped(
    std::int64_t now_ms, const std::string& topology_fingerprint,
    const std::string& request_scope) noexcept {
  // Check genuine global failures first (driver missing, VDD IOCTL/pipe
  // failure, snapshot failure) before checking per-request state.
  if (!allows(now_ms, topology_fingerprint)) {
    return false;
  }
  // Evict entries tied to an older physical topology when the physical layout
  // genuinely changes; VDD-only add/remove leaves the fingerprint identical.
  if (!topology_fingerprint.empty()) {
    for (auto it = scoped_failures.begin(); it != scoped_failures.end();) {
      if (!it->second.topology_fingerprint.empty() &&
          it->second.topology_fingerprint != topology_fingerprint) {
        it = scoped_failures.erase(it);
      } else {
        ++it;
      }
    }
  }
  const std::string key = topology_fingerprint + "|" + request_scope;
  const auto it = scoped_failures.find(key);
  if (it != scoped_failures.end()) {
    if (it->second.paused) {
      return false;
    }
    if (it->second.retry_after_ms > 0 && now_ms < it->second.retry_after_ms) {
      return false;
    }
  }
  return true;
}

void VirtualDisplayCreateBackoff::record_success() noexcept {
  consecutive_failures = 0;
  retry_after_ms = 0;
  last_driver_installed = false;
  topology_paused = false;
  paused_topology_fingerprint.clear();
  scoped_failures.clear();
  last_global_failure = {};
  manual_retry_all_once = false;
  manual_retry_device_scopes.clear();
}

void VirtualDisplayCreateBackoff::record_success_scoped(
    const std::string& topology_fingerprint,
    const std::string& request_scope) {
  scoped_failures.erase(topology_fingerprint + "|" + request_scope);
  last_global_failure = {};
  // A successful creation proves global driver/snapshot paths work, while
  // preserving any unrelated device/spec pauses in `scoped_failures`.
  consecutive_failures = 0;
  retry_after_ms = 0;
  last_driver_installed = false;
  if (scoped_failures.empty()) {
    topology_paused = false;
    paused_topology_fingerprint.clear();
  }
}

void VirtualDisplayCreateBackoff::record_failure(std::int64_t now_ms,
                                                 bool driver_installed) noexcept {
  ++consecutive_failures;
  retry_after_ms =
      now_ms + virtual_display_create_backoff_ms(consecutive_failures);
  last_driver_installed = driver_installed;
}

void VirtualDisplayCreateBackoff::record_transient_failure_scoped(
    std::int64_t now_ms, bool driver_installed,
    const std::string& topology_fingerprint, const std::string& request_scope) {
  const std::string key = topology_fingerprint + "|" + request_scope;
  auto& entry = scoped_failures[key];
  // A transient failure breaks any consecutive deterministic failure streak
  // for this scope and starts finite backoff on this scope only.
  entry.consecutive_failures = 0;
  entry.stage.clear();
  entry.error_code = 0;
  entry.paused = false;
  entry.topology_fingerprint = topology_fingerprint;
  ++entry.transient_failures;
  entry.retry_after_ms =
      now_ms + virtual_display_create_backoff_ms(entry.transient_failures);
  last_driver_installed = driver_installed;
}

void VirtualDisplayCreateBackoff::record_deterministic_failure(
    std::int64_t now_ms, bool driver_installed,
    const std::string& topology_fingerprint) {
  record_deterministic_failure_scoped(now_ms, driver_installed,
                                      topology_fingerprint, "default",
                                      "display_config", 87U);
}

void VirtualDisplayCreateBackoff::record_deterministic_failure_scoped(
    std::int64_t now_ms, bool driver_installed,
    const std::string& topology_fingerprint, const std::string& request_scope,
    const std::string& stage, std::uint32_t error_code) {
  const std::string key = topology_fingerprint + "|" + request_scope;
  auto& entry = scoped_failures[key];
  if (entry.consecutive_failures > 0 &&
      entry.topology_fingerprint == topology_fingerprint &&
      entry.stage == stage && entry.error_code == error_code) {
    ++entry.consecutive_failures;
  } else {
    entry.consecutive_failures = 1;
    entry.topology_fingerprint = topology_fingerprint;
    entry.stage = stage;
    entry.error_code = error_code;
  }
  entry.transient_failures = 0;
  entry.retry_after_ms =
      now_ms + virtual_display_create_backoff_ms(entry.consecutive_failures);
  entry.paused = (entry.consecutive_failures >= kDeterministicPauseThreshold);
  last_driver_installed = driver_installed;
}

void VirtualDisplayCreateBackoff::grant_manual_retry_once(
    std::string_view device_scope) {
  const std::string_view trimmed = trim_ascii_view(device_scope);
  if (trimmed.empty()) {
    manual_retry_all_once = true;
  } else {
    manual_retry_device_scopes.insert(std::string(trimmed));
  }
}

bool VirtualDisplayCreateBackoff::consume_manual_retry_once(
    std::string_view request_scope) {
  if (manual_retry_all_once) {
    manual_retry_all_once = false;
    return true;
  }
  const std::size_t sep = request_scope.find('|');
  const std::string_view dev =
      trim_ascii_view(sep == std::string_view::npos
                          ? request_scope
                          : request_scope.substr(0, sep));
  const auto it = manual_retry_device_scopes.find(std::string(dev));
  if (it != manual_retry_device_scopes.end()) {
    manual_retry_device_scopes.erase(it);
    return true;
  }
  return false;
}

void VirtualDisplayCreateBackoff::set_last_failure(
    const std::string& topology_fingerprint, const std::string& request_scope,
    const VirtualDisplayFailureInfo& info) {
  const std::string key = topology_fingerprint + "|" + request_scope;
  scoped_failures[key].last_failure = info;
}

void VirtualDisplayCreateBackoff::set_last_global_failure(
    const VirtualDisplayFailureInfo& info) {
  last_global_failure = info;
}

VirtualDisplayFailureInfo VirtualDisplayCreateBackoff::last_failure_for(
    const std::string& topology_fingerprint,
    const std::string& request_scope) const {
  const std::string key = topology_fingerprint + "|" + request_scope;
  const auto it = scoped_failures.find(key);
  if (it != scoped_failures.end() &&
      it->second.last_failure.category != VirtualDisplayFailureCategory::None) {
    return it->second.last_failure;
  }
  return last_global_failure;
}

VirtualDisplayRollbackDecision decide_virtual_display_rollback(
    const VirtualDisplayRollbackInput& input, bool rolling_back) {
  VirtualDisplayRollbackDecision decision;
  decision.mtt_count_after = std::max(0, input.mtt_count_before);

  const std::string failure = rolling_back ? "；回滚失败" : "清理失败";

  if (input.backend == VirtualDisplayBackend::ParsecVdd) {
    if (!input.instance_tracked) {
      decision.log_suffix =
          failure + "，未找到对应的托管实例，无法执行回滚";
      return decision;
    }
    if (!input.handle_available) {
      decision.keep_managed = true;
      decision.log_suffix =
          failure + "，实例保留在托管列表中待后续清理"
          "（Parsec VDD 句柄不可用）";
      return decision;
    }
    decision.attempted = true;
    if (!input.remove_ok) {
      decision.keep_managed = true;
      decision.log_suffix =
          failure + "，实例保留在托管列表中待后续清理"
          "（VDD_IOCTL_REMOVE 失败，Win32=" +
          std::to_string(input.remove_error_code) + "）";
      return decision;
    }
    if (!input.update_ok) {
      decision.keep_managed = true;
      decision.log_suffix =
          failure + "，实例保留在托管列表中待后续清理"
          "（VDD_IOCTL_UPDATE 失败，Win32=" +
          std::to_string(input.update_error_code) + "）";
      return decision;
    }
    decision.erase_managed = true;
    decision.rolled_back = true;
    if (rolling_back) {
      decision.log_suffix =
          "；已回滚该实例 (VDD_IOCTL_REMOVE + VDD_IOCTL_UPDATE)";
    }
    return decision;
  }

  if (input.backend == VirtualDisplayBackend::MttVdd) {
    if (!input.instance_tracked) {
      decision.log_suffix =
          failure + "，未找到对应的托管实例，无法执行回滚";
      return decision;
    }
    decision.attempted = true;
    if (!input.mtt_command_ok) {
      decision.keep_managed = true;
      decision.log_suffix =
          failure + "，实例保留在托管列表中待后续清理"
          "（SETDISPLAYCOUNT 失败，Win32=" +
          std::to_string(input.mtt_error_code) + "）";
      if (!input.mtt_response.empty()) {
        decision.log_suffix += "；响应: " + input.mtt_response;
      }
      return decision;
    }
    decision.erase_managed = true;
    decision.decrement_mtt_count = true;
    decision.mtt_count_after = std::max(0, input.mtt_count_before - 1);
    decision.rolled_back = true;
    if (rolling_back) {
      decision.log_suffix = "；已回滚 (SETDISPLAYCOUNT " +
                            std::to_string(decision.mtt_count_after) + ")";
    }
    return decision;
  }

  decision.log_suffix = failure + "，未知虚拟屏后端";
  return decision;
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
    const std::unordered_set<std::string>& before_device_names,
    std::optional<DisplayPathAddress> expected_target) {
  // When a target identity is known, match strictly by (adapter LUID, target
  // ID). Never fall back by device name or candidate count when the expected
  // target is absent or duplicated.
  if (expected_target.has_value()) {
    if (expected_target->target_id == 0) {
      return std::nullopt;
    }
    std::vector<MonitorInfo> exact_matches;
    for (const auto& m : current_monitors) {
      if (!m.is_virtual) {
        continue;
      }
      if (m.adapter_low == expected_target->adapter_low &&
          m.adapter_high == expected_target->adapter_high &&
          m.target_id == expected_target->target_id) {
        exact_matches.push_back(m);
      }
    }
    if (exact_matches.size() == 1U) {
      return exact_matches.front();
    }
    return std::nullopt;
  }

  // Without a resolved target identity, collect every newly exposed virtual
  // monitor first and return ONLY when there is a unique candidate so the
  // selection never depends on enumeration order.
  std::vector<MonitorInfo> candidates;
  for (const auto& m : current_monitors) {
    if (!m.is_virtual) {
      continue;
    }
    if (!m.name.empty() && before_device_names.count(m.name) != 0) {
      continue;
    }
    candidates.push_back(m);
  }
  if (candidates.size() == 1U) {
    return candidates.front();
  }
  return std::nullopt;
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

const MonitorInfo* find_virtual_monitor_by_target(
    const std::vector<MonitorInfo>& monitors,
    const DisplayPathAddress& target) {
  if (target.target_id == 0) {
    return nullptr;
  }
  const MonitorInfo* match = nullptr;
  for (const auto& m : monitors) {
    if (!m.is_virtual || m.handle == 0) {
      continue;
    }
    if (m.adapter_low == target.adapter_low &&
        m.adapter_high == target.adapter_high &&
        m.target_id == target.target_id) {
      if (match != nullptr) {
        return nullptr;  // Ambiguous duplicate virtual target.
      }
      match = &m;
    }
  }
  return match;
}

const MonitorInfo* resolve_strict_virtual_capture_source(
    const std::vector<MonitorInfo>& monitors, const DisplayPathAddress& target) {
  const auto* monitor = find_virtual_monitor_by_target(monitors, target);
  return monitor != nullptr && monitor->independent_virtual_source &&
                 !monitor->name.empty()
             ? monitor
             : nullptr;
}

bool should_attempt_virtual_target_activation(
    int step, bool already_attempted,
    const std::optional<DisplayPathAddress>& resolved_target,
    bool monitor_exposed) noexcept {
  return !already_attempted && !monitor_exposed &&
         resolved_target.has_value() && resolved_target->target_id != 0 &&
         step >= kMinPollStepBeforeActivate;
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

}  // namespace deskmate::windows
