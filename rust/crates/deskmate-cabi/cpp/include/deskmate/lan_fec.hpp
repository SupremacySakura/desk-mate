#pragma once

#include "deskmate/protocol.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace deskmate::lan {

using deskmate::protocol::LanFecMode;

inline constexpr std::size_t kMaxFecTotalShards = 255;
inline constexpr std::uint8_t kMaxLanFecDataShards = 200;
inline constexpr std::uint8_t kMaxLanFecParityShards = 55;

struct FecDecodeStats {
  bool used_fast_path{false};
  std::size_t recovered_shards{0};
};

[[nodiscard]] inline std::uint8_t gf256_mul(std::uint8_t a,
                                            std::uint8_t b) noexcept {
  return dm_lan_gf256_mul(a, b);
}

[[nodiscard]] inline std::uint8_t gf256_inv(std::uint8_t a) noexcept {
  return dm_lan_gf256_inv(a);
}

[[nodiscard]] inline bool encode_parity(
    std::span<const std::span<const std::uint8_t>> data_shards,
    std::span<std::span<std::uint8_t>> parity_shards,
    std::size_t shard_size) noexcept {
  std::vector<const std::uint8_t*> d_ptrs;
  d_ptrs.reserve(data_shards.size());
  for (const auto& s : data_shards) {
    if (s.size() != shard_size) return false;
    d_ptrs.push_back(s.data());
  }
  std::vector<std::uint8_t*> p_ptrs;
  p_ptrs.reserve(parity_shards.size());
  for (auto& s : parity_shards) {
    if (s.size() != shard_size) return false;
    p_ptrs.push_back(s.data());
  }
  return dm_lan_fec_encode_parity(d_ptrs.data(), d_ptrs.size(),
                                  p_ptrs.empty() ? nullptr : p_ptrs.data(),
                                  p_ptrs.size(), shard_size);
}

[[nodiscard]] inline bool decode_missing(
    std::span<std::span<std::uint8_t>> shards,
    std::span<const bool> present_mask, std::size_t k, std::size_t m,
    std::size_t shard_size, FecDecodeStats* stats = nullptr) {
  if (shards.size() != k + m || present_mask.size() != k + m) {
    return false;
  }
  std::vector<std::uint8_t*> ptrs;
  ptrs.reserve(shards.size());
  for (auto& s : shards) {
    if (s.size() != shard_size) return false;
    ptrs.push_back(s.data());
  }
  bool fast_path = false;
  std::size_t recovered = 0;
  const bool ok = dm_lan_fec_decode_missing(ptrs.data(), present_mask.data(), k,
                                            m, shard_size, &fast_path,
                                            &recovered);
  if (stats != nullptr) {
    stats->used_fast_path = fast_path;
    stats->recovered_shards = recovered;
  }
  return ok;
}

class LanFecPolicy {
 public:
  [[nodiscard]] static std::uint8_t compute_parity_shards(
      std::uint8_t data_shards, bool is_keyframe, std::uint32_t loss_ppm,
      LanFecMode mode) noexcept {
    return dm_lan_fec_compute_parity_shards(data_shards, is_keyframe, loss_ppm,
                                            static_cast<std::uint8_t>(mode));
  }
};

}  // namespace deskmate::lan
