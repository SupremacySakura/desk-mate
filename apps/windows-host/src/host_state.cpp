#include "deskmate/windows/host_state.hpp"
#include "deskmate/windows/capture_encoder.hpp"
#include "deskmate/windows/studio_ui_model.hpp"
#include "host_util.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>  // must follow windows.h
#endif

namespace deskmate::windows {

const char* display_position_id(DisplayPosition pos) noexcept {
  switch (pos) {
    case DisplayPosition::Right:
      return "right";
    case DisplayPosition::Left:
      return "left";
    case DisplayPosition::Top:
      return "top";
    case DisplayPosition::Bottom:
      return "bottom";
  }
  return "right";
}

std::optional<DisplayPosition> display_position_from_id(
    const std::string& id) noexcept {
  if (id == "right") {
    return DisplayPosition::Right;
  }
  if (id == "left") {
    return DisplayPosition::Left;
  }
  if (id == "top") {
    return DisplayPosition::Top;
  }
  if (id == "bottom") {
    return DisplayPosition::Bottom;
  }
  return std::nullopt;
}

std::string display_position_label(DisplayPosition pos) {
  switch (pos) {
    case DisplayPosition::Right:
      return "主屏右侧";
    case DisplayPosition::Left:
      return "主屏左侧";
    case DisplayPosition::Top:
      return "主屏上方";
    case DisplayPosition::Bottom:
      return "主屏下方";
  }
  return "主屏右侧";
}

std::string display_position_short_label(DisplayPosition pos) {
  switch (pos) {
    case DisplayPosition::Right:
      return "右侧";
    case DisplayPosition::Left:
      return "左侧";
    case DisplayPosition::Top:
      return "上方";
    case DisplayPosition::Bottom:
      return "下方";
  }
  return "右侧";
}

namespace {

std::string trim_ws(std::string value) {
  return std::string(host_util::trim_sv(value));
}

}  // namespace

deskmate::protocol::ClientPlatform client_platform_from_name(
    const std::string& name) noexcept {
  std::string lower;
  lower.reserve(name.size());
  for (unsigned char ch : name) {
    lower.push_back(static_cast<char>(std::tolower(ch)));
  }
  if (lower == "harmonyos") {
    return deskmate::protocol::ClientPlatform::HarmonyOS;
  }
  if (lower == "android") {
    return deskmate::protocol::ClientPlatform::Android;
  }
  if (lower == "macos") {
    return deskmate::protocol::ClientPlatform::MacOS;
  }
  if (lower == "windows") {
    return deskmate::protocol::ClientPlatform::Windows;
  }
  return deskmate::protocol::ClientPlatform::Unknown;
}

deskmate::protocol::ClientPlatform fallback_client_platform(
    const std::string& manufacturer, const std::string& device_name) {
  std::string haystack = manufacturer + " " + device_name;
  for (char& ch : haystack) {
    ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
  }
  if (haystack.find("huawei") != std::string::npos ||
      haystack.find("harmony") != std::string::npos ||
      haystack.find("matepad") != std::string::npos ||
      haystack.find("mate ") != std::string::npos ||
      haystack.find("pura") != std::string::npos ||
      haystack.find("华为") != std::string::npos ||
      haystack.find("鸿蒙") != std::string::npos) {
    return deskmate::protocol::ClientPlatform::HarmonyOS;
  }
  if (haystack.find("android") != std::string::npos ||
      haystack.find("xiaomi") != std::string::npos ||
      haystack.find("redmi") != std::string::npos ||
      haystack.find("samsung") != std::string::npos ||
      haystack.find("galaxy") != std::string::npos ||
      haystack.find("oppo") != std::string::npos ||
      haystack.find("vivo") != std::string::npos ||
      haystack.find("oneplus") != std::string::npos ||
      haystack.find("lenovo") != std::string::npos ||
      haystack.find("honor") != std::string::npos ||
      haystack.find("pixel") != std::string::npos ||
      haystack.find("google") != std::string::npos ||
      haystack.find("motorola") != std::string::npos ||
      haystack.find("sony") != std::string::npos) {
    return deskmate::protocol::ClientPlatform::Android;
  }
  return deskmate::protocol::ClientPlatform::Unknown;
}

std::string PairedDevice::display_name() const {
  const std::string trimmed = trim_ws(custom_name);
  return trimmed.empty() ? default_name : trimmed;
}

deskmate::protocol::ClientPlatform PairedDevice::resolved_platform() const {
  if (platform != deskmate::protocol::ClientPlatform::Unknown) {
    return platform;
  }
  return fallback_client_platform(manufacturer, display_name());
}

std::optional<std::string> normalize_performance_preset_id(
    const std::string& raw) {
  std::string low = trim_ws(raw);
  for (char& ch : low) {
    ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
  }
  if (low == "smart_balanced" || low == "text_office" ||
      low == "low_latency" || low == "high_quality" ||
      low == "power_saver" || low == "custom") {
    return low;
  }
  return std::nullopt;
}

std::optional<std::string> normalize_priority_tier_id(const std::string& raw) {
  std::string low = trim_ws(raw);
  for (char& ch : low) {
    ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
  }
  if (low == "auto" || low == "prioritized" || low == "background") {
    return low;
  }
  return std::nullopt;
}

double priority_tier_weight(const std::string& tier) noexcept {
  if (tier == "prioritized") {
    return 1.6;
  }
  if (tier == "background") {
    return 0.55;
  }
  return 1.0;
}

std::uint32_t resolve_user_max_bitrate_kbps(
    deskmate::protocol::StreamQualityPreset preset,
    std::uint16_t max_bitrate_mbps,
    bool usb_high_speed_cap) noexcept {
  if (max_bitrate_mbps > 0) {
    return static_cast<std::uint32_t>(std::clamp<int>(max_bitrate_mbps, 5, 120)) *
           1000U;
  }
  const bool text_sharp =
      preset == deskmate::protocol::StreamQualityPreset::TextSharp;
  return text_sharp ? (usb_high_speed_cap ? 36000U : 60000U) : 24000U;
}

std::uint32_t compute_constrained_bitrate_kbps(
    const BitrateConstraintInput& input) noexcept {
  const std::uint32_t min_kbps =
      input.encoder_min_kbps > 0 ? input.encoder_min_kbps
                                 : kMinDynamicBitrateKbps;
  const std::uint32_t max_kbps =
      std::max(min_kbps, input.encoder_max_kbps > 0 ? input.encoder_max_kbps
                                                    : kMaxDynamicBitrateKbps);
  std::uint32_t result = max_kbps;
  if (input.user_max_bitrate_kbps > 0) {
    result = std::min(result, input.user_max_bitrate_kbps);
  }
  if (input.link_abr_target_kbps > 0) {
    result = std::min(result, input.link_abr_target_kbps);
  }
  if (input.multi_device_budget_kbps > 0) {
    result = std::min(result, input.multi_device_budget_kbps);
  }
  return std::clamp(result, min_kbps, max_kbps);
}

std::vector<PriorityBudgetAllocation> allocate_priority_bitrate_budgets(
    const std::vector<PriorityBudgetEntry>& entries) {
  std::vector<PriorityBudgetAllocation> out;
  out.reserve(entries.size());
  if (entries.empty()) {
    return out;
  }
  double weight_sum = 0.0;
  for (const auto& entry : entries) {
    if (entry.priority_weight > 0.0) {
      weight_sum += entry.priority_weight;
    }
  }
  const double count = static_cast<double>(entries.size());
  for (const auto& entry : entries) {
    const double safe_weight =
        entry.priority_weight > 0.0 ? entry.priority_weight : 1.0;
    const double rel_share =
        (entries.size() == 1U || weight_sum <= 0.0)
            ? 1.0
            : std::clamp((safe_weight * count) / weight_sum, 0.45, 1.8);
    const std::uint32_t min_kbps =
        entry.encoder_min_kbps > 0 ? entry.encoder_min_kbps
                                   : kMinDynamicBitrateKbps;
    const std::uint32_t max_kbps =
        std::max(min_kbps, entry.encoder_max_kbps > 0 ? entry.encoder_max_kbps
                                                      : kMaxDynamicBitrateKbps);
    const std::uint32_t effective_base_kbps = compute_constrained_bitrate_kbps(
        BitrateConstraintInput{
            entry.user_max_bitrate_kbps,
            entry.link_abr_target_kbps,
            entry.base_bitrate_kbps,
            min_kbps,
            max_kbps,
        });
    const std::uint32_t multi_device_budget_kbps = static_cast<std::uint32_t>(
        std::clamp<std::int64_t>(
            std::llround(static_cast<double>(effective_base_kbps) * rel_share),
            static_cast<std::int64_t>(min_kbps),
            static_cast<std::int64_t>(max_kbps)));
    const std::uint32_t final_kbps = compute_constrained_bitrate_kbps(
        BitrateConstraintInput{
            entry.user_max_bitrate_kbps,
            entry.link_abr_target_kbps,
            multi_device_budget_kbps,
            min_kbps,
            max_kbps,
        });
    out.push_back(PriorityBudgetAllocation{rel_share, multi_device_budget_kbps,
                                           final_kbps});
  }
  return out;
}

std::optional<PerformancePresetSpec> performance_preset_spec(
    const std::string& preset_id) noexcept {
  if (preset_id == "smart_balanced") {
    return PerformancePresetSpec{
        deskmate::protocol::StreamQualityPreset::Standard, 1.0, true, true,
        kIdleFpsModeAuto};
  }
  if (preset_id == "text_office") {
    return PerformancePresetSpec{
        deskmate::protocol::StreamQualityPreset::TextSharp, 1.15, true, true,
        kIdleFpsModeAuto};
  }
  if (preset_id == "low_latency") {
    return PerformancePresetSpec{
        deskmate::protocol::StreamQualityPreset::Standard, 0.85, true, true,
        kIdleFpsModeMatchTarget};
  }
  if (preset_id == "high_quality") {
    return PerformancePresetSpec{
        deskmate::protocol::StreamQualityPreset::TextSharp, 1.35, true, false,
        kIdleFpsModeOff};
  }
  if (preset_id == "power_saver") {
    return PerformancePresetSpec{
        deskmate::protocol::StreamQualityPreset::Standard, 0.65, true, true,
        10};
  }
  return std::nullopt;
}

bool PairedDevice::is_generic_name(const std::string& name) {
  const std::string t = trim_ws(name);
  return t.empty() || t == "Android" || t == "Accessory" || t == "DeskMate" ||
         t == "DeskMate Extended Display" || t == "DeskMate accessory" ||
         t == "DeskMate device" || t == "DeskMate 平板设备" ||
         t == "DeskMate 设备" || t == "HarmonyOS 平板" ||
         t == "HarmonyOS 设备" || t == "HarmonyOS / Android 设备";
}

std::int64_t SettingsStore::now_epoch_seconds() {
  return std::chrono::duration_cast<std::chrono::seconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

namespace {

bool is_hex_str(const std::string& s) {
  if (s.empty()) return false;
  for (unsigned char ch : s) {
    if (!std::isxdigit(ch)) return false;
  }
  return true;
}

std::string lower_ascii_copy(std::string s) {
  for (char& ch : s) {
    ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
  }
  return s;
}

bool is_transient_device_id(const std::string& id) {
  const std::string low = lower_ascii_copy(trim_ws(id));
  if (low.rfind("usb:port:", 0) == 0 || low.rfind("usb:18d1:", 0) == 0) {
    return true;
  }
  if (low.rfind("usb:", 0) == 0) {
    const auto first = low.find(':');
    const auto second = low.find(':', first + 1);
    if (second != std::string::npos &&
        low.find(':', second + 1) == std::string::npos) {
      const std::string p1 = low.substr(first + 1, second - first - 1);
      const std::string p2 = low.substr(second + 1);
      if ((p1.size() == 2 || p1.size() == 4) &&
          (p2.size() == 2 || p2.size() == 4) &&
          is_hex_str(p1) && is_hex_str(p2)) {
        return true;
      }
    }
  }
  return false;
}

std::string canonical_device_id(const std::string& id,
                                const std::string& serial) {
  const std::string clean_id = trim_ws(id);
  const std::string clean_serial = trim_ws(serial);
  if (!clean_serial.empty() && is_transient_device_id(clean_id)) {
    return "usb:" + clean_serial;
  }
  return clean_id;
}

bool matches_same_physical_device(const PairedDevice& existing,
                                  const std::string& candidate_id,
                                  const std::string& candidate_serial,
                                  const std::string& candidate_name,
                                  const std::string& candidate_mfg) {
  if (existing.id == candidate_id) {
    return true;
  }
  const std::string ex_serial = trim_ws(existing.serial);
  const std::string cand_serial = trim_ws(candidate_serial);
  if (!ex_serial.empty() && !cand_serial.empty() &&
      lower_ascii_copy(ex_serial) == lower_ascii_copy(cand_serial)) {
    return true;
  }
  const bool either_transient =
      is_transient_device_id(existing.id) || is_transient_device_id(candidate_id);
  if (either_transient && !PairedDevice::is_generic_name(existing.default_name) &&
      !PairedDevice::is_generic_name(candidate_name) &&
      lower_ascii_copy(trim_ws(existing.default_name)) ==
          lower_ascii_copy(trim_ws(candidate_name))) {
    const std::string ex_mfg = trim_ws(existing.manufacturer);
    const std::string cand_mfg = trim_ws(candidate_mfg);
    if (ex_mfg.empty() || cand_mfg.empty() ||
        lower_ascii_copy(ex_mfg) == lower_ascii_copy(cand_mfg)) {
      return true;
    }
  }
  return false;
}

}  // namespace

bool SettingsStore::record_seen_device(
    const std::string& id, const std::string& name,
    const std::string& manufacturer, const std::string& serial,
    const std::string& resolution, bool mark_connected,
    deskmate::protocol::ClientPlatform platform) {
  const std::string clean_serial = trim_ws(serial);
  const std::string clean_id = canonical_device_id(id, clean_serial);
  if (clean_id.empty()) {
    return false;
  }
  const std::string mfg = trim_ws(manufacturer);
  const std::string fallback =
      mfg.empty() ? "HarmonyOS / Android 设备" : (mfg + " 设备");
  const std::string clean_name = trim_ws(name);
  const std::string resolved_name = clean_name.empty() ? fallback : clean_name;
  const std::int64_t now = now_epoch_seconds();

  std::vector<std::size_t> matched_indices;
  for (std::size_t i = 0; i < prefs_.paired_devices.size(); ++i) {
    if (matches_same_physical_device(prefs_.paired_devices[i], clean_id,
                                     clean_serial, resolved_name, mfg)) {
      matched_indices.push_back(i);
    }
  }

  if (!matched_indices.empty()) {
    const std::size_t primary_idx = matched_indices.front();
    auto& existing = prefs_.paired_devices[primary_idx];
    bool changed = false;
    const std::string target_id =
        (!is_transient_device_id(clean_id) || is_transient_device_id(existing.id))
            ? clean_id
            : existing.id;
    if (existing.id != target_id) {
      existing.id = target_id;
      changed = true;
    }
    if (matched_indices.size() > 1) {
      for (std::size_t k = matched_indices.size(); k-- > 1;) {
        const auto& dup = prefs_.paired_devices[matched_indices[k]];
        if (existing.custom_name.empty() && !dup.custom_name.empty()) {
          existing.custom_name = dup.custom_name;
        }
        if (!existing.preferred_position.has_value() &&
            dup.preferred_position.has_value()) {
          existing.preferred_position = dup.preferred_position;
        }
        if (!existing.preferred_placement.has_value() &&
            dup.preferred_placement.has_value()) {
          existing.preferred_placement = dup.preferred_placement;
        }
        if (existing.serial.empty() && !dup.serial.empty()) {
          existing.serial = dup.serial;
        }
        if (dup.first_paired_epoch_s > 0 &&
            (existing.first_paired_epoch_s == 0 ||
             dup.first_paired_epoch_s < existing.first_paired_epoch_s)) {
          existing.first_paired_epoch_s = dup.first_paired_epoch_s;
        }
        if (dup.last_connected_epoch_s > existing.last_connected_epoch_s) {
          existing.last_connected_epoch_s = dup.last_connected_epoch_s;
        }
        if (dup.manual_connect_only) {
          existing.manual_connect_only = true;
        }
        prefs_.paired_devices.erase(prefs_.paired_devices.begin() +
                                    static_cast<std::ptrdiff_t>(matched_indices[k]));
        changed = true;
      }
    }
    auto& updated = prefs_.paired_devices[primary_idx];
    if (!PairedDevice::is_generic_name(resolved_name) &&
        (PairedDevice::is_generic_name(updated.default_name) ||
         updated.default_name != resolved_name)) {
      updated.default_name = resolved_name;
      changed = true;
    }
    if (!clean_serial.empty() && updated.serial != clean_serial) {
      updated.serial = clean_serial;
      changed = true;
    }
    if (!mfg.empty() && updated.manufacturer != mfg) {
      updated.manufacturer = mfg;
      changed = true;
    }
    if (platform != deskmate::protocol::ClientPlatform::Unknown &&
        updated.platform != platform) {
      updated.platform = platform;
      changed = true;
    }
    if (!resolution.empty() && resolution != "NONE" &&
        resolution != "none" && updated.last_resolution != resolution) {
      updated.last_resolution = resolution;
      changed = true;
    }
    if (mark_connected && now - updated.last_connected_epoch_s >= 1) {
      updated.last_connected_epoch_s = now;
      changed = true;
    }
    if (changed) {
      sort_devices();
      save();
    }
    return changed;
  }

  PairedDevice created;
  created.id = clean_id;
  created.default_name = resolved_name;
  created.serial = clean_serial;
  created.manufacturer = mfg;
  created.platform = platform;
  created.allowed = true;
  created.last_connected_epoch_s = now;
  created.first_paired_epoch_s = now;
  if (!resolution.empty() && resolution != "NONE" && resolution != "none") {
    created.last_resolution = resolution;
  }
  prefs_.paired_devices.push_back(std::move(created));
  sort_devices();
  save();
  return true;
}

std::optional<std::size_t> SettingsStore::find_device_index(
    const std::string& id, const std::string& serial) const {
  const std::string clean_id = trim_ws(id);
  const std::string clean_serial = trim_ws(serial);
  if (!clean_id.empty()) {
    for (std::size_t i = 0; i < prefs_.paired_devices.size(); ++i) {
      if (prefs_.paired_devices[i].id == clean_id) {
        return i;
      }
    }
  }
  const std::string canonical = canonical_device_id(clean_id, clean_serial);
  if (!canonical.empty() && canonical != clean_id) {
    for (std::size_t i = 0; i < prefs_.paired_devices.size(); ++i) {
      if (prefs_.paired_devices[i].id == canonical) {
        return i;
      }
    }
  }
  std::string lookup_serial = clean_serial;
  if (lookup_serial.empty() && clean_id.rfind("usb:", 0) == 0 &&
      !is_transient_device_id(clean_id)) {
    lookup_serial = clean_id.substr(4);
  }
  if (!lookup_serial.empty()) {
    const std::string target_lower = lower_ascii_copy(lookup_serial);
    for (std::size_t i = 0; i < prefs_.paired_devices.size(); ++i) {
      const std::string ex_serial = trim_ws(prefs_.paired_devices[i].serial);
      if (!ex_serial.empty() && lower_ascii_copy(ex_serial) == target_lower) {
        return i;
      }
    }
  }
  return std::nullopt;
}

void SettingsStore::deduplicate_loaded_devices() {
  std::vector<PairedDevice> merged;
  merged.reserve(prefs_.paired_devices.size());
  for (auto& cand : prefs_.paired_devices) {
    const std::string canonical = canonical_device_id(cand.id, cand.serial);
    if (!canonical.empty()) {
      cand.id = canonical;
    }
    bool found = false;
    for (auto& existing : merged) {
      if (matches_same_physical_device(existing, cand.id, cand.serial,
                                       cand.default_name, cand.manufacturer)) {
        if (is_transient_device_id(existing.id) &&
            !is_transient_device_id(cand.id)) {
          existing.id = cand.id;
        }
        if (existing.custom_name.empty() && !cand.custom_name.empty()) {
          existing.custom_name = cand.custom_name;
        }
        if (PairedDevice::is_generic_name(existing.default_name) &&
            !PairedDevice::is_generic_name(cand.default_name)) {
          existing.default_name = cand.default_name;
        }
        if (existing.serial.empty() && !cand.serial.empty()) {
          existing.serial = cand.serial;
        }
        if (existing.manufacturer.empty() && !cand.manufacturer.empty()) {
          existing.manufacturer = cand.manufacturer;
        }
        if (existing.platform == deskmate::protocol::ClientPlatform::Unknown &&
            cand.platform != deskmate::protocol::ClientPlatform::Unknown) {
          existing.platform = cand.platform;
        }
        if (!existing.preferred_position.has_value() &&
            cand.preferred_position.has_value()) {
          existing.preferred_position = cand.preferred_position;
        }
        if (!existing.preferred_placement.has_value() &&
            cand.preferred_placement.has_value()) {
          existing.preferred_placement = cand.preferred_placement;
        }
        if (existing.scale_percent == 0 && cand.scale_percent > 0) {
          existing.scale_percent = cand.scale_percent;
        }
        if (existing.scale_preset == DisplayScalePreset::Standard &&
            cand.scale_preset != DisplayScalePreset::Standard) {
          existing.scale_preset = cand.scale_preset;
        }
        if (existing.mirror_source_device_name.empty() &&
            !cand.mirror_source_device_name.empty()) {
          existing.mirror_source_device_name = cand.mirror_source_device_name;
        }
        if (cand.first_paired_epoch_s > 0 &&
            (existing.first_paired_epoch_s == 0 ||
             cand.first_paired_epoch_s < existing.first_paired_epoch_s)) {
          existing.first_paired_epoch_s = cand.first_paired_epoch_s;
        }
        if (cand.last_connected_epoch_s > existing.last_connected_epoch_s) {
          existing.last_connected_epoch_s = cand.last_connected_epoch_s;
        }
        if (!cand.allowed) {
          existing.allowed = false;
        }
        if (cand.manual_connect_only) {
          existing.manual_connect_only = true;
        }
        found = true;
        break;
      }
    }
    if (!found) {
      merged.push_back(std::move(cand));
    }
  }
  prefs_.paired_devices = std::move(merged);
}

void SettingsStore::set_allowed(const std::string& id, bool allowed) {
  if (const auto idx = find_device_index(id); idx.has_value()) {
    auto& d = prefs_.paired_devices[*idx];
    if (d.allowed != allowed) {
      d.allowed = allowed;
      save();
    }
  }
}

void SettingsStore::set_manual_connect_only(const std::string& id,
                                            bool manual_only) {
  if (const auto idx = find_device_index(id); idx.has_value()) {
    auto& d = prefs_.paired_devices[*idx];
    if (d.manual_connect_only != manual_only) {
      d.manual_connect_only = manual_only;
      save();
    }
  }
}

void SettingsStore::rename(const std::string& id,
                           const std::string& custom_name) {
  if (const auto idx = find_device_index(id); idx.has_value()) {
    prefs_.paired_devices[*idx].custom_name = trim_ws(custom_name);
    save();
  }
}

void SettingsStore::remove(const std::string& id) {
  const auto before = prefs_.paired_devices.size();
  prefs_.paired_devices.erase(
      std::remove_if(prefs_.paired_devices.begin(),
                     prefs_.paired_devices.end(),
                     [&](const PairedDevice& d) { return d.id == id; }),
      prefs_.paired_devices.end());
  if (prefs_.paired_devices.size() != before) {
    save();
  }
}

bool SettingsStore::is_allowed(const std::string& id) const {
  if (const auto idx = find_device_index(id); idx.has_value()) {
    return prefs_.paired_devices[*idx].allowed;
  }
  return true;
}

bool SettingsStore::is_manual_connect_only(const std::string& id,
                                           const std::string& serial) const {
  if (const auto idx = find_device_index(id, serial); idx.has_value()) {
    return prefs_.paired_devices[*idx].manual_connect_only;
  }
  return false;
}

std::vector<std::string> SettingsStore::blocked_device_ids() const {
  std::vector<std::string> out;
  for (const auto& d : prefs_.paired_devices) {
    if (!d.allowed) {
      out.push_back(d.id);
    }
  }
  return out;
}

std::string SettingsStore::display_name_for(
    const std::string& id, const std::string& serial) const {
  if (const auto idx = find_device_index(id, serial); idx.has_value()) {
    return prefs_.paired_devices[*idx].display_name();
  }
  return {};
}

std::optional<DisplayPosition> SettingsStore::preferred_position_for(
    const std::string& id, const std::string& serial) const {
  if (const auto idx = find_device_index(id, serial); idx.has_value()) {
    return prefs_.paired_devices[*idx].preferred_position;
  }
  return std::nullopt;
}

void SettingsStore::set_preferred_position(
    const std::string& id, std::optional<DisplayPosition> pos,
    const std::string& serial) {
  if (const auto idx = find_device_index(id, serial); idx.has_value()) {
    auto& d = prefs_.paired_devices[*idx];
    if (d.preferred_position != pos) {
      d.preferred_position = pos;
      save();
    }
  }
}

std::optional<SavedDisplayPlacement> SettingsStore::preferred_placement_for(
    const std::string& id, const std::string& serial) const {
  if (const auto idx = find_device_index(id, serial); idx.has_value()) {
    return prefs_.paired_devices[*idx].preferred_placement;
  }
  return std::nullopt;
}

void SettingsStore::set_preferred_placement(
    const std::string& id, std::optional<SavedDisplayPlacement> placement,
    const std::string& serial) {
  if (const auto idx = find_device_index(id, serial); idx.has_value()) {
    auto& d = prefs_.paired_devices[*idx];
    if (d.preferred_placement != placement) {
      d.preferred_placement = std::move(placement);
      save();
    }
  }
}

DisplayScalePreset SettingsStore::scale_preset_for(
    const std::string& id, const std::string& serial) const {
  if (const auto idx = find_device_index(id, serial); idx.has_value()) {
    return prefs_.paired_devices[*idx].scale_preset;
  }
  return DisplayScalePreset::Standard;
}

void SettingsStore::set_scale_preset(const std::string& id,
                                     DisplayScalePreset preset,
                                     const std::string& serial) {
  if (const auto idx = find_device_index(id, serial); idx.has_value()) {
    auto& d = prefs_.paired_devices[*idx];
    if (d.scale_preset != preset) {
      d.scale_preset = preset;
      save();
    }
  }
}

int SettingsStore::scale_percent_for(const std::string& id,
                                     const std::string& serial) const {
  if (const auto idx = find_device_index(id, serial); idx.has_value()) {
    return prefs_.paired_devices[*idx].scale_percent;
  }
  return 0;
}

void SettingsStore::set_scale_percent(const std::string& id, int percent,
                                      const std::string& serial) {
  const int norm = normalize_dpi_scale_percent(percent);
  if (const auto idx = find_device_index(id, serial); idx.has_value()) {
    auto& d = prefs_.paired_devices[*idx];
    if (d.scale_percent != norm) {
      d.scale_percent = norm;
      save();
    }
  }
}

std::string SettingsStore::mirror_source_for(
    const std::string& id, const std::string& serial) const {
  if (const auto idx = find_device_index(id, serial); idx.has_value()) {
    return prefs_.paired_devices[*idx].mirror_source_device_name;
  }
  return {};
}

void SettingsStore::set_mirror_source(const std::string& id,
                                      const std::string& device_name,
                                      const std::string& serial) {
  if (const auto idx = find_device_index(id, serial); idx.has_value()) {
    auto& d = prefs_.paired_devices[*idx];
    if (d.mirror_source_device_name != device_name) {
      d.mirror_source_device_name = device_name;
      save();
    }
  }
}

std::optional<std::string> SettingsStore::performance_preset_for(
    const std::string& id, const std::string& serial) const {
  if (const auto idx = find_device_index(id, serial); idx.has_value()) {
    return prefs_.paired_devices[*idx].performance_preset;
  }
  return std::nullopt;
}

void SettingsStore::set_performance_preset(
    const std::string& id, const std::optional<std::string>& preset_id,
    const std::string& serial) {
  std::optional<std::string> normalized;
  if (preset_id.has_value() && !preset_id->empty()) {
    normalized = normalize_performance_preset_id(*preset_id);
    if (!normalized.has_value()) {
      return;
    }
  }
  if (const auto idx = find_device_index(id, serial); idx.has_value()) {
    auto& d = prefs_.paired_devices[*idx];
    if (d.performance_preset != normalized) {
      d.performance_preset = std::move(normalized);
      save();
    }
  }
}

std::string SettingsStore::priority_tier_for(
    const std::string& id, const std::string& serial) const {
  if (const auto idx = find_device_index(id, serial); idx.has_value()) {
    const auto& tier = prefs_.paired_devices[*idx].priority_tier;
    if (normalize_priority_tier_id(tier).has_value()) {
      return tier;
    }
  }
  return "auto";
}

void SettingsStore::set_priority_tier(const std::string& id,
                                      const std::string& tier,
                                      const std::string& serial) {
  const auto normalized = normalize_priority_tier_id(tier);
  if (!normalized.has_value()) {
    return;
  }
  if (const auto idx = find_device_index(id, serial); idx.has_value()) {
    auto& d = prefs_.paired_devices[*idx];
    if (d.priority_tier != *normalized) {
      d.priority_tier = *normalized;
      save();
    }
  }
}

void SettingsStore::sort_devices() {
  std::sort(prefs_.paired_devices.begin(), prefs_.paired_devices.end(),
            [](const PairedDevice& a, const PairedDevice& b) {
              return a.last_connected_epoch_s > b.last_connected_epoch_s;
            });
}

std::string SettingsStore::relative_time_text(std::int64_t epoch_s,
                                              std::int64_t now_epoch_s) {
  if (epoch_s <= 0) {
    return "未知";
  }
  const std::int64_t now =
      now_epoch_s > 0 ? now_epoch_s : now_epoch_seconds();
  const std::int64_t diff = std::max<std::int64_t>(0, now - epoch_s);
  if (diff < 60) {
    return "刚刚";
  }
  if (diff < 3600) {
    return std::to_string(diff / 60) + " 分钟前";
  }
  if (diff < 86400) {
    return std::to_string(diff / 3600) + " 小时前";
  }
  if (diff < 86400 * 30) {
    return std::to_string(diff / 86400) + " 天前";
  }
  std::time_t t = static_cast<std::time_t>(epoch_s);
  std::tm tm_val{};
#ifdef _WIN32
  localtime_s(&tm_val, &t);
#else
  localtime_r(&t, &tm_val);
#endif
  char buf[32]{};
  std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d", tm_val.tm_year + 1900,
                tm_val.tm_mon + 1, tm_val.tm_mday);
  return std::string(buf);
}

#ifdef _WIN32
namespace {
constexpr wchar_t kRunRegKey[] =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kRunValueName[] = L"DeskMate";
}  // namespace

StartupStatus StartupManager::current_status() const {
  StartupStatus status;
  status.error_message = last_error_;
  HKEY key = nullptr;
  const LONG rc = RegOpenKeyExW(HKEY_CURRENT_USER, kRunRegKey, 0, KEY_READ, &key);
  if (rc == ERROR_SUCCESS && key != nullptr) {
    DWORD type = 0;
    DWORD size = 0;
    const LONG q = RegQueryValueExW(key, kRunValueName, nullptr, &type, nullptr,
                                    &size);
    RegCloseKey(key);
    if (q == ERROR_SUCCESS && size > 0) {
      status.launch_at_login_enabled = true;
      status.status_description =
          "已添加到 Windows 启动项（HKCU\\...\\Run），登录系统时将自动运行桌伴副屏。";
      return status;
    }
  }
  status.launch_at_login_enabled = false;
  status.status_description =
      "未开启。开启后登录 Windows 时将自动运行桌伴副屏。";
  return status;
}

StartupStatus StartupManager::set_launch_at_login(bool enabled) {
  last_error_.clear();
  HKEY key = nullptr;
  const LONG rc = RegCreateKeyExW(HKEY_CURRENT_USER, kRunRegKey, 0, nullptr,
                                  REG_OPTION_NON_VOLATILE, KEY_WRITE, nullptr,
                                  &key, nullptr);
  if (rc != ERROR_SUCCESS || key == nullptr) {
    last_error_ = "无法打开注册表启动项 (err=" + std::to_string(rc) + ")";
    return current_status();
  }
  if (enabled) {
    wchar_t exe[MAX_PATH]{};
    const DWORD len = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) {
      last_error_ = "获取可执行文件路径失败";
      RegCloseKey(key);
      return current_status();
    }
    const std::wstring quoted = std::wstring(L"\"") + exe + L"\"";
    const LONG set_rc = RegSetValueExW(
        key, kRunValueName, 0, REG_SZ,
        reinterpret_cast<const BYTE*>(quoted.c_str()),
        static_cast<DWORD>((quoted.size() + 1) * sizeof(wchar_t)));
    if (set_rc != ERROR_SUCCESS) {
      last_error_ = "写入启动项失败 (err=" + std::to_string(set_rc) + ")";
    }
  } else {
    const LONG del_rc = RegDeleteValueW(key, kRunValueName);
    if (del_rc != ERROR_SUCCESS && del_rc != ERROR_FILE_NOT_FOUND) {
      last_error_ = "移除启动项失败 (err=" + std::to_string(del_rc) + ")";
    }
  }
  RegCloseKey(key);
  return current_status();
}

void StartupManager::open_startup_settings() const {
  ShellExecuteW(nullptr, L"open", L"ms-settings:startupapps", nullptr, nullptr,
                SW_SHOWNORMAL);
}

#else

StartupStatus StartupManager::current_status() const {
  return {false, "仅 Windows 运行时支持开机启动项配置。", last_error_};
}

StartupStatus StartupManager::set_launch_at_login(bool) {
  return current_status();
}

void StartupManager::open_startup_settings() const {}

#endif

}  // namespace deskmate::windows
