#include "WindowsBackendInternal.hpp"
#ifdef DESKMATE_WIN_SHIM_REAL_BACKEND
#include "WindowsHostEvents.hpp"
#endif

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <new>
#include <string>
#include <thread>
#include <utility>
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

#ifdef DESKMATE_WIN_SHIM_REAL_BACKEND
#include "deskmate/windows/capture_encoder.hpp"
#include "deskmate/windows/host_controller.hpp"
#endif

/*
 * DeskMate Windows Native Shim (Phase 1B — ABI v2).
 *
 * Supports two compile-time modes via CMake option `DESKMATE_WIN_SHIM_REAL_BACKEND`:
 *   - OFF (default): Lightweight Win32 DisplayConfig/Monitor shim (fast unit tests).
 *   - ON  (Phase 1B): Real `deskmate::windows::HostController` engine backed by
 *     `deskmate_windows_backend.lib` (36 non-UI `.cpp` files including
 *     `virtual_mic.cpp` & `studio_ui_model.cpp`, linked with `dwmapi.lib`,
 *     zero `d2d1`/`dwrite`) and MSVC `libusb-1.0.lib`.
 */

namespace deskmate::win_shim {

uint64_t now_epoch_ms() {
    using namespace std::chrono;
    return static_cast<uint64_t>(
        duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count());
}

void copy_cstr(char* dst, size_t cap, const char* src) {
    if (dst == nullptr || cap == 0) {
        return;
    }
    if (src == nullptr) {
        dst[0] = '\0';
        return;
    }
    const size_t len = std::strlen(src);
    const size_t copy_len = len < (cap - 1) ? len : (cap - 1);
    if (copy_len > 0) {
        std::memcpy(dst, src, copy_len);
    }
    dst[copy_len] = '\0';
}

uint64_t fnv1a_64(const std::string& data) {
    uint64_t h = 14695981039346656037ULL;
    for (unsigned char c : data) {
        h ^= static_cast<uint64_t>(c);
        h *= 1099511628211ULL;
    }
    return h;
}

std::string json_escape(const std::string& input) {
    std::string out;
    out.reserve(input.size() + 8);
    for (unsigned char c : input) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8]{};
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    return out;
}

std::string json_string(const std::string& value) {
    std::string out;
    out.reserve(value.size() + 2);
    out.push_back('"');
    out += json_escape(value);
    out.push_back('"');
    return out;
}

std::string json_string_or_null(const std::string& value) {
    return value.empty() ? std::string("null") : json_string(value);
}

std::string json_bool(bool value) {
    return value ? "true" : "false";
}

std::string json_double(double value) {
    char buf[64]{};
    std::snprintf(buf, sizeof(buf), "%.2f", value);
    return buf;
}

namespace {

const char* find_json_value_start(const char* json, const char* key) {
    if (json == nullptr || key == nullptr || key[0] == '\0') {
        return nullptr;
    }
    std::string needle;
    needle.reserve(std::strlen(key) + 2);
    needle.push_back('"');
    needle += key;
    needle.push_back('"');

    const char* p = json;
    while ((p = std::strstr(p, needle.c_str())) != nullptr) {
        const char* after = p + needle.size();
        while (*after == ' ' || *after == '\t' || *after == '\r' || *after == '\n') {
            ++after;
        }
        if (*after == ':') {
            ++after;
            while (*after == ' ' || *after == '\t' || *after == '\r' || *after == '\n') {
                ++after;
            }
            return after;
        }
        p = after;
    }
    return nullptr;
}

}  // namespace

bool json_get_bool(const char* json, const char* key, bool* out_value) {
    if (out_value == nullptr) return false;
    const char* p = find_json_value_start(json, key);
    if (p == nullptr) return false;
    if (std::strncmp(p, "true", 4) == 0) {
        *out_value = true;
        return true;
    }
    if (std::strncmp(p, "false", 5) == 0) {
        *out_value = false;
        return true;
    }
    return false;
}

bool json_get_int64(const char* json, const char* key, int64_t* out_value) {
    if (out_value == nullptr) return false;
    const char* p = find_json_value_start(json, key);
    if (p == nullptr) return false;
    char* end = nullptr;
    const long long val = std::strtoll(p, &end, 10);
    if (end == p) return false;
    *out_value = static_cast<int64_t>(val);
    return true;
}

bool json_get_uint64(const char* json, const char* key, uint64_t* out_value) {
    if (out_value == nullptr) return false;
    const char* p = find_json_value_start(json, key);
    if (p == nullptr || *p == '-') return false;
    char* end = nullptr;
    const unsigned long long val = std::strtoull(p, &end, 10);
    if (end == p) return false;
    *out_value = static_cast<uint64_t>(val);
    return true;
}

bool json_get_double(const char* json, const char* key, double* out_value) {
    if (out_value == nullptr) return false;
    const char* p = find_json_value_start(json, key);
    if (p == nullptr) return false;
    char* end = nullptr;
    const double val = std::strtod(p, &end);
    if (end == p) return false;
    *out_value = val;
    return true;
}

bool json_get_string(const char* json,
                     const char* key,
                     std::string* out_value,
                     bool* out_is_null) {
    if (out_is_null != nullptr) *out_is_null = false;
    const char* p = find_json_value_start(json, key);
    if (p == nullptr) return false;
    if (std::strncmp(p, "null", 4) == 0) {
        if (out_is_null != nullptr) *out_is_null = true;
        if (out_value != nullptr) out_value->clear();
        return true;
    }
    if (*p != '"') return false;
    ++p;
    std::string decoded;
    while (*p != '\0' && *p != '"') {
        if (*p == '\\' && p[1] != '\0') {
            ++p;
            switch (*p) {
                case '"': decoded.push_back('"'); break;
                case '\\': decoded.push_back('\\'); break;
                case '/': decoded.push_back('/'); break;
                case 'b': decoded.push_back('\b'); break;
                case 'f': decoded.push_back('\f'); break;
                case 'n': decoded.push_back('\n'); break;
                case 'r': decoded.push_back('\r'); break;
                case 't': decoded.push_back('\t'); break;
                default: decoded.push_back(*p); break;
            }
        } else {
            decoded.push_back(*p);
        }
        ++p;
    }
    if (*p != '"') return false;
    if (out_value != nullptr) {
        *out_value = std::move(decoded);
    }
    return true;
}

