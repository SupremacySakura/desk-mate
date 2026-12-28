#pragma once

#include "deskmate_cabi.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace deskmate::cabi_detail {

struct OwnedBytesGuard {
  DmOwnedBytes buf{};

  OwnedBytesGuard() = default;
  explicit OwnedBytesGuard(DmOwnedBytes b) : buf(b) {}
  ~OwnedBytesGuard() { dm_cabi_bytes_free(buf); }

  OwnedBytesGuard(const OwnedBytesGuard&) = delete;
  OwnedBytesGuard& operator=(const OwnedBytesGuard&) = delete;

  [[nodiscard]] std::vector<std::uint8_t> to_vector() const {
    if (buf.ptr == nullptr || buf.len == 0) {
      return {};
    }
    return std::vector<std::uint8_t>(buf.ptr, buf.ptr + buf.len);
  }

  [[nodiscard]] std::string to_string() const {
    if (buf.ptr == nullptr || buf.len == 0) {
      return {};
    }
    return std::string(reinterpret_cast<const char*>(buf.ptr), buf.len);
  }
};

[[nodiscard]] inline DmSlice to_slice(std::span<const std::uint8_t> s) noexcept {
  return DmSlice{s.empty() ? nullptr : s.data(), s.size()};
}

[[nodiscard]] inline DmSlice to_slice(std::string_view s) noexcept {
  return DmSlice{
      s.empty() ? nullptr : reinterpret_cast<const std::uint8_t*>(s.data()),
      s.size()};
}

[[nodiscard]] inline std::string_view to_string_view(DmSlice s) noexcept {
  if (s.ptr == nullptr || s.len == 0) {
    return {};
  }
  return std::string_view(reinterpret_cast<const char*>(s.ptr), s.len);
}

[[nodiscard]] inline std::string to_string(DmSlice s) {
  if (s.ptr == nullptr || s.len == 0) {
    return {};
  }
  return std::string(reinterpret_cast<const char*>(s.ptr), s.len);
}

[[nodiscard]] inline std::vector<std::uint8_t> to_vector(DmSlice s) {
  if (s.ptr == nullptr || s.len == 0) {
    return {};
  }
  return std::vector<std::uint8_t>(s.ptr, s.ptr + s.len);
}

template <typename T, typename C, typename F, typename Conv, typename... Args>
[[nodiscard]] inline const std::optional<T>& optional_cache(
    std::optional<T>& cache, F f, Conv conv, Args&&... args) {
  C c{};
  if (f(std::forward<Args>(args)..., &c)) {
    cache = conv(c);
  } else {
    cache.reset();
  }
  return cache;
}

template <typename T, typename C, auto Conv, typename F, typename... Args>
[[nodiscard]] inline std::vector<T> collect_vec(F f, Args&&... args) {
  std::vector<T> out;
  auto cb = [](void* ctx, const C* item) {
    static_cast<std::vector<T>*>(ctx)->push_back(Conv(*item));
  };
  f(std::forward<Args>(args)..., &out, cb);
  return out;
}

}  // namespace deskmate::cabi_detail
