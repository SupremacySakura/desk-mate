#include "update_json.hpp"

#include <cctype>
#include <cstdint>
#include <memory>
#include <utility>

namespace deskmate::platform::detail {
namespace {

void append_utf8(std::string& out, unsigned code) {
  if (code < 0x80u) {
    out.push_back(static_cast<char>(code));
  } else if (code < 0x800u) {
    out.push_back(static_cast<char>(0xC0u | (code >> 6u)));
    out.push_back(static_cast<char>(0x80u | (code & 0x3Fu)));
  } else if (code < 0x10000u) {
    out.push_back(static_cast<char>(0xE0u | (code >> 12u)));
    out.push_back(static_cast<char>(0x80u | ((code >> 6u) & 0x3Fu)));
    out.push_back(static_cast<char>(0x80u | (code & 0x3Fu)));
  } else {
    out.push_back(static_cast<char>(0xF0u | (code >> 18u)));
    out.push_back(static_cast<char>(0x80u | ((code >> 12u) & 0x3Fu)));
    out.push_back(static_cast<char>(0x80u | ((code >> 6u) & 0x3Fu)));
    out.push_back(static_cast<char>(0x80u | (code & 0x3Fu)));
  }
}

}  // namespace

const JsonVal* JsonVal::find(std::string_view key) const {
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

bool MiniJsonParser::parse(JsonVal& out) {
  skip_ws();
  if (!parse_value(out, 0)) {
    return false;
  }
  skip_ws();
  return pos_ == src_.size();
}

void MiniJsonParser::skip_ws() {
  while (pos_ < src_.size() &&
         std::isspace(static_cast<unsigned char>(src_[pos_])) != 0) {
    ++pos_;
  }
}

bool MiniJsonParser::consume(char expected) {
  skip_ws();
  if (pos_ < src_.size() && src_[pos_] == expected) {
    ++pos_;
    return true;
  }
  return false;
}

bool MiniJsonParser::parse_value(JsonVal& out, int depth) {
  if (depth >= kMaxJsonDepth) {
    return false;
  }
  skip_ws();
  if (pos_ >= src_.size()) {
    return false;
  }
  const char ch = src_[pos_];
  if (ch == '"') {
    out.type = JsonVal::Type::String;
    return parse_string(out.str_val);
  }
  if (ch == '{') {
    return parse_object(out, depth + 1);
  }
  if (ch == '[') {
    return parse_array(out, depth + 1);
  }
  if (ch == 't' && src_.substr(pos_, 4) == "true") {
    pos_ += 4;
    out.type = JsonVal::Type::Bool;
    out.bool_val = true;
    return true;
  }
  if (ch == 'f' && src_.substr(pos_, 5) == "false") {
    pos_ += 5;
    out.type = JsonVal::Type::Bool;
    out.bool_val = false;
    return true;
  }
  if (ch == 'n' && src_.substr(pos_, 4) == "null") {
    pos_ += 4;
    out.type = JsonVal::Type::Null;
    return true;
  }
  if (ch == '-' || std::isdigit(static_cast<unsigned char>(ch)) != 0) {
    return parse_number(out);
  }
  return false;
}

bool MiniJsonParser::parse_hex4(unsigned& code) {
  if (pos_ + 4 > src_.size()) {
    return false;
  }
  code = 0;
  for (int i = 0; i < 4; ++i) {
    const char h = src_[pos_++];
    code <<= 4u;
    if (h >= '0' && h <= '9') {
      code |= static_cast<unsigned>(h - '0');
    } else if (h >= 'a' && h <= 'f') {
      code |= static_cast<unsigned>(h - 'a' + 10);
    } else if (h >= 'A' && h <= 'F') {
      code |= static_cast<unsigned>(h - 'A' + 10);
    } else {
      return false;
    }
  }
  return true;
}

bool MiniJsonParser::parse_string(std::string& out) {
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
    if (static_cast<unsigned char>(ch) < 0x20u) {
      return false;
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
          unsigned code = 0;
          if (!parse_hex4(code)) {
            return false;
          }
          if (code == 0u) {
            return false;
          }
          if (code >= 0xDC00u && code <= 0xDFFFu) {
            return false;
          }
          if (code >= 0xD800u && code <= 0xDBFFu) {
            if (pos_ + 6 > src_.size() || src_[pos_] != '\\' ||
                src_[pos_ + 1] != 'u') {
              return false;
            }
            pos_ += 2;
            unsigned low = 0;
            if (!parse_hex4(low) || low < 0xDC00u || low > 0xDFFFu) {
              return false;
            }
            code = 0x10000u + (((code - 0xD800u) << 10u) | (low - 0xDC00u));
          }
          append_utf8(out, code);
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

bool MiniJsonParser::parse_number(JsonVal& out) {
  const std::size_t start = pos_;
  if (src_[pos_] == '-') {
    ++pos_;
  }
  if (pos_ >= src_.size() ||
      std::isdigit(static_cast<unsigned char>(src_[pos_])) == 0) {
    return false;
  }
  std::uint64_t uval = 0;
  bool ok_uint = (src_[start] != '-');
  while (pos_ < src_.size() &&
         std::isdigit(static_cast<unsigned char>(src_[pos_])) != 0) {
    const unsigned digit = static_cast<unsigned>(src_[pos_] - '0');
    if (ok_uint && uval <= (UINT64_MAX - digit) / 10ULL) {
      uval = uval * 10ULL + digit;
    } else {
      ok_uint = false;
    }
    ++pos_;
  }
  if (pos_ < src_.size() && src_[pos_] == '.') {
    ok_uint = false;
    ++pos_;
    if (pos_ >= src_.size() ||
        std::isdigit(static_cast<unsigned char>(src_[pos_])) == 0) {
      return false;
    }
    while (pos_ < src_.size() &&
           std::isdigit(static_cast<unsigned char>(src_[pos_])) != 0) {
      ++pos_;
    }
  }
  if (pos_ < src_.size() && (src_[pos_] == 'e' || src_[pos_] == 'E')) {
    ok_uint = false;
    ++pos_;
    if (pos_ < src_.size() && (src_[pos_] == '+' || src_[pos_] == '-')) {
      ++pos_;
    }
    if (pos_ >= src_.size() ||
        std::isdigit(static_cast<unsigned char>(src_[pos_])) == 0) {
      return false;
    }
    while (pos_ < src_.size() &&
           std::isdigit(static_cast<unsigned char>(src_[pos_])) != 0) {
      ++pos_;
    }
  }
  out.type = JsonVal::Type::Number;
  out.uint_val = ok_uint ? uval : 0;
  out.valid_uint = ok_uint;
  return true;
}

bool MiniJsonParser::parse_array(JsonVal& out, int depth) {
  if (depth > kMaxJsonDepth || !consume('[')) {
    return false;
  }
  out.type = JsonVal::Type::Array;
  out.arr_val.clear();
  skip_ws();
  if (pos_ < src_.size() && src_[pos_] == ']') {
    ++pos_;
    return true;
  }
  for (;;) {
    JsonVal elem;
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

bool MiniJsonParser::parse_object(JsonVal& out, int depth) {
  if (depth > kMaxJsonDepth || !consume('{')) {
    return false;
  }
  out.type = JsonVal::Type::Object;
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
    if (out.find(key) != nullptr) {
      return false;
    }
    if (!consume(':')) {
      return false;
    }
    JsonVal val;
    if (!parse_value(val, depth)) {
      return false;
    }
    out.obj_val.emplace_back(std::move(key),
                             std::make_unique<JsonVal>(std::move(val)));
    if (consume('}')) {
      return true;
    }
    if (!consume(',')) {
      return false;
    }
  }
}

}  // namespace deskmate::platform::detail
