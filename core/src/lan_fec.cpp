#include "deskmate/lan_fec.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <vector>

namespace deskmate::lan {
namespace {

struct Gf256Tables {
  std::array<std::uint8_t, 512> exp{};
  std::array<std::uint8_t, 256> log{};
  std::array<std::array<std::uint8_t, 256>, 256> mul{};

  Gf256Tables() noexcept {
    std::uint16_t x = 1;
    for (int i = 0; i < 255; ++i) {
      exp[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(x);
      log[static_cast<std::size_t>(x)] = static_cast<std::uint8_t>(i);
      x <<= 1;
      if ((x & 0x100u) != 0) {
        x ^= 0x11Du;  // x^8 + x^4 + x^3 + x^2 + 1
      }
    }
    for (int i = 255; i < 512; ++i) {
      exp[static_cast<std::size_t>(i)] =
          exp[static_cast<std::size_t>(i - 255)];
    }
    log[0] = 0;
    for (int a = 0; a < 256; ++a) {
      for (int b = 0; b < 256; ++b) {
        if (a == 0 || b == 0) {
          mul[static_cast<std::size_t>(a)][static_cast<std::size_t>(b)] = 0;
        } else {
          mul[static_cast<std::size_t>(a)][static_cast<std::size_t>(b)] =
              exp[static_cast<std::size_t>(log[static_cast<std::size_t>(a)]) +
                  static_cast<std::size_t>(log[static_cast<std::size_t>(b)])];
        }
      }
    }
  }
};

const Gf256Tables& gf_tables() noexcept {
  static const Gf256Tables tables;
  return tables;
}

inline std::uint8_t cauchy_coeff(std::size_t k, std::size_t parity_row,
                                 std::size_t col) noexcept {
  const auto x = static_cast<std::uint8_t>(k + parity_row);
  const auto y = static_cast<std::uint8_t>(col);
  return gf256_inv(static_cast<std::uint8_t>(x ^ y));
}

void mul_add_row(std::uint8_t* dst, const std::uint8_t* src,
                 std::uint8_t coeff, std::size_t len) noexcept {
  if (coeff == 0 || len == 0) {
    return;
  }
  if (coeff == 1) {
    for (std::size_t i = 0; i < len; ++i) {
      dst[i] ^= src[i];
    }
    return;
  }
  const auto& row = gf_tables().mul[coeff];
  for (std::size_t i = 0; i < len; ++i) {
    dst[i] ^= row[src[i]];
  }
}

bool invert_gf256_matrix(std::vector<std::uint8_t>& mat, std::size_t n,
                         std::vector<std::uint8_t>& inv) {
  inv.assign(n * n, 0);
  for (std::size_t i = 0; i < n; ++i) {
    inv[i * n + i] = 1;
  }

  for (std::size_t col = 0; col < n; ++col) {
    std::size_t pivot = col;
    while (pivot < n && mat[pivot * n + col] == 0) {
      ++pivot;
    }
    if (pivot == n) {
      return false;
    }
    if (pivot != col) {
      for (std::size_t j = 0; j < n; ++j) {
        std::swap(mat[col * n + j], mat[pivot * n + j]);
        std::swap(inv[col * n + j], inv[pivot * n + j]);
      }
    }
    const std::uint8_t pivot_val = mat[col * n + col];
    if (pivot_val != 1) {
      const std::uint8_t inv_pivot = gf256_inv(pivot_val);
      const auto& mul_row = gf_tables().mul[inv_pivot];
      for (std::size_t j = 0; j < n; ++j) {
        mat[col * n + j] = mul_row[mat[col * n + j]];
        inv[col * n + j] = mul_row[inv[col * n + j]];
      }
    }
    for (std::size_t row = 0; row < n; ++row) {
      if (row == col) {
        continue;
      }
      const std::uint8_t factor = mat[row * n + col];
      if (factor == 0) {
        continue;
      }
      mul_add_row(mat.data() + row * n, mat.data() + col * n, factor, n);
      mul_add_row(inv.data() + row * n, inv.data() + col * n, factor, n);
    }
  }
  return true;
}

std::uint32_t ceil_div_pct(std::uint32_t k, std::uint32_t pct) noexcept {
  return (k * pct + 99u) / 100u;
}

}  // namespace

std::uint8_t gf256_mul(std::uint8_t a, std::uint8_t b) noexcept {
  return gf_tables().mul[a][b];
}

std::uint8_t gf256_inv(std::uint8_t a) noexcept {
  if (a == 0) {
    return 0;
  }
  const auto& t = gf_tables();
  return t.exp[static_cast<std::size_t>(255u - t.log[a])];
}

bool encode_parity(
    std::span<const std::span<const std::uint8_t>> data_shards,
    std::span<std::span<std::uint8_t>> parity_shards,
    std::size_t shard_size) noexcept {
  const std::size_t k = data_shards.size();
  const std::size_t m = parity_shards.size();
  if (k == 0 || k + m > kMaxFecTotalShards) {
    return false;
  }
  for (std::size_t i = 0; i < k; ++i) {
    if (data_shards[i].size() != shard_size) {
      return false;
    }
  }
  for (std::size_t r = 0; r < m; ++r) {
    if (parity_shards[r].size() != shard_size) {
      return false;
    }
  }
  if (m == 0 || shard_size == 0) {
    return true;
  }

  for (std::size_t r = 0; r < m; ++r) {
    std::uint8_t* out = parity_shards[r].data();
    std::memset(out, 0, shard_size);
    for (std::size_t c = 0; c < k; ++c) {
      const std::uint8_t coeff = cauchy_coeff(k, r, c);
      mul_add_row(out, data_shards[c].data(), coeff, shard_size);
    }
  }
  return true;
}

bool decode_missing(std::span<std::span<std::uint8_t>> shards,
                    std::span<const bool> present_mask, std::size_t k,
                    std::size_t m, std::size_t shard_size,
                    FecDecodeStats* stats) {
  if (stats != nullptr) {
    *stats = FecDecodeStats{};
  }
  if (k == 0 || k + m > kMaxFecTotalShards || shards.size() != k + m ||
      present_mask.size() != k + m) {
    return false;
  }
  for (std::size_t i = 0; i < k + m; ++i) {
    if (shards[i].size() != shard_size) {
      return false;
    }
  }

  // Zero-loss fast path: all data shards 0..k-1 are present -> zero matrix math.
  bool all_data_present = true;
  for (std::size_t i = 0; i < k; ++i) {
    if (!present_mask[i]) {
      all_data_present = false;
      break;
    }
  }
  if (all_data_present) {
    if (stats != nullptr) {
      stats->used_fast_path = true;
      stats->recovered_shards = 0;
    }
    return true;
  }

  // Gather exactly k present shard indices (preferring data shards first).
  std::vector<std::size_t> selected;
  selected.reserve(k);
  for (std::size_t i = 0; i < k + m && selected.size() < k; ++i) {
    if (present_mask[i]) {
      selected.push_back(i);
    }
  }
  if (selected.size() < k) {
    return false;
  }

  // Build k x k submatrix of [I_k ; Cauchy_P] for the selected rows.
  std::vector<std::uint8_t> submat(k * k, 0);
  for (std::size_t row = 0; row < k; ++row) {
    const std::size_t shard_idx = selected[row];
    if (shard_idx < k) {
      submat[row * k + shard_idx] = 1;
    } else {
      const std::size_t parity_row = shard_idx - k;
      for (std::size_t col = 0; col < k; ++col) {
        submat[row * k + col] = cauchy_coeff(k, parity_row, col);
      }
    }
  }

  std::vector<std::uint8_t> inv;
  if (!invert_gf256_matrix(submat, k, inv)) {
    return false;
  }

  // Reconstruct only the missing data shards (0..k-1).
  std::size_t recovered = 0;
  for (std::size_t data_idx = 0; data_idx < k; ++data_idx) {
    if (present_mask[data_idx]) {
      continue;
    }
    std::uint8_t* dst = shards[data_idx].data();
    std::memset(dst, 0, shard_size);
    for (std::size_t j = 0; j < k; ++j) {
      const std::uint8_t coeff = inv[data_idx * k + j];
      if (coeff != 0) {
        mul_add_row(dst, shards[selected[j]].data(), coeff, shard_size);
      }
    }
    ++recovered;
  }

  if (stats != nullptr) {
    stats->used_fast_path = false;
    stats->recovered_shards = recovered;
  }
  return true;
}

std::uint8_t LanFecPolicy::compute_parity_shards(std::uint8_t data_shards,
                                                 bool is_keyframe,
                                                 std::uint32_t loss_ppm,
                                                 LanFecMode mode) noexcept {
  if (data_shards == 0 || mode == LanFecMode::Off) {
    return 0;
  }

  std::uint32_t parity = 0;
  if (mode == LanFecMode::High) {
    if (is_keyframe) {
      parity = std::max<std::uint32_t>(2u, ceil_div_pct(data_shards, 35u));
    } else {
      parity = std::max<std::uint32_t>(1u, ceil_div_pct(data_shards, 25u));
    }
  } else {
    // Auto mode
    std::uint32_t pct = 10u;
    if (loss_ppm >= 30000u) {
      pct = 30u;
    } else if (loss_ppm >= 5000u) {
      pct = 20u;
    }
    if (is_keyframe) {
      pct = std::max<std::uint32_t>(pct, 25u);
      parity = std::max<std::uint32_t>(2u, ceil_div_pct(data_shards, pct));
    } else {
      parity = std::max<std::uint32_t>(1u, ceil_div_pct(data_shards, pct));
    }
  }

  const std::uint32_t max_allowed = std::min<std::uint32_t>(
      kMaxLanFecParityShards,
      static_cast<std::uint32_t>(kMaxFecTotalShards) - data_shards);
  return static_cast<std::uint8_t>(std::min(parity, max_allowed));
}

}  // namespace deskmate::lan
