#pragma once

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace deskmate::windows {

struct SnapbackRect {
  int left{0};
  int top{0};
  int width{0};
  int height{0};

  [[nodiscard]] int right() const noexcept { return left + width; }
  [[nodiscard]] int bottom() const noexcept { return top + height; }
  [[nodiscard]] bool valid() const noexcept { return width > 0 && height > 0; }
  [[nodiscard]] bool contains_center_of(const SnapbackRect& other) const noexcept {
    if (!valid() || !other.valid()) {
      return false;
    }
    const int cx = other.left + other.width / 2;
    const int cy = other.top + other.height / 2;
    return cx >= left && cx < right() && cy >= top && cy < bottom();
  }
  [[nodiscard]] bool operator==(const SnapbackRect& other) const noexcept = default;
};

struct SavedDisplayWindow {
  std::string app_id;
  std::string title;
  std::uint64_t window_handle{0};
  double rel_x{0.0};
  double rel_y{0.0};
  double rel_w{0.0};
  double rel_h{0.0};
  bool was_maximized{false};

  [[nodiscard]] bool operator==(const SavedDisplayWindow& other) const noexcept {
    return app_id == other.app_id && title == other.title &&
           window_handle == other.window_handle &&
           was_maximized == other.was_maximized &&
           std::abs(rel_x - other.rel_x) < 1e-6 &&
           std::abs(rel_y - other.rel_y) < 1e-6 &&
           std::abs(rel_w - other.rel_w) < 1e-6 &&
           std::abs(rel_h - other.rel_h) < 1e-6;
  }
};

struct WindowSnapbackSnapshot {
  std::string device_id;
  std::int64_t updated_epoch_s{0};
  std::vector<SavedDisplayWindow> windows;
};

struct LiveWindowCandidate {
  std::uint64_t window_handle{0};
  std::string app_id;
  std::string title;
  SnapbackRect normal_rect;
  SnapbackRect current_rect;
  bool is_maximized{false};
  bool is_on_target_display{false};
};

struct WindowSnapbackMove {
  std::uint64_t window_handle{0};
  std::string app_id;
  std::string title;
  SnapbackRect target_rect;
  bool should_maximize{false};
  int match_tier{0};
};

inline constexpr std::size_t kMaxSnapbackWindowsPerDevice = 32;
inline constexpr int kSnapbackEmptyClearConfirmations = 2;

[[nodiscard]] inline std::string snapback_ascii_lower(std::string_view input) {
  std::string out;
  out.reserve(input.size());
  for (unsigned char ch : input) {
    out.push_back(static_cast<char>(std::tolower(ch)));
  }
  return out;
}

[[nodiscard]] inline std::string snapback_trim(std::string_view input) {
  std::size_t start = 0;
  while (start < input.size() &&
         std::isspace(static_cast<unsigned char>(input[start])) != 0) {
    ++start;
  }
  std::size_t end = input.size();
  while (end > start &&
         std::isspace(static_cast<unsigned char>(input[end - 1])) != 0) {
    --end;
  }
  return std::string(input.substr(start, end - start));
}

[[nodiscard]] inline std::string normalize_snapback_app_id(
    std::string_view path_or_name) {
  const std::size_t slash = path_or_name.find_last_of("\\/");
  const std::string_view base =
      (slash == std::string_view::npos) ? path_or_name
                                        : path_or_name.substr(slash + 1);
  return snapback_ascii_lower(snapback_trim(base));
}

[[nodiscard]] inline bool is_snapback_excluded_window_class(
    std::string_view class_name) {
  const std::string lower = snapback_ascii_lower(snapback_trim(class_name));
  if (lower.empty()) {
    return true;
  }
  static constexpr const char* kExcluded[] = {
      "progman",
      "workerw",
      "shell_traywnd",
      "shell_secondarytraywnd",
      "notifyiconoverflowwindow",
      "tasklistthumbnailwnd",
      "windows.ui.core.corewindow",
      "applicationframeinputsinkwindow",
      "edgeuiinputtopwndclass",
      "dummydwmlistenerwindow",
      "foregroundstaging",
      "multitaskingviewframe",
      "dv2controlhost",
      "msgrimewindowclass",
      "sysshadow",
      "tooltips_class32",
      "ime",
      "msctfime ui",
  };
  for (const char* item : kExcluded) {
    if (lower == item) {
      return true;
    }
  }
  return false;
}

[[nodiscard]] inline SnapbackRect workspace_rect_to_screen_rect(
    const SnapbackRect& workspace_rect, const SnapbackRect& monitor_bounds,
    const SnapbackRect& monitor_work_area) noexcept {
  if (!workspace_rect.valid() || !monitor_bounds.valid() ||
      !monitor_work_area.valid()) {
    return workspace_rect;
  }
  const int offset_x = monitor_work_area.left - monitor_bounds.left;
  const int offset_y = monitor_work_area.top - monitor_bounds.top;
  return SnapbackRect{
      workspace_rect.left + offset_x,
      workspace_rect.top + offset_y,
      workspace_rect.width,
      workspace_rect.height,
  };
}

[[nodiscard]] inline SnapbackRect fallback_normal_rect_in_work_area(
    const SnapbackRect& target_work_area) noexcept {
  if (!target_work_area.valid()) {
    return {};
  }
  const int min_w = std::min(200, target_work_area.width);
  const int min_h = std::min(150, target_work_area.height);
  const int w = std::clamp(
      static_cast<int>(
          std::lround(static_cast<double>(target_work_area.width) * 0.8)),
      min_w, target_work_area.width);
  const int h = std::clamp(
      static_cast<int>(
          std::lround(static_cast<double>(target_work_area.height) * 0.8)),
      min_h, target_work_area.height);
  const int left = target_work_area.left + (target_work_area.width - w) / 2;
  const int top = target_work_area.top + (target_work_area.height - h) / 2;
  return SnapbackRect{left, top, w, h};
}

[[nodiscard]] inline SnapbackRect resolve_maximized_normal_rect_for_target(
    const SnapbackRect& workspace_normal_rect,
    const SnapbackRect& normal_monitor_bounds,
    const SnapbackRect& normal_monitor_work_area,
    const SnapbackRect& target_bounds,
    const SnapbackRect& target_work_area) noexcept {
  if (workspace_normal_rect.valid()) {
    const SnapbackRect screen_normal = workspace_rect_to_screen_rect(
        workspace_normal_rect, normal_monitor_bounds, normal_monitor_work_area);
    if (target_bounds.valid() &&
        target_bounds.contains_center_of(screen_normal)) {
      return screen_normal;
    }
  }
  return fallback_normal_rect_in_work_area(target_work_area);
}

[[nodiscard]] inline SavedDisplayWindow normalize_window_to_work_area(
    const LiveWindowCandidate& candidate, const SnapbackRect& work_area) {
  SavedDisplayWindow saved;
  saved.app_id = normalize_snapback_app_id(candidate.app_id);
  saved.title = snapback_trim(candidate.title);
  saved.window_handle = candidate.window_handle;
  saved.was_maximized = candidate.is_maximized;

  const SnapbackRect& src =
      candidate.normal_rect.valid() ? candidate.normal_rect
                                    : candidate.current_rect;
  if (work_area.valid() && src.valid()) {
    const double ww = static_cast<double>(work_area.width);
    const double wh = static_cast<double>(work_area.height);
    saved.rel_x = static_cast<double>(src.left - work_area.left) / ww;
    saved.rel_y = static_cast<double>(src.top - work_area.top) / wh;
    saved.rel_w = std::max(0.01, static_cast<double>(src.width) / ww);
    saved.rel_h = std::max(0.01, static_cast<double>(src.height) / wh);
  }
  return saved;
}

[[nodiscard]] inline SnapbackRect restore_rect_in_work_area(
    double rel_x, double rel_y, double rel_w, double rel_h,
    const SnapbackRect& work_area) {
  if (!work_area.valid()) {
    return {};
  }
  const int min_w = std::min(200, work_area.width);
  const int min_h = std::min(150, work_area.height);

  const double safe_w =
      std::isfinite(rel_w) ? rel_w : 0.6;
  const double safe_h =
      std::isfinite(rel_h) ? rel_h : 0.6;
  const double safe_x =
      std::isfinite(rel_x) ? rel_x : 0.05;
  const double safe_y =
      std::isfinite(rel_y) ? rel_y : 0.05;

  const int raw_w =
      static_cast<int>(std::lround(safe_w * static_cast<double>(work_area.width)));
  const int raw_h =
      static_cast<int>(std::lround(safe_h * static_cast<double>(work_area.height)));
  const int clamped_w = std::clamp(raw_w, min_w, work_area.width);
  const int clamped_h = std::clamp(raw_h, min_h, work_area.height);

  const int raw_left =
      work_area.left +
      static_cast<int>(std::lround(safe_x * static_cast<double>(work_area.width)));
  const int raw_top =
      work_area.top +
      static_cast<int>(std::lround(safe_y * static_cast<double>(work_area.height)));

  const int max_left = work_area.left + work_area.width - clamped_w;
  const int max_top = work_area.top + work_area.height - clamped_h;
  const int clamped_left = std::clamp(raw_left, work_area.left, max_left);
  const int clamped_top = std::clamp(raw_top, work_area.top, max_top);

  return SnapbackRect{clamped_left, clamped_top, clamped_w, clamped_h};
}

namespace detail {

[[nodiscard]] inline bool title_prefix_or_substring_match(
    const std::string& a, const std::string& b, std::size_t& score_out) {
  const std::string la = snapback_ascii_lower(snapback_trim(a));
  const std::string lb = snapback_ascii_lower(snapback_trim(b));
  if (la.size() < 2 || lb.size() < 2) {
    return false;
  }
  if (la.rfind(lb, 0) == 0 || lb.rfind(la, 0) == 0) {
    score_out = std::min(la.size(), lb.size()) * 2 + 100;
    return true;
  }
  if (la.find(lb) != std::string::npos || lb.find(la) != std::string::npos) {
    score_out = std::min(la.size(), lb.size());
    return true;
  }
  // Common prefix of at least 6 bytes handles browser/editor tab title changes
  // such as "Doc.pdf - Chrome" vs "Doc.pdf (Page 2) - Chrome".
  std::size_t prefix = 0;
  const std::size_t limit = std::min(la.size(), lb.size());
  while (prefix < limit && la[prefix] == lb[prefix]) {
    ++prefix;
  }
  if (prefix >= 6) {
    score_out = prefix;
    return true;
  }
  return false;
}

inline std::string snapback_json_escape(std::string_view value) {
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

struct SnapbackJsonValue {
  enum class Type { Null, Bool, Number, String, Array, Object };
  Type type{Type::Null};
  bool bool_val{false};
  double num_val{0.0};
  std::string str_val;
  std::vector<SnapbackJsonValue> arr_val;
  std::vector<std::pair<std::string, std::unique_ptr<SnapbackJsonValue>>> obj_val;

  [[nodiscard]] const SnapbackJsonValue* find(std::string_view key) const {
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

  [[nodiscard]] std::string get_string(std::string_view key,
                                       const std::string& def = {}) const {
    const auto* v = find(key);
    return (v != nullptr && v->type == Type::String) ? v->str_val : def;
  }

  [[nodiscard]] bool get_bool(std::string_view key, bool def = false) const {
    const auto* v = find(key);
    return (v != nullptr && v->type == Type::Bool) ? v->bool_val : def;
  }

  [[nodiscard]] double get_double(std::string_view key,
                                  double def = 0.0) const {
    const auto* v = find(key);
    return (v != nullptr && v->type == Type::Number) ? v->num_val : def;
  }

  [[nodiscard]] std::int64_t get_i64(std::string_view key,
                                     std::int64_t def = 0) const {
    const auto* v = find(key);
    return (v != nullptr && v->type == Type::Number)
               ? static_cast<std::int64_t>(v->num_val)
               : def;
  }

  [[nodiscard]] std::uint64_t get_u64(std::string_view key,
                                      std::uint64_t def = 0) const {
    const auto* v = find(key);
    if (v == nullptr) {
      return def;
    }
    if (v->type == Type::String && !v->str_val.empty()) {
      char* end = nullptr;
      const unsigned long long parsed =
          std::strtoull(v->str_val.c_str(), &end, 10);
      if (end != v->str_val.c_str()) {
        return static_cast<std::uint64_t>(parsed);
      }
    }
    if (v->type == Type::Number && v->num_val >= 0.0) {
      return static_cast<std::uint64_t>(v->num_val);
    }
    return def;
  }
};

class SnapbackJsonParser {
 public:
  explicit SnapbackJsonParser(std::string text) : src_(std::move(text)) {}

  bool parse(SnapbackJsonValue& out) {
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

  bool parse_value(SnapbackJsonValue& out) {
    skip_ws();
    if (pos_ >= src_.size()) {
      return false;
    }
    const char ch = src_[pos_];
    if (ch == '"') {
      out.type = SnapbackJsonValue::Type::String;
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
      out.type = SnapbackJsonValue::Type::Bool;
      out.bool_val = true;
      return true;
    }
    if (ch == 'f' && src_.compare(pos_, 5, "false") == 0) {
      pos_ += 5;
      out.type = SnapbackJsonValue::Type::Bool;
      out.bool_val = false;
      return true;
    }
    if (ch == 'n' && src_.compare(pos_, 4, "null") == 0) {
      pos_ += 4;
      out.type = SnapbackJsonValue::Type::Null;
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

  bool parse_number(SnapbackJsonValue& out) {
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
    out.type = SnapbackJsonValue::Type::Number;
    return true;
  }

  bool parse_array(SnapbackJsonValue& out) {
    if (!consume('[')) {
      return false;
    }
    out.type = SnapbackJsonValue::Type::Array;
    out.arr_val.clear();
    skip_ws();
    if (pos_ < src_.size() && src_[pos_] == ']') {
      ++pos_;
      return true;
    }
    for (;;) {
      SnapbackJsonValue elem;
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

  bool parse_object(SnapbackJsonValue& out) {
    if (!consume('{')) {
      return false;
    }
    out.type = SnapbackJsonValue::Type::Object;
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
      SnapbackJsonValue val;
      if (!parse_value(val)) {
        return false;
      }
      out.obj_val.emplace_back(
          std::move(key), std::make_unique<SnapbackJsonValue>(std::move(val)));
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

}  // namespace detail

[[nodiscard]] inline std::vector<WindowSnapbackMove> plan_window_snapback_moves(
    const WindowSnapbackSnapshot& snapshot,
    const std::vector<LiveWindowCandidate>& candidates,
    const SnapbackRect& target_work_area) {
  std::vector<WindowSnapbackMove> moves;
  if (!target_work_area.valid() || snapshot.windows.empty() ||
      candidates.empty()) {
    return moves;
  }

  struct NormalizedCand {
    std::size_t index{0};
    std::string app_id;
    std::string title;
  };
  std::vector<NormalizedCand> norm_cands;
  norm_cands.reserve(candidates.size());
  for (std::size_t i = 0; i < candidates.size(); ++i) {
    const auto app = normalize_snapback_app_id(candidates[i].app_id);
    if (candidates[i].window_handle == 0 || app.empty()) {
      continue;
    }
    norm_cands.push_back(
        NormalizedCand{i, app, snapback_trim(candidates[i].title)});
  }
  if (norm_cands.empty()) {
    return moves;
  }

  std::vector<bool> used_saved(snapshot.windows.size(), false);
  std::vector<bool> used_cand(norm_cands.size(), false);

  auto emit_pair = [&](std::size_t s_idx, std::size_t c_idx, int tier) {
    used_saved[s_idx] = true;
    used_cand[c_idx] = true;
    const auto& cand = candidates[norm_cands[c_idx].index];
    if (cand.is_on_target_display) {
      return;
    }
    const auto& saved = snapshot.windows[s_idx];
    WindowSnapbackMove mv;
    mv.window_handle = cand.window_handle;
    mv.app_id = norm_cands[c_idx].app_id;
    mv.title = norm_cands[c_idx].title;
    mv.target_rect = restore_rect_in_work_area(
        saved.rel_x, saved.rel_y, saved.rel_w, saved.rel_h, target_work_area);
    mv.should_maximize = saved.was_maximized;
    mv.match_tier = tier;
    if (mv.target_rect.valid()) {
      moves.push_back(std::move(mv));
    }
  };

  // Tier 1: exact runtime window handle + same app_id.
  for (std::size_t s = 0; s < snapshot.windows.size(); ++s) {
    const auto& saved = snapshot.windows[s];
    const std::string s_app = normalize_snapback_app_id(saved.app_id);
    if (saved.window_handle == 0 || s_app.empty()) {
      continue;
    }
    for (std::size_t c = 0; c < norm_cands.size(); ++c) {
      if (used_cand[c]) {
        continue;
      }
      if (norm_cands[c].app_id == s_app &&
          candidates[norm_cands[c].index].window_handle ==
              saved.window_handle) {
        emit_pair(s, c, 1);
        break;
      }
    }
  }

  // Tier 2: same app_id + exact non-empty title match.
  for (std::size_t s = 0; s < snapshot.windows.size(); ++s) {
    if (used_saved[s]) {
      continue;
    }
    const auto& saved = snapshot.windows[s];
    const std::string s_app = normalize_snapback_app_id(saved.app_id);
    const std::string s_title = snapback_ascii_lower(snapback_trim(saved.title));
    if (s_app.empty() || s_title.empty()) {
      continue;
    }
    for (std::size_t c = 0; c < norm_cands.size(); ++c) {
      if (used_cand[c]) {
        continue;
      }
      if (norm_cands[c].app_id == s_app &&
          snapback_ascii_lower(norm_cands[c].title) == s_title) {
        emit_pair(s, c, 2);
        break;
      }
    }
  }

  // Tier 3: same app_id + title prefix/substring match (best score first).
  for (std::size_t s = 0; s < snapshot.windows.size(); ++s) {
    if (used_saved[s]) {
      continue;
    }
    const auto& saved = snapshot.windows[s];
    const std::string s_app = normalize_snapback_app_id(saved.app_id);
    if (s_app.empty() || snapback_trim(saved.title).empty()) {
      continue;
    }
    std::optional<std::size_t> best_c;
    std::size_t best_score = 0;
    for (std::size_t c = 0; c < norm_cands.size(); ++c) {
      if (used_cand[c] || norm_cands[c].app_id != s_app) {
        continue;
      }
      std::size_t score = 0;
      if (detail::title_prefix_or_substring_match(saved.title,
                                                  norm_cands[c].title, score)) {
        if (!best_c.has_value() || score > best_score) {
          best_c = c;
          best_score = score;
        }
      }
    }
    if (best_c.has_value()) {
      emit_pair(s, *best_c, 3);
    }
  }

  // Tier 4: sole remaining unmatched window for a given app_id in both pools.
  std::unordered_map<std::string, std::vector<std::size_t>> rem_saved;
  std::unordered_map<std::string, std::vector<std::size_t>> rem_cand;
  for (std::size_t s = 0; s < snapshot.windows.size(); ++s) {
    if (used_saved[s]) {
      continue;
    }
    const std::string s_app = normalize_snapback_app_id(snapshot.windows[s].app_id);
    if (!s_app.empty()) {
      rem_saved[s_app].push_back(s);
    }
  }
  for (std::size_t c = 0; c < norm_cands.size(); ++c) {
    if (!used_cand[c]) {
      rem_cand[norm_cands[c].app_id].push_back(c);
    }
  }
  for (const auto& [app, s_list] : rem_saved) {
    if (s_list.size() != 1U) {
      continue;
    }
    const auto it = rem_cand.find(app);
    if (it != rem_cand.end() && it->second.size() == 1U) {
      emit_pair(s_list[0], it->second[0], 4);
    }
  }

  return moves;
}

class WindowSnapbackStore {
 public:
  explicit WindowSnapbackStore(std::string storage_path = {})
      : storage_path_(std::move(storage_path)) {
    if (!storage_path_.empty()) {
      (void)load();
    }
  }

  [[nodiscard]] const std::string& path() const noexcept {
    return storage_path_;
  }

  void set_storage_path(std::string path) {
    storage_path_ = std::move(path);
    if (!storage_path_.empty()) {
      (void)load();
    }
  }

  [[nodiscard]] std::optional<WindowSnapbackSnapshot> snapshot_for(
      const std::string& device_id) const {
    const auto it = snapshots_.find(device_id);
    if (it == snapshots_.end()) {
      return std::nullopt;
    }
    return it->second;
  }

  // Records a window sample for `device_id` with empty-overwrite protection:
  // - Never overwrites an existing snapshot with an empty list when the
  //   virtual display is offline/tearing down.
  // - When online & extended, requires `kSnapbackEmptyClearConfirmations`
  //   consecutive empty reads before clearing a previously valid snapshot.
  bool record_sample(const std::string& device_id,
                     std::vector<SavedDisplayWindow> windows,
                     bool display_online_and_extended,
                     std::int64_t epoch_s = 0) {
    if (device_id.empty()) {
      return false;
    }
    if (windows.size() > kMaxSnapbackWindowsPerDevice) {
      windows.resize(kMaxSnapbackWindowsPerDevice);
    }
    const std::int64_t ts =
        epoch_s > 0
            ? epoch_s
            : std::chrono::duration_cast<std::chrono::seconds>(
                  std::chrono::system_clock::now().time_since_epoch())
                  .count();

    if (windows.empty()) {
      if (!display_online_and_extended) {
        return false;
      }
      int& empty_count = consecutive_empty_[device_id];
      ++empty_count;
      if (empty_count < kSnapbackEmptyClearConfirmations) {
        return false;
      }
      const auto erased = snapshots_.erase(device_id);
      if (erased > 0) {
        (void)save();
        return true;
      }
      return false;
    }

    consecutive_empty_[device_id] = 0;
    auto it = snapshots_.find(device_id);
    if (it != snapshots_.end() && it->second.windows == windows) {
      it->second.updated_epoch_s = ts;
      return false;
    }
    WindowSnapbackSnapshot snap;
    snap.device_id = device_id;
    snap.updated_epoch_s = ts;
    snap.windows = std::move(windows);
    snapshots_[device_id] = std::move(snap);
    (void)save();
    return true;
  }

  void clear_device(const std::string& device_id) {
    consecutive_empty_.erase(device_id);
    if (snapshots_.erase(device_id) > 0) {
      (void)save();
    }
  }

  bool load() {
    if (storage_path_.empty()) {
      return false;
    }
    std::ifstream in(storage_path_, std::ios::binary);
    if (!in.is_open()) {
      return false;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    detail::SnapbackJsonValue root;
    detail::SnapbackJsonParser parser(ss.str());
    if (!parser.parse(root) ||
        root.type != detail::SnapbackJsonValue::Type::Object) {
      return false;
    }
    const auto* devices = root.find("devices");
    if (devices == nullptr ||
        devices->type != detail::SnapbackJsonValue::Type::Array) {
      return false;
    }
    std::unordered_map<std::string, WindowSnapbackSnapshot> loaded;
    for (const auto& dev_val : devices->arr_val) {
      if (dev_val.type != detail::SnapbackJsonValue::Type::Object) {
        continue;
      }
      WindowSnapbackSnapshot snap;
      snap.device_id = dev_val.get_string("device_id");
      if (snap.device_id.empty()) {
        continue;
      }
      snap.updated_epoch_s = dev_val.get_i64("updated_epoch_s", 0);
      const auto* wins = dev_val.find("windows");
      if (wins != nullptr &&
          wins->type == detail::SnapbackJsonValue::Type::Array) {
        for (const auto& w_val : wins->arr_val) {
          if (w_val.type != detail::SnapbackJsonValue::Type::Object) {
            continue;
          }
          SavedDisplayWindow w;
          w.app_id = normalize_snapback_app_id(w_val.get_string("app_id"));
          if (w.app_id.empty()) {
            continue;
          }
          w.title = w_val.get_string("title");
          w.window_handle = w_val.get_u64("window_handle", 0);
          w.rel_x = w_val.get_double("rel_x", 0.0);
          w.rel_y = w_val.get_double("rel_y", 0.0);
          w.rel_w = w_val.get_double("rel_w", 0.5);
          w.rel_h = w_val.get_double("rel_h", 0.5);
          w.was_maximized = w_val.get_bool("was_maximized", false);
          snap.windows.push_back(std::move(w));
          if (snap.windows.size() >= kMaxSnapbackWindowsPerDevice) {
            break;
          }
        }
      }
      if (!snap.windows.empty()) {
        loaded[snap.device_id] = std::move(snap);
      }
    }
    snapshots_ = std::move(loaded);
    consecutive_empty_.clear();
    return true;
  }

  bool save() const {
    if (storage_path_.empty()) {
      return false;
    }
    std::error_code ec;
    const std::filesystem::path target(storage_path_);
    if (target.has_parent_path()) {
      std::filesystem::create_directories(target.parent_path(), ec);
    }

    std::vector<const WindowSnapbackSnapshot*> ordered;
    ordered.reserve(snapshots_.size());
    for (const auto& [id, snap] : snapshots_) {
      (void)id;
      ordered.push_back(&snap);
    }
    std::sort(ordered.begin(), ordered.end(),
              [](const WindowSnapbackSnapshot* a,
                 const WindowSnapbackSnapshot* b) {
                return a->device_id < b->device_id;
              });

    std::ostringstream out;
    out << "{\n  \"version\": 1,\n  \"devices\": [\n";
    for (std::size_t i = 0; i < ordered.size(); ++i) {
      const auto& snap = *ordered[i];
      out << "    {\n";
      out << "      \"device_id\": \""
          << detail::snapback_json_escape(snap.device_id) << "\",\n";
      out << "      \"updated_epoch_s\": " << snap.updated_epoch_s << ",\n";
      out << "      \"windows\": [\n";
      for (std::size_t j = 0; j < snap.windows.size(); ++j) {
        const auto& w = snap.windows[j];
        out << "        {\n";
        out << "          \"app_id\": \""
            << detail::snapback_json_escape(w.app_id) << "\",\n";
        out << "          \"title\": \""
            << detail::snapback_json_escape(w.title) << "\",\n";
        out << "          \"window_handle\": \"" << w.window_handle << "\",\n";
        out << "          \"rel_x\": " << w.rel_x << ",\n";
        out << "          \"rel_y\": " << w.rel_y << ",\n";
        out << "          \"rel_w\": " << w.rel_w << ",\n";
        out << "          \"rel_h\": " << w.rel_h << ",\n";
        out << "          \"was_maximized\": "
            << (w.was_maximized ? "true" : "false") << "\n";
        out << "        }" << (j + 1 < snap.windows.size() ? "," : "") << "\n";
      }
      out << "      ]\n";
      out << "    }" << (i + 1 < ordered.size() ? "," : "") << "\n";
    }
    out << "  ]\n}\n";

    const std::string text = out.str();
    const std::filesystem::path tmp_path =
        target.string() + ".tmp";
    {
      std::ofstream file(tmp_path, std::ios::binary | std::ios::trunc);
      if (!file.is_open()) {
        return false;
      }
      file.write(text.data(), static_cast<std::streamsize>(text.size()));
      file.flush();
      if (!file.good()) {
        file.close();
        std::filesystem::remove(tmp_path, ec);
        return false;
      }
    }
    std::filesystem::rename(tmp_path, target, ec);
    if (ec) {
      // On Windows, std::filesystem::rename may fail if target exists on some
      // CRT/MinGW builds; fall back to remove + rename.
      std::error_code rm_ec;
      std::filesystem::remove(target, rm_ec);
      ec.clear();
      std::filesystem::rename(tmp_path, target, ec);
      if (ec) {
        std::filesystem::remove(tmp_path, rm_ec);
        return false;
      }
    }
    return true;
  }

 private:
  std::string storage_path_;
  std::unordered_map<std::string, WindowSnapbackSnapshot> snapshots_;
  std::unordered_map<std::string, int> consecutive_empty_;
};

// System-level Win32 integration manager (implemented in src/window_snapback.cpp).
// All Win32 window enumeration & move APIs execute strictly outside core locks
// and on a dedicated background worker thread (or synchronous pre-destroy call
// from unlocked context).
class WindowSnapbackManager {
 public:
  using LogCallback = std::function<void(std::string)>;

  explicit WindowSnapbackManager(std::string storage_path = {});
  ~WindowSnapbackManager();

  WindowSnapbackManager(const WindowSnapbackManager&) = delete;
  WindowSnapbackManager& operator=(const WindowSnapbackManager&) = delete;

  void set_storage_path(std::string path);
  void set_log_callback(LogCallback cb);
  void set_enabled(bool enabled) noexcept;
  [[nodiscard]] bool enabled() const noexcept;

  // Synchronous capture used right before destroying a virtual display.
  // MUST NOT be called while holding HostController::mutex_ or injector_mutex.
  void capture_before_destroy(const std::string& device_id,
                              std::uintptr_t monitor_handle,
                              SnapbackRect monitor_rect);

  // Non-blocking throttled (~4s) periodic sample dispatched to worker thread.
  void request_periodic_sample(const std::string& device_id,
                               std::uintptr_t monitor_handle,
                               SnapbackRect monitor_rect);

  // Schedules a debounced (~700ms) restore on the worker thread, cancellable
  // by generation/device/link when disconnect or mode change occurs.
  void schedule_restore(const std::string& device_id, std::uint64_t link_id,
                        std::uintptr_t monitor_handle,
                        SnapbackRect monitor_rect, int delay_ms = 700);

  void cancel_for_device(const std::string& device_id);
  void cancel_for_link(std::uint64_t link_id);
  void cancel_all();
  void shutdown();

  [[nodiscard]] static std::string default_storage_path_for_settings(
      const std::string& settings_path);

 private:
  struct PendingSample {
    std::string device_id;
    std::uintptr_t monitor_handle{0};
    SnapbackRect monitor_rect;
  };

  struct PendingRestore {
    std::string device_id;
    std::uint64_t link_id{0};
    std::uint64_t generation{0};
    std::uintptr_t monitor_handle{0};
    SnapbackRect monitor_rect;
    std::chrono::steady_clock::time_point run_at{};
  };

  void ensure_worker_started_locked();
  void worker_loop();
  void run_sample(const std::string& device_id, std::uintptr_t monitor_handle,
                  SnapbackRect monitor_rect, bool display_online_and_extended);
  void run_restore(const PendingRestore& job);
  void log(std::string line);

  std::atomic<bool> enabled_{true};
  mutable std::mutex store_mutex_;
  WindowSnapbackStore store_;

  mutable std::mutex log_mutex_;
  LogCallback log_cb_;

  std::mutex worker_mutex_;
  std::condition_variable worker_cv_;
  std::thread worker_;
  bool worker_started_{false};
  bool worker_stop_{false};
  std::uint64_t next_generation_{1};
  std::unordered_map<std::string, std::chrono::steady_clock::time_point>
      last_periodic_sample_at_;
  std::vector<PendingSample> pending_samples_;
  std::unordered_map<std::string, PendingRestore> pending_restores_;
};

}  // namespace deskmate::windows
