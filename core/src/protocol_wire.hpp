#pragma once

#include "deskmate/protocol.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace deskmate::protocol::detail {

inline constexpr std::size_t kMaxControlBodyBytes = kMaxNonVideoPayload - 10;

inline void append_u16(std::vector<std::uint8_t>& out, std::uint16_t value) {
  out.push_back(static_cast<std::uint8_t>(value & 0xFFU));
  out.push_back(static_cast<std::uint8_t>((value >> 8U) & 0xFFU));
}

inline void append_u32(std::vector<std::uint8_t>& out, std::uint32_t value) {
  for (std::size_t i = 0; i < 4; ++i) {
    out.push_back(static_cast<std::uint8_t>((value >> (i * 8U)) & 0xFFU));
  }
}

inline void append_u64(std::vector<std::uint8_t>& out, std::uint64_t value) {
  for (std::size_t i = 0; i < 8; ++i) {
    out.push_back(static_cast<std::uint8_t>((value >> (i * 8U)) & 0xFFU));
  }
}

inline std::uint16_t read_u16(std::span<const std::uint8_t> bytes,
                              std::size_t offset) {
  return static_cast<std::uint16_t>(
      static_cast<std::uint16_t>(bytes[offset]) |
      (static_cast<std::uint16_t>(bytes[offset + 1]) << 8U));
}

inline std::uint32_t read_u32(std::span<const std::uint8_t> bytes,
                              std::size_t offset) {
  std::uint32_t value = 0;
  for (std::size_t index = 0; index < 4; ++index) {
    value |= static_cast<std::uint32_t>(bytes[offset + index]) << (index * 8U);
  }
  return value;
}

inline std::uint64_t read_u64(std::span<const std::uint8_t> bytes,
                              std::size_t offset) {
  std::uint64_t value = 0;
  for (std::size_t index = 0; index < 8; ++index) {
    value |= static_cast<std::uint64_t>(bytes[offset + index]) << (index * 8U);
  }
  return value;
}

inline ProtocolError error(ErrorCode code, ErrorAction action,
                           std::string_view detail) {
  return ProtocolError{code, action, detail};
}

inline bool append_str_u8(std::vector<std::uint8_t>& out,
                          std::string_view value, std::size_t max_len) {
  if (value.size() > max_len || value.size() > 255U) {
    return false;
  }
  out.push_back(static_cast<std::uint8_t>(value.size()));
  out.insert(out.end(), value.begin(), value.end());
  return true;
}

inline bool append_str_u16(std::vector<std::uint8_t>& out,
                           std::string_view value, std::size_t max_len) {
  if (value.size() > max_len || value.size() > 65535U) {
    return false;
  }
  append_u16(out, static_cast<std::uint16_t>(value.size()));
  out.insert(out.end(), value.begin(), value.end());
  return true;
}

inline bool read_str_u8(std::span<const std::uint8_t> body,
                        std::size_t& offset, std::size_t max_len,
                        std::string& out) {
  if (offset >= body.size()) {
    return false;
  }
  const std::size_t len = body[offset++];
  if (len > max_len || offset + len > body.size()) {
    return false;
  }
  out.assign(reinterpret_cast<const char*>(body.data() + offset), len);
  offset += len;
  return true;
}

inline bool read_str_u16(std::span<const std::uint8_t> body,
                         std::size_t& offset, std::size_t max_len,
                         std::string& out) {
  if (offset + 2 > body.size()) {
    return false;
  }
  const std::size_t len = read_u16(body, offset);
  offset += 2;
  if (len > max_len || offset + len > body.size()) {
    return false;
  }
  out.assign(reinterpret_cast<const char*>(body.data() + offset), len);
  offset += len;
  return true;
}

}  // namespace deskmate::protocol::detail