#ifdef _WIN32
std::string wide_to_utf8(const wchar_t* wstr) {
    if (wstr == nullptr || wstr[0] == L'\0') {
        return {};
    }
    const int needed = WideCharToMultiByte(CP_UTF8, 0, wstr, -1, nullptr, 0, nullptr, nullptr);
    if (needed <= 1) {
        return {};
    }
    std::string out(static_cast<size_t>(needed - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wstr, -1, out.data(), needed, nullptr, nullptr);
    return out;
}

std::string query_computer_name() {
    wchar_t buf[MAX_COMPUTERNAME_LENGTH + 1]{};
    DWORD len = MAX_COMPUTERNAME_LENGTH + 1;
    if (GetComputerNameW(buf, &len) && len > 0) {
        return wide_to_utf8(buf);
    }
    wchar_t env_buf[256]{};
    const DWORD env_len = GetEnvironmentVariableW(L"COMPUTERNAME", env_buf, 256);
    if (env_len > 0 && env_len < 256) {
        return wide_to_utf8(env_buf);
    }
    return "Windows";
}

namespace {

uint32_t hash_device_name(const wchar_t* name, uint32_t fallback_index) {
    if (name == nullptr || name[0] == L'\0') {
        return fallback_index;
    }
    uint32_t hash = 2166136261u;
    for (const wchar_t* p = name; *p != L'\0'; ++p) {
        hash ^= static_cast<uint32_t>(*p);
        hash *= 16777619u;
    }
    return hash == 0 ? fallback_index : hash;
}

bool contains_ascii_ci(const std::string& haystack, const char* needle) {
    if (needle == nullptr || needle[0] == '\0') {
        return false;
    }
    const size_t nlen = std::strlen(needle);
    if (haystack.size() < nlen) {
        return false;
    }
    for (size_t i = 0; i + nlen <= haystack.size(); ++i) {
        bool match = true;
        for (size_t j = 0; j < nlen; ++j) {
            char a = haystack[i + j];
            char b = needle[j];
            if (a >= 'A' && a <= 'Z') a = static_cast<char>(a - 'A' + 'a');
            if (b >= 'A' && b <= 'Z') b = static_cast<char>(b - 'A' + 'a');
            if (a != b) {
                match = false;
                break;
            }
        }
        if (match) {
            return true;
        }
    }
    return false;
}

double query_monitor_scale(HMONITOR monitor) {
    UINT dpi_x = 96;
    UINT dpi_y = 96;
    if (SUCCEEDED(GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpi_x, &dpi_y)) &&
        dpi_x > 0) {
        return static_cast<double>(dpi_x) / 96.0;
    }
    return 1.0;
}

struct EnumContext {
    std::vector<RawDisplayEntry>* items{nullptr};
    const std::vector<std::pair<std::wstring, DisplayConfigTargetInfo>>* ccd_names{nullptr};
    uint32_t next_fallback_id{1};
};

BOOL CALLBACK monitor_enum_proc(HMONITOR monitor, HDC, LPRECT, LPARAM context) {
    auto* ctx = reinterpret_cast<EnumContext*>(context);
    if (ctx == nullptr || ctx->items == nullptr) {
        return FALSE;
    }

    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(monitor, &info)) {
        return TRUE;
    }

    RawDisplayEntry raw{};
    DmDisplayInfo& entry = raw.info;
    entry.id = hash_device_name(info.szDevice, ctx->next_fallback_id++);
    entry.is_primary = (info.dwFlags & MONITORINFOF_PRIMARY) != 0 ? 1u : 0u;
    entry.scale = query_monitor_scale(monitor);

    const double px_left = static_cast<double>(info.rcMonitor.left);
    const double px_top = static_cast<double>(info.rcMonitor.top);
    const double px_width = static_cast<double>(info.rcMonitor.right - info.rcMonitor.left);
    const double px_height = static_cast<double>(info.rcMonitor.bottom - info.rcMonitor.top);
    entry.x = px_left / entry.scale;
    entry.y = px_top / entry.scale;
    entry.width = px_width / entry.scale;
    entry.height = px_height / entry.scale;

    DEVMODEW mode{};
    mode.dmSize = sizeof(mode);
    if (EnumDisplaySettingsW(info.szDevice, ENUM_CURRENT_SETTINGS, &mode) != 0 &&
        mode.dmDisplayFrequency > 1) {
        raw.refresh_hz = static_cast<int>(mode.dmDisplayFrequency);
    }

    std::string ccd_friendly;
    std::string ccd_path;
    if (ctx->ccd_names != nullptr) {
        for (const auto& [gdi_name, target_info] : *ctx->ccd_names) {
            if (_wcsicmp(gdi_name.c_str(), info.szDevice) == 0) {
                if (ccd_friendly.empty() && !target_info.friendly_name.empty()) {
                    ccd_friendly = target_info.friendly_name;
                }
                if (ccd_path.empty() && !target_info.device_path.empty()) {
                    ccd_path = target_info.device_path;
                }
                break;
            }
        }
    }

    std::string adapter_name;
    std::string adapter_id;
    DISPLAY_DEVICEW adapter_dd{};
    adapter_dd.cb = sizeof(adapter_dd);
    for (DWORD idx = 0; EnumDisplayDevicesW(nullptr, idx, &adapter_dd, 0); ++idx) {
        if (_wcsicmp(adapter_dd.DeviceName, info.szDevice) == 0) {
            adapter_name = wide_to_utf8(adapter_dd.DeviceString);
            adapter_id = wide_to_utf8(adapter_dd.DeviceID);
            break;
        }
        ZeroMemory(&adapter_dd, sizeof(adapter_dd));
        adapter_dd.cb = sizeof(adapter_dd);
    }

    std::string monitor_name;
    DISPLAY_DEVICEW mon_dd{};
    mon_dd.cb = sizeof(mon_dd);
    if (EnumDisplayDevicesW(info.szDevice, 0, &mon_dd, 0)) {
        monitor_name = wide_to_utf8(mon_dd.DeviceString);
    }

    const bool is_virtual =
        contains_ascii_ci(ccd_friendly, "parsec virtual") ||
        contains_ascii_ci(ccd_path, "parsec") ||
        contains_ascii_ci(adapter_name, "parsec virtual") ||
        contains_ascii_ci(adapter_name, "virtual display") ||
        contains_ascii_ci(adapter_id, "parsec") ||
        contains_ascii_ci(adapter_name, "iddsample");
    entry.is_virtual = is_virtual ? 1u : 0u;
    entry.is_deskmate_virtual =
        (contains_ascii_ci(ccd_friendly, "deskmate") ||
         contains_ascii_ci(adapter_name, "deskmate"))
            ? 1u
            : 0u;

    std::string label;
    if (!ccd_friendly.empty()) {
        label = ccd_friendly;
    } else if (is_virtual && !adapter_name.empty()) {
        label = adapter_name;
    } else if (!monitor_name.empty() && monitor_name != "Generic PnP Monitor") {
        label = monitor_name;
    } else if (!adapter_name.empty()) {
        label = adapter_name;
    } else {
        label = wide_to_utf8(info.szDevice);
    }
    copy_cstr(entry.name, sizeof(entry.name), label.c_str());

    ctx->items->push_back(raw);
    return TRUE;
}

}  // namespace

