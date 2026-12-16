#pragma once

#include "deskmate/protocol.hpp"

#include <cstddef>
#include <cstdint>
#include <span>

namespace deskmate::lan {

using deskmate::protocol::LanFecMode;

inline constexpr std::size_t kMaxFecTotalShards = 255;
inline constexpr std::uint8_t kMaxLanFecDataShards = 200;
inline constexpr std::uint8_t kMaxLanFecParityShards = 55;

struct FecDecodeStats {
  bool used_fast_path{false};
  std::size_t recovered_shards{0};
};

// GF(2^8) primitive polynomial 0x11D (x^8 + x^4 + x^3 + x^2 + 1).
[[nodiscard]] std::uint8_t gf256_mul(std::uint8_t a, std::uint8_t b) noexcept;
[[nodiscard]] std::uint8_t gf256_inv(std::uint8_t a) noexcept;

// Systematic Cauchy Reed-Solomon encoder.
// Leaves data_shards untouched and writes `m = parity_shards.size()` parity
// shards. Requires `k >= 1`, `k + m <= 255`, and every shard has `shard_size`
// bytes.
[[nodiscard]] bool encode_parity(
    std::span<const std::span<const std::uint8_t>> data_shards,
    std::span<std::span<std::uint8_t>> parity_shards,
    std::size_t shard_size) noexcept;

// Systematic Cauchy Reed-Solomon decoder.
// `shards` has length `k + m` (data shards 0..k-1 followed by parity shards
// k..k+m-1), each of length `shard_size`. `present_mask` has length `k + m`.
// Fast path: if all 0..k-1 data shards are present, returns true immediately
// with zero matrix operations (`stats->used_fast_path = true`).
// Otherwise, if at least `k` shards are present, reconstructs all missing data
// shards in-place and returns true.
[[nodiscard]] bool decode_missing(std::span<std::span<std::uint8_t>> shards,
                                  std::span<const bool> present_mask,
                                  std::size_t k, std::size_t m,
                                  std::size_t shard_size,
                                  FecDecodeStats* stats = nullptr);

class LanFecPolicy {
 public:
  [[nodiscard]] static std::uint8_t compute_parity_shards(
      std::uint8_t data_shards, bool is_keyframe, std::uint32_t loss_ppm,
      LanFecMode mode) noexcept;
};

}  // namespace deskmate::lan
