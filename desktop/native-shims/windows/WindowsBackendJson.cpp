#include "WindowsBackendInternal.hpp"

#ifdef DESKMATE_WIN_SHIM_REAL_BACKEND

#include "deskmate/platform/lan_host_service.hpp"
#include "deskmate/protocol.hpp"
#include "deskmate/session_types.hpp"
#include "deskmate/windows/capture_encoder.hpp"
#include "deskmate/windows/display_topology.hpp"
#include "deskmate/windows/host_state.hpp"
#include "deskmate/windows/input_injector.hpp"
#include "deskmate/windows/multi_finger_gesture.hpp"
#include "deskmate/windows/updater.hpp"
#include "deskmate/windows/usb_onboarding.hpp"
#include "deskmate/windows/virtual_display.hpp"

#include <algorithm>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellscalingapi.h>
#endif

namespace deskmate::win_shim {

namespace {

const char* quality_preset_id(deskmate::protocol::StreamQualityPreset preset) {
    switch (preset) {
        case deskmate::protocol::StreamQualityPreset::TextSharp:
            return "textSharp";
        case deskmate::protocol::StreamQualityPreset::Standard:
        default:
            return "standard";
    }
}

const char* update_phase_id(deskmate::windows::UpdatePhase phase) {
    switch (phase) {
        case deskmate::windows::UpdatePhase::Idle: return "idle";
        case deskmate::windows::UpdatePhase::Checking: return "checking";
        case deskmate::windows::UpdatePhase::UpToDate: return "upToDate";
        case deskmate::windows::UpdatePhase::Available: return "available";
        case deskmate::windows::UpdatePhase::Downloading: return "downloading";
        case deskmate::windows::UpdatePhase::Verifying: return "verifying";
        case deskmate::windows::UpdatePhase::Installing: return "installing";
        case deskmate::windows::UpdatePhase::Failed: return "failed";
        default: return "idle";
    }
}

void append_string_array(std::string& out, const std::vector<std::string>& items) {
    out.push_back('[');
    for (size_t i = 0; i < items.size(); ++i) {
        if (i > 0) out.push_back(',');
        out += json_string(items[i]);
    }
    out.push_back(']');
}

void append_int_array(std::string& out, const std::vector<int>& items) {
    out.push_back('[');
    for (size_t i = 0; i < items.size(); ++i) {
        if (i > 0) out.push_back(',');
        out += std::to_string(items[i]);
    }
    out.push_back(']');
}

void append_string_set(std::string& out, const std::set<std::string>& items) {
    out.push_back('[');
    bool first = true;
    for (const auto& item : items) {
        if (!first) out.push_back(',');
        first = false;
        out += json_string(item);
    }
    out.push_back(']');
}

std::string resolve_display_label(const deskmate::windows::TopologyDisplayItem& d,
                                  const std::vector<RawDisplayEntry>& win32_displays) {
    // Prefer real EDID friendly monitor names when HostController only saw a
    // generic or GPU adapter label.
    if (!d.is_virtual &&
        (d.name.empty() || d.name == "Generic PnP Monitor" ||
         d.name.find("NVIDIA ") == 0 || d.name.find("Intel(R) ") == 0 ||
         d.name.find("AMD Radeon") == 0)) {
        for (const auto& raw : win32_displays) {
            if (raw.info.id == d.id && raw.info.name[0] != '\0') {
                return std::string(raw.info.name);
            }
            if (d.is_primary && raw.info.is_primary && raw.info.name[0] != '\0') {
                return std::string(raw.info.name);
            }
        }
    }
    return d.name;
}

double resolve_display_scale(const deskmate::windows::TopologyDisplayItem& d,
                             const std::vector<RawDisplayEntry>& win32_displays) {
    for (const auto& raw : win32_displays) {
        if (raw.info.id == d.id && raw.info.scale > 0.1) {
            return raw.info.scale;
        }
        if (d.is_primary && raw.info.is_primary && raw.info.scale > 0.1) {
            return raw.info.scale;
        }
    }
    return 1.0;
}

}  // namespace

std::string serialize_host_ui_state_json(
    const deskmate::windows::HostUiState& s,
    uint64_t revision,
    size_t applied_layout_count,
    bool has_edid_override) {
    std::vector<RawDisplayEntry> win32_displays;
#ifdef _WIN32
    if (has_edid_override) {
        collect_displays_win32(win32_displays);
    }
#else
    (void)has_edid_override;
#endif

    std::string out;
    out.reserve(4096);
    out += "{";
    out += "\"schema_version\":2,";
    out += "\"revision\":" + std::to_string(revision) + ",";
    out += "\"platform\":\"windows\",";
    out += "\"host_name\":" + json_string(s.host_name) + ",";

    // status
    out += "\"status\":{";
    out += "\"title\":" + json_string(s.title) + ",";
    out += "\"guidance\":" + json_string(s.guidance) + ",";
    out += "\"badge\":" + json_string(s.badge) + ",";
    out += "\"linked\":" + json_bool(s.linked) + ",";
    out += "\"service_running\":" + json_bool(s.service_running) + ",";
    out += "\"auto_start_service\":" + json_bool(s.auto_start_service) + ",";
    out += "\"auto_connect_on_plug\":" + json_bool(s.auto_connect_on_plug) + ",";
    out += "\"launch_at_login\":" + json_bool(s.launch_at_login) + ",";
    out += "\"login_item_needs_approval\":false,";
    out += "\"startup_summary\":" + json_string(
        s.startup_summary.empty()
            ? ("Windows HostController ready (applied_placements=" +
               std::to_string(applied_layout_count) + ")")
            : s.startup_summary) + ",";
    out += "\"startup_error\":" + json_string(s.startup_error) + ",";
    out += "\"can_retry\":" + json_bool(s.can_retry) + ",";
    out += "\"needs_restart\":" + json_bool(s.elevated_restart_requested) + ",";
    out += "\"fault\":{";
    out += "\"kind\":" + json_string(s.fault_kind) + ",";
    out += "\"title\":" + json_string(s.fault_title) + ",";
    out += "\"message\":" + json_string(s.fault_message) + ",";
    out += "\"action\":" + json_string(s.fault_action) + ",";
    out += "\"action_label\":" + json_string(s.fault_action_label) + ",";
    out += "\"stop_command\":\"\",";
    out += "\"is_warning\":" + json_bool(s.fault_is_warning) + ",";
    out += "\"summary\":" + json_string(s.fault_summary);
    out += "}},";

    // selected_link_id
    if (s.selected_link_id != 0) {
        out += "\"selected_link_id\":" + std::to_string(s.selected_link_id) + ",";
    } else {
        out += "\"selected_link_id\":null,";
    }

    // active_sessions
    out += "\"active_sessions\":[";
    for (size_t i = 0; i < s.active_sessions.size(); ++i) {
        if (i > 0) out.push_back(',');
        const auto& ch = s.active_sessions[i];
        const std::string_view plat = deskmate::protocol::client_platform_name(ch.platform);
        const char* pos_id = deskmate::windows::display_position_id(ch.position);
        const char* scale_id = deskmate::windows::display_scale_preset_id(ch.scale_preset);
        out += "{";
        out += "\"link_id\":" + std::to_string(ch.link_id) + ",";
        out += "\"device_id\":" + json_string(ch.device_id) + ",";
        out += "\"device_name\":" + json_string(ch.device_name) + ",";
        out += "\"platform\":" + json_string(std::string(plat)) + ",";
        out += "\"state\":" + json_string(ch.state) + ",";
        out += "\"badge\":" + json_string(ch.badge) + ",";
        out += "\"linked\":" + json_bool(ch.linked) + ",";
        out += "\"streaming\":" + json_bool(ch.streaming) + ",";
        out += "\"stream_summary\":" + json_string(ch.stream_summary) + ",";
        out += "\"position\":" + json_string(pos_id ? pos_id : "right") + ",";
        out += "\"work_mode\":" + std::to_string(static_cast<int>(ch.work_mode)) + ",";
        out += "\"scale_preset\":" + json_string(scale_id ? scale_id : "standard") + ",";
        out += "\"scale_percent\":" + std::to_string(ch.scale_percent) + ",";
        out += "\"current_dpi_scale_percent\":" + std::to_string(ch.current_dpi_scale_percent) + ",";
        out += "\"recommended_dpi_scale_percent\":" + std::to_string(ch.recommended_dpi_scale_percent) + ",";
        out += "\"available_dpi_scale_percents\":";
        append_int_array(out, ch.available_dpi_scale_percents);
        out += ",\"hidpi_capable\":true,";
        const auto source = std::find_if(s.physical_displays.begin(), s.physical_displays.end(),
            [&ch](const auto& display) { return display.name == ch.mirror_source_device_name; });
        out += "\"mirror_source_display_id\":" +
               (source == s.physical_displays.end() ? "null" : std::to_string(source->display_id)) + ",";
        out += "\"mirror_source_device_name\":" + json_string(ch.mirror_source_device_name) + ",";
        out += "\"quality_preset\":" + json_string(quality_preset_id(ch.quality_preset)) + ",";
        out += "\"max_bitrate_mbps\":" + std::to_string(ch.max_bitrate_mbps) + ",";
        out += "\"effective_color_space_label\":" + json_string(ch.effective_color_space_label) + ",";
        out += "\"pixel_format_label\":" + json_string(ch.pixel_format_label) + ",";
        out += "\"hdr10_active\":" + json_bool(ch.hdr10_active) + ",";
        out += "\"fallback_8bit\":" + json_bool(ch.fallback_8bit) + ",";
        out += "\"mic_enabled\":" + json_bool(ch.mic_enabled) + ",";
        out += "\"mic_muted\":" + json_bool(ch.mic_muted) + ",";
        out += "\"mic_rms_level\":" + json_double(static_cast<double>(ch.mic_rms_level)) + ",";
        out += "\"live_fps\":" + std::to_string(ch.live_fps) + ",";
        out += "\"live_bitrate_mbps\":" + json_double(ch.live_bitrate_mbps) + ",";
        out += "\"input_event_count\":" + std::to_string(ch.input_event_count) + ",";
        out += "\"display_id\":" + std::to_string(ch.display_id) + ",";
        out += "\"is_lan\":" + json_bool(ch.is_lan) + ",";
        out += "\"transport_label\":" + json_string(ch.transport_label) + ",";
        out += "\"transport_kind\":" + json_string(ch.transport_kind) + ",";
        out += "\"available_transports\":[";
        for (size_t ti = 0; ti < ch.available_transports.size(); ++ti) {
            if (ti > 0) out.push_back(',');
            const auto& opt = ch.available_transports[ti];
            out += "{\"kind\":" + json_string(opt.kind) +
                   ",\"label\":" + json_string(opt.label) +
                   ",\"link_id\":" + std::to_string(opt.link_id) +
                   ",\"active\":" + json_bool(opt.active) + "}";
        }
        out += "],";
        out += "\"video_enabled\":" + json_bool(ch.video_enabled) + ",";
        out += "\"input_enabled\":" + json_bool(ch.input_enabled) + ",";
        out += "\"lan_rtt_ms\":" + json_double(static_cast<double>(ch.lan_rtt_us) / 1000.0) + ",";
        out += "\"lan_loss_pct\":" + json_double(static_cast<double>(ch.lan_loss_ppm) / 10000.0) + ",";
        out += "\"lan_fec_recovered\":" + std::to_string(ch.lan_fec_recovered) + ",";
        out += "\"lan_silenced\":" + json_bool(ch.lan_silenced) + ",";
        out += "\"lan_fallback_reason\":" + json_string(ch.lan_active_fallback_reason) + ",";
        out += "\"lan_target_bitrate_kbps\":" + std::to_string(ch.lan_target_bitrate_kbps) + ",";
        out += "\"is_idle_static\":" + json_bool(ch.is_idle_static) + ",";
        out += "\"has_active_anomaly\":" + json_bool(ch.has_active_anomaly) + ",";
        out += "\"performance_preset\":" + json_string(ch.performance_preset) + ",";
        out += "\"priority_tier\":" + json_string(ch.priority_tier) + ",";
        out += "\"capture_new_fps\":" + (ch.capture_new_fps.has_value() ? json_double(*ch.capture_new_fps) : "null") + ",";
        out += "\"capture_idle_repeat_fps\":" + (ch.capture_idle_repeat_fps.has_value() ? json_double(*ch.capture_idle_repeat_fps) : "null") + ",";
        out += "\"encode_fps\":" + (ch.encode_fps.has_value() ? json_double(*ch.encode_fps) : "null") + ",";
        out += "\"send_fps\":" + (ch.send_fps.has_value() ? json_double(*ch.send_fps) : "null") + ",";
        out += "\"encode_ms\":" + (ch.encode_ms.has_value() ? json_double(*ch.encode_ms) : "null") + ",";
        out += "\"send_queue_depth\":" + (ch.send_queue_depth.has_value() ? std::to_string(*ch.send_queue_depth) : "null") + ",";
        out += "\"is_idle_paced\":" + json_bool(ch.is_idle_paced) + ",";
        out += "\"peer_protocol_caps\":" + std::to_string(ch.peer_protocol_caps) + ",";
        out += "\"peer_is_legacy\":" + json_bool(ch.peer_is_legacy) + ",";
        out += "\"readiness_stage\":" + std::to_string(ch.readiness_stage) + ",";
        out += "\"surface_generation\":" + std::to_string(ch.surface_generation) + ",";
        out += "\"error\":" + json_string(ch.error);
        out += "}";
    }
    out += "],";

    // pending_devices
    out += "\"pending_devices\":[";
    for (size_t i = 0; i < s.pending_connect_devices.size(); ++i) {
        if (i > 0) out.push_back(',');
        const auto& pd = s.pending_connect_devices[i];
        const std::string_view plat = deskmate::protocol::client_platform_name(pd.platform);
        out += "{";
        out += "\"id\":" + json_string(pd.id) + ",";
        out += "\"name\":" + json_string(pd.name) + ",";
        out += "\"manufacturer\":" + json_string(pd.manufacturer) + ",";
        out += "\"serial\":" + json_string(pd.serial) + ",";
        out += "\"platform\":" + json_string(std::string(plat)) + ",";
        out += "\"in_accessory_mode\":" + json_bool(pd.in_accessory_mode) + ",";
        out += "\"manual_only\":" + json_bool(pd.manual_only);
        out += "}";
    }
    out += "],";

    // paired_devices
    out += "\"paired_devices\":[";
    for (size_t i = 0; i < s.paired_devices.size(); ++i) {
        if (i > 0) out.push_back(',');
        const auto& pd = s.paired_devices[i];
        const std::string_view plat =
            deskmate::protocol::client_platform_name(pd.resolved_platform());
        const bool is_online = s.online_device_ids.count(pd.id) > 0;
        const bool is_connected = s.connected_device_ids.count(pd.id) > 0;
        const bool is_manual_disc = s.manually_disconnected_device_ids.count(pd.id) > 0;
        const bool is_passive_disc = s.passively_disconnected_device_ids.count(pd.id) > 0;
        const char* scale_id = deskmate::windows::display_scale_preset_id(pd.scale_preset);
        out += "{";
        out += "\"id\":" + json_string(pd.id) + ",";
        out += "\"default_name\":" + json_string(pd.default_name) + ",";
        out += "\"custom_name\":" + json_string(pd.custom_name) + ",";
        out += "\"serial\":" + json_string(pd.serial) + ",";
        out += "\"manufacturer\":" + json_string(pd.manufacturer) + ",";
        out += "\"platform\":" + json_string(std::string(plat)) + ",";
        out += "\"allowed\":" + json_bool(pd.allowed) + ",";
        out += "\"manual_connect_only\":" + json_bool(pd.manual_connect_only) + ",";
        out += "\"online\":" + json_bool(is_online) + ",";
        out += "\"connected\":" + json_bool(is_connected) + ",";
        out += "\"manually_disconnected\":" + json_bool(is_manual_disc) + ",";
        out += "\"passively_disconnected\":" + json_bool(is_passive_disc) + ",";
        out += "\"last_connected_epoch_s\":" + std::to_string(pd.last_connected_epoch_s) + ",";
        out += "\"last_resolution\":" + json_string(pd.last_resolution) + ",";
        if (pd.preferred_position.has_value()) {
            const char* pid = deskmate::windows::display_position_id(*pd.preferred_position);
            out += "\"preferred_position\":" + json_string(pid ? pid : "right") + ",";
        } else {
            out += "\"preferred_position\":\"\",";
        }
        out += "\"scale_preset\":" + json_string(scale_id ? scale_id : "standard") + ",";
        out += "\"scale_percent\":" + std::to_string(pd.scale_percent) + ",";
        out += "\"mirror_source_device_name\":" + json_string(pd.mirror_source_device_name);
        out += "}";
    }
    out += "],";

    // topology_displays (with Win32 EDID fallback when HostUiState is sparse)
    out += "\"topology_displays\":[";
    if (!s.topology_displays.empty()) {
        for (size_t i = 0; i < s.topology_displays.size(); ++i) {
            if (i > 0) out.push_back(',');
            const auto& d = s.topology_displays[i];
            const double scale = resolve_display_scale(d, win32_displays);
            const std::string label = resolve_display_label(d, win32_displays);
            out += "{";
            out += "\"id\":" + std::to_string(d.id) + ",";
            out += "\"name\":" + json_string(label) + ",";
            out += "\"is_primary\":" + json_bool(d.is_primary) + ",";
            out += "\"is_virtual\":" + json_bool(d.is_virtual) + ",";
            out += "\"is_deskmate_virtual\":" + json_bool(d.is_deskmate_virtual) + ",";
            out += "\"x\":" + json_double(d.x) + ",";
            out += "\"y\":" + json_double(d.y) + ",";
            out += "\"width\":" + json_double(d.width) + ",";
            out += "\"height\":" + json_double(d.height) + ",";
            out += "\"scale\":" + json_double(scale) + ",";
            out += "\"refresh_hz\":" + std::to_string(d.refresh_hz > 0 ? d.refresh_hz : 60) + ",";
            if (d.link_id != 0) {
                out += "\"linked_link_id\":" + std::to_string(d.link_id);
            } else {
                out += "\"linked_link_id\":null";
            }
            out += "}";
        }
    } else if (!win32_displays.empty()) {
        for (size_t i = 0; i < win32_displays.size(); ++i) {
            if (i > 0) out.push_back(',');
            const auto& raw = win32_displays[i];
            out += "{";
            out += "\"id\":" + std::to_string(raw.info.id) + ",";
            out += "\"name\":" + json_string(raw.info.name) + ",";
            out += "\"is_primary\":" + json_bool(raw.info.is_primary != 0) + ",";
            out += "\"is_virtual\":" + json_bool(raw.info.is_virtual != 0) + ",";
            out += "\"is_deskmate_virtual\":" + json_bool(raw.info.is_deskmate_virtual != 0) + ",";
            out += "\"x\":" + json_double(raw.info.x) + ",";
            out += "\"y\":" + json_double(raw.info.y) + ",";
            out += "\"width\":" + json_double(raw.info.width) + ",";
            out += "\"height\":" + json_double(raw.info.height) + ",";
            out += "\"scale\":" + json_double(raw.info.scale) + ",";
            out += "\"refresh_hz\":" + std::to_string(raw.refresh_hz > 0 ? raw.refresh_hz : 60) + ",";
            out += "\"linked_link_id\":null";
            out += "}";
        }
    }
    out += "],";

    // physical_displays & display_choices
    out += "\"physical_displays\":[";
    for (size_t i = 0; i < s.physical_displays.size(); ++i) {
        if (i > 0) out.push_back(',');
        const auto& c = s.physical_displays[i];
        out += "{";
        out += "\"id\":" + std::to_string(c.display_id) + ",";
        out += "\"handle\":" + std::to_string(static_cast<uint64_t>(c.handle)) + ",";
        out += "\"name\":" + json_string(c.name) + ",";
        out += "\"title\":" + json_string(c.title) + ",";
        out += "\"width\":" + std::to_string(c.width) + ",";
        out += "\"height\":" + std::to_string(c.height) + ",";
        out += "\"refresh_hz\":" + std::to_string(c.refresh_hz) + ",";
        out += "\"primary\":" + json_bool(c.primary);
        out += "}";
    }
    out += "],";

    out += "\"display_choices\":[";
    for (size_t i = 0; i < s.choices.size(); ++i) {
        if (i > 0) out.push_back(',');
        const auto& c = s.choices[i];
        out += "{";
        out += "\"id\":" + std::to_string(c.display_id) + ",";
        out += "\"handle\":" + std::to_string(static_cast<uint64_t>(c.handle)) + ",";
        out += "\"name\":" + json_string(c.name) + ",";
        out += "\"title\":" + json_string(c.title) + ",";
        out += "\"width\":" + std::to_string(c.width) + ",";
        out += "\"height\":" + std::to_string(c.height) + ",";
        out += "\"refresh_hz\":" + std::to_string(c.refresh_hz) + ",";
        out += "\"primary\":" + json_bool(c.primary);
        out += "}";
    }
    out += "],";

    if (s.selected_monitor != 0) {
        out += "\"selected_display_id\":" + std::to_string(static_cast<uint64_t>(s.selected_monitor)) + ",";
    } else {
        out += "\"selected_display_id\":null,";
    }

    // capture_and_input
    const char* default_pos_id = deskmate::windows::display_position_id(s.position);
    const char* touch_id = deskmate::windows::touch_mode_id(s.touch_input_mode);
    const char* gesture_id = deskmate::windows::multi_finger_gesture_mode_id(s.multi_finger_gesture_mode);
    out += "\"capture_and_input\":{";
    out += "\"video_enabled\":" + json_bool(s.video_enabled) + ",";
    out += "\"input_enabled\":" + json_bool(s.input_enabled) + ",";
    out += "\"clipboard_sync_enabled\":" + json_bool(s.clipboard_sync_enabled) + ",";
    out += "\"auto_virtual_display\":" + json_bool(s.auto_virtual_display) + ",";
    out += "\"window_snapback_enabled\":" + json_bool(s.window_snapback_enabled) + ",";
    out += "\"default_position\":" + json_string(default_pos_id ? default_pos_id : "right") + ",";
    out += "\"default_virtual_scale_percent\":" + std::to_string(s.default_virtual_scale_percent) + ",";
    out += "\"negotiated_refresh_label\":" + json_string(s.negotiated_refresh_label) + ",";
    out += "\"idle_fps_policy\":{\"enabled\":" + json_bool(s.idle_fps_policy_enabled) +
           ",\"idle_fps\":" + std::to_string(s.idle_fps) + ",\"active_fps\":" +
           std::to_string(s.negotiated_refresh_hz > 0 ? s.negotiated_refresh_hz : 60) +
           ",\"mode\":" +
           json_string(deskmate::windows::idle_fps_policy_mode_id(
               s.idle_fps_policy_enabled, s.idle_fps)) +
           "},";
    out += "\"touch_input_mode\":" + json_string(touch_id ? touch_id : "compatible") + ",";
    out += "\"multi_finger_gesture_mode\":" + json_string(gesture_id ? gesture_id : "three_or_four") + ",";
    out += "\"game_touch_multi_finger_gestures\":" + json_bool(s.game_touch_multi_finger_gestures) + ",";
    out += "\"pointer_speed_gain\":1.0,";
    out += "\"hardware_hdr10_supported\":" + json_bool(s.hevc_main10_available) + ",";
    out += "\"touch_capability\":{";
    out += "\"virtual_hid_available\":" + json_bool(s.touch_capability.native_touch_available) + ",";
    out += "\"fallback_active\":" + json_bool(s.touch_capability.fallback_active) + ",";
    out += "\"active_backend_label\":" + json_string(s.touch_capability.active_backend_label) + ",";
    out += "\"status_detail\":" + json_string(s.touch_capability.status_detail);
    out += "}},";

    // permissions_and_drivers
    out += "\"permissions_and_drivers\":{";
    out += "\"screen_permission\":true,";
    out += "\"input_permission\":true,";
    out += "\"is_elevated\":" + json_bool(s.is_elevated) + ",";
    out += "\"uipi_prompt_visible\":" + json_bool(s.uipi_prompt_visible) + ",";
    out += "\"uipi_prompt_title\":" + json_string(s.uipi_prompt_title) + ",";
    out += "\"uipi_prompt_detail\":" + json_string(s.uipi_prompt_detail) + ",";
    out += "\"uipi_target_name\":" + json_string(s.uipi_target_name) + ",";
    out += "\"driver_missing\":" + json_bool(s.driver_missing) + ",";
    out += "\"candidate_driver_missing\":" + json_bool(s.candidate_driver_missing) + ",";
    out += "\"driver_hint\":" + json_string(s.driver_hint) + ",";
    out += "\"has_wdi_bind_helper\":" + json_bool(s.has_wdi_bind_helper) + ",";
    out += "\"winusb_binding\":" + json_bool(s.winusb_binding) + ",";
    out += "\"winusb_bind_message\":" + json_string(s.winusb_bind_message) + ",";
    out += "\"usbdk_installed\":" + json_bool(s.usbdk_installed) + ",";
    out += "\"usbdk_active\":" + json_bool(s.usbdk_active) + ",";
    out += "\"usbdk_installing\":" + json_bool(s.usbdk_installing) + ",";
    out += "\"usbdk_install_message\":" + json_string(s.usbdk_install_message) + ",";
    out += "\"usb_conflicts\":[";
    for (size_t i = 0; i < s.usb_conflicts.size(); ++i) {
        if (i > 0) out.push_back(',');
        const auto& c = s.usb_conflicts[i];
        out += "{";
        out += "\"process_name\":" + json_string(c.process_name) + ",";
        out += "\"display_name\":" + json_string(c.display_name) + ",";
        out += "\"service_name\":" + json_string(c.service_name) + ",";
        out += "\"is_service\":" + json_bool(c.is_service);
        out += "}";
    }
    out += "],";
    out += "\"usb_conflicts_resolving\":" + json_bool(s.usb_conflicts_resolving) + ",";
    out += "\"usb_conflicts_message\":" + json_string(s.usb_conflicts_message) + ",";
    out += "\"vdd_installed\":" + json_bool(s.vdd_installed) + ",";
    out += "\"vdd_active\":" + json_bool(s.vdd_active) + ",";
    out += "\"vdd_backend_name\":" + json_string(s.vdd_backend_name) + ",";
    out += "\"vdd_status_detail\":" + json_string(s.vdd_status_detail);
    out += "},";

    // audio_mic
    out += "\"audio_mic\":{";
    out += "\"audio_target_device_ids\":";
    append_string_set(out, s.audio_target_device_ids);
    out += ",\"audio_mute_host\":" + json_bool(s.audio_mute_host) + ",";
    out += "\"audio_active\":" + json_bool(s.audio_active) + ",";
    out += "\"audio_error\":" + json_string(s.audio_error) + ",";
    out += "\"virtual_mic_installed\":" + json_bool(s.vbcable_installed) + ",";
    out += "\"virtual_mic_busy\":false,";
    out += "\"virtual_mic_device_name\":" + json_string(s.vbcable_device_name) + ",";
    out += "\"virtual_mic_status_message\":" + json_string(s.vbcable_status_detail) + ",";
    out += "\"auto_switch_default_input_for_virtual_mic\":" +
           json_bool(s.auto_switch_default_input_for_virtual_mic);
    out += "},";

    // lan
    out += "\"lan\":{";
    out += "\"enabled\":" + json_bool(s.lan_enabled) + ",";
    out += "\"running\":" + json_bool(s.lan_running) + ",";
    out += "\"tcp_port\":" + std::to_string(s.lan_tcp_port) + ",";
    out += "\"local_ip\":" + json_string(s.lan_local_ip) + ",";
    out += "\"local_ips\":";
    append_string_array(out, s.lan_local_ips);
    out += ",\"usb_ips\":";
    append_string_array(out, s.lan_usb_ips);
    out += ",\"local_interfaces\":[";
    for (size_t i = 0; i < s.lan_local_ips.size(); ++i) {
        if (i > 0) out.push_back(',');
        bool is_usb = false;
        for (const auto& u : s.lan_usb_ips) {
            if (u == s.lan_local_ips[i]) {
                is_usb = true;
                break;
            }
        }
        out += "{\"name\":" + json_string(is_usb ? "USB RNDIS" : "LAN") + ",";
        out += "\"ip\":" + json_string(s.lan_local_ips[i]) + ",";
        out += "\"is_usb\":" + json_bool(is_usb) + "}";
    }
    out += "],";
    out += "\"usb_tether_device_detected\":" + json_bool(!s.lan_usb_ips.empty()) + ",";
    out += "\"usb_tether_rndis_detected\":" + json_bool(!s.lan_usb_ips.empty()) + ",";
    out += "\"host_fingerprint\":" + json_string(s.lan_host_fingerprint) + ",";
    out += "\"pin\":" + json_string(s.lan_pin) + ",";
    out += "\"pin_locked\":" + json_bool(s.lan_pin_locked) + ",";
    out += "\"qr_remaining_seconds\":" + std::to_string(s.lan_qr_remaining_seconds) + ",";
    out += "\"qr_uri\":" + json_string(s.lan_qr_uri) + ",";
    out += "\"trusted_count\":" + std::to_string(s.lan_trusted_count) + ",";
    out += "\"trusted_devices\":[";
    for (size_t i = 0; i < s.lan_trusted_devices.size(); ++i) {
        if (i > 0) out.push_back(',');
        const auto& td = s.lan_trusted_devices[i];
        const std::string_view plat = deskmate::protocol::client_platform_name(td.platform);
        out += "{";
        out += "\"fingerprint\":" + json_string(td.fingerprint) + ",";
        out += "\"device_name\":" + json_string(td.device_name) + ",";
        out += "\"platform\":" + json_string(std::string(plat)) + ",";
        out += "\"last_seen_epoch_s\":" + std::to_string(td.last_seen_epoch_s);
        out += "}";
    }
    out += "],";
    out += "\"mdns_status\":" + json_string(s.lan_mdns_status) + ",";
    out += "\"error\":" + json_string(s.lan_error) + ",";
    out += "\"firewall_hint\":" + json_string(s.lan_firewall_hint) + ",";
    out += "\"firewall_public_missing\":" + json_bool(s.lan_firewall_public_missing) + ",";
    out += "\"firewall_fixing\":" + json_bool(s.lan_firewall_fixing) + ",";
    out += "\"firewall_fix_message\":" + json_string(s.lan_firewall_fix_message);
    out += "},";

    // usb_net (Windows uses RNDIS rather than root helper)
    out += "\"usb_net\":{";
    out += "\"supported\":false,\"installed\":false,\"enabled\":false,\"routing_mode\":\"auto\",\"status\":\"\",\"error\":null";
    out += "},";

    // update
    out += "\"update\":{";
    out += "\"current_version\":" + json_string(s.update.current_version) + ",";
    out += "\"phase\":" + json_string(update_phase_id(s.update.phase)) + ",";
    out += "\"available_version\":" + json_string_or_null(s.update.available_version) + ",";
    out += "\"release_notes\":" + json_string(s.update.release_notes) + ",";
    out += "\"release_url\":" + json_string(s.update.release_url) + ",";
    out += "\"progress\":" + json_double(s.update.progress) + ",";
    out += "\"downloaded_bytes\":" + std::to_string(s.update.downloaded_bytes) + ",";
    out += "\"total_bytes\":" + std::to_string(s.update.total_bytes) + ",";
    out += "\"status_text\":" + json_string(s.update.status_text) + ",";
    out += "\"error_message\":" + json_string(s.update.error_message) + ",";
    out += "\"auto_check_updates\":" + json_bool(s.update.auto_check_updates) + ",";
    out += "\"mirror_prefix\":" + json_string(s.update.mirror_prefix) + ",";
    out += "\"skipped_version\":" + (s.update.skipped_version.empty() ? "null" : json_string(s.update.skipped_version)) + ",";
    out += "\"is_skipped\":" + json_bool(s.update.is_skipped) + ",";
    out += "\"last_checked_text\":" + json_string(s.update.last_checked_text) + ",";
    out += "\"restart_requested\":" + json_bool(s.update.restart_requested) + ",";
    out += "\"legacy_file_count\":" + std::to_string(s.update.legacy_file_count) + ",";
    out += "\"legacy_total_bytes\":" + std::to_string(s.update.legacy_total_bytes) + ",";
    out += "\"legacy_cleanup_message\":" + json_string(s.update.legacy_cleanup_message);
    out += "},";

    // power_thermal (real Win32 GetSystemPowerStatus; thermal honestly unknown)
    out += "\"power_thermal\":{";
    out += "\"battery_percent\":" +
           (s.battery_percent.has_value()
                ? std::to_string(static_cast<unsigned>(*s.battery_percent))
                : "null") +
           ",";
    out += "\"is_charging\":" +
           (s.is_charging.has_value() ? json_bool(*s.is_charging) : "null") +
           ",";
    out += "\"thermal_pressure\":" +
           json_string(s.thermal_pressure.empty() ? "unknown" : s.thermal_pressure);
    out += "},";

    // diagnostics & recent_logs
    out += "\"diagnostic_text\":" + json_string(s.diagnostic) + ",";
    out += "\"recent_logs\":";
    append_string_array(out, s.recent_logs);

    out += "}";
    return out;
}

}  // namespace deskmate::win_shim

#endif  // DESKMATE_WIN_SHIM_REAL_BACKEND