std::vector<std::pair<std::wstring, DisplayConfigTargetInfo>>
query_active_display_config_names() {
    std::vector<std::pair<std::wstring, DisplayConfigTargetInfo>> result;
    std::vector<DISPLAYCONFIG_PATH_INFO> paths;
    std::vector<DISPLAYCONFIG_MODE_INFO> modes;

    bool ok = false;
    for (int attempt = 0; attempt < 4; ++attempt) {
        UINT32 path_count = 0;
        UINT32 mode_count = 0;
        if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS,
                                        &path_count, &mode_count) != ERROR_SUCCESS) {
            return result;
        }
        if (path_count == 0) {
            return result;
        }
        paths.assign(path_count, DISPLAYCONFIG_PATH_INFO{});
        modes.assign(mode_count, DISPLAYCONFIG_MODE_INFO{});
        const LONG rc = QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &path_count,
                                           paths.data(), &mode_count, modes.data(),
                                           nullptr);
        if (rc == ERROR_SUCCESS) {
            paths.resize(path_count);
            ok = true;
            break;
        }
        if (rc != ERROR_INSUFFICIENT_BUFFER) {
            return result;
        }
    }
    if (!ok) {
        return result;
    }

    for (const auto& path : paths) {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME src_name{};
        src_name.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
        src_name.header.size = sizeof(src_name);
        src_name.header.adapterId = path.sourceInfo.adapterId;
        src_name.header.id = path.sourceInfo.id;
        if (DisplayConfigGetDeviceInfo(&src_name.header) != ERROR_SUCCESS ||
            src_name.viewGdiDeviceName[0] == L'\0') {
            continue;
        }

        DISPLAYCONFIG_TARGET_DEVICE_NAME target_name{};
        target_name.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME;
        target_name.header.size = sizeof(target_name);
        target_name.header.adapterId = path.targetInfo.adapterId;
        target_name.header.id = path.targetInfo.id;
        if (DisplayConfigGetDeviceInfo(&target_name.header) != ERROR_SUCCESS) {
            continue;
        }

        DisplayConfigTargetInfo info;
        if (target_name.flags.friendlyNameFromEdid ||
            target_name.monitorFriendlyDeviceName[0] != L'\0') {
            info.friendly_name = wide_to_utf8(target_name.monitorFriendlyDeviceName);
        }
        info.device_path = wide_to_utf8(target_name.monitorDevicePath);
        result.emplace_back(std::wstring(src_name.viewGdiDeviceName), std::move(info));
    }
    return result;
}

bool collect_displays_win32(std::vector<RawDisplayEntry>& out) {
    const auto ccd_names = query_active_display_config_names();
    EnumContext ctx{&out, &ccd_names, 1};
    return EnumDisplayMonitors(nullptr, nullptr, monitor_enum_proc,
                               reinterpret_cast<LPARAM>(&ctx)) != FALSE;
}
#else
std::string query_computer_name() {
    return "Windows";
}
#endif

}  // namespace deskmate::win_shim

struct DmHostHandle {
    std::mutex mutex;
    std::condition_variable cv;
    DmHostEventCallback callback{nullptr};
    void* user_data{nullptr};
    size_t in_flight_callbacks{0};
    bool closing{false};

    uint64_t revision{1};
    size_t last_applied_placement_count{0};

#ifdef DESKMATE_WIN_SHIM_REAL_BACKEND
    std::unique_ptr<deskmate::windows::HostController> controller;
    std::unique_ptr<deskmate::win_shim::WindowsHostEvents> host_events;
    std::mutex poll_mutex;
    std::condition_variable poll_cv;
    std::thread poll_thread;
    bool poll_stop{false};
    bool poll_wake{false};
    uint64_t last_state_hash{0};
    uint64_t last_clipboard_toast_seq{0};
    std::chrono::steady_clock::time_point last_perf_emit{};
    uint64_t idle_unchanged_polls{0};
    // Protected by `mutex`: caches the latest serialized JSON matching `revision`.
    std::string cached_state_json;
    uint64_t cached_state_revision{0};
    size_t cached_state_applied_count{0};
#else
    bool service_running{true};
    bool lan_enabled{true};
    std::string lan_pin{"482 910"};
    int qr_remaining_seconds{120};
    uint32_t pin_counter{1};
    std::string host_name;
#endif
};

