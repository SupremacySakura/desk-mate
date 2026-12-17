#include "qr_decoder.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

namespace deskmate::android::qr {
namespace {

// ==================== GF(256) with primitive poly 0x11D ====================
struct GfTables {
  std::array<std::uint8_t, 512> exp{};
  std::array<std::uint8_t, 256> log{};

  constexpr GfTables() {
    int x = 1;
    for (int i = 0; i < 255; ++i) {
      exp[i] = static_cast<std::uint8_t>(x);
      exp[i + 255] = static_cast<std::uint8_t>(x);
      log[x] = static_cast<std::uint8_t>(i);
      x <<= 1;
      if (x & 0x100) {
        x ^= 0x11D;
      }
    }
    log[0] = 0;
  }

  constexpr std::uint8_t mul(std::uint8_t a, std::uint8_t b) const {
    if (a == 0 || b == 0) {
      return 0;
    }
    return exp[static_cast<int>(log[a]) + static_cast<int>(log[b])];
  }

  constexpr std::uint8_t inv(std::uint8_t a) const {
    return exp[255 - static_cast<int>(log[a])];
  }
};

constexpr GfTables kGf{};

// Reed-Solomon decoder for QR Code generator polynomial roots alpha^0 .. alpha^(n_ec-1).
// Codeword c[0..n-1] represents c[0]*x^(n-1) + ... + c[n-1].
bool rs_decode_clean(std::vector<std::uint8_t>& data, int n_ec) {
  const int n = static_cast<int>(data.size());
  if (n_ec <= 0 || n <= n_ec) {
    return false;
  }

  // Syndromes S_i = C(alpha^i), i = 0 .. n_ec - 1
  std::vector<std::uint8_t> synd(static_cast<std::size_t>(n_ec), 0);
  bool has_error = false;
  for (int i = 0; i < n_ec; ++i) {
    const std::uint8_t x = kGf.exp[i];
    std::uint8_t val = 0;
    for (int j = 0; j < n; ++j) {
      val = static_cast<std::uint8_t>(kGf.mul(val, x) ^ data[static_cast<std::size_t>(j)]);
    }
    synd[static_cast<std::size_t>(i)] = val;
    if (val != 0) {
      has_error = true;
    }
  }
  if (!has_error) {
    return true;
  }

  // Polynomials stored low-degree first: p[0] + p[1]*x + ...
  std::vector<std::uint8_t> C{1};
  std::vector<std::uint8_t> B{1};
  int L = 0;
  int m = 1;
  std::uint8_t b = 1;

  for (int n_iter = 0; n_iter < n_ec; ++n_iter) {
    std::uint8_t d = synd[static_cast<std::size_t>(n_iter)];
    for (int i = 1; i <= L; ++i) {
      d ^= kGf.mul(C[static_cast<std::size_t>(i)], synd[static_cast<std::size_t>(n_iter - i)]);
    }
    if (d == 0) {
      ++m;
    } else if (2 * L <= n_iter) {
      std::vector<std::uint8_t> T = C;
      const std::uint8_t coef = kGf.mul(d, kGf.inv(b));
      if (C.size() < B.size() + static_cast<std::size_t>(m)) {
        C.resize(B.size() + static_cast<std::size_t>(m), 0);
      }
      for (std::size_t i = 0; i < B.size(); ++i) {
        C[i + static_cast<std::size_t>(m)] ^= kGf.mul(coef, B[i]);
      }
      L = n_iter + 1 - L;
      B = std::move(T);
      b = d;
      m = 1;
    } else {
      const std::uint8_t coef = kGf.mul(d, kGf.inv(b));
      if (C.size() < B.size() + static_cast<std::size_t>(m)) {
        C.resize(B.size() + static_cast<std::size_t>(m), 0);
      }
      for (std::size_t i = 0; i < B.size(); ++i) {
        C[i + static_cast<std::size_t>(m)] ^= kGf.mul(coef, B[i]);
      }
      ++m;
    }
  }

  while (!C.empty() && C.back() == 0) {
    C.pop_back();
  }
  const int num_errors = static_cast<int>(C.size()) - 1;
  if (num_errors <= 0 || num_errors * 2 > n_ec) {
    return false;
  }

  // Chien search: find roots X_k^-1 of C(x) among alpha^(-(n-1)) .. alpha^0
  std::vector<int> err_pos;
  err_pos.reserve(static_cast<std::size_t>(num_errors));
  std::vector<std::uint8_t> err_inv_x;
  err_inv_x.reserve(static_cast<std::size_t>(num_errors));

  for (int pos = 0; pos < n; ++pos) {
    const int power = n - 1 - pos;  // X = alpha^power, X^-1 = alpha^(255 - power)
    const std::uint8_t inv_x = kGf.exp[(255 - (power % 255)) % 255];
    std::uint8_t eval = 0;
    for (int i = static_cast<int>(C.size()) - 1; i >= 0; --i) {
      eval = static_cast<std::uint8_t>(kGf.mul(eval, inv_x) ^ C[static_cast<std::size_t>(i)]);
    }
    if (eval == 0) {
      err_pos.push_back(pos);
      err_inv_x.push_back(inv_x);
    }
  }

  if (static_cast<int>(err_pos.size()) != num_errors) {
    return false;
  }

  // Error evaluator Omega(x) = (S(x) * C(x)) mod x^n_ec
  std::vector<std::uint8_t> omega(static_cast<std::size_t>(n_ec), 0);
  for (int i = 0; i < n_ec; ++i) {
    for (int j = 0; j < static_cast<int>(C.size()); ++j) {
      if (i + j < n_ec) {
        omega[static_cast<std::size_t>(i + j)] ^=
            kGf.mul(synd[static_cast<std::size_t>(i)], C[static_cast<std::size_t>(j)]);
      }
    }
  }

  // Formal derivative C'(x) in GF(2^8): odd terms keep coeff at index-1
  // C'(x) = sum_{i odd} C[i] * x^(i-1)
  for (int k = 0; k < num_errors; ++k) {
    const std::uint8_t inv_x = err_inv_x[static_cast<std::size_t>(k)];
    std::uint8_t num = 0;
    for (int i = n_ec - 1; i >= 0; --i) {
      num = static_cast<std::uint8_t>(kGf.mul(num, inv_x) ^ omega[static_cast<std::size_t>(i)]);
    }
    std::uint8_t den = 0;
    const std::uint8_t inv_x2 = kGf.mul(inv_x, inv_x);
    for (int i = (static_cast<int>(C.size()) - 1) | 1; i >= 1; i -= 2) {
      if (i < static_cast<int>(C.size())) {
        den = static_cast<std::uint8_t>(kGf.mul(den, inv_x2) ^ C[static_cast<std::size_t>(i)]);
      }
    }
    if (den == 0) {
      return false;
    }
    // For FCR=0 (roots alpha^0..alpha^(n_ec-1)), standard Forney formula is:
    // e_k = X_k * Omega(X_k^-1) / C'(X_k^-1)
    // Wait: let's check X_k factor:
    // Since S_0 = sum e_j, S(x) = sum e_j / (1 - X_j x).
    // C(x) = prod (1 - X_j x), C'(x) = -sum_k X_k prod_{j!=k}(1 - X_j x).
    // Omega(X_k^-1) = e_k * prod_{j!=k}(1 - X_j X_k^-1) = e_k * (-C'(X_k^-1) / X_k).
    // Therefore e_k = X_k * Omega(X_k^-1) / C'(X_k^-1)!
    // Wait: when inv_x = X_k^-1, X_k = kGf.inv(inv_x).
    const std::uint8_t x_k = kGf.inv(inv_x);
    const std::uint8_t mag = kGf.mul(x_k, kGf.mul(num, kGf.inv(den)));
    data[static_cast<std::size_t>(err_pos[static_cast<std::size_t>(k)])] ^= mag;
  }

  // Re-verify all syndromes are 0 after correction
  for (int i = 0; i < n_ec; ++i) {
    const std::uint8_t x = kGf.exp[i];
    std::uint8_t val = 0;
    for (int j = 0; j < n; ++j) {
      val = static_cast<std::uint8_t>(kGf.mul(val, x) ^ data[static_cast<std::size_t>(j)]);
    }
    if (val != 0) {
      return false;
    }
  }
  return true;
}

// ==================== ISO 18004 Metadata Tables (V1..V16) ====================
struct EcBlockSpec {
  std::uint8_t ec_per_block;
  std::uint8_t g1_blocks;
  std::uint8_t g1_data;
  std::uint8_t g2_blocks;
  std::uint8_t g2_data;
};

// Indexed by [version - 1][ec_level], where ec_level: 0=L, 1=M, 2=Q, 3=H.
constexpr std::array<std::array<EcBlockSpec, 4>, 16> kBlockTable = {{
    // V1 (26 codewords)
    {{ {7, 1, 19, 0, 0}, {10, 1, 16, 0, 0}, {13, 1, 13, 0, 0}, {17, 1, 9, 0, 0} }},
    // V2 (44 codewords)
    {{ {10, 1, 34, 0, 0}, {16, 1, 28, 0, 0}, {22, 1, 22, 0, 0}, {28, 1, 16, 0, 0} }},
    // V3 (70 codewords)
    {{ {15, 1, 55, 0, 0}, {26, 1, 44, 0, 0}, {18, 2, 17, 0, 0}, {22, 2, 13, 0, 0} }},
    // V4 (100 codewords)
    {{ {20, 1, 80, 0, 0}, {18, 2, 32, 0, 0}, {26, 2, 24, 0, 0}, {16, 4, 9, 0, 0} }},
    // V5 (134 codewords)
    {{ {26, 1, 108, 0, 0}, {24, 2, 43, 0, 0}, {18, 2, 15, 2, 16}, {22, 2, 11, 2, 12} }},
    // V6 (172 codewords)
    {{ {18, 2, 68, 0, 0}, {16, 4, 27, 0, 0}, {24, 4, 19, 0, 0}, {28, 4, 15, 0, 0} }},
    // V7 (196 codewords)
    {{ {20, 2, 78, 0, 0}, {18, 4, 31, 0, 0}, {18, 2, 14, 4, 15}, {26, 4, 13, 1, 14} }},
    // V8 (242 codewords)
    {{ {24, 2, 97, 0, 0}, {22, 2, 38, 2, 39}, {22, 4, 18, 2, 19}, {26, 4, 14, 2, 15} }},
    // V9 (292 codewords)
    {{ {30, 2, 116, 0, 0}, {22, 3, 36, 2, 37}, {20, 4, 16, 4, 17}, {24, 4, 12, 4, 13} }},
    // V10 (346 codewords)
    {{ {18, 2, 68, 2, 69}, {26, 4, 43, 1, 44}, {24, 6, 19, 2, 20}, {28, 6, 15, 2, 16} }},
    // V11 (404 codewords)
    {{ {20, 4, 81, 0, 0}, {30, 1, 50, 4, 51}, {28, 4, 22, 4, 23}, {24, 3, 12, 8, 13} }},
    // V12 (466 codewords)
    {{ {24, 2, 92, 2, 93}, {22, 6, 36, 2, 37}, {26, 4, 20, 6, 21}, {28, 7, 14, 4, 15} }},
    // V13 (532 codewords)
    {{ {26, 4, 107, 0, 0}, {22, 8, 37, 1, 38}, {24, 8, 20, 4, 21}, {22, 12, 11, 4, 12} }},
    // V14 (581 codewords)
    {{ {30, 3, 115, 1, 116}, {24, 4, 40, 5, 41}, {20, 11, 16, 5, 17}, {24, 11, 12, 5, 13} }},
    // V15 (655 codewords)
    {{ {22, 5, 87, 1, 88}, {24, 5, 41, 5, 42}, {30, 5, 24, 7, 25}, {24, 11, 12, 7, 13} }},
    // V16 (733 codewords)
    {{ {24, 5, 98, 1, 99}, {28, 7, 45, 3, 46}, {24, 15, 19, 2, 20}, {30, 3, 15, 13, 16} }},
}};

// Alignment pattern coordinates per version (1..16), terminated by 0.
constexpr std::array<std::array<std::uint8_t, 5>, 16> kAlignCoords = {{
    {{0, 0, 0, 0, 0}},       // V1
    {{6, 18, 0, 0, 0}},      // V2
    {{6, 22, 0, 0, 0}},      // V3
    {{6, 26, 0, 0, 0}},      // V4
    {{6, 30, 0, 0, 0}},      // V5
    {{6, 34, 0, 0, 0}},      // V6
    {{6, 22, 38, 0, 0}},     // V7
    {{6, 24, 42, 0, 0}},     // V8
    {{6, 26, 46, 0, 0}},     // V9
    {{6, 28, 50, 0, 0}},     // V10
    {{6, 30, 54, 0, 0}},     // V11
    {{6, 32, 58, 0, 0}},     // V12
    {{6, 34, 62, 0, 0}},     // V13
    {{6, 26, 46, 66, 0}},    // V14
    {{6, 26, 48, 70, 0}},    // V15
    {{6, 26, 50, 74, 0}},    // V16
}};

int popcount16(std::uint32_t v) {
  int c = 0;
  while (v) {
    v &= (v - 1);
    ++c;
  }
  return c;
}

// Compute 15-bit format codeword for 5-bit info (bits 4..3 = ec_raw, 2..0 = mask)
std::uint16_t encode_format_bits(int data5) {
  int d = data5 << 10;
  for (int i = 14; i >= 10; --i) {
    if (d & (1 << i)) {
      d ^= (0x537 << (i - 10));
    }
  }
  return static_cast<std::uint16_t>(((data5 << 10) | d) ^ 0x5412);
}

// Decode 15-bit format info (returns ec_level 0..3 as L/M/Q/H, mask 0..7)
bool decode_format_info(std::uint16_t raw1, std::uint16_t raw2, int& ec_level,
                        int& mask) {
  int best_diff = 4;  // allow up to 3 bit errors
  int best_data = -1;
  for (int data5 = 0; data5 < 32; ++data5) {
    const std::uint16_t expected = encode_format_bits(data5);
    const int d1 = popcount16(expected ^ raw1);
    const int d2 = popcount16(expected ^ raw2);
    const int d = std::min(d1, d2);
    if (d < best_diff) {
      best_diff = d;
      best_data = data5;
      if (d == 0) {
        break;
      }
    }
  }
  if (best_data < 0) {
    return false;
  }
  // In QR spec, format bits 4..3: 01=L(0), 00=M(1), 11=Q(2), 10=H(3)
  const int ec_bits = (best_data >> 3) & 3;
  switch (ec_bits) {
    case 1: ec_level = 0; break;  // L
    case 0: ec_level = 1; break;  // M
    case 3: ec_level = 2; break;  // Q
    case 2: ec_level = 3; break;  // H
    default: return false;
  }
  mask = best_data & 7;
  return true;
}

std::uint32_t encode_version_bits(int ver) {
  int d = ver << 12;
  for (int i = 17; i >= 12; --i) {
    if (d & (1 << i)) {
      d ^= (0x1F25 << (i - 12));
    }
  }
  return static_cast<std::uint32_t>((ver << 12) | d);
}

int decode_version_info(std::uint32_t raw1, std::uint32_t raw2) {
  int best_diff = 4;
  int best_ver = -1;
  for (int ver = 7; ver <= 16; ++ver) {
    const std::uint32_t expected = encode_version_bits(ver);
    const int d = std::min(popcount16(expected ^ raw1), popcount16(expected ^ raw2));
    if (d < best_diff) {
      best_diff = d;
      best_ver = ver;
      if (d == 0) {
        break;
      }
    }
  }
  return best_ver;
}

bool eval_mask(int mask, int row, int col) {
  switch (mask) {
    case 0: return ((row + col) & 1) == 0;
    case 1: return (row & 1) == 0;
    case 2: return (col % 3) == 0;
    case 3: return ((row + col) % 3) == 0;
    case 4: return (((row >> 1) + (col / 3)) & 1) == 0;
    case 5: return (((row * col) & 1) + ((row * col) % 3)) == 0;
    case 6: return ((((row * col) & 1) + ((row * col) % 3)) & 1) == 0;
    case 7: return ((((row + col) & 1) + ((row * col) % 3)) & 1) == 0;
    default: return false;
  }
}

std::vector<bool> build_function_mask(int version) {
  const int dim = version * 4 + 17;
  std::vector<bool> fn(static_cast<std::size_t>(dim * dim), false);
  auto mark_rect = [&](int x0, int y0, int w, int h) {
    for (int y = std::max(0, y0); y < std::min(dim, y0 + h); ++y) {
      for (int x = std::max(0, x0); x < std::min(dim, x0 + w); ++x) {
        fn[static_cast<std::size_t>(y * dim + x)] = true;
      }
    }
  };

  // Finders + separators + format info around TL, TR, BL
  mark_rect(0, 0, 9, 9);
  mark_rect(dim - 8, 0, 8, 9);
  mark_rect(0, dim - 8, 9, 8);

  // Timing patterns
  for (int i = 8; i < dim - 8; ++i) {
    fn[static_cast<std::size_t>(6 * dim + i)] = true;
    fn[static_cast<std::size_t>(i * dim + 6)] = true;
  }

  // Alignment patterns
  const auto& coords = kAlignCoords[static_cast<std::size_t>(version - 1)];
  for (std::uint8_t cy : coords) {
    if (cy == 0) {
      break;
    }
    for (std::uint8_t cx : coords) {
      if (cx == 0) {
        break;
      }
      if ((cx == 6 && cy == 6) ||
          (cx == 6 && cy == dim - 7) ||
          (cx == dim - 7 && cy == 6)) {
        continue;
      }
      mark_rect(static_cast<int>(cx) - 2, static_cast<int>(cy) - 2, 5, 5);
    }
  }

  // Version info blocks for V >= 7
  if (version >= 7) {
    mark_rect(0, dim - 11, 6, 3);
    mark_rect(dim - 11, 0, 3, 6);
  }
  return fn;
}

// ==================== Binarization ====================
struct BitImage {
  int width{0};
  int height{0};
  std::vector<std::uint8_t> bits;  // 1 = dark, 0 = light

