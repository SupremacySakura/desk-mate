#include "deskmate/windows/host_state.hpp"
#include "deskmate/windows/capture_encoder.hpp"
#include "deskmate/windows/studio_ui_model.hpp"

#include <algorithm>
#include <chrono>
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
  const auto is_ws = [](unsigned char ch) { return std::isspace(ch) != 0; };
  value.erase(value.begin(),
              std::find_if(value.begin(), value.end(),
                           [&](unsigned char ch) { return !is_ws(ch); }));
  value.erase(std::find_if(value.rbegin(), value.rend(),
                           [&](unsigned char ch) { return !is_ws(ch); })
                  .base(),
              value.end());
  return value;
}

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

  bool parse_value(JsonValue& out) {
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
      return parse_object(out);
    }
    if (ch == '[') {
      return parse_array(out);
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

  bool parse_array(JsonValue& out) {
    if (!consume('[')) {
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
      if (!parse_value(elem)) {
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

  bool parse_object(JsonValue& out) {
    if (!consume('{')) {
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
      if (!parse_value(val)) {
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

  std::string src_;
  std::size_t pos_{0};
};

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

bool PairedDevice::is_generic_name(const std::string& name) {
  const std::string t = trim_ws(name);
  return t.empty() || t == "Android" || t == "Accessory" || t == "DeskMate" ||
         t == "DeskMate Extended Display" || t == "DeskMate accessory" ||
         t == "DeskMate device" || t == "DeskMate 平板设备" ||
         t == "DeskMate 设备" || t == "HarmonyOS 平板" ||
         t == "HarmonyOS 设备" || t == "HarmonyOS / Android 设备";
}

SettingsStore::SettingsStore(std::string storage_path)
    : storage_path_(storage_path.empty() ? default_settings_path()
                                         : std::move(storage_path)) {
  load();
}

std::int64_t SettingsStore::now_epoch_seconds() {
  return std::chrono::duration_cast<std::chrono::seconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

bool SettingsStore::load() {
  std::ifstream in(storage_path_, std::ios::binary);
  if (!in.is_open()) {
    return false;
  }
  std::ostringstream ss;
  ss << in.rdbuf();
  JsonValue root;
  JsonParser parser(ss.str());
  if (!parser.parse(root) || root.type != JsonValue::Type::Object) {
    return false;
  }
  prefs_.auto_virtual_display =
      root.get_bool("auto_virtual_display", prefs_.auto_virtual_display);
  prefs_.window_snapback_enabled =
      root.get_bool("window_snapback_enabled", prefs_.window_snapback_enabled);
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
  prefs_.audio_mute_host = root.get_bool("audio_mute_host", false);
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
      prefs_.paired_devices.push_back(std::move(dev));
    }
  }
  deduplicate_loaded_devices();
  sort_devices();
  return true;
}

bool SettingsStore::save() const {
  std::error_code ec;
  const std::filesystem::path target(storage_path_);
  if (target.has_parent_path()) {
    std::filesystem::create_directories(target.parent_path(), ec);
  }
  std::ostringstream out;
  out << "{\n";
  out << "  \"auto_virtual_display\": "
      << (prefs_.auto_virtual_display ? "true" : "false") << ",\n";
  out << "  \"window_snapback_enabled\": "
      << (prefs_.window_snapback_enabled ? "true" : "false") << ",\n";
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
  out << "  \"audio_mute_host\": "
      << (prefs_.audio_mute_host ? "true" : "false") << ",\n";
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
      out << "        \"offset_x\": " << pl.offset_x << ",\n";
      out << "        \"offset_y\": " << pl.offset_y << ",\n";
      out << "        \"anchor_width\": " << pl.anchor_width << ",\n";
      out << "        \"anchor_height\": " << pl.anchor_height << ",\n";
      out << "        \"target_width\": " << pl.target_width << ",\n";
      out << "        \"target_height\": " << pl.target_height << ",\n";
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
        << json_escape(d.mirror_source_device_name) << "\"\n";
    out << "    }" << (i + 1 < prefs_.paired_devices.size() ? "," : "") << "\n";
  }
  out << "  ]\n}\n";

  std::ofstream file(storage_path_, std::ios::binary | std::ios::trunc);
  if (!file.is_open()) {
    return false;
  }
  const std::string text = out.str();
  file.write(text.data(), static_cast<std::streamsize>(text.size()));
  return file.good();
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
