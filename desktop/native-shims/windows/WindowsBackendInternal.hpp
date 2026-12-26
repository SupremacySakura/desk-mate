#pragma once

#include "../../ffi/include/deskmate_host_ffi.h"

#include <cstdint>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#ifdef DESKMATE_WIN_SHIM_REAL_BACKEND
#include "deskmate/windows/host_state.hpp"
namespace deskmate::windows {
class HostController;
struct HostOptions;
}
#endif

namespace deskmate::win_shim {

uint64_t now_epoch_ms();
void copy_cstr(char* dst, size_t cap, const char* src);
uint64_t fnv1a_64(const std::string& data);

// Compact zero-dependency JSON helpers (encoding & flat-object parsing).
std::string json_escape(const std::string& input);
std::string json_string(const std::string& value);
std::string json_string_or_null(const std::string& value);
std::string json_bool(bool value);
std::string json_double(double value);

bool json_get_bool(const char* json, const char* key, bool* out_value);
bool json_get_int64(const char* json, const char* key, int64_t* out_value);
bool json_get_uint64(const char* json, const char* key, uint64_t* out_value);
bool json_get_double(const char* json, const char* key, double* out_value);
// Returns true when key exists and value is a JSON string (or sets *out_is_null=true on null).
bool json_get_string(const char* json,
                     const char* key,
                     std::string* out_value,
                     bool* out_is_null = nullptr);

#ifdef _WIN32
std::string wide_to_utf8(const wchar_t* wstr);
std::string query_computer_name();

struct DisplayConfigTargetInfo {
    std::string friendly_name;
    std::string device_path;
};

struct RawDisplayEntry {
    DmDisplayInfo info{};
    int refresh_hz{60};
};

std::vector<std::pair<std::wstring, DisplayConfigTargetInfo>>
query_active_display_config_names();

bool collect_displays_win32(std::vector<RawDisplayEntry>& out);
#else
std::string query_computer_name();
#endif

#ifdef DESKMATE_WIN_SHIM_REAL_BACKEND
const windows::HostOptions& startup_host_options();

std::string serialize_host_ui_state_json(
    const deskmate::windows::HostUiState& state,
    uint64_t revision,
    size_t applied_layout_count,
    bool has_edid_override);

DmHostStatus dispatch_host_controller_command(
    deskmate::windows::HostController& controller,
    const char* command_id,
    const char* args_json,
    bool* out_dirty);
#endif

}  // namespace deskmate::win_shim