  bool get(int x, int y) const {
    if (x < 0 || y < 0 || x >= width || y >= height) {
      return false;
    }
    return bits[static_cast<std::size_t>(y * width + x)] != 0;
  }
};

BitImage binarize_hybrid(const std::vector<std::uint8_t>& gray, int w, int h) {
  BitImage img;
  img.width = w;
  img.height = h;
  img.bits.assign(static_cast<std::size_t>(w * h), 0);

  constexpr int kBlockSize = 8;
  const int sub_w = std::max(1, (w + kBlockSize - 1) >> 3);
  const int sub_h = std::max(1, (h + kBlockSize - 1) >> 3);
  std::vector<int> black_points(static_cast<std::size_t>(sub_w * sub_h), 0);

  for (int by = 0; by < sub_h; ++by) {
    int y0 = by * kBlockSize;
    if (y0 + kBlockSize > h) {
      y0 = std::max(0, h - kBlockSize);
    }
    for (int bx = 0; bx < sub_w; ++bx) {
      int x0 = bx * kBlockSize;
      if (x0 + kBlockSize > w) {
        x0 = std::max(0, w - kBlockSize);
      }
      int sum = 0;
      int min_v = 255;
      int max_v = 0;
      const int y_end = std::min(h, y0 + kBlockSize);
      const int x_end = std::min(w, x0 + kBlockSize);
      int count = 0;
      for (int y = y0; y < y_end; ++y) {
        const std::uint8_t* row = &gray[static_cast<std::size_t>(y * w)];
        for (int x = x0; x < x_end; ++x) {
          const int pix = row[x];
          sum += pix;
          if (pix < min_v) min_v = pix;
          if (pix > max_v) max_v = pix;
          ++count;
        }
      }
      int avg = count > 0 ? (sum / count) : 128;
      if (max_v - min_v <= 24) {
        avg = min_v / 2;
        if (by > 0 && bx > 0) {
          const int prev_avg =
              (black_points[static_cast<std::size_t>((by - 1) * sub_w + bx)] +
               2 * black_points[static_cast<std::size_t>(by * sub_w + (bx - 1))] +
               black_points[static_cast<std::size_t>((by - 1) * sub_w + (bx - 1))]) /
              4;
          if (min_v < prev_avg) {
            avg = prev_avg;
          }
        }
      }
      black_points[static_cast<std::size_t>(by * sub_w + bx)] = avg;
    }
  }

  for (int by = 0; by < sub_h; ++by) {
    const int cy = std::clamp(by, 2, std::max(2, sub_h - 3));
    const int y0 = by * kBlockSize;
    const int y_end = std::min(h, y0 + kBlockSize);
    for (int bx = 0; bx < sub_w; ++bx) {
      const int cx = std::clamp(bx, 2, std::max(2, sub_w - 3));
      int sum = 0;
      int cnt = 0;
      for (int dy = -2; dy <= 2; ++dy) {
        const int sy = cy + dy;
        if (sy < 0 || sy >= sub_h) continue;
        for (int dx = -2; dx <= 2; ++dx) {
          const int sx = cx + dx;
          if (sx < 0 || sx >= sub_w) continue;
          sum += black_points[static_cast<std::size_t>(sy * sub_w + sx)];
          ++cnt;
        }
      }
      const int thresh = cnt > 0 ? (sum / cnt) : 128;
      const int x0 = bx * kBlockSize;
      const int x_end = std::min(w, x0 + kBlockSize);
      for (int y = y0; y < y_end; ++y) {
        const std::uint8_t* src = &gray[static_cast<std::size_t>(y * w)];
        std::uint8_t* dst = &img.bits[static_cast<std::size_t>(y * w)];
        for (int x = x0; x < x_end; ++x) {
          dst[x] = (src[x] <= thresh) ? 1 : 0;
        }
      }
    }
  }
  return img;
}

BitImage binarize_otsu(const std::vector<std::uint8_t>& gray, int w, int h) {
  std::array<int, 256> hist{};
  for (std::uint8_t v : gray) {
    ++hist[v];
  }
  const double total = static_cast<double>(gray.size());
  double sum_all = 0.0;
  for (int i = 0; i < 256; ++i) {
    sum_all += i * hist[static_cast<std::size_t>(i)];
  }
  double sum_b = 0.0;
  double w_b = 0.0;
  double max_var = -1.0;
  int thresh = 128;
  for (int t = 0; t < 256; ++t) {
    w_b += hist[static_cast<std::size_t>(t)];
    if (w_b <= 0.0) continue;
    const double w_f = total - w_b;
    if (w_f <= 0.0) break;
    sum_b += t * hist[static_cast<std::size_t>(t)];
    const double m_b = sum_b / w_b;
    const double m_f = (sum_all - sum_b) / w_f;
    const double var_between = w_b * w_f * (m_b - m_f) * (m_b - m_f);
    if (var_between > max_var) {
      max_var = var_between;
      thresh = t;
    }
  }

  BitImage img;
  img.width = w;
  img.height = h;
  img.bits.resize(static_cast<std::size_t>(w * h));
  for (std::size_t i = 0; i < gray.size(); ++i) {
    img.bits[i] = (gray[i] <= thresh) ? 1 : 0;
  }
  return img;
}

// ==================== Finder Pattern Detection ====================
struct FinderCenter {
  float x{0.0f};
  float y{0.0f};
  float module_size{0.0f};
  int count{1};
};

bool found_pattern_cross(const int counts[5]) {
  int total = 0;
  for (int i = 0; i < 5; ++i) {
    if (counts[i] == 0) {
      return false;
    }
    total += counts[i];
  }
  if (total < 7) {
    return false;
  }
  const float mod = static_cast<float>(total) / 7.0f;
  const float max_var = mod * 0.55f;
  return std::fabs(mod - static_cast<float>(counts[0])) < max_var &&
         std::fabs(mod - static_cast<float>(counts[1])) < max_var &&
         std::fabs(3.0f * mod - static_cast<float>(counts[2])) < 3.0f * max_var &&
         std::fabs(mod - static_cast<float>(counts[3])) < max_var &&
         std::fabs(mod - static_cast<float>(counts[4])) < max_var;
}

float center_from_end(const int counts[5], int end) {
  return static_cast<float>(end - counts[4] - counts[3]) - static_cast<float>(counts[2]) * 0.5f;
}

float cross_check_vertical(const BitImage& img, int start_y, int center_x,
                           int max_count, int orig_total) {
  int counts[5]{};
  int y = start_y;
  while (y >= 0 && img.get(center_x, y)) {
    ++counts[2];
    --y;
  }
  if (y < 0) return -1.0f;
  while (y >= 0 && !img.get(center_x, y) && counts[1] <= max_count) {
    ++counts[1];
    --y;
  }
  if (y < 0 || counts[1] > max_count) return -1.0f;
  while (y >= 0 && img.get(center_x, y) && counts[0] <= max_count) {
    ++counts[0];
    --y;
  }
  if (counts[0] > max_count) return -1.0f;

  y = start_y + 1;
  while (y < img.height && img.get(center_x, y)) {
    ++counts[2];
    ++y;
  }
  if (y >= img.height) return -1.0f;
  while (y < img.height && !img.get(center_x, y) && counts[3] <= max_count) {
    ++counts[3];
    ++y;
  }
  if (y >= img.height || counts[3] > max_count) return -1.0f;
  while (y < img.height && img.get(center_x, y) && counts[4] <= max_count) {
    ++counts[4];
    ++y;
  }
  if (counts[4] > max_count) return -1.0f;

  const int total = counts[0] + counts[1] + counts[2] + counts[3] + counts[4];
  if (5 * std::abs(total - orig_total) >= 2 * orig_total) {
    return -1.0f;
  }
  return found_pattern_cross(counts) ? center_from_end(counts, y) : -1.0f;
}

float cross_check_horizontal(const BitImage& img, int start_x, int center_y,
                             int max_count, int orig_total) {
  int counts[5]{};
  int x = start_x;
  while (x >= 0 && img.get(x, center_y)) {
    ++counts[2];
    --x;
  }
  if (x < 0) return -1.0f;
  while (x >= 0 && !img.get(x, center_y) && counts[1] <= max_count) {
    ++counts[1];
    --x;
  }
  if (x < 0 || counts[1] > max_count) return -1.0f;
  while (x >= 0 && img.get(x, center_y) && counts[0] <= max_count) {
    ++counts[0];
    --x;
  }
  if (counts[0] > max_count) return -1.0f;

  x = start_x + 1;
  while (x < img.width && img.get(x, center_y)) {
    ++counts[2];
    ++x;
  }
  if (x >= img.width) return -1.0f;
  while (x < img.width && !img.get(x, center_y) && counts[3] <= max_count) {
    ++counts[3];
    ++x;
  }
  if (x >= img.width || counts[3] > max_count) return -1.0f;
  while (x < img.width && img.get(x, center_y) && counts[4] <= max_count) {
    ++counts[4];
    ++x;
  }
  if (counts[4] > max_count) return -1.0f;

  const int total = counts[0] + counts[1] + counts[2] + counts[3] + counts[4];
  if (5 * std::abs(total - orig_total) >= 2 * orig_total) {
    return -1.0f;
  }
  return found_pattern_cross(counts) ? center_from_end(counts, x) : -1.0f;
}

bool cross_check_diagonal(const BitImage& img, int center_y, int center_x) {
  int counts[5]{};
  int i = 0;
  while (center_y >= i && center_x >= i && img.get(center_x - i, center_y - i)) {
    ++counts[2];
    ++i;
  }
  if (counts[2] == 0) return false;
  while (center_y >= i && center_x >= i && !img.get(center_x - i, center_y - i)) {
    ++counts[1];
    ++i;
  }
  if (counts[1] == 0) return false;
  while (center_y >= i && center_x >= i && img.get(center_x - i, center_y - i)) {
    ++counts[0];
    ++i;
  }
  if (counts[0] == 0) return false;

  int j = 1;
  while (center_y + j < img.height && center_x + j < img.width &&
         img.get(center_x + j, center_y + j)) {
    ++counts[2];
    ++j;
  }
  while (center_y + j < img.height && center_x + j < img.width &&
         !img.get(center_x + j, center_y + j)) {
    ++counts[3];
    ++j;
  }
  if (counts[3] == 0) return false;
  while (center_y + j < img.height && center_x + j < img.width &&
         img.get(center_x + j, center_y + j)) {
    ++counts[4];
    ++j;
  }
  if (counts[4] == 0) return false;
  return found_pattern_cross(counts);
}

std::vector<FinderCenter> find_finders(const BitImage& img) {
  std::vector<FinderCenter> centers;
  const int row_step = std::max(1, std::min(2, img.height / 160));

  auto handle_possible_center = [&](const int counts[5], int y, int end_x) {
    const int total = counts[0] + counts[1] + counts[2] + counts[3] + counts[4];
    float cx = center_from_end(counts, end_x);
    const float cy = cross_check_vertical(img, y, static_cast<int>(cx), counts[2], total);
    if (cy < 0.0f) return;
    cx = cross_check_horizontal(img, static_cast<int>(cx), static_cast<int>(cy),
                                counts[2], total);
    if (cx < 0.0f) return;
    if (!cross_check_diagonal(img, static_cast<int>(cy), static_cast<int>(cx))) {
      return;
    }
    const float mod = static_cast<float>(total) / 7.0f;
    for (auto& existing : centers) {
      if (std::fabs(cy - existing.y) <= mod * 2.0f &&
          std::fabs(cx - existing.x) <= mod * 2.0f &&
          std::fabs(mod - existing.module_size) <= std::max(1.0f, existing.module_size * 0.5f)) {
        const float n = static_cast<float>(existing.count);
        existing.x = (existing.x * n + cx) / (n + 1.0f);
        existing.y = (existing.y * n + cy) / (n + 1.0f);
        existing.module_size = (existing.module_size * n + mod) / (n + 1.0f);
        ++existing.count;
        return;
      }
    }
    centers.push_back(FinderCenter{cx, cy, mod, 1});
  };

  for (int y = row_step - 1; y < img.height; y += row_step) {
    int counts[5]{};
    int cur = 0;
    for (int x = 0; x < img.width; ++x) {
      if (img.get(x, y)) {
        if ((cur & 1) == 1) {
          ++cur;
        }
        ++counts[cur];
      } else {
        if ((cur & 1) == 0) {
          if (cur == 4) {
            if (found_pattern_cross(counts)) {
              handle_possible_center(counts, y, x);
              counts[0] = counts[2];
              counts[1] = counts[3];
              counts[2] = counts[4];
              counts[3] = 1;
              counts[4] = 0;
              cur = 3;
            } else {
              counts[0] = counts[2];
              counts[1] = counts[3];
              counts[2] = counts[4];
              counts[3] = 1;
              counts[4] = 0;
              cur = 3;
            }
          } else {
            ++cur;
            ++counts[cur];
          }
        } else {
          ++counts[cur];
        }
      }
    }
    if (cur == 4 && found_pattern_cross(counts)) {
      handle_possible_center(counts, y, img.width);
    }
  }

  std::sort(centers.begin(), centers.end(),
            [](const FinderCenter& a, const FinderCenter& b) {
              return a.count > b.count;
            });
  if (centers.size() > 12) {
    centers.resize(12);
  }
  return centers;
}

// ==================== Alignment Pattern & Perspective Transform ====================
struct Point2f {
  float x{0.0f};
  float y{0.0f};
};

// Perspective transform mapping (u, v) -> (x, y) via 3x3 matrix [row][col]
struct Homography {
  double m[3][3]{};

