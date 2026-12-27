#include "deskmate/windows/host_state.hpp"
#include "deskmate/windows/capture_encoder.hpp"
#include "deskmate/windows/studio_ui_model.hpp"
#include "deskmate/platform/utf8_path.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>
#endif

namespace deskmate::windows {
namespace {

std::string json_escape(const std::string& value) {
  std::string out;
  out.reserve(value.size() + 8);
  for (unsigned char ch : value) {
    switch (ch) {
      case '"':
        out += "\\\"";
        break;
      case '\\':
        out += "\\\\";
        break;
      case '\n':
        out += "\\n";
        break;
      case '\r':
        out += "\\r";
        break;
      case '\t':
        out += "\\t";
        break;
      default:
        if (ch < 0x20) {
          char buf[8]{};
          std::snprintf(buf, sizeof(buf), "\\u%04x", ch);
          out += buf;
        } else {
          out.push_back(static_cast<char>(ch));
        }
        break;
    }
  }
  return out;
}

// Minimal recursive-descent JSON reader for HostPreferences persistence.
struct JsonValue {
  enum class Type { Null, Bool, Number, String, Array, Object };
  Type type{Type::Null};
  bool bool_val{false};
  double num_val{0.0};
  std::string str_val;
  std::vector<JsonValue> arr_val;
  // Held by pointer: `std::pair<std::string, JsonValue>` would instantiate
  // pair with an incomplete JsonValue, which libstdc++ 15 rejects
  // ("arithmetic on a pointer to an incomplete type").
  std::vector<std::pair<std::string, std::unique_ptr<JsonValue>>> obj_val;

  const JsonValue* find(const std::string& key) const {
    if (type != Type::Object) {
      return nullptr;
    }
    for (const auto& [k, v] : obj_val) {
      if (k == key) {
        return v.get();
      }
    }
    return nullptr;
  }

  std::string get_string(const std::string& key,
                         const std::string& def = {}) const {
    const auto* v = find(key);
    return (v != nullptr && v->type == Type::String) ? v->str_val : def;
  }

  bool get_bool(const std::string& key, bool def = false) const {
    const auto* v = find(key);
    return (v != nullptr && v->type == Type::Bool) ? v->bool_val : def;
  }

  std::int64_t get_i64(const std::string& key, std::int64_t def = 0) const {
    const auto* v = find(key);
    return (v != nullptr && v->type == Type::Number)
               ? static_cast<std::int64_t>(v->num_val)
               : def;
  }

  double get_double(const std::string& key, double def = 0.0) const {
    const auto* v = find(key);
    return (v != nullptr && v->type == Type::Number) ? v->num_val : def;
  }
};

class JsonParser {
 public:
  explicit JsonParser(std::string text) : src_(std::move(text)) {}

  bool parse(JsonValue& out) {
    skip_ws();
    if (!parse_value(out)) {
      return false;
    }
    skip_ws();
    return pos_ == src_.size();
  }

 private:
  void skip_ws() {
    while (pos_ < src_.size() &&
           std::isspace(static_cast<unsigned char>(src_[pos_])) != 0) {
      ++pos_;
    }
  }

  bool consume(char expected) {
    skip_ws();
    if (pos_ < src_.size() && src_[pos_] == expected) {
      ++pos_;
      return true;
    }
    return false;
  }

  bool parse_value(JsonValue& out, int depth = 0) {
    if (depth >= kMaxJsonDepth) {
      return false;
    }
    skip_ws();
    if (pos_ >= src_.size()) {
      return false;
    }
    const char ch = src_[pos_];
    if (ch == '"') {
      out.type = JsonValue::Type::String;
      return parse_string(out.str_val);
    }
    if (ch == '{') {
      return parse_object(out, depth + 1);
    }
    if (ch == '[') {
      return parse_array(out, depth + 1);
    }
    if (ch == 't' && src_.compare(pos_, 4, "true") == 0) {
      pos_ += 4;
      out.type = JsonValue::Type::Bool;
      out.bool_val = true;
      return true;
    }
    if (ch == 'f' && src_.compare(pos_, 5, "false") == 0) {
      pos_ += 5;
      out.type = JsonValue::Type::Bool;
      out.bool_val = false;
      return true;
    }
    if (ch == 'n' && src_.compare(pos_, 4, "null") == 0) {
      pos_ += 4;
      out.type = JsonValue::Type::Null;
      return true;
    }
    if (ch == '-' || std::isdigit(static_cast<unsigned char>(ch)) != 0) {
      return parse_number(out);
    }
    return false;
  }