namespace {

using namespace deskmate::win_shim;

void emit_event(DmHostHandle* handle,
                DmHostEventKind kind,
                uint32_t code,
                const char* message,
                const DmPerfSample* perf = nullptr) {
    if (handle == nullptr) {
        return;
    }

    DmHostEventCallback cb = nullptr;
    void* ud = nullptr;
    {
        std::lock_guard<std::mutex> lock(handle->mutex);
        if (handle->closing || handle->callback == nullptr) {
            return;
        }
        cb = handle->callback;
        ud = handle->user_data;
        ++handle->in_flight_callbacks;
    }

    DmHostEvent ev{};
    ev.kind = kind;
    ev.code = code;
    ev.timestamp_ms = now_epoch_ms();
    if (perf != nullptr) {
        ev.perf = *perf;
    }
    copy_cstr(ev.message, sizeof(ev.message), message);

    cb(&ev, ud);

    {
        std::lock_guard<std::mutex> lock(handle->mutex);
        if (handle->in_flight_callbacks > 0) {
            --handle->in_flight_callbacks;
        }
        if (handle->in_flight_callbacks == 0) {
            handle->cv.notify_all();
        }
    }
}

uint64_t bump_revision(DmHostHandle* handle) {
    std::lock_guard<std::mutex> lock(handle->mutex);
    ++handle->revision;
#ifdef DESKMATE_WIN_SHIM_REAL_BACKEND
    handle->cached_state_revision = 0;
    handle->cached_state_json.clear();
#endif
    return handle->revision;
}

#ifdef DESKMATE_WIN_SHIM_REAL_BACKEND
constexpr bool kUseEdidDisplayOverride = true;

bool find_top_level_revision_span(const std::string& json,
                                  size_t* value_start,
                                  size_t* value_end) {
    constexpr const char* kKey = "\"revision\":";
    const size_t pos = json.find(kKey);
    if (pos == std::string::npos || pos > 64) {
        return false;
    }
    const size_t start = pos + std::strlen(kKey);
    size_t end = start;
    while (end < json.size() && json[end] >= '0' && json[end] <= '9') {
        ++end;
    }
    if (end == start) {
        return false;
    }
    *value_start = start;
    *value_end = end;
    return true;
}

uint64_t hash_state_json_canonical(const std::string& json) {
    size_t start = 0;
    size_t end = 0;
    if (!find_top_level_revision_span(json, &start, &end)) {
        return fnv1a_64(json);
    }
    uint64_t h = 14695981039346656037ULL;
    for (size_t i = 0; i < start; ++i) {
        h ^= static_cast<uint64_t>(static_cast<unsigned char>(json[i]));
        h *= 1099511628211ULL;
    }
    for (size_t i = end; i < json.size(); ++i) {
        h ^= static_cast<uint64_t>(static_cast<unsigned char>(json[i]));
        h *= 1099511628211ULL;
    }
    return h;
}

std::string with_revision(std::string json, uint64_t new_rev) {
    size_t start = 0;
    size_t end = 0;
    if (find_top_level_revision_span(json, &start, &end)) {
        json.replace(start, end - start, std::to_string(new_rev));
    }
    return json;
}

void wake_poll_thread(DmHostHandle* handle) {
    if (handle == nullptr) return;
    {
        std::lock_guard<std::mutex> lock(handle->poll_mutex);
        handle->poll_wake = true;
    }
    handle->poll_cv.notify_all();
}

void run_poll_loop(DmHostHandle* handle) {
    while (true) {
        bool woke = false;
        const auto wait_ms = handle->idle_unchanged_polls >= 4
                                 ? std::chrono::milliseconds(1000)
                                 : std::chrono::milliseconds(250);
        {
            std::unique_lock<std::mutex> lock(handle->poll_mutex);
            handle->poll_cv.wait_for(
                lock, wait_ms, [handle] {
                    return handle->poll_stop || handle->poll_wake;
                });
            if (handle->poll_stop) {
                return;
            }
            woke = handle->poll_wake;
            handle->poll_wake = false;
        }
        if (woke) {
            handle->idle_unchanged_polls = 0;
        }

        if (handle->controller == nullptr) {
            continue;
        }

        const auto snap = handle->controller->snapshot_ui_state();

        // Forward clipboard toast events.
        if (snap.clipboard_toast_seq != 0 &&
            snap.clipboard_toast_seq != handle->last_clipboard_toast_seq &&
            !snap.clipboard_toast_text.empty()) {
            handle->last_clipboard_toast_seq = snap.clipboard_toast_seq;
            emit_event(handle, DM_HOST_EVENT_CLIPBOARD_TOAST,
                       snap.clipboard_toast_warning ? 1u : 0u,
                       snap.clipboard_toast_text.c_str());
        }

        // Forward high-frequency POD perf sample at 1 Hz while a session is active.
        // Always follow the truly active streaming link (never stay pinned on a
        // silenced or 0 FPS idle sibling after transport switching).
        const auto now_steady = std::chrono::steady_clock::now();
        if (!snap.active_sessions.empty() &&
            (handle->last_perf_emit.time_since_epoch().count() == 0 ||
             now_steady - handle->last_perf_emit >= std::chrono::seconds(1))) {
            handle->last_perf_emit = now_steady;
            const deskmate::windows::ActiveSessionView* selected = nullptr;
            for (const auto& cand : snap.active_sessions) {
                if (cand.linked && !cand.lan_silenced && cand.streaming &&
                    cand.live_fps > 0) {
                    selected = &cand;
                    break;
                }
            }
            if (selected == nullptr) {
                for (const auto& cand : snap.active_sessions) {
                    if (cand.linked && !cand.lan_silenced &&
                        (cand.streaming || cand.live_fps > 0)) {
                        selected = &cand;
                        break;
                    }
                }
            }
            if (selected == nullptr) {
                for (const auto& cand : snap.active_sessions) {
                    if (cand.linked && !cand.lan_silenced) {
                        selected = &cand;
                        break;
                    }
                }
            }
            if (selected == nullptr) {
                selected = &snap.active_sessions.front();
            }
            const auto& ch = *selected;
            DmPerfSample perf{};
            perf.timestamp_ms = now_epoch_ms();
            perf.fps = static_cast<float>(ch.live_fps);
            perf.bitrate_mbps = static_cast<float>(ch.live_bitrate_mbps);
            perf.encode_ms = 0.0f;
            perf.rtt_ms = static_cast<float>(ch.lan_rtt_us) / 1000.0f;
            perf.loss_pct = static_cast<float>(ch.lan_loss_ppm) / 10000.0f;
            emit_event(handle, DM_HOST_EVENT_PERF_SAMPLE,
                       static_cast<uint32_t>(ch.link_id & 0xFFFFFFFFu),
                       ch.transport_label.c_str(), &perf);
        }

        // Detect state mutations via canonical FNV-1a hash (ignoring `revision`)
        // using the same `kUseEdidDisplayOverride` flag as dm_host_get_state_json().
        uint64_t rev = 0;
        size_t applied = 0;
        {
            std::lock_guard<std::mutex> lock(handle->mutex);
            if (handle->closing) return;
            rev = handle->revision;
            applied = handle->last_applied_placement_count;
        }
        std::string json =
            serialize_host_ui_state_json(snap, rev, applied, kUseEdidDisplayOverride);
        const uint64_t h = hash_state_json_canonical(json);
        if (handle->last_state_hash == 0) {
            handle->last_state_hash = h;
            handle->idle_unchanged_polls = 0;
            std::lock_guard<std::mutex> lock(handle->mutex);
            if (!handle->closing && handle->revision == rev &&
                handle->last_applied_placement_count == applied) {
                handle->cached_state_json = std::move(json);
                handle->cached_state_revision = rev;
                handle->cached_state_applied_count = applied;
            }
        } else if (h != handle->last_state_hash) {
            handle->last_state_hash = h;
            handle->idle_unchanged_polls = 0;
            uint64_t new_rev = 0;
            {
                std::lock_guard<std::mutex> lock(handle->mutex);
                if (handle->closing) return;
                const uint64_t prev_rev = handle->revision;
                ++handle->revision;
                new_rev = handle->revision;
                if (prev_rev == rev &&
                    handle->last_applied_placement_count == applied) {
                    handle->cached_state_json =
                        with_revision(std::move(json), new_rev);
                    handle->cached_state_revision = new_rev;
                    handle->cached_state_applied_count = applied;
                } else {
                    handle->cached_state_revision = 0;
                    handle->cached_state_json.clear();
                }
            }
            char msg[64]{};
            std::snprintf(msg, sizeof(msg), "revision=%llu",
                          static_cast<unsigned long long>(new_rev));
            emit_event(handle, DM_HOST_EVENT_STATE_DIRTY,
                       static_cast<uint32_t>(new_rev & 0xFFFFFFFFu), msg);
        } else {
            {
                std::lock_guard<std::mutex> lock(handle->mutex);
                if (!handle->closing && handle->revision == rev &&
                    handle->last_applied_placement_count == applied &&
                    handle->cached_state_revision != rev) {
                    handle->cached_state_json = std::move(json);
                    handle->cached_state_revision = rev;
                    handle->cached_state_applied_count = applied;
                }
            }
            if (snap.active_sessions.empty()) {
                if (handle->idle_unchanged_polls < 1000) {
                    ++handle->idle_unchanged_polls;
                }
            } else {
                handle->idle_unchanged_polls = 0;
            }
        }
    }
}
#else
std::string build_lightweight_state_json(DmHostHandle* handle, uint64_t* out_revision) {
    uint64_t rev = 0;
    bool running = true;
    bool lan_on = true;
    std::string pin;
    int qr_rem = 120;
    size_t applied_count = 0;
    std::string host_name;
    {
        std::lock_guard<std::mutex> lock(handle->mutex);
        rev = handle->revision;
        running = handle->service_running;
        lan_on = handle->lan_enabled;
        pin = handle->lan_pin;
        qr_rem = handle->qr_remaining_seconds;
        applied_count = handle->last_applied_placement_count;
        host_name = handle->host_name;
    }
    if (out_revision != nullptr) {
        *out_revision = rev;
    }

    std::string topology_json = "[";
#ifdef _WIN32
    std::vector<RawDisplayEntry> displays;
    if (collect_displays_win32(displays)) {
        for (size_t i = 0; i < displays.size(); ++i) {
            if (i > 0) topology_json.push_back(',');
            const auto& d = displays[i];
            topology_json += "{";
            topology_json += "\"id\":" + std::to_string(d.info.id) + ",";
            topology_json += "\"name\":" + json_string(d.info.name) + ",";
            topology_json += "\"is_primary\":" + json_bool(d.info.is_primary != 0) + ",";
            topology_json += "\"is_virtual\":" + json_bool(d.info.is_virtual != 0) + ",";
            topology_json += "\"is_deskmate_virtual\":" + json_bool(d.info.is_deskmate_virtual != 0) + ",";
            topology_json += "\"x\":" + json_double(d.info.x) + ",";
            topology_json += "\"y\":" + json_double(d.info.y) + ",";
            topology_json += "\"width\":" + json_double(d.info.width) + ",";
            topology_json += "\"height\":" + json_double(d.info.height) + ",";
            topology_json += "\"scale\":" + json_double(d.info.scale) + ",";
            topology_json += "\"refresh_hz\":" + std::to_string(d.refresh_hz) + ",";
            topology_json += "\"linked_link_id\":null";
            topology_json += "}";
        }
    }
#endif
    topology_json.push_back(']');

    std::string json;
    json.reserve(1024 + topology_json.size());
    json += "{";
    json += "\"schema_version\":2,";
    json += "\"revision\":" + std::to_string(rev) + ",";
    json += "\"platform\":\"windows\",";
    json += "\"host_name\":" + json_string(host_name) + ",";
    json += "\"status\":{";
    json += "\"title\":" + json_string(running ? "等待设备连接" : "串流服务已停止") + ",";
    json += "\"badge\":" + json_string(running ? "未连接" : "已停止") + ",";
    json += "\"linked\":false,";
    json += "\"service_running\":" + json_bool(running) + ",";
    json += "\"auto_start_service\":true,";
    json += "\"auto_connect_on_plug\":true,";
    json += "\"launch_at_login\":false,";
    json += "\"startup_summary\":\"Windows C++20 ABI v2 shim ready (applied_placements=" +
            std::to_string(applied_count) + ")\"";
    json += "},";
    json += "\"active_sessions\":[],\"pending_devices\":[],\"paired_devices\":[],";
    json += "\"topology_displays\":" + topology_json + ",";
    json += "\"capture_and_input\":{\"video_enabled\":true,\"input_enabled\":true,"
            "\"clipboard_sync_enabled\":true,\"auto_virtual_display\":true,"
            "\"window_snapback_enabled\":true,\"default_position\":\"right\","
            "\"pointer_speed_gain\":1.0,\"hardware_hdr10_supported\":true},";
    json += "\"permissions_and_drivers\":{\"screen_permission\":true,\"input_permission\":true},";
    json += "\"lan\":{\"enabled\":" + json_bool(lan_on) +
            ",\"running\":" + json_bool(lan_on && running) +
            ",\"tcp_port\":19820,\"pin\":" + json_string(pin) +
            ",\"qr_remaining_seconds\":" + std::to_string(qr_rem) +
            ",\"mdns_status\":" + json_string((lan_on && running) ? "mDNS 广播中" : "未发布") + "},";
    std::string power_json = "\"power_thermal\":{\"battery_percent\":null,\"is_charging\":null,\"thermal_pressure\":\"unknown\"},";
#ifdef _WIN32
    {
        SYSTEM_POWER_STATUS sps{};
        if (GetSystemPowerStatus(&sps) != FALSE) {
            const std::string bat =
                ((sps.BatteryFlag & 128U) == 0U && sps.BatteryLifePercent <= 100U)
                    ? std::to_string(static_cast<unsigned>(sps.BatteryLifePercent))
                    : "null";
            const std::string chg =
                sps.ACLineStatus == 1U ? "true"
                : (sps.ACLineStatus == 0U ? "false" : "null");
            power_json = "\"power_thermal\":{\"battery_percent\":" + bat +
                         ",\"is_charging\":" + chg +
                         ",\"thermal_pressure\":\"unknown\"},";
        }
    }
#endif
    json += power_json;
    json += "\"update\":{\"current_version\":\"2.3.0\",\"phase\":\"upToDate\","
            "\"status_text\":\"已是最新版本\",\"auto_check_updates\":true}";
    json += "}";
    return json;
}
#endif

}  // namespace

