#include "WindowsBackendInternal.hpp"

#ifdef DESKMATE_WIN_SHIM_REAL_BACKEND

#include "deskmate/protocol.hpp"
#include "deskmate/windows/host_controller.hpp"
#include "deskmate/windows/host_state.hpp"
#include "deskmate/windows/input_injector.hpp"
#include "deskmate/windows/multi_finger_gesture.hpp"
#include "deskmate/windows/virtual_display.hpp"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <windows.h>
#include <shellapi.h>
#include <optional>
#include <string>

namespace deskmate::win_shim {

namespace {

DmHostStatus open_shell_target(const wchar_t* target, const wchar_t* verb = L"open") {
    return reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, verb, target, nullptr,
                                                  nullptr, SW_SHOWNORMAL)) > 32
               ? DM_HOST_OK : DM_HOST_ERR_INTERNAL;
}

DmHostStatus run_bundled_driver(const wchar_t* filename, const wchar_t* fallback) {
    std::wstring exe(32768, L'\0');
    const DWORD size = GetModuleFileNameW(nullptr, exe.data(), static_cast<DWORD>(exe.size()));
    if (size == 0 || size >= exe.size()) return DM_HOST_ERR_INTERNAL;
    exe.resize(size);
    const auto driver = std::filesystem::path(exe).parent_path() / L"drivers" / filename;
    std::error_code ec;
    if (std::filesystem::is_regular_file(driver, ec)) {
        return open_shell_target(driver.c_str(), L"runas");
    }
    return open_shell_target(fallback);
}

bool parse_quality_preset(const std::string& raw,
                          deskmate::protocol::StreamQualityPreset* out) {
    if (out == nullptr) return false;
    if (raw == "standard" || raw == "Standard" || raw == "smooth") {
        *out = deskmate::protocol::StreamQualityPreset::Standard;
        return true;
    }
    if (raw == "textSharp" || raw == "text_sharp" || raw == "TextSharp" ||
        raw == "high" || raw == "ultra") {
        *out = deskmate::protocol::StreamQualityPreset::TextSharp;
        return true;
    }
    return false;
}

bool parse_work_mode(int64_t raw, deskmate::protocol::WorkMode* out) {
    if (out == nullptr) return false;
    switch (raw) {
        case 1: *out = deskmate::protocol::WorkMode::ExtendedDisplay; return true;
        case 2: *out = deskmate::protocol::WorkMode::KeyboardTrackpad; return true;
        case 3: *out = deskmate::protocol::WorkMode::MirrorDisplay; return true;
        case 4: *out = deskmate::protocol::WorkMode::DrawingTablet; return true;
        default: return false;
    }
}

}  // namespace