  bool parse_string(std::string& out) {
    if (pos_ >= src_.size() || src_[pos_] != '"') {
      return false;
    }
    ++pos_;
    out.clear();
    while (pos_ < src_.size()) {
      const char ch = src_[pos_++];
      if (ch == '"') {
        return true;
      }
      if (ch == '\\') {
        if (pos_ >= src_.size()) {
          return false;
        }
        const char esc = src_[pos_++];
        switch (esc) {
          case '"':
            out.push_back('"');
            break;
          case '\\':
            out.push_back('\\');
            break;
          case '/':
            out.push_back('/');
            break;
          case 'b':
            out.push_back('\b');
            break;
          case 'f':
            out.push_back('\f');
            break;
          case 'n':
            out.push_back('\n');
            break;
          case 'r':
            out.push_back('\r');
            break;
          case 't':
            out.push_back('\t');
            break;
          case 'u': {
            if (pos_ + 4 > src_.size()) {
              return false;
            }
            unsigned code = 0;
            for (int i = 0; i < 4; ++i) {
              const char hex = src_[pos_++];
              code <<= 4U;
              if (hex >= '0' && hex <= '9') {
                code |= static_cast<unsigned>(hex - '0');
              } else if (hex >= 'a' && hex <= 'f') {
                code |= static_cast<unsigned>(hex - 'a' + 10);
              } else if (hex >= 'A' && hex <= 'F') {
                code |= static_cast<unsigned>(hex - 'A' + 10);
              } else {
                return false;
              }
            }
            if (code < 0x80) {
              out.push_back(static_cast<char>(code));
            } else if (code < 0x800) {
              out.push_back(static_cast<char>(0xC0 | (code >> 6U)));
              out.push_back(static_cast<char>(0x80 | (code & 0x3FU)));
            } else {
              out.push_back(static_cast<char>(0xE0 | (code >> 12U)));
              out.push_back(static_cast<char>(0x80 | ((code >> 6U) & 0x3FU)));
              out.push_back(static_cast<char>(0x80 | (code & 0x3FU)));
            }
            break;
          }
          default:
            return false;
        }
      } else {
        out.push_back(ch);
      }
    }
    return false;
  }

  bool parse_number(JsonValue& out) {
    const std::size_t start = pos_;
    if (src_[pos_] == '-') {
      ++pos_;
    }
    while (pos_ < src_.size() &&
           std::isdigit(static_cast<unsigned char>(src_[pos_])) != 0) {
      ++pos_;
    }
    if (pos_ < src_.size() && src_[pos_] == '.') {
      ++pos_;
      while (pos_ < src_.size() &&
             std::isdigit(static_cast<unsigned char>(src_[pos_])) != 0) {
        ++pos_;
      }
    }
    if (pos_ < src_.size() && (src_[pos_] == 'e' || src_[pos_] == 'E')) {
      ++pos_;
      if (pos_ < src_.size() && (src_[pos_] == '+' || src_[pos_] == '-')) {
        ++pos_;
      }
      while (pos_ < src_.size() &&
             std::isdigit(static_cast<unsigned char>(src_[pos_])) != 0) {
        ++pos_;
      }
    }
    const std::string num_str = src_.substr(start, pos_ - start);
    char* end = nullptr;
    out.num_val = std::strtod(num_str.c_str(), &end);
    if (end == num_str.c_str()) {
      return false;
    }
    out.type = JsonValue::Type::Number;
    return true;
  }