  Point2f map(double u, double v) const {
    const double den = m[2][0] * u + m[2][1] * v + m[2][2];
    const double x = (m[0][0] * u + m[0][1] * v + m[0][2]) / den;
    const double y = (m[1][0] * u + m[1][1] * v + m[1][2]) / den;
    return Point2f{static_cast<float>(x), static_cast<float>(y)};
  }
};

Homography mul_h(const Homography& a, const Homography& b) {
  Homography r{};
  for (int i = 0; i < 3; ++i) {
    for (int j = 0; j < 3; ++j) {
      r.m[i][j] = a.m[i][0] * b.m[0][j] + a.m[i][1] * b.m[1][j] + a.m[i][2] * b.m[2][j];
    }
  }
  return r;
}

// Builds unit-square (0,0)->p0, (1,0)->p1, (1,1)->p2, (0,1)->p3 projective transform
Homography square_to_quad(Point2f p0, Point2f p1, Point2f p2, Point2f p3) {
  const double dx3 = p0.x - p1.x + p2.x - p3.x;
  const double dy3 = p0.y - p1.y + p2.y - p3.y;
  Homography h{};
  if (std::fabs(dx3) < 1e-6 && std::fabs(dy3) < 1e-6) {
    h.m[0][0] = p1.x - p0.x; h.m[0][1] = p2.x - p1.x; h.m[0][2] = p0.x;
    h.m[1][0] = p1.y - p0.y; h.m[1][1] = p2.y - p1.y; h.m[1][2] = p0.y;
    h.m[2][0] = 0.0;         h.m[2][1] = 0.0;         h.m[2][2] = 1.0;
    return h;
  }
  const double dx1 = p1.x - p2.x;
  const double dx2 = p3.x - p2.x;
  const double dy1 = p1.y - p2.y;
  const double dy2 = p3.y - p2.y;
  const double denom = dx1 * dy2 - dx2 * dy1;
  if (std::fabs(denom) < 1e-9) {
    h.m[0][0] = p1.x - p0.x; h.m[0][1] = p2.x - p1.x; h.m[0][2] = p0.x;
    h.m[1][0] = p1.y - p0.y; h.m[1][1] = p2.y - p1.y; h.m[1][2] = p0.y;
    h.m[2][0] = 0.0;         h.m[2][1] = 0.0;         h.m[2][2] = 1.0;
    return h;
  }
  const double c20 = (dx3 * dy2 - dx2 * dy3) / denom;
  const double c21 = (dx1 * dy3 - dx3 * dy1) / denom;
  h.m[0][0] = p1.x - p0.x + c20 * p1.x;
  h.m[0][1] = p3.x - p0.x + c21 * p3.x;
  h.m[0][2] = p0.x;
  h.m[1][0] = p1.y - p0.y + c20 * p1.y;
  h.m[1][1] = p3.y - p0.y + c21 * p3.y;
  h.m[1][2] = p0.y;
  h.m[2][0] = c20;
  h.m[2][1] = c21;
  h.m[2][2] = 1.0;
  return h;
}

Homography quad_to_square(Point2f p0, Point2f p1, Point2f p2, Point2f p3) {
  const Homography s = square_to_quad(p0, p1, p2, p3);
  Homography adj{};
  adj.m[0][0] = s.m[1][1] * s.m[2][2] - s.m[1][2] * s.m[2][1];
  adj.m[0][1] = s.m[0][2] * s.m[2][1] - s.m[0][1] * s.m[2][2];
  adj.m[0][2] = s.m[0][1] * s.m[1][2] - s.m[0][2] * s.m[1][1];
  adj.m[1][0] = s.m[1][2] * s.m[2][0] - s.m[1][0] * s.m[2][2];
  adj.m[1][1] = s.m[0][0] * s.m[2][2] - s.m[0][2] * s.m[2][0];
  adj.m[1][2] = s.m[0][2] * s.m[1][0] - s.m[0][0] * s.m[1][2];
  adj.m[2][0] = s.m[1][0] * s.m[2][1] - s.m[1][1] * s.m[2][0];
  adj.m[2][1] = s.m[0][1] * s.m[2][0] - s.m[0][0] * s.m[2][1];
  adj.m[2][2] = s.m[0][0] * s.m[1][1] - s.m[0][1] * s.m[1][0];
  return adj;
}

Homography build_qr_transform(Point2f tl, Point2f tr, Point2f bl, Point2f br,
                              float u_br, float v_br, int dim) {
  const float u0 = 3.5f;
  const float v0 = 3.5f;
  const float u1 = static_cast<float>(dim) - 3.5f;
  const float v1 = 3.5f;
  const float u3 = 3.5f;
  const float v3 = static_cast<float>(dim) - 3.5f;

  const Homography q2s = quad_to_square(
      Point2f{u0, v0}, Point2f{u1, v1}, Point2f{u_br, v_br}, Point2f{u3, v3});
  const Homography s2q = square_to_quad(tl, tr, br, bl);
  return mul_h(s2q, q2s);
}

bool find_alignment_near(const BitImage& img, float est_x, float est_y,
                         float mod_size, Point2f& out_center) {
  const int radius = std::max(8, static_cast<int>(mod_size * 5.0f));
  const int x_min = std::max(0, static_cast<int>(est_x) - radius);
  const int x_max = std::min(img.width - 1, static_cast<int>(est_x) + radius);
  const int y_min = std::max(0, static_cast<int>(est_y) - radius);
  const int y_max = std::min(img.height - 1, static_cast<int>(est_y) + radius);
  const float max_var = mod_size * 0.5f;

  auto found_w_b_w = [&](const int c[3]) {
    for (int i = 0; i < 3; ++i) {
      if (c[i] == 0 || std::fabs(mod_size - static_cast<float>(c[i])) >= max_var) {
        return false;
      }
    }
    return true;
  };

  float best_dist2 = std::numeric_limits<float>::max();
  bool found = false;

  for (int dy = 0; dy <= y_max - y_min; ++dy) {
    const int y = static_cast<int>(est_y) + ((dy & 1) ? -((dy + 1) >> 1) : (dy >> 1));
    if (y < y_min || y > y_max) continue;

    int counts[3]{};  // white, black, white
    int state = 0;
    for (int x = x_min; x <= x_max; ++x) {
      const bool dark = img.get(x, y);
      if (!dark) {
        if (state == 0 || state == 2) {
          ++counts[state];
        } else {
          state = 2;
          counts[2] = 1;
        }
      } else {
        if (state == 0) {
          if (counts[0] > 0) {
            state = 1;
            counts[1] = 1;
          }
        } else if (state == 1) {
          ++counts[1];
        } else {
          if (found_w_b_w(counts)) {
            const float cx = static_cast<float>(x - counts[2]) -
                             static_cast<float>(counts[1]) * 0.5f;
            // Verify vertical W:B:W at int(cx)
            const int ix = static_cast<int>(cx);
            int vc[3]{};
            int vy = y;
            while (vy >= y_min && img.get(ix, vy)) { ++vc[1]; --vy; }
            while (vy >= y_min && !img.get(ix, vy)) { ++vc[0]; --vy; }
            vy = y + 1;
            while (vy <= y_max && img.get(ix, vy)) { ++vc[1]; ++vy; }
            while (vy <= y_max && !img.get(ix, vy)) { ++vc[2]; ++vy; }
            if (found_w_b_w(vc)) {
              const float cy = static_cast<float>(vy - vc[2]) -
                               static_cast<float>(vc[1]) * 0.5f;
              const float d2 = (cx - est_x) * (cx - est_x) + (cy - est_y) * (cy - est_y);
              if (d2 < best_dist2) {
                best_dist2 = d2;
                out_center = Point2f{cx, cy};
                found = true;
              }
            }
          }
          counts[0] = counts[2];
          counts[1] = 1;
          counts[2] = 0;
          state = 1;
        }
      }
    }
  }
  return found;
}

// ==================== Bitstream Data Decoder ====================
int char_count_bits(int version, int mode) {
  if (mode == 1) {  // Numeric
    return version <= 9 ? 10 : 12;
  }
  if (mode == 2) {  // Alphanumeric
    return version <= 9 ? 9 : 11;
  }
  if (mode == 4) {  // Byte
    return version <= 9 ? 8 : 16;
  }
  return 0;
}

struct BitReader {
  const std::vector<std::uint8_t>& bytes;
  int bit_pos{0};

