#pragma once

#include "deskmate/detail/cabi_helpers.hpp"
#include "deskmate/lan_crypto.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace deskmate::platform {

class Sha256Hasher {
 public:
  Sha256Hasher() noexcept : handle_(dm_platform_sha256_hasher_new()) {}
  ~Sha256Hasher() noexcept { dm_platform_sha256_hasher_free(handle_); }
  Sha256Hasher(const Sha256Hasher&) = delete;
  Sha256Hasher& operator=(const Sha256Hasher&) = delete;

  void update(std::span<const std::uint8_t> data) noexcept {
    dm_platform_sha256_hasher_update(handle_, cabi_detail::to_slice(data));
  }
  [[nodiscard]] std::array<std::uint8_t, 32> finalize() noexcept {
    std::array<std::uint8_t, 32> out{};
    (void)dm_platform_sha256_hasher_finalize(handle_, out.data());
    return out;
  }

 private:
  DmUpdateSha256Hasher* handle_{nullptr};
};

[[nodiscard]] inline std::array<std::uint8_t, 32> sha256(
    std::span<const std::uint8_t> data) noexcept {
  std::array<std::uint8_t, 32> out{};
  (void)dm_platform_sha256(cabi_detail::to_slice(data), out.data());
  return out;
}

[[nodiscard]] inline bool sha256_file(const std::string& path,
                                      std::array<std::uint8_t, 32>& out_hash,
                                      std::uint64_t& out_size) {
  return dm_platform_sha256_file(cabi_detail::to_slice(path), out_hash.data(),
                                 &out_size);
}

[[nodiscard]] inline std::array<std::uint8_t, 64> sha512(
    std::span<const std::uint8_t> data) noexcept {
  std::array<std::uint8_t, 64> out{};
  (void)dm_platform_sha512(cabi_detail::to_slice(data), out.data());
  return out;
}

[[nodiscard]] inline bool ed25519_verify(
    std::span<const std::uint8_t, 32> pubkey,
    std::span<const std::uint8_t> message,
    std::span<const std::uint8_t, 64> signature) noexcept {
  return dm_platform_ed25519_verify(pubkey.data(),
                                    cabi_detail::to_slice(message),
                                    signature.data());
}

[[nodiscard]] inline std::string hex_encode(
    std::span<const std::uint8_t> bytes) {
  cabi_detail::OwnedBytesGuard out;
  (void)dm_platform_hex_encode(cabi_detail::to_slice(bytes), &out.buf);
  return out.to_string();
}

[[nodiscard]] inline bool hex_decode(std::string_view hex,
                                     std::vector<std::uint8_t>& out) {
  cabi_detail::OwnedBytesGuard buf;
  if (!dm_platform_hex_decode(cabi_detail::to_slice(hex), &buf.buf)) {
    return false;
  }
  out = buf.to_vector();
  return true;
}

}  // namespace deskmate::platform