  bool parse_array(JsonValue& out, int depth) {
    if (depth > kMaxJsonDepth || !consume('[')) {
      return false;
    }
    out.type = JsonValue::Type::Array;
    out.arr_val.clear();
    skip_ws();
    if (pos_ < src_.size() && src_[pos_] == ']') {
      ++pos_;
      return true;
    }
    for (;;) {
      JsonValue elem;
      if (!parse_value(elem, depth)) {
        return false;
      }
      out.arr_val.push_back(std::move(elem));
      if (consume(']')) {
        return true;
      }
      if (!consume(',')) {
        return false;
      }
    }
  }

  bool parse_object(JsonValue& out, int depth) {
    if (depth > kMaxJsonDepth || !consume('{')) {
      return false;
    }
    out.type = JsonValue::Type::Object;
    out.obj_val.clear();
    skip_ws();
    if (pos_ < src_.size() && src_[pos_] == '}') {
      ++pos_;
      return true;
    }
    for (;;) {
      skip_ws();
      std::string key;
      if (!parse_string(key)) {
        return false;
      }
      if (!consume(':')) {
        return false;
      }
      JsonValue val;
      if (!parse_value(val, depth)) {
        return false;
      }
      out.obj_val.emplace_back(std::move(key),
                               std::make_unique<JsonValue>(std::move(val)));
      if (consume('}')) {
        return true;
      }
      if (!consume(',')) {
        return false;
      }
    }
  }

  static constexpr int kMaxJsonDepth = 64;
  std::string src_;
  std::size_t pos_{0};
};

double finite_or_zero(double value) noexcept {
  return std::isfinite(value) ? value : 0.0;
}

bool write_file_atomic(const std::filesystem::path& target,
                       const std::string& content) {
  static std::atomic<std::uint64_t> tmp_seq{0};
  const std::uint64_t seq = tmp_seq.fetch_add(1ULL, std::memory_order_relaxed);
#ifdef _WIN32
  const std::filesystem::path tmp(target.wstring() + L".tmp." +
                                  std::to_wstring(GetCurrentProcessId()) +
                                  L"." + std::to_wstring(seq));
  HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                         FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT,
                         nullptr);
  if (h == INVALID_HANDLE_VALUE) {
    return false;
  }
  bool ok = true;
  std::size_t offset = 0;
  while (offset < content.size()) {
    const DWORD chunk = static_cast<DWORD>(
        std::min<std::size_t>(content.size() - offset, 65536U));
    DWORD written = 0;
    if (!WriteFile(h, content.data() + offset, chunk, &written, nullptr) ||
        written == 0) {
      ok = false;
      break;
    }
    offset += static_cast<std::size_t>(written);
  }
  if (ok) {
    ok = FlushFileBuffers(h) != FALSE;
  }
  CloseHandle(h);
  if (!ok) {
    DeleteFileW(tmp.c_str());
    return false;
  }
  if (!MoveFileExW(tmp.c_str(), target.c_str(),
                   MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    DeleteFileW(tmp.c_str());
    return false;
  }
  return true;
#else
  const std::filesystem::path tmp(
      target.string() + ".tmp." + std::to_string(::getpid()) + "." +
      std::to_string(seq));
  const int fd =
      ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC,
             0600);
  if (fd < 0) {
    return false;
  }
  bool ok = true;
  std::size_t offset = 0;
  while (offset < content.size()) {
    const ssize_t n =
        ::write(fd, content.data() + offset, content.size() - offset);
    if (n < 0) {
      if (errno == EINTR) {
        continue;
      }
      ok = false;
      break;
    }
    if (n == 0) {
      ok = false;
      break;
    }
    offset += static_cast<std::size_t>(n);
  }
  if (ok && ::fsync(fd) != 0) {
    ok = false;
  }
  if (::close(fd) != 0) {
    ok = false;
  }
  if (!ok) {
    ::unlink(tmp.c_str());
    return false;
  }
  if (::rename(tmp.c_str(), target.c_str()) != 0) {
    ::unlink(tmp.c_str());
    return false;
  }
  return true;
#endif
}

std::string default_settings_path() {
#ifdef _WIN32
  wchar_t buffer[MAX_PATH]{};
  const DWORD len = GetEnvironmentVariableW(L"APPDATA", buffer, MAX_PATH);
  if (len > 0 && len < MAX_PATH) {
    const int utf8_len = WideCharToMultiByte(CP_UTF8, 0, buffer, -1, nullptr, 0,
                                             nullptr, nullptr);
    if (utf8_len > 1) {
      std::string base(static_cast<std::size_t>(utf8_len - 1), '\0');
      WideCharToMultiByte(CP_UTF8, 0, buffer, -1, base.data(), utf8_len,
                          nullptr, nullptr);
      return base + "\\DeskMate\\settings.json";
    }
  }
  return "deskmate_settings.json";
#else
  const char* home = std::getenv("HOME");
  if (home != nullptr && home[0] != '\0') {
    return std::string(home) + "/.config/deskmate/settings.json";
  }
  return "/tmp/deskmate_settings.json";
#endif
}

}  // namespace