  int available() const {
    return static_cast<int>(bytes.size()) * 8 - bit_pos;
  }

  int read(int n) {
    if (n <= 0 || n > 24 || available() < n) {
      return -1;
    }
    int val = 0;
    for (int i = 0; i < n; ++i) {
      const int byte_idx = bit_pos >> 3;
      const int bit_idx = 7 - (bit_pos & 7);
      val = (val << 1) | ((bytes[static_cast<std::size_t>(byte_idx)] >> bit_idx) & 1);
      ++bit_pos;
    }
    return val;
  }
};

constexpr char kAlnumTable[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ $%*+-./:";

bool decode_data_bytes(const std::vector<std::uint8_t>& bytes, int version,
                       std::string& out) {
  out.clear();
  BitReader br{bytes, 0};
  while (br.available() >= 4) {
    const int mode = br.read(4);
    if (mode <= 0) {  // Terminator (0000) or error
      break;
    }
    if (mode == 7) {  // ECI
      if (br.available() < 8) return false;
      const int first = br.read(8);
      if ((first & 0x80) == 0) {
        // 1-byte ECI assignment
      } else if ((first & 0xC0) == 0x80) {
        if (br.read(8) < 0) return false;
      } else if ((first & 0xE0) == 0xC0) {
        if (br.read(16) < 0) return false;
      } else {
        return false;
      }
      continue;
    }
    const int cbits = char_count_bits(version, mode);
    if (cbits <= 0) {
      return false;
    }
    const int count = br.read(cbits);
    if (count < 0) {
      return false;
    }
    if (mode == 4) {  // Byte mode
      if (br.available() < count * 8) return false;
      for (int i = 0; i < count; ++i) {
        const int b = br.read(8);
        if (b < 0) return false;
        out.push_back(static_cast<char>(static_cast<std::uint8_t>(b)));
      }
    } else if (mode == 1) {  // Numeric
      int rem = count;
      while (rem >= 3) {
        const int v = br.read(10);
        if (v < 0 || v >= 1000) return false;
        out.push_back(static_cast<char>('0' + (v / 100)));
        out.push_back(static_cast<char>('0' + ((v / 10) % 10)));
        out.push_back(static_cast<char>('0' + (v % 10)));
        rem -= 3;
      }
      if (rem == 2) {
        const int v = br.read(7);
        if (v < 0 || v >= 100) return false;
        out.push_back(static_cast<char>('0' + (v / 10)));
        out.push_back(static_cast<char>('0' + (v % 10)));
      } else if (rem == 1) {
        const int v = br.read(4);
        if (v < 0 || v >= 10) return false;
        out.push_back(static_cast<char>('0' + v));
      }
    } else if (mode == 2) {  // Alphanumeric
      int rem = count;
      while (rem >= 2) {
        const int v = br.read(11);
        if (v < 0 || v >= 45 * 45) return false;
        out.push_back(kAlnumTable[v / 45]);
        out.push_back(kAlnumTable[v % 45]);
        rem -= 2;
      }
      if (rem == 1) {
        const int v = br.read(6);
        if (v < 0 || v >= 45) return false;
        out.push_back(kAlnumTable[v]);
      }
    } else {
      return false;
    }
  }
  return !out.empty();
}

// ==================== Grid Sampling & Decoding ====================
bool try_decode_sampled_grid(const std::vector<std::uint8_t>& grid, int dim,
                             std::string& out_text) {
  auto bit_at = [&](int x, int y) -> int {
    return grid[static_cast<std::size_t>(y * dim + x)] ? 1 : 0;
  };

  // 1. Version verification for V7+
  int version = (dim - 17) / 4;
  if (version < 1 || version > 16) {
    return false;
  }
  if (version >= 7) {
    std::uint32_t v1 = 0;
    std::uint32_t v2 = 0;
    for (int i = 5; i >= 0; --i) {
      for (int j = 2; j >= 0; --j) {
        v1 = (v1 << 1) | static_cast<std::uint32_t>(bit_at(i, dim - 11 + j));
        v2 = (v2 << 1) | static_cast<std::uint32_t>(bit_at(dim - 11 + j, i));
      }
    }
    const int decoded_ver = decode_version_info(v1, v2);
    if (decoded_ver >= 7 && decoded_ver != version) {
      return false;
    }
  }

  // 2. Format Info (Copy 1 & Copy 2)
  std::uint16_t f1 = 0;
  for (int x = 0; x <= 5; ++x) f1 = static_cast<std::uint16_t>((f1 << 1) | bit_at(x, 8));
  f1 = static_cast<std::uint16_t>((f1 << 1) | bit_at(7, 8));
  f1 = static_cast<std::uint16_t>((f1 << 1) | bit_at(8, 8));
  f1 = static_cast<std::uint16_t>((f1 << 1) | bit_at(8, 7));
  for (int y = 5; y >= 0; --y) f1 = static_cast<std::uint16_t>((f1 << 1) | bit_at(8, y));

  std::uint16_t f2 = 0;
  for (int y = dim - 1; y >= dim - 7; --y) f2 = static_cast<std::uint16_t>((f2 << 1) | bit_at(8, y));
  for (int x = dim - 8; x < dim; ++x) f2 = static_cast<std::uint16_t>((f2 << 1) | bit_at(x, 8));

  int ec_level = 0;
  int mask = 0;
  if (!decode_format_info(f1, f2, ec_level, mask)) {
    return false;
  }

  // 3. Read codewords in standard zig-zag order
  const std::vector<bool> fn_mask = build_function_mask(version);
  const EcBlockSpec& spec =
      kBlockTable[static_cast<std::size_t>(version - 1)][static_cast<std::size_t>(ec_level)];
  const int total_blocks = spec.g1_blocks + spec.g2_blocks;
  const int total_codewords =
      spec.g1_blocks * (spec.g1_data + spec.ec_per_block) +
      spec.g2_blocks * (spec.g2_data + spec.ec_per_block);

  std::vector<std::uint8_t> raw_cw;
  raw_cw.reserve(static_cast<std::size_t>(total_codewords));

  bool reading_up = true;
  int cur_byte = 0;
  int bits_read = 0;
  for (int right_col = dim - 1; right_col > 0; right_col -= 2) {
    if (right_col == 6) {
      --right_col;
    }
    for (int step = 0; step < dim; ++step) {
      const int row = reading_up ? (dim - 1 - step) : step;
      for (int dc = 0; dc < 2; ++dc) {
        const int col = right_col - dc;
        if (fn_mask[static_cast<std::size_t>(row * dim + col)]) {
          continue;
        }
        int bit = bit_at(col, row);
        if (eval_mask(mask, row, col)) {
          bit ^= 1;
        }
        cur_byte = (cur_byte << 1) | bit;
        ++bits_read;
        if (bits_read == 8) {
          raw_cw.push_back(static_cast<std::uint8_t>(cur_byte));
          cur_byte = 0;
          bits_read = 0;
        }
      }
    }
    reading_up = !reading_up;
  }

  if (static_cast<int>(raw_cw.size()) < total_codewords) {
    return false;
  }

  // 4. De-interleave into RS blocks
  std::vector<std::vector<std::uint8_t>> blocks(static_cast<std::size_t>(total_blocks));
  std::vector<int> data_lens(static_cast<std::size_t>(total_blocks), 0);
  for (int i = 0; i < spec.g1_blocks; ++i) {
    data_lens[static_cast<std::size_t>(i)] = spec.g1_data;
    blocks[static_cast<std::size_t>(i)].reserve(
        static_cast<std::size_t>(spec.g1_data + spec.ec_per_block));
  }
  for (int i = 0; i < spec.g2_blocks; ++i) {
    const std::size_t idx = static_cast<std::size_t>(spec.g1_blocks + i);
    data_lens[idx] = spec.g2_data;
    blocks[idx].reserve(static_cast<std::size_t>(spec.g2_data + spec.ec_per_block));
  }

  std::size_t cw_idx = 0;
  const int max_data_len = std::max<int>(spec.g1_data, spec.g2_data);
  for (int col = 0; col < max_data_len; ++col) {
    for (int b = 0; b < total_blocks; ++b) {
      if (col < data_lens[static_cast<std::size_t>(b)]) {
        blocks[static_cast<std::size_t>(b)].push_back(raw_cw[cw_idx++]);
      }
    }
  }
  for (int col = 0; col < spec.ec_per_block; ++col) {
    for (int b = 0; b < total_blocks; ++b) {
      blocks[static_cast<std::size_t>(b)].push_back(raw_cw[cw_idx++]);
    }
  }

  // 5. RS decode each block & concatenate data bytes
  std::vector<std::uint8_t> data_bytes;
  for (int b = 0; b < total_blocks; ++b) {
    auto& blk = blocks[static_cast<std::size_t>(b)];
    if (!rs_decode_clean(blk, spec.ec_per_block)) {
      return false;
    }
    const int dlen = data_lens[static_cast<std::size_t>(b)];
    data_bytes.insert(data_bytes.end(), blk.begin(), blk.begin() + dlen);
  }

  return decode_data_bytes(data_bytes, version, out_text);
}

std::string try_decode_bit_image(const BitImage& img) {
  const std::vector<FinderCenter> finders = find_finders(img);
  if (finders.size() < 3) {
    return {};
  }

  auto dist = [](const FinderCenter& a, const FinderCenter& b) -> float {
    const float dx = a.x - b.x;
    const float dy = a.y - b.y;
    return std::sqrt(dx * dx + dy * dy);
  };

  for (std::size_t i = 0; i < finders.size(); ++i) {
    for (std::size_t j = i + 1; j < finders.size(); ++j) {
      for (std::size_t k = j + 1; k < finders.size(); ++k) {
        FinderCenter a = finders[i];
        FinderCenter b = finders[j];
        FinderCenter c = finders[k];

        const float min_m = std::min({a.module_size, b.module_size, c.module_size});
        const float max_m = std::max({a.module_size, b.module_size, c.module_size});
        if (min_m <= 0.8f || max_m / min_m > 1.65f) {
          continue;
        }

        const float dab = dist(a, b);
        const float dbc = dist(b, c);
        const float dac = dist(a, c);

        // Pick top-left as the vertex opposite the longest side (hypotenuse)
        FinderCenter tl, p1, p2;
        if (dbc >= dab && dbc >= dac) {
          tl = a; p1 = b; p2 = c;
        } else if (dac >= dab && dac >= dbc) {
          tl = b; p1 = a; p2 = c;
        } else {
          tl = c; p1 = a; p2 = b;
        }

        const float d1 = dist(tl, p1);
        const float d2 = dist(tl, p2);
        if (d1 < 10.0f || d2 < 10.0f) {
          continue;
        }
        const float leg_ratio = std::max(d1, d2) / std::min(d1, d2);
        if (leg_ratio > 1.45f) {
          continue;
        }

        // Cross product in image coordinates (x right, y down):
        // (TR - TL) x (BL - TL) > 0
        const float cross = (p1.x - tl.x) * (p2.y - tl.y) - (p1.y - tl.y) * (p2.x - tl.x);
        const FinderCenter tr = (cross > 0.0f) ? p1 : p2;
        const FinderCenter bl = (cross > 0.0f) ? p2 : p1;

        const float dot = ((tr.x - tl.x) * (bl.x - tl.x) + (tr.y - tl.y) * (bl.y - tl.y)) /
                          (d1 * d2);
        if (std::fabs(dot) > 0.45f) {
          continue;
        }

        const float mod_size = (tl.module_size + tr.module_size + bl.module_size) / 3.0f;
        const float raw_dim = ((d1 + d2) * 0.5f) / mod_size + 7.0f;
        int base_ver = static_cast<int>(std::lround((raw_dim - 17.0f) / 4.0f));
        base_ver = std::clamp(base_ver, 1, 16);

        const int ver_offsets[3] = {0, -1, 1};
        for (int off : ver_offsets) {
          const int ver = base_ver + off;
          if (ver < 1 || ver > 16) {
            continue;
          }
          const int dim = ver * 4 + 17;

          auto sample_and_decode = [&](Point2f br_pt, float u_br, float v_br) -> std::string {
            const Homography xform = build_qr_transform(
                Point2f{tl.x, tl.y}, Point2f{tr.x, tr.y},
                Point2f{bl.x, bl.y}, br_pt, u_br, v_br, dim);

            std::vector<std::uint8_t> grid(static_cast<std::size_t>(dim * dim), 0);
            for (int row = 0; row < dim; ++row) {
              for (int col = 0; col < dim; ++col) {
                const Point2f pt = xform.map(static_cast<double>(col) + 0.5,
                                             static_cast<double>(row) + 0.5);
                const int ix = static_cast<int>(std::lround(pt.x));
                const int iy = static_cast<int>(std::lround(pt.y));
                if (ix < 0 || ix >= img.width || iy < 0 || iy >= img.height) {
                  return {};
                }
                grid[static_cast<std::size_t>(row * dim + col)] = img.get(ix, iy) ? 1 : 0;
              }
            }
            std::string decoded;
            if (try_decode_sampled_grid(grid, dim, decoded)) {
              return decoded;
            }
            return {};
          };

          const Point2f affine_br{tr.x + bl.x - tl.x, tr.y + bl.y - tl.y};
          const float corner_uv = static_cast<float>(dim) - 3.5f;

          if (ver >= 2) {
            const float rel = static_cast<float>(dim - 10) / static_cast<float>(dim - 7);
            const float est_ax = tl.x + rel * (tr.x - tl.x) + rel * (bl.x - tl.x);
            const float est_ay = tl.y + rel * (tr.y - tl.y) + rel * (bl.y - tl.y);
            Point2f align_pt{};
            if (find_alignment_near(img, est_ax, est_ay, mod_size, align_pt)) {
              std::string res = sample_and_decode(
                  align_pt, static_cast<float>(dim) - 6.5f, static_cast<float>(dim) - 6.5f);
              if (!res.empty()) {
                return res;
              }
            }
          }

          std::string res = sample_and_decode(affine_br, corner_uv, corner_uv);
          if (!res.empty()) {
            return res;
          }
        }
      }
    }
  }
  return {};
}

}  // namespace

std::string decode_qr_luma(const std::uint8_t* luma, int width, int height,
                           int row_stride) {
  if (luma == nullptr || width < 21 || height < 21 || row_stride < width) {
    return {};
  }

  // Downsample integer factor if frame is high-resolution (> 960px) for fast real-time scanning
  int scale = 1;
  while ((width / scale > 960) || (height / scale > 960)) {
    scale *= 2;
  }

  const int w = width / scale;
  const int h = height / scale;
  if (w < 21 || h < 21) {
    return {};
  }

  std::vector<std::uint8_t> gray(static_cast<std::size_t>(w * h));
  if (scale == 1) {
    for (int y = 0; y < h; ++y) {
      const std::uint8_t* src = luma + static_cast<std::size_t>(y) * row_stride;
      std::uint8_t* dst = &gray[static_cast<std::size_t>(y * w)];
      std::copy_n(src, w, dst);
    }
  } else {
    const int area = scale * scale;
    for (int y = 0; y < h; ++y) {
      for (int x = 0; x < w; ++x) {
        int sum = 0;
        const int sy0 = y * scale;
        const int sx0 = x * scale;
        for (int dy = 0; dy < scale; ++dy) {
          const std::uint8_t* src = luma + static_cast<std::size_t>(sy0 + dy) * row_stride + sx0;
          for (int dx = 0; dx < scale; ++dx) {
            sum += src[dx];
          }
        }
        gray[static_cast<std::size_t>(y * w + x)] = static_cast<std::uint8_t>(sum / area);
      }
    }
  }

  // Pass 1: Hybrid local adaptive binarizer (handles uneven lighting, glare, shadows)
  {
    const BitImage hybrid = binarize_hybrid(gray, w, h);
    std::string res = try_decode_bit_image(hybrid);
    if (!res.empty()) {
      return res;
    }
  }

  // Pass 2: Global Otsu fallback (handles ultra-clean synthetic or low-margin frames)
  {
    const BitImage otsu = binarize_otsu(gray, w, h);
    std::string res = try_decode_bit_image(otsu);
    if (!res.empty()) {
      return res;
    }
  }

  return {};
}

}  // namespace deskmate::android::qr