DmHostStatus dispatch_host_controller_command(
    deskmate::windows::HostController& controller,
    const char* command_id,
    const char* args_json,
    bool* out_dirty) {
    if (command_id == nullptr || command_id[0] == '\0') {
        return DM_HOST_ERR_INVALID_ARG;
    }
    const char* args = (args_json != nullptr) ? args_json : "{}";
    if (out_dirty != nullptr) {
        *out_dirty = false;
    }
    auto mark_dirty = [&]() {
        if (out_dirty != nullptr) *out_dirty = true;
    };

    // Service & lifecycle
    if (std::strcmp(command_id, "service.set_running") == 0) {
        bool enabled = false;
        if (!json_get_bool(args, "enabled", &enabled)) return DM_HOST_ERR_INVALID_ARG;
        controller.set_service_running(enabled);
        mark_dirty();
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "service.retry") == 0) {
        controller.retry();
        mark_dirty();
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "service.set_auto_start") == 0) {
        bool enabled = false;
        if (!json_get_bool(args, "enabled", &enabled)) return DM_HOST_ERR_INVALID_ARG;
        controller.set_auto_start_service(enabled);
        mark_dirty();
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "service.set_auto_connect_on_plug") == 0) {
        bool enabled = false;
        if (!json_get_bool(args, "enabled", &enabled)) return DM_HOST_ERR_INVALID_ARG;
        controller.set_auto_connect_on_plug(enabled);
        mark_dirty();
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "service.set_launch_at_login") == 0) {
        bool enabled = false;
        if (!json_get_bool(args, "enabled", &enabled)) return DM_HOST_ERR_INVALID_ARG;
        controller.set_launch_at_login(enabled);
        mark_dirty();
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "service.open_startup_settings") == 0) {
        controller.open_startup_settings();
        return DM_HOST_OK;
    }

    // Sessions & topology
    if (std::strcmp(command_id, "session.select_link") == 0) {
        uint64_t link_id = 0;
        if (!json_get_uint64(args, "link_id", &link_id)) return DM_HOST_ERR_INVALID_ARG;
        controller.select_link(link_id);
        mark_dirty();
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "session.disconnect_link") == 0 ||
        std::strcmp(command_id, "session.disconnect") == 0) {
        uint64_t link_id = 0;
        if (!json_get_uint64(args, "link_id", &link_id)) return DM_HOST_ERR_INVALID_ARG;
        controller.disconnect_link(link_id);
        mark_dirty();
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "session.set_position") == 0) {
        uint64_t link_id = 0;
        std::string pos_str;
        if (!json_get_uint64(args, "link_id", &link_id) ||
            !json_get_string(args, "position", &pos_str)) {
            return DM_HOST_ERR_INVALID_ARG;
        }
        auto pos = deskmate::windows::display_position_from_id(pos_str);
        if (!pos.has_value()) return DM_HOST_ERR_INVALID_ARG;
        controller.set_link_position(link_id, *pos);
        mark_dirty();
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "session.set_work_mode") == 0) {
        uint64_t link_id = 0;
        int64_t mode_raw = 0;
        if (!json_get_uint64(args, "link_id", &link_id) ||
            !json_get_int64(args, "mode", &mode_raw)) {
            return DM_HOST_ERR_INVALID_ARG;
        }
        deskmate::protocol::WorkMode mode{};
        if (!parse_work_mode(mode_raw, &mode)) return DM_HOST_ERR_INVALID_ARG;
        controller.set_link_work_mode(link_id, mode);
        mark_dirty();
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "session.set_scale_preset") == 0) {
        uint64_t link_id = 0;
        std::string preset_str;
        if (!json_get_uint64(args, "link_id", &link_id) ||
            !json_get_string(args, "preset", &preset_str)) {
            return DM_HOST_ERR_INVALID_ARG;
        }
        auto preset = deskmate::windows::display_scale_preset_from_id(preset_str);
        if (!preset.has_value()) return DM_HOST_ERR_INVALID_ARG;
        controller.set_link_scale_preset(link_id, *preset);
        mark_dirty();
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "session.set_scale_percent") == 0) {
        uint64_t link_id = 0;
        int64_t percent = 0;
        if (!json_get_uint64(args, "link_id", &link_id) ||
            !json_get_int64(args, "percent", &percent)) {
            return DM_HOST_ERR_INVALID_ARG;
        }
        controller.set_link_scale_percent(link_id, static_cast<int>(percent));
        mark_dirty();
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "session.set_mirror_source") == 0) {
        uint64_t link_id = 0;
        std::string device_name;
        if (!json_get_uint64(args, "link_id", &link_id)) return DM_HOST_ERR_INVALID_ARG;
        uint64_t display_id = 0;
        if (json_get_uint64(args, "display_id", &display_id)) {
            const auto snapshot = controller.snapshot_ui_state();
            const auto& displays = snapshot.physical_displays;
            const auto it = std::find_if(displays.begin(), displays.end(),
                [display_id](const auto& display) { return display.display_id == display_id; });
            if (it == displays.end()) return DM_HOST_ERR_INVALID_ARG;
            device_name = it->name;
        } else {
            json_get_string(args, "device_name", &device_name);
        }
        controller.set_link_mirror_source(link_id, device_name);
        mark_dirty();
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "session.set_quality_preset") == 0) {
        uint64_t link_id = 0;
        std::string preset_str;
        if (!json_get_uint64(args, "link_id", &link_id) ||
            !json_get_string(args, "preset", &preset_str)) {
            return DM_HOST_ERR_INVALID_ARG;
        }
        deskmate::protocol::StreamQualityPreset preset{};
        if (!parse_quality_preset(preset_str, &preset)) return DM_HOST_ERR_INVALID_ARG;
        controller.set_link_quality_preset(link_id, preset);
        mark_dirty();
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "session.toggle_mic") == 0) {
        uint64_t link_id = 0;
        if (!json_get_uint64(args, "link_id", &link_id)) return DM_HOST_ERR_INVALID_ARG;
        controller.toggle_link_mic(link_id);
        mark_dirty();
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "session.set_video_enabled") == 0) {
        uint64_t link_id = 0;
        bool enabled = false;
        if (!json_get_uint64(args, "link_id", &link_id) ||
            !json_get_bool(args, "enabled", &enabled)) {
            return DM_HOST_ERR_INVALID_ARG;
        }
        controller.set_link_video_enabled(link_id, enabled);
        mark_dirty();
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "session.set_input_enabled") == 0) {
        uint64_t link_id = 0;
        bool enabled = false;
        if (!json_get_uint64(args, "link_id", &link_id) ||
            !json_get_bool(args, "enabled", &enabled)) {
            return DM_HOST_ERR_INVALID_ARG;
        }
        controller.set_link_input_enabled(link_id, enabled);
        mark_dirty();
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "session.switch_transport") == 0) {
        uint64_t link_id = 0;
        std::string target_transport;
        if (!json_get_uint64(args, "link_id", &link_id) ||
            !json_get_string(args, "target_transport", &target_transport)) {
            return DM_HOST_ERR_INVALID_ARG;
        }
        const int rc = controller.switch_link_transport(link_id, target_transport);
        if (rc == 0) {
            mark_dirty();
            return DM_HOST_OK;
        }
        if (rc == -2) {
            return DM_HOST_ERR_NOT_SUPPORTED;
        }
        return DM_HOST_ERR_INVALID_ARG;
    }
    if (std::strcmp(command_id, "display.set_auto_virtual") == 0) {
        bool enabled = false;
        if (!json_get_bool(args, "enabled", &enabled)) return DM_HOST_ERR_INVALID_ARG;
        controller.set_auto_virtual_display(enabled);
        mark_dirty();
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "display.set_window_snapback") == 0) {
        bool enabled = false;
        if (!json_get_bool(args, "enabled", &enabled)) return DM_HOST_ERR_INVALID_ARG;
        controller.set_window_snapback_enabled(enabled);
        mark_dirty();
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "display.set_default_position") == 0) {
        std::string pos_str;
        if (!json_get_string(args, "position", &pos_str)) return DM_HOST_ERR_INVALID_ARG;
        auto pos = deskmate::windows::display_position_from_id(pos_str);
        if (!pos.has_value()) return DM_HOST_ERR_INVALID_ARG;
        controller.set_default_position(*pos);
        mark_dirty();
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "display.set_default_virtual_scale") == 0) {
        int64_t percent = 0;
        if (!json_get_int64(args, "percent", &percent)) return DM_HOST_ERR_INVALID_ARG;
        controller.set_default_virtual_scale_percent(static_cast<int>(percent));
        mark_dirty();
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "display.choose_source") == 0) {
        uint64_t handle = 0;
        json_get_uint64(args, "handle", &handle);
        controller.choose_monitor(static_cast<std::uintptr_t>(handle));
        mark_dirty();
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "displays.refresh") == 0 ||
        std::strcmp(command_id, "display.refresh") == 0) {
        controller.refresh_displays();
        mark_dirty();
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "display.set_idle_fps_policy") == 0 ||
        std::strcmp(command_id, "capture.set_idle_fps_policy") == 0) {
        bool enabled = true;
        const bool has_enabled = json_get_bool(args, "enabled", &enabled);
        std::string mode;
        const bool has_mode = json_get_string(args, "mode", &mode);
        int64_t idle_fps = 0;
        const bool has_idle = json_get_int64(args, "idle_fps", &idle_fps);
        int64_t active_fps = 0;
        if (json_get_int64(args, "active_fps", &active_fps) &&
            (active_fps < 1 || active_fps > 240)) {
            return DM_HOST_ERR_INVALID_ARG;
        }
        if (has_mode && mode == "auto") {
            controller.set_idle_fps_policy(true, -2);
            mark_dirty();
            return DM_HOST_OK;
        }
        if (has_mode && mode == "off") {
            controller.set_idle_fps_policy(false, 0);
            mark_dirty();
            return DM_HOST_OK;
        }
        if (has_mode && mode == "match_target") {
            controller.set_idle_fps_policy(true, -1);
            mark_dirty();
            return DM_HOST_OK;
        }
        if (has_idle && idle_fps == -2) {
            if (has_enabled && !enabled) {
                return DM_HOST_ERR_INVALID_ARG;
            }
            controller.set_idle_fps_policy(true, -2);
            mark_dirty();
            return DM_HOST_OK;
        }
        if (!has_idle || (enabled && idle_fps == 0) || idle_fps < -2 ||
            idle_fps > 120 || (!enabled && idle_fps != 0)) {
            return DM_HOST_ERR_INVALID_ARG;
        }
        controller.set_idle_fps_policy(enabled, static_cast<int>(idle_fps));
        mark_dirty();
        return DM_HOST_OK;
    }

    // Performance presets & multi-device priority scheduling
    if (std::strcmp(command_id, "perf.set_preset") == 0) {
        std::string preset;
        if (!json_get_string(args, "preset", &preset) ||
            !controller.set_global_performance_preset(preset)) {
            return DM_HOST_ERR_INVALID_ARG;
        }
        mark_dirty();
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "perf.set_device_preset") == 0) {
        std::string device_id;
        json_get_string(args, "device_id", &device_id);
        uint64_t link_id = 0;
        json_get_uint64(args, "link_id", &link_id);
        if (device_id.empty() && link_id == 0) {
            return DM_HOST_ERR_INVALID_ARG;
        }
        std::string preset_str;
        bool is_null = false;
        std::optional<std::string> preset_opt;
        if (json_get_string(args, "preset", &preset_str, &is_null)) {
            if (!is_null && !preset_str.empty() && preset_str != "global") {
                preset_opt = preset_str;
            }
        }
        if (!controller.set_device_performance_preset(device_id, link_id, preset_opt)) {
            return DM_HOST_ERR_INVALID_ARG;
        }
        mark_dirty();
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "session.set_priority_tier") == 0) {
        std::string device_id;
        json_get_string(args, "device_id", &device_id);
        uint64_t link_id = 0;
        json_get_uint64(args, "link_id", &link_id);
        std::string priority;
        if ((device_id.empty() && link_id == 0) ||
            !json_get_string(args, "priority", &priority) ||
            !controller.set_device_priority_tier(device_id, link_id, priority)) {
            return DM_HOST_ERR_INVALID_ARG;
        }
        mark_dirty();
        return DM_HOST_OK;
    }

    // Capture & clipboard
    if (std::strcmp(command_id, "capture.set_video_enabled") == 0) {
        bool enabled = false;
        if (!json_get_bool(args, "enabled", &enabled)) return DM_HOST_ERR_INVALID_ARG;
        controller.set_video_enabled(enabled);
        mark_dirty();
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "capture.set_input_enabled") == 0) {
        bool enabled = false;
        if (!json_get_bool(args, "enabled", &enabled)) return DM_HOST_ERR_INVALID_ARG;
        controller.set_input_enabled(enabled);
        mark_dirty();
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "clipboard.set_sync_enabled") == 0) {
        bool enabled = false;
        if (!json_get_bool(args, "enabled", &enabled)) return DM_HOST_ERR_INVALID_ARG;
        controller.set_clipboard_sync_enabled(enabled);
        mark_dirty();
        return DM_HOST_OK;
    }

    // Devices
    if (std::strcmp(command_id, "device.connect_pending") == 0) {
        std::string device_id;
        if (!json_get_string(args, "device_id", &device_id)) return DM_HOST_ERR_INVALID_ARG;
        controller.connect_pending_device(device_id);
        mark_dirty();
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "device.reconnect") == 0) {
        std::string device_id;
        json_get_string(args, "device_id", &device_id);
        controller.reconnect_device(device_id);
        mark_dirty();
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "device.set_allowed") == 0) {
        std::string device_id;
        bool allowed = false;
        if (!json_get_string(args, "device_id", &device_id) ||
            !json_get_bool(args, "allowed", &allowed)) {
            return DM_HOST_ERR_INVALID_ARG;
        }
        controller.set_device_allowed(device_id, allowed);
        mark_dirty();
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "device.set_manual_only") == 0) {
        std::string device_id;
        bool manual_only = false;
        if (!json_get_string(args, "device_id", &device_id) ||
            !json_get_bool(args, "manual_only", &manual_only)) {
            return DM_HOST_ERR_INVALID_ARG;
        }
        controller.set_device_manual_connect_only(device_id, manual_only);
        mark_dirty();
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "device.set_preferred_position") == 0) {
        std::string device_id;
        std::string pos_str;
        bool is_null = false;
        if (!json_get_string(args, "device_id", &device_id)) return DM_HOST_ERR_INVALID_ARG;
        std::optional<deskmate::windows::DisplayPosition> pos;
        if (json_get_string(args, "position", &pos_str, &is_null) && !is_null) {
            pos = deskmate::windows::display_position_from_id(pos_str);
            if (!pos.has_value()) return DM_HOST_ERR_INVALID_ARG;
        }
        controller.set_device_preferred_position(device_id, pos);
        mark_dirty();
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "device.rename") == 0) {
        std::string device_id;
        std::string name;
        if (!json_get_string(args, "device_id", &device_id) ||
            !json_get_string(args, "name", &name)) {
            return DM_HOST_ERR_INVALID_ARG;
        }
        controller.rename_device(device_id, name);
        mark_dirty();
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "device.remove") == 0) {
        std::string device_id;
        if (!json_get_string(args, "device_id", &device_id)) return DM_HOST_ERR_INVALID_ARG;
        controller.remove_device(device_id);
        mark_dirty();
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "device.refresh") == 0) {
        controller.refresh_devices();
        mark_dirty();
        return DM_HOST_OK;
    }

    // LAN
    if (std::strcmp(command_id, "lan.set_enabled") == 0) {
        bool enabled = false;
        if (!json_get_bool(args, "enabled", &enabled)) return DM_HOST_ERR_INVALID_ARG;
        controller.set_lan_service_enabled(enabled);
        mark_dirty();
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "lan.select_ip") == 0) {
        std::string ip;
        if (!json_get_string(args, "ip", &ip)) return DM_HOST_ERR_INVALID_ARG;
        controller.set_lan_preferred_ip(ip);
        mark_dirty();
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "lan.refresh_pairing") == 0 ||
        std::strcmp(command_id, "lan.refresh_pin") == 0) {
        controller.refresh_lan_pairing();
        mark_dirty();
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "lan.revoke_device") == 0) {
        std::string fp;
        if (!json_get_string(args, "fingerprint", &fp)) return DM_HOST_ERR_INVALID_ARG;
        const bool ok = controller.revoke_lan_device(fp);
        mark_dirty();
        return ok ? DM_HOST_OK : DM_HOST_ERR_INTERNAL;
    }
    if (std::strcmp(command_id, "lan.clear_trusted") == 0) {
        const bool ok = controller.clear_lan_trusted_devices();
        mark_dirty();
        return ok ? DM_HOST_OK : DM_HOST_ERR_INTERNAL;
    }
    if (std::strcmp(command_id, "lan.fix_firewall") == 0 ||
        std::strcmp(command_id, "windows.fix_firewall") == 0) {
        controller.fix_lan_firewall_async();
        mark_dirty();
        return DM_HOST_OK;
    }

    // Audio & virtual mic
    if (std::strcmp(command_id, "audio.set_device_enabled") == 0) {
        std::string device_id;
        bool enabled = false;
        if (!json_get_string(args, "device_id", &device_id) ||
            !json_get_bool(args, "enabled", &enabled)) {
            return DM_HOST_ERR_INVALID_ARG;
        }
        controller.set_audio_device_enabled(device_id, enabled);
        mark_dirty();
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "audio.set_mute_host") == 0) {
        bool muted = false;
        if (!json_get_bool(args, "muted", &muted)) return DM_HOST_ERR_INVALID_ARG;
        controller.set_audio_mute_host(muted);
        mark_dirty();
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "audio.set_auto_switch_mic") == 0) {
        bool enabled = false;
        if (!json_get_bool(args, "enabled", &enabled)) return DM_HOST_ERR_INVALID_ARG;
        controller.set_auto_switch_default_input_for_virtual_mic(enabled);
        mark_dirty();
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "mic.install_driver") == 0 ||
        std::strcmp(command_id, "audio.install_virtual_mic") == 0) {
        controller.refresh_virtual_mic_driver();
        mark_dirty();
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "mic.uninstall_driver") == 0 ||
        std::strcmp(command_id, "audio.uninstall_virtual_mic") == 0) {
        // VB-Cable on Windows is installed/uninstalled via its external installer.
        controller.refresh_virtual_mic_driver();
        mark_dirty();
        return DM_HOST_OK;
    }

    // Touch & gestures
    if (std::strcmp(command_id, "touch.set_mode") == 0) {
        std::string mode_str;
        if (!json_get_string(args, "mode", &mode_str)) return DM_HOST_ERR_INVALID_ARG;
        controller.set_touch_input_mode(deskmate::windows::touch_mode_from_id(mode_str));
        mark_dirty();
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "touch.set_gesture_mode") == 0) {
        std::string mode_str;
        if (!json_get_string(args, "mode", &mode_str)) return DM_HOST_ERR_INVALID_ARG;
        controller.set_multi_finger_gesture_mode(
            deskmate::windows::multi_finger_gesture_mode_from_id(mode_str));
        mark_dirty();
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "touch.set_game_multi_finger") == 0) {
        bool enabled = false;
        if (!json_get_bool(args, "enabled", &enabled)) return DM_HOST_ERR_INVALID_ARG;
        controller.set_game_touch_multi_finger_gestures(enabled);
        mark_dirty();
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "touch.set_pointer_speed_gain") == 0) {
        double gain = 1.0;
        if (!json_get_double(args, "gain", &gain) || gain <= 0.0 || gain > 5.0) {
            return DM_HOST_ERR_INVALID_ARG;
        }
        // Windows trackpad sensitivity is configured via OS pointer settings.
        mark_dirty();
        return DM_HOST_OK;
    }

    // Permissions (macOS-only prompts; clean no-op on Windows)
    if (std::strcmp(command_id, "permission.open") == 0 ||
        std::strcmp(command_id, "permission.request_accessibility") == 0) {
        return DM_HOST_OK;
    }

    // Drivers & UIPI
    if (std::strcmp(command_id, "driver.install_vdd") == 0) {
        return run_bundled_driver(L"parsec-vdd-0.45.0.0-setup.exe",
                                  L"https://github.com/nomi-san/parsec-vdd/releases/latest");
    }
    if (std::strcmp(command_id, "driver.open_zadig") == 0) {
        return run_bundled_driver(L"zadig-2.9.exe", L"https://zadig.akeo.ie/");
    }
    if (std::strcmp(command_id, "driver.open_display_settings") == 0) {
        return open_shell_target(L"ms-settings:display");
    }
    if (std::strcmp(command_id, "driver.bind_winusb") == 0) {
        controller.bind_winusb_driver();
        mark_dirty();
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "driver.install_usbdk") == 0) {
        controller.install_usbdk_driver();
        mark_dirty();
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "driver.scan_usb_conflicts") == 0) {
        controller.scan_usb_conflicts_now();
        mark_dirty();
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "driver.resolve_usb_conflicts") == 0) {
        controller.resolve_usb_conflicts();
        mark_dirty();
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "driver.dismiss_usb_conflicts") == 0) {
        controller.dismiss_usb_conflicts();
        mark_dirty();
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "uipi.dismiss_prompt") == 0) {
        controller.dismiss_uipi_prompt();
        mark_dirty();
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "uipi.elevated_restart") == 0) {
        const bool ok = controller.trigger_elevated_restart();
        mark_dirty();
        return ok ? DM_HOST_OK : DM_HOST_ERR_INTERNAL;
    }

    // Updates
    if (std::strcmp(command_id, "update.check") == 0) {
        bool manual = true;
        json_get_bool(args, "manual", &manual);
        controller.check_for_updates(manual);
        mark_dirty();
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "update.skip") == 0) {
        controller.skip_available_update();
        mark_dirty();
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "update.clear_skip") == 0) {
        controller.clear_skipped_update();
        mark_dirty();
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "update.install") == 0) {
        controller.install_available_update();
        mark_dirty();
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "update.set_auto_check") == 0) {
        bool enabled = false;
        if (!json_get_bool(args, "enabled", &enabled)) return DM_HOST_ERR_INVALID_ARG;
        controller.set_auto_check_updates(enabled);
        mark_dirty();
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "update.set_mirror_prefix") == 0) {
        std::string prefix;
        if (!json_get_string(args, "prefix", &prefix)) return DM_HOST_ERR_INVALID_ARG;
        controller.set_update_mirror_prefix(prefix);
        mark_dirty();
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "update.cleanup_legacy") == 0) {
        controller.cleanup_legacy_update_files();
        mark_dirty();
        return DM_HOST_OK;
    }

    // Theme/UI persistence forwarding (optional)
    if (std::strcmp(command_id, "ui.set_theme_mode") == 0) {
        std::string mode;
        if (!json_get_string(args, "mode", &mode)) return DM_HOST_ERR_INVALID_ARG;
        controller.set_ui_theme_mode(mode);
        mark_dirty();
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "ui.set_accent_preset") == 0) {
        std::string preset;
        if (!json_get_string(args, "preset", &preset)) return DM_HOST_ERR_INVALID_ARG;
        controller.set_ui_accent_preset(preset);
        mark_dirty();
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "ui.set_reduce_motion") == 0) {
        bool enabled = false;
        if (!json_get_bool(args, "enabled", &enabled)) return DM_HOST_ERR_INVALID_ARG;
        controller.set_ui_reduce_motion(enabled);
        mark_dirty();
        return DM_HOST_OK;
    }

    return DM_HOST_ERR_NOT_SUPPORTED;
}

}  // namespace deskmate::win_shim

#endif  // DESKMATE_WIN_SHIM_REAL_BACKEND