SettingsStore::SettingsStore(std::string storage_path)
    : storage_path_(storage_path.empty() ? default_settings_path()
                                         : std::move(storage_path)) {
  load();
}

bool SettingsStore::load() {
  constexpr std::uint64_t kMaxSettingsFileBytes = 4ULL * 1024ULL * 1024ULL;
  const std::filesystem::path file_path =
      deskmate::platform::utf8_to_fs_path(storage_path_);
  std::error_code ec;
  const auto file_size = std::filesystem::file_size(file_path, ec);
  if (ec || file_size > kMaxSettingsFileBytes) {
    return false;
  }
  std::ifstream in(file_path, std::ios::binary);
  if (!in.is_open()) {
    return false;
  }
  std::string content(static_cast<std::size_t>(file_size), '\0');
  in.read(content.data(), static_cast<std::streamsize>(file_size));
  const auto bytes_read = in.gcount();
  if (bytes_read < 0) {
    return false;
  }
  content.resize(static_cast<std::size_t>(bytes_read));
  JsonValue root;
  JsonParser parser(std::move(content));
  if (!parser.parse(root) || root.type != JsonValue::Type::Object) {
    return false;
  }
  prefs_.auto_virtual_display =
      root.get_bool("auto_virtual_display", prefs_.auto_virtual_display);
  prefs_.window_snapback_enabled =
      root.get_bool("window_snapback_enabled", prefs_.window_snapback_enabled);
  prefs_.idle_fps_policy_enabled =
      root.get_bool("idle_fps_policy_enabled", prefs_.idle_fps_policy_enabled);
  const auto idle_fps = root.get_i64("idle_fps", prefs_.idle_fps);
  prefs_.idle_fps = normalize_idle_fps_value(prefs_.idle_fps_policy_enabled,
                                             static_cast<int>(idle_fps));
  if (const auto perf = normalize_performance_preset_id(
          root.get_string("performance_preset", prefs_.performance_preset));
      perf.has_value()) {
    prefs_.performance_preset = *perf;
  }
  if (const auto pos =
          display_position_from_id(root.get_string("default_position", "right"));
      pos.has_value()) {
    prefs_.default_position = *pos;
  }
  prefs_.default_virtual_scale_percent = normalize_dpi_scale_percent(
      static_cast<int>(root.get_i64("default_virtual_scale_percent", 0)));
  prefs_.allow_input = root.get_bool("allow_input", prefs_.allow_input);
  if (const auto* clip_val = root.find("clipboardSyncEnabled");
      clip_val != nullptr && clip_val->type == JsonValue::Type::Bool) {
    prefs_.clipboard_sync_enabled = clip_val->bool_val;
  } else {
    prefs_.clipboard_sync_enabled =
        root.get_bool("clipboard_sync_enabled", prefs_.clipboard_sync_enabled);
  }
  prefs_.touch_input_mode =
      touch_mode_from_id(root.get_string("touch_input_mode", "compatible_gestures"));
  prefs_.multi_finger_gesture_mode = multi_finger_gesture_mode_from_id(
      root.get_string("multi_finger_gesture_mode", "three_or_four_fingers"));
  prefs_.game_touch_multi_finger_gestures =
      root.get_bool("game_touch_multi_finger_gestures", false);
  prefs_.auto_start_service =
      root.get_bool("auto_start_service", prefs_.auto_start_service);
  prefs_.auto_connect_on_plug =
      root.get_bool("auto_connect_on_plug", prefs_.auto_connect_on_plug);
  prefs_.auto_check_updates =
      root.get_bool("auto_check_updates", prefs_.auto_check_updates);
  prefs_.update_mirror_prefix = root.get_string("update_mirror_prefix");
  prefs_.skipped_update_version = root.get_string("skipped_update_version");
  prefs_.last_notified_update_version =
      root.get_string("last_notified_update_version");
  prefs_.preferred_monitor_name = root.get_string("preferred_monitor_name");
  prefs_.lan_service_enabled =
      root.get_bool("lan_service_enabled", prefs_.lan_service_enabled);
  {
    const auto raw_port = root.get_i64(
        "lan_tcp_port", static_cast<std::int64_t>(prefs_.lan_tcp_port));
    if (raw_port > 0 && raw_port <= 65535) {
      prefs_.lan_tcp_port = static_cast<std::uint16_t>(raw_port);
    }
  }
  {
    const std::string pref = root.get_string("lan_transport_preference",
                                             prefs_.lan_transport_preference);
    if (pref == "usb_first" || pref == "lan_preferred" || pref == "usb_only" ||
        pref == "lan_only") {
      prefs_.lan_transport_preference = pref;
    }
  }
  prefs_.ui_theme_mode = normalize_theme_mode(
      root.get_string("ui_theme_mode", prefs_.ui_theme_mode));
  prefs_.ui_accent_preset = normalize_accent_preset(
      root.get_string("ui_accent_preset", prefs_.ui_accent_preset));
  prefs_.ui_accent_custom_hex = normalize_hex_color(
      root.get_string("ui_accent_custom_hex", prefs_.ui_accent_custom_hex),
      "#F5B82E");
  prefs_.ui_reduce_motion =
      root.get_bool("ui_reduce_motion", prefs_.ui_reduce_motion);
  prefs_.ui_sidebar_collapsed =
      root.get_bool("ui_sidebar_collapsed", prefs_.ui_sidebar_collapsed);
  prefs_.perf_window_pinned =
      root.get_bool("perf_window_pinned", prefs_.perf_window_pinned);
  prefs_.perf_window_compact =
      root.get_bool("perf_window_compact", prefs_.perf_window_compact);
  prefs_.perf_window_details_expanded = root.get_bool(
      "perf_window_details_expanded", prefs_.perf_window_details_expanded);
  prefs_.perf_window_has_pos =
      root.get_bool("perf_window_has_pos", prefs_.perf_window_has_pos);
  prefs_.perf_window_x =
      static_cast<int>(root.get_i64("perf_window_x", prefs_.perf_window_x));
  prefs_.perf_window_y =
      static_cast<int>(root.get_i64("perf_window_y", prefs_.perf_window_y));
  prefs_.audio_mute_host = root.get_bool("audio_mute_host", false);
  prefs_.auto_switch_default_input_for_virtual_mic =
      root.get_bool("auto_switch_default_input_for_virtual_mic", true);
  prefs_.audio_target_device_ids.clear();
  if (const auto* audio_arr = root.find("audio_target_device_ids");
      audio_arr != nullptr && audio_arr->type == JsonValue::Type::Array) {
    for (const auto& item : audio_arr->arr_val) {
      if (item.type == JsonValue::Type::String && !item.str_val.empty()) {
        prefs_.audio_target_device_ids.insert(item.str_val);
      }
    }
  }

  prefs_.paired_devices.clear();
  if (const auto* arr = root.find("paired_devices");
      arr != nullptr && arr->type == JsonValue::Type::Array) {
    for (const auto& item : arr->arr_val) {
      if (item.type != JsonValue::Type::Object) {
        continue;
      }
      PairedDevice dev;
      dev.id = item.get_string("id");
      if (dev.id.empty()) {
        continue;
      }
      dev.default_name = item.get_string("default_name", "HarmonyOS / Android 设备");
      dev.custom_name = item.get_string("custom_name");
      dev.serial = item.get_string("serial");
      dev.manufacturer = item.get_string("manufacturer");
      dev.platform = client_platform_from_name(item.get_string("platform"));
      dev.allowed = item.get_bool("allowed", true);
      dev.manual_connect_only = item.get_bool("manual_connect_only", false);
      dev.last_connected_epoch_s = item.get_i64("last_connected_epoch_s", 0);
      dev.first_paired_epoch_s = item.get_i64("first_paired_epoch_s", 0);
      dev.last_resolution = item.get_string("last_resolution");
      dev.preferred_position =
          display_position_from_id(item.get_string("preferred_position"));
      if (const auto* pp = item.find("preferred_placement");
          pp != nullptr && pp->type == JsonValue::Type::Object) {
        SavedDisplayPlacement pl;
        pl.anchor_key = pp->get_string("anchor_key", "primary");
        if (pl.anchor_key.empty()) {
          pl.anchor_key = "primary";
        }
        pl.offset_x = pp->get_double("offset_x", 0.0);
        pl.offset_y = pp->get_double("offset_y", 0.0);
        pl.anchor_width = pp->get_double("anchor_width", 0.0);
        pl.anchor_height = pp->get_double("anchor_height", 0.0);
        pl.target_width = pp->get_double("target_width", 0.0);
        pl.target_height = pp->get_double("target_height", 0.0);
        const int cf = static_cast<int>(pp->get_i64("cardinal_fallback", 0));
        pl.cardinal_fallback = std::clamp(cf, 0, 3);
        dev.preferred_placement = std::move(pl);
      }
      if (const auto sp = display_scale_preset_from_id(
              item.get_string("scale_preset", "standard"));
          sp.has_value()) {
        dev.scale_preset = *sp;
      }
      dev.scale_percent = normalize_dpi_scale_percent(
          static_cast<int>(item.get_i64("scale_percent", 0)));
      dev.mirror_source_device_name =
          item.get_string("mirror_source_device_name");
      if (const auto* dev_perf = item.find("performance_preset");
          dev_perf != nullptr && dev_perf->type == JsonValue::Type::String) {
        dev.performance_preset =
            normalize_performance_preset_id(dev_perf->str_val);
      }
      if (const auto dev_prio = normalize_priority_tier_id(
              item.get_string("priority_tier", "auto"));
          dev_prio.has_value()) {
        dev.priority_tier = *dev_prio;
      }
      prefs_.paired_devices.push_back(std::move(dev));
    }
  }
  deduplicate_loaded_devices();
  sort_devices();
  return true;
}

