#pragma once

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
  Sha256Hasher() noexcept = default;

  void update(std::span<const std::uint8_t> data) noexcept;
  [[nodiscard]] std::array<std::uint8_t, 32> finalize() noexcept;

 private:
  deskmate::lan::Sha256 hasher_{};
};

[[nodiscard]] std::array<std::uint8_t, 32> sha256(
    std::span<const std::uint8_t> data) noexcept;

[[nodiscard]] bool sha256_file(const std::string& path,
                               std::array<std::uint8_t, 32>& out_hash,
                               std::uint64_t& out_size);

[[nodiscard]] std::array<std::uint8_t, 64> sha512(
    std::span<const std::uint8_t> data) noexcept;

[[nodiscard]] bool ed25519_verify(
    std::span<const std::uint8_t, 32> pubkey,
    std::span<const std::uint8_t> message,
    std::span<const std::uint8_t, 64> signature) noexcept;

[[nodiscard]] std::string hex_encode(std::span<const std::uint8_t> bytes);

[[nodiscard]] bool hex_decode(std::string_view hex,
                              std::vector<std::uint8_t>& out);

}  // namespace deskmate::platform
