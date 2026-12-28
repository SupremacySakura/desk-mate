#pragma once

#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace deskmate::windows::json_dom {

inline std::string json_escape(std::string_view value) {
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

struct JsonValue {
  enum class Type { Null, Bool, Number, String, Array, Object };
  Type type{Type::Null};
  bool bool_val{false};
  double num_val{0.0};
  std::string str_val;
  std::vector<JsonValue> arr_val;
  std::vector<std::pair<std::string, std::unique_ptr<JsonValue>>> obj_val;

  [[nodiscard]] const JsonValue* find(std::string_view key) const {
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

  [[nodiscard]] std::int64_t get_i64(std::string_view key,
                                     std::int64_t def = 0) const {
    const auto* v = find(key);
    return (v != nullptr && v->type == Type::Number)
               ? static_cast<std::int64_t>(v->num_val)
               : def;
  }

  [[nodiscard]] double get_double(std::string_view key,
                                  double def = 0.0) const {
    const auto* v = find(key);
    return (v != nullptr && v->type == Type::Number) ? v->num_val : def;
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

class JsonParser {
 public:
  // max_depth <= 0 disables depth limits (Snapback). When positive (Settings
  // uses 64), parse_value rejects depth >= max_depth and containers reject
  // depth > max_depth, matching the original SettingsStore reader.
  explicit JsonParser(std::string text, int max_depth = 0)
      : src_(std::move(text)), max_depth_(max_depth) {}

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
    if (max_depth_ > 0 && depth >= max_depth_) {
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
    if ((max_depth_ > 0 && depth > max_depth_) || !consume('[')) {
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
    if ((max_depth_ > 0 && depth > max_depth_) || !consume('{')) {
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
      out.obj_val.emplace_back(
          std::move(key), std::make_unique<JsonValue>(std::move(val)));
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
  int max_depth_{0};
};

}  // namespace deskmate::windows::json_dom