bool SettingsStore::save() const {
  std::error_code ec;
  const std::filesystem::path target =
      deskmate::platform::utf8_to_fs_path(storage_path_);
  if (target.empty()) {
    return false;
  }
  if (target.has_parent_path()) {
    std::filesystem::create_directories(target.parent_path(), ec);
  }
  std::ostringstream out;
  out << "{\n";
  out << "  \"auto_virtual_display\": "
      << (prefs_.auto_virtual_display ? "true" : "false") << ",\n";
  out << "  \"window_snapback_enabled\": "
      << (prefs_.window_snapback_enabled ? "true" : "false") << ",\n";
  out << "  \"idle_fps_policy_enabled\": "
      << (prefs_.idle_fps_policy_enabled ? "true" : "false") << ",\n";
  out << "  \"idle_fps\": " << prefs_.idle_fps << ",\n";
  out << "  \"performance_preset\": \""
      << json_escape(prefs_.performance_preset) << "\",\n";
  out << "  \"default_position\": \""
      << display_position_id(prefs_.default_position) << "\",\n";
  out << "  \"default_virtual_scale_percent\": "
      << prefs_.default_virtual_scale_percent << ",\n";
  out << "  \"allow_input\": " << (prefs_.allow_input ? "true" : "false")
      << ",\n";
  out << "  \"clipboardSyncEnabled\": "
      << (prefs_.clipboard_sync_enabled ? "true" : "false") << ",\n";
  out << "  \"touch_input_mode\": \""
      << touch_mode_id(prefs_.touch_input_mode) << "\",\n";
  out << "  \"multi_finger_gesture_mode\": \""
      << multi_finger_gesture_mode_id(prefs_.multi_finger_gesture_mode)
      << "\",\n";
  out << "  \"game_touch_multi_finger_gestures\": "
      << (prefs_.game_touch_multi_finger_gestures ? "true" : "false")
      << ",\n";
  out << "  \"auto_start_service\": "
      << (prefs_.auto_start_service ? "true" : "false") << ",\n";
  out << "  \"auto_connect_on_plug\": "
      << (prefs_.auto_connect_on_plug ? "true" : "false") << ",\n";
  out << "  \"auto_check_updates\": "
      << (prefs_.auto_check_updates ? "true" : "false") << ",\n";
  out << "  \"update_mirror_prefix\": \""
      << json_escape(prefs_.update_mirror_prefix) << "\",\n";
  out << "  \"skipped_update_version\": \""
      << json_escape(prefs_.skipped_update_version) << "\",\n";
  out << "  \"last_notified_update_version\": \""
      << json_escape(prefs_.last_notified_update_version) << "\",\n";
  out << "  \"preferred_monitor_name\": \""
      << json_escape(prefs_.preferred_monitor_name) << "\",\n";
  out << "  \"lan_service_enabled\": "
      << (prefs_.lan_service_enabled ? "true" : "false") << ",\n";
  out << "  \"lan_tcp_port\": " << prefs_.lan_tcp_port << ",\n";
  out << "  \"lan_transport_preference\": \""
      << json_escape(prefs_.lan_transport_preference) << "\",\n";
  out << "  \"ui_theme_mode\": \""
      << json_escape(normalize_theme_mode(prefs_.ui_theme_mode)) << "\",\n";
  out << "  \"ui_accent_preset\": \""
      << json_escape(normalize_accent_preset(prefs_.ui_accent_preset)) << "\",\n";
  out << "  \"ui_accent_custom_hex\": \""
      << json_escape(normalize_hex_color(prefs_.ui_accent_custom_hex, "#F5B82E"))
      << "\",\n";
  out << "  \"ui_reduce_motion\": "
      << (prefs_.ui_reduce_motion ? "true" : "false") << ",\n";
  out << "  \"ui_sidebar_collapsed\": "
      << (prefs_.ui_sidebar_collapsed ? "true" : "false") << ",\n";
  out << "  \"perf_window_pinned\": "
      << (prefs_.perf_window_pinned ? "true" : "false") << ",\n";
  out << "  \"perf_window_compact\": "
      << (prefs_.perf_window_compact ? "true" : "false") << ",\n";
  out << "  \"perf_window_details_expanded\": "
      << (prefs_.perf_window_details_expanded ? "true" : "false") << ",\n";
  out << "  \"perf_window_has_pos\": "
      << (prefs_.perf_window_has_pos ? "true" : "false") << ",\n";
  out << "  \"perf_window_x\": " << prefs_.perf_window_x << ",\n";
  out << "  \"perf_window_y\": " << prefs_.perf_window_y << ",\n";
  out << "  \"audio_mute_host\": "
      << (prefs_.audio_mute_host ? "true" : "false") << ",\n";
  out << "  \"auto_switch_default_input_for_virtual_mic\": "
      << (prefs_.auto_switch_default_input_for_virtual_mic ? "true" : "false")
      << ",\n";
  out << "  \"audio_target_device_ids\": [";
  {
    std::size_t idx = 0;
    for (const auto& dev_id : prefs_.audio_target_device_ids) {
      if (idx++ > 0) {
        out << ", ";
      }
      out << "\"" << json_escape(dev_id) << "\"";
    }
  }
  out << "],\n";
  out << "  \"paired_devices\": [\n";
  for (std::size_t i = 0; i < prefs_.paired_devices.size(); ++i) {
    const auto& d = prefs_.paired_devices[i];
    out << "    {\n";
    out << "      \"id\": \"" << json_escape(d.id) << "\",\n";
    out << "      \"default_name\": \"" << json_escape(d.default_name) << "\",\n";
    out << "      \"custom_name\": \"" << json_escape(d.custom_name) << "\",\n";
    out << "      \"serial\": \"" << json_escape(d.serial) << "\",\n";
    out << "      \"manufacturer\": \"" << json_escape(d.manufacturer) << "\",\n";
    out << "      \"platform\": \""
        << deskmate::protocol::client_platform_name(d.platform) << "\",\n";
    out << "      \"allowed\": " << (d.allowed ? "true" : "false") << ",\n";
    out << "      \"manual_connect_only\": "
        << (d.manual_connect_only ? "true" : "false") << ",\n";
    out << "      \"last_connected_epoch_s\": " << d.last_connected_epoch_s
        << ",\n";
    out << "      \"first_paired_epoch_s\": " << d.first_paired_epoch_s << ",\n";
    out << "      \"last_resolution\": \"" << json_escape(d.last_resolution)
        << "\",\n";
    if (d.preferred_position.has_value()) {
      out << "      \"preferred_position\": \""
          << display_position_id(*d.preferred_position) << "\",\n";
    } else {
      out << "      \"preferred_position\": null,\n";
    }
    if (d.preferred_placement.has_value()) {
      const auto& pl = *d.preferred_placement;
      out << "      \"preferred_placement\": {\n";
      out << "        \"anchor_key\": \"" << json_escape(pl.anchor_key)
          << "\",\n";
      out << "        \"offset_x\": " << finite_or_zero(pl.offset_x) << ",\n";
      out << "        \"offset_y\": " << finite_or_zero(pl.offset_y) << ",\n";
      out << "        \"anchor_width\": " << finite_or_zero(pl.anchor_width)
          << ",\n";
      out << "        \"anchor_height\": " << finite_or_zero(pl.anchor_height)
          << ",\n";
      out << "        \"target_width\": " << finite_or_zero(pl.target_width)
          << ",\n";
      out << "        \"target_height\": " << finite_or_zero(pl.target_height)
          << ",\n";
      out << "        \"cardinal_fallback\": " << pl.cardinal_fallback
          << "\n";
      out << "      },\n";
    } else {
      out << "      \"preferred_placement\": null,\n";
    }
    out << "      \"scale_preset\": \""
        << display_scale_preset_id(d.scale_preset) << "\",\n";
    out << "      \"scale_percent\": " << d.scale_percent << ",\n";
    out << "      \"mirror_source_device_name\": \""
        << json_escape(d.mirror_source_device_name) << "\",\n";
    if (d.performance_preset.has_value()) {
      out << "      \"performance_preset\": \""
          << json_escape(*d.performance_preset) << "\",\n";
    } else {
      out << "      \"performance_preset\": null,\n";
    }
    out << "      \"priority_tier\": \"" << json_escape(d.priority_tier)
        << "\"\n";
    out << "    }" << (i + 1 < prefs_.paired_devices.size() ? "," : "") << "\n";
  }
  out << "  ]\n}\n";

  return write_file_atomic(target, out.str());
}

}  // namespace deskmate::windows