extern "C" {

uint32_t dm_host_abi_version(void) {
    return DM_HOST_FFI_ABI_VERSION;
}

DmHostStatus dm_host_create(DmHostHandle** out_handle) {
    if (out_handle == nullptr) {
        return DM_HOST_ERR_INVALID_ARG;
    }
    *out_handle = nullptr;
    auto* handle = new (std::nothrow) DmHostHandle();
    if (handle == nullptr) {
        return DM_HOST_ERR_INTERNAL;
    }

#ifdef DESKMATE_WIN_SHIM_REAL_BACKEND
    handle->controller = std::make_unique<deskmate::windows::HostController>(
        deskmate::win_shim::startup_host_options());
    handle->controller->set_update_state_changed_callback([handle]() {
        wake_poll_thread(handle);
    });
    handle->controller->start();
    try {
        handle->host_events = std::make_unique<deskmate::win_shim::WindowsHostEvents>(*handle->controller);
        handle->poll_thread = std::thread(run_poll_loop, handle);
    } catch (...) {
        handle->host_events.reset();
        handle->controller->set_update_state_changed_callback({});
        handle->controller->stop();
        delete handle;
        return DM_HOST_ERR_INTERNAL;
    }
#else
    handle->host_name = query_computer_name();
#endif

    *out_handle = handle;
    return DM_HOST_OK;
}

void dm_host_destroy(DmHostHandle* handle) {
    if (handle == nullptr) {
        return;
    }

    {
        std::unique_lock<std::mutex> lock(handle->mutex);
        handle->closing = true;
        handle->callback = nullptr;
        handle->user_data = nullptr;
    }

#ifdef DESKMATE_WIN_SHIM_REAL_BACKEND
    if (handle->controller != nullptr) {
        handle->controller->set_update_state_changed_callback({});
    }
    {
        std::lock_guard<std::mutex> plock(handle->poll_mutex);
        handle->poll_stop = true;
    }
    handle->poll_cv.notify_all();
    if (handle->poll_thread.joinable()) {
        handle->poll_thread.join();
    }
#endif

    {
        std::unique_lock<std::mutex> lock(handle->mutex);
        handle->cv.wait(lock, [handle] { return handle->in_flight_callbacks == 0; });
    }

#ifdef DESKMATE_WIN_SHIM_REAL_BACKEND
    if (handle->controller != nullptr) {
        handle->host_events.reset();
        handle->controller->stop();
        handle->controller.reset();
    }
#endif

    delete handle;
}

DmHostStatus dm_host_set_event_callback(
    DmHostHandle* handle,
    DmHostEventCallback callback,
    void* user_data) {
    if (handle == nullptr) {
        return DM_HOST_ERR_INVALID_ARG;
    }
    std::unique_lock<std::mutex> lock(handle->mutex);
    if (handle->closing) {
        return DM_HOST_ERR_CLOSED;
    }
    handle->callback = callback;
    handle->user_data = user_data;
    if (callback == nullptr) {
        handle->cv.wait(lock, [handle] { return handle->in_flight_callbacks == 0; });
    }
    return DM_HOST_OK;
}

DmHostStatus dm_host_request_refresh(DmHostHandle* handle) {
    if (handle == nullptr) {
        return DM_HOST_ERR_INVALID_ARG;
    }
    {
        std::lock_guard<std::mutex> lock(handle->mutex);
        if (handle->closing) {
            return DM_HOST_ERR_CLOSED;
        }
    }

#ifdef DESKMATE_WIN_SHIM_REAL_BACKEND
    if (handle->controller != nullptr) {
        handle->controller->refresh_displays();
    }
#endif

    size_t count = 0;
    const DmHostStatus status = dm_host_enumerate_displays(handle, nullptr, 0, &count);
    const uint64_t rev = bump_revision(handle);

    char msg[DM_HOST_MESSAGE_CAP]{};
    if (status == DM_HOST_OK) {
        std::snprintf(msg, sizeof(msg), "windows refresh complete: %zu display(s) online", count);
    } else {
        std::snprintf(msg, sizeof(msg), "windows refresh failed: status=%d", status);
    }
    emit_event(handle, DM_HOST_EVENT_DISPLAYS_CHANGED, static_cast<uint32_t>(count), msg);

    char rev_msg[64]{};
    std::snprintf(rev_msg, sizeof(rev_msg), "revision=%llu",
                  static_cast<unsigned long long>(rev));
    emit_event(handle, DM_HOST_EVENT_STATE_DIRTY, static_cast<uint32_t>(rev & 0xFFFFFFFFu),
               rev_msg);
    return status;
}

DmHostStatus dm_host_enumerate_displays(
    DmHostHandle* handle,
    DmDisplayInfo* out_items,
    size_t out_cap,
    size_t* out_len) {
    if (handle == nullptr || out_len == nullptr) {
        return DM_HOST_ERR_INVALID_ARG;
    }
    {
        std::lock_guard<std::mutex> lock(handle->mutex);
        if (handle->closing) {
            *out_len = 0;
            return DM_HOST_ERR_CLOSED;
        }
    }

#ifdef _WIN32
    std::vector<RawDisplayEntry> collected;
    if (!collect_displays_win32(collected)) {
        *out_len = 0;
        return DM_HOST_ERR_INTERNAL;
    }

    const size_t total = collected.size();
    *out_len = total;
    if (total == 0 || out_items == nullptr || out_cap == 0) {
        return DM_HOST_OK;
    }

    const size_t copy_count = total < out_cap ? total : out_cap;
    for (size_t i = 0; i < copy_count; ++i) {
        out_items[i] = collected[i].info;
    }
    return total > out_cap ? DM_HOST_ERR_BUFFER_TOO_SMALL : DM_HOST_OK;
#else
    (void)out_items;
    (void)out_cap;
    *out_len = 0;
    return DM_HOST_ERR_NOT_SUPPORTED;
#endif
}

DmHostStatus dm_host_apply_display_layout(
    DmHostHandle* handle,
    const DmDisplayPlacement* items,
    size_t count) {
    if (handle == nullptr) {
        return DM_HOST_ERR_INVALID_ARG;
    }
    if (count > 0 && items == nullptr) {
        return DM_HOST_ERR_INVALID_ARG;
    }

    uint64_t rev = 0;
    {
        std::lock_guard<std::mutex> lock(handle->mutex);
        if (handle->closing) {
            return DM_HOST_ERR_CLOSED;
        }
        handle->last_applied_placement_count = count;
        ++handle->revision;
        rev = handle->revision;
    }

#ifdef DESKMATE_WIN_SHIM_REAL_BACKEND
    if (handle->controller != nullptr && count > 0) {
#ifdef _WIN32
        const auto monitors = deskmate::windows::enumerate_monitors();
        std::vector<deskmate::windows::MonitorPlacement> placements;
        placements.reserve(count);
        for (size_t i = 0; i < count; ++i) {
            const auto& it = items[i];
            deskmate::windows::MonitorPlacement p{};
            p.left = static_cast<int>(it.origin_x);
            p.top = static_cast<int>(it.origin_y);
            p.primary = (it.is_primary != 0);
            for (const auto& m : monitors) {
                if (m.display_id == it.display_id) {
                    p.handle = m.handle;
                    p.device_name = m.name;
                    break;
                }
            }
            if (p.handle == 0 && i < monitors.size()) {
                p.handle = monitors[i].handle;
                p.device_name = monitors[i].name;
            }
            if (p.handle != 0) {
                placements.push_back(std::move(p));
            }
        }
        if (!placements.empty()) {
            handle->controller->apply_display_layout(placements);
        }
#endif
    }
#endif

    char msg[128]{};
    std::snprintf(msg, sizeof(msg), "apply_display_layout count=%zu", count);
    emit_event(handle, DM_HOST_EVENT_DISPLAYS_CHANGED, static_cast<uint32_t>(count), msg);

    char rev_msg[64]{};
    std::snprintf(rev_msg, sizeof(rev_msg), "revision=%llu",
                  static_cast<unsigned long long>(rev));
    emit_event(handle, DM_HOST_EVENT_STATE_DIRTY, static_cast<uint32_t>(rev & 0xFFFFFFFFu),
               rev_msg);
    return DM_HOST_OK;
}

DmHostStatus dm_host_get_state_json(
    DmHostHandle* handle,
    char* out_buf,
    size_t out_cap,
    size_t* out_len,
    uint64_t* out_revision) {
    if (handle == nullptr || out_len == nullptr) {
        return DM_HOST_ERR_INVALID_ARG;
    }
    uint64_t rev = 0;
    size_t applied_count = 0;
#ifdef DESKMATE_WIN_SHIM_REAL_BACKEND
    std::string json;
    {
        std::lock_guard<std::mutex> lock(handle->mutex);
        if (handle->closing) {
            *out_len = 0;
            return DM_HOST_ERR_CLOSED;
        }
        rev = handle->revision;
        applied_count = handle->last_applied_placement_count;
        if (handle->cached_state_revision == rev &&
            handle->cached_state_applied_count == applied_count &&
            !handle->cached_state_json.empty()) {
            json = handle->cached_state_json;
        }
    }
    if (out_revision != nullptr) {
        *out_revision = rev;
    }
    if (json.empty()) {
        const auto snap = handle->controller->snapshot_ui_state();
        json = serialize_host_ui_state_json(snap, rev, applied_count,
                                            kUseEdidDisplayOverride);
        std::lock_guard<std::mutex> lock(handle->mutex);
        if (!handle->closing && handle->revision == rev &&
            handle->last_applied_placement_count == applied_count) {
            handle->cached_state_json = json;
            handle->cached_state_revision = rev;
            handle->cached_state_applied_count = applied_count;
        }
    }
#else
    {
        std::lock_guard<std::mutex> lock(handle->mutex);
        if (handle->closing) {
            *out_len = 0;
            return DM_HOST_ERR_CLOSED;
        }
        rev = handle->revision;
        applied_count = handle->last_applied_placement_count;
    }
    (void)rev;
    (void)applied_count;
    const std::string json = build_lightweight_state_json(handle, out_revision);
#endif

    const size_t required = json.size() + 1;
    *out_len = required;

    if (out_buf == nullptr || out_cap == 0) {
        return DM_HOST_OK;
    }
    if (out_cap < required) {
        return DM_HOST_ERR_BUFFER_TOO_SMALL;
    }
    std::memcpy(out_buf, json.data(), json.size());
    out_buf[json.size()] = '\0';
    return DM_HOST_OK;
}

DmHostStatus dm_host_exec_command(
    DmHostHandle* handle,
    const char* command_id,
    const char* args_json) {
    if (handle == nullptr || command_id == nullptr || command_id[0] == '\0') {
        return DM_HOST_ERR_INVALID_ARG;
    }
    {
        std::lock_guard<std::mutex> lock(handle->mutex);
        if (handle->closing) {
            return DM_HOST_ERR_CLOSED;
        }
    }

#ifdef DESKMATE_WIN_SHIM_REAL_BACKEND
    bool dirty = false;
    const DmHostStatus status =
        dispatch_host_controller_command(*handle->controller, command_id, args_json, &dirty);
    if (status == DM_HOST_OK && dirty) {
        const uint64_t rev = bump_revision(handle);
        char msg[128]{};
        std::snprintf(msg, sizeof(msg), "cmd=%s rev=%llu", command_id,
                      static_cast<unsigned long long>(rev));
        emit_event(handle, DM_HOST_EVENT_STATE_DIRTY,
                   static_cast<uint32_t>(rev & 0xFFFFFFFFu), msg);
        wake_poll_thread(handle);
    }
    return status;
#else
    if (std::strcmp(command_id, "service.set_running") == 0) {
        bool enabled = false;
        if (!json_get_bool(args_json, "enabled", &enabled)) {
            return DM_HOST_ERR_INVALID_ARG;
        }
        uint64_t rev = 0;
        {
            std::lock_guard<std::mutex> lock(handle->mutex);
            handle->service_running = enabled;
            ++handle->revision;
            rev = handle->revision;
        }
        char msg[64]{};
        std::snprintf(msg, sizeof(msg), "service.set_running=%s", enabled ? "true" : "false");
        emit_event(handle, DM_HOST_EVENT_STATE_DIRTY, static_cast<uint32_t>(rev & 0xFFFFFFFFu),
                   msg);
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "displays.refresh") == 0 ||
        std::strcmp(command_id, "display.refresh") == 0) {
        return dm_host_request_refresh(handle);
    }
    if (std::strcmp(command_id, "lan.set_enabled") == 0) {
        bool enabled = false;
        if (!json_get_bool(args_json, "enabled", &enabled)) {
            return DM_HOST_ERR_INVALID_ARG;
        }
        uint64_t rev = 0;
        {
            std::lock_guard<std::mutex> lock(handle->mutex);
            handle->lan_enabled = enabled;
            ++handle->revision;
            rev = handle->revision;
        }
        char msg[64]{};
        std::snprintf(msg, sizeof(msg), "lan.set_enabled=%s", enabled ? "true" : "false");
        emit_event(handle, DM_HOST_EVENT_STATE_DIRTY, static_cast<uint32_t>(rev & 0xFFFFFFFFu),
                   msg);
        return DM_HOST_OK;
    }
    if (std::strcmp(command_id, "lan.refresh_pairing") == 0) {
        uint64_t rev = 0;
        std::string pin;
        {
            std::lock_guard<std::mutex> lock(handle->mutex);
            const uint32_t seed =
                static_cast<uint32_t>((now_epoch_ms() + handle->pin_counter++ * 7919u) % 900000u) +
                100000u;
            char pin_buf[16]{};
            std::snprintf(pin_buf, sizeof(pin_buf), "%03u %03u", seed / 1000u, seed % 1000u);
            handle->lan_pin = pin_buf;
            handle->qr_remaining_seconds = 120;
            ++handle->revision;
            rev = handle->revision;
            pin = handle->lan_pin;
        }
        char msg[64]{};
        std::snprintf(msg, sizeof(msg), "lan.refresh_pairing=%s", pin.c_str());
        emit_event(handle, DM_HOST_EVENT_STATE_DIRTY, static_cast<uint32_t>(rev & 0xFFFFFFFFu),
                   msg);
        return DM_HOST_OK;
    }
    return DM_HOST_ERR_NOT_SUPPORTED;
#endif
}

}  // extern "C"
