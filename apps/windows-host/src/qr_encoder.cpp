#include "deskmate/windows/qr_encoder.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <vector>

namespace deskmate::windows {

namespace {

// ISO/IEC 18004 Version 1-10 specifications for ECC Level M (format bits 00) and Level L (format bits 01).
struct QrVersionSpec {
  int version;
  int total_codewords;
  int ecc_per_block;
  int num_blocks;
  int data_codewords;
  int format_ecc_bits;  // L = 1, M = 0
};

// Level M (preferred for good scan reliability), Versions 1..10
constexpr QrVersionSpec kSpecsM[] = {
    {1, 26, 10, 1, 16, 0},
    {2, 44, 16, 1, 28, 0},
    {3, 70, 26, 1, 44, 0},
    {4, 100, 18, 2, 64, 0},
    {5, 134, 24, 2, 86, 0},
    {6, 172, 16, 4, 108, 0},
    {7, 196, 18, 4, 124, 0},
    {8, 242, 22, 4, 154, 0},
    {9, 292, 22, 5, 182, 0},
    {10, 346, 26, 5, 216, 0},
};

// Level L fallback for longer payloads (Versions 10 only needed if > 213 bytes)
constexpr QrVersionSpec kSpecL10 = {10, 346, 18, 4, 274, 1};

uint8_t gf_mul(uint8_t a, uint8_t b) {
  uint8_t res = 0;
  for (int i = 0; i < 8; ++i) {
    if ((b & 1u) != 0u) {
      res ^= a;
    }
    const bool hi = (a & 0x80u) != 0u;
    a = static_cast<uint8_t>(a << 1u);
    if (hi) {
      a ^= 0x1Du;
    }
    b = static_cast<uint8_t>(b >> 1u);
  }
  return res;
}

std::vector<uint8_t> rs_generator_poly(int degree) {
  std::vector<uint8_t> poly(static_cast<std::size_t>(degree), 0);
  poly.back() = 1;
  uint8_t root = 1;
  for (int i = 0; i < degree; ++i) {
    for (int j = 0; j < degree; ++j) {
      poly[static_cast<std::size_t>(j)] = gf_mul(poly[static_cast<std::size_t>(j)], root);
      if (j + 1 < degree) {
        poly[static_cast<std::size_t>(j)] ^= poly[static_cast<std::size_t>(j + 1)];
      }
    }
    root = gf_mul(root, 0x02u);
  }
  return poly;
}

std::vector<uint8_t> rs_compute_remainder(const std::vector<uint8_t>& data, const std::vector<uint8_t>& gen) {
  std::vector<uint8_t> rem(gen.size(), 0);
  for (uint8_t byte : data) {
    const uint8_t factor = static_cast<uint8_t>(byte ^ rem[0]);
    rem.erase(rem.begin());
    rem.push_back(0);
    for (std::size_t i = 0; i < gen.size(); ++i) {
      rem[i] ^= gf_mul(gen[i], factor);
    }
  }
  return rem;
}

std::vector<int> alignment_pattern_positions(int version) {
  if (version <= 1) {
    return {};
  }
  const int num_align = version / 7 + 2;
  const int size = version * 4 + 17;
  const int step = (version == 32) ? 26 : ((version * 4 + num_align * 2 + 1) / (num_align * 2 - 2)) * 2;
  std::vector<int> result;
  result.push_back(6);
  for (int pos = size - 7; static_cast<int>(result.size()) < num_align; pos -= step) {
    result.insert(result.begin() + 1, pos);
  }
  return result;
}

void append_bits(std::vector<uint8_t>& bits, uint32_t value, int len) {
  for (int i = len - 1; i >= 0; --i) {
    bits.push_back(static_cast<uint8_t>((value >> i) & 1u));
  }
}

class QrGrid {
 public:
  explicit QrGrid(int version)
      : version_(version),
        size_(version * 4 + 17),
        modules_(static_cast<std::size_t>(size_ * size_), 0),
        is_function_(static_cast<std::size_t>(size_ * size_), 0) {}

  int size() const { return size_; }

  void set_function(int x, int y, bool dark) {
    if (x < 0 || y < 0 || x >= size_ || y >= size_) {
      return;
    }
    const std::size_t idx = static_cast<std::size_t>(y * size_ + x);
    modules_[idx] = dark ? 1u : 0u;
    is_function_[idx] = 1u;
  }

  bool is_function(int x, int y) const {
    return is_function_[static_cast<std::size_t>(y * size_ + x)] != 0u;
  }

  bool get(int x, int y) const {
    return modules_[static_cast<std::size_t>(y * size_ + x)] != 0u;
  }

  void set_data(int x, int y, bool dark) {
    modules_[static_cast<std::size_t>(y * size_ + x)] = dark ? 1u : 0u;
  }

  void draw_function_patterns(int format_ecc_bits) {
    // Timing patterns
    for (int i = 0; i < size_; ++i) {
      set_function(6, i, (i % 2) == 0);
      set_function(i, 6, (i % 2) == 0);
    }

    // 3 Finder patterns + separators
    draw_finder(3, 3);
    draw_finder(size_ - 4, 3);
    draw_finder(3, size_ - 4);

    // Alignment patterns
    const auto align = alignment_pattern_positions(version_);
    const std::size_t n = align.size();
    for (std::size_t i = 0; i < n; ++i) {
      for (std::size_t j = 0; j < n; ++j) {
        if ((i == 0 && j == 0) || (i == 0 && j + 1 == n) || (i + 1 == n && j == 0)) {
          continue;
        }
        draw_alignment(align[i], align[j]);
      }
    }

    // Reserve format bits with dummy mask 0 first
    draw_format_bits(format_ecc_bits, 0);

    // Version info for version >= 7
    if (version_ >= 7) {
      draw_version_bits();
    }
  }

  void draw_codewords(const std::vector<uint8_t>& codewords) {
    std::size_t bit_index = 0;
    const std::size_t total_bits = codewords.size() * 8;
    for (int right = size_ - 1; right >= 1; right -= 2) {
      if (right == 6) {
        right = 5;
      }
      for (int vert = 0; vert < size_; ++vert) {
        for (int j = 0; j < 2; ++j) {
          const int x = right - j;
          const bool upward = (((right + 1) & 2) == 0);
          const int y = upward ? (size_ - 1 - vert) : vert;
          if (!is_function(x, y) && bit_index < total_bits) {
            const bool dark = ((codewords[bit_index >> 3u] >> (7u - (bit_index & 7u))) & 1u) != 0u;
            set_data(x, y, dark);
            ++bit_index;
          }
        }
      }
    }
  }

  void apply_mask(int mask) {
    for (int y = 0; y < size_; ++y) {
      for (int x = 0; x < size_; ++x) {
        if (is_function(x, y)) {
          continue;
        }
        bool invert = false;
        switch (mask) {
          case 0: invert = ((x + y) % 2) == 0; break;
          case 1: invert = (y % 2) == 0; break;
          case 2: invert = (x % 3) == 0; break;
          case 3: invert = ((x + y) % 3) == 0; break;
          case 4: invert = (((x / 3) + (y / 2)) % 2) == 0; break;
          case 5: invert = ((x * y) % 2 + (x * y) % 3) == 0; break;
          case 6: invert = ((((x * y) % 2 + (x * y) % 3) % 2) == 0); break;
          case 7: invert = ((((x + y) % 2 + (x * y) % 3) % 2) == 0); break;
          default: break;
        }
        if (invert) {
          const std::size_t idx = static_cast<std::size_t>(y * size_ + x);
          modules_[idx] ^= 1u;
        }
      }
    }
  }

  void draw_format_bits(int format_ecc_bits, int mask) {
    const int data = (format_ecc_bits << 3) | mask;
    int rem = data;
    for (int i = 0; i < 10; ++i) {
      rem = (rem << 1) ^ (((rem >> 9) & 1) * 0x537);
    }
    const int bits = ((data << 10) | rem) ^ 0x5412;

    for (int i = 0; i <= 5; ++i) {
      set_function(8, i, ((bits >> i) & 1) != 0);
    }
    set_function(8, 7, ((bits >> 6) & 1) != 0);
    set_function(8, 8, ((bits >> 7) & 1) != 0);
    set_function(7, 8, ((bits >> 8) & 1) != 0);
    for (int i = 9; i < 15; ++i) {
      set_function(14 - i, 8, ((bits >> i) & 1) != 0);
    }

    for (int i = 0; i < 8; ++i) {
      set_function(size_ - 1 - i, 8, ((bits >> i) & 1) != 0);
    }
    for (int i = 8; i < 15; ++i) {
      set_function(8, size_ - 15 + i, ((bits >> i) & 1) != 0);
    }
    set_function(8, size_ - 8, true);  // Dark module
  }

  int penalty_score() const {
    int score = 0;
    // Rule 1: adjacent modules in row/column
    for (int y = 0; y < size_; ++y) {
      bool run_color = get(0, y);
      int run_len = 1;
      for (int x = 1; x < size_; ++x) {
        if (get(x, y) == run_color) {
          ++run_len;
          if (run_len == 5) {
            score += 3;
          } else if (run_len > 5) {
            score += 1;
          }
        } else {
          run_color = !run_color;
          run_len = 1;
        }
      }
    }
    for (int x = 0; x < size_; ++x) {
      bool run_color = get(x, 0);
      int run_len = 1;
      for (int y = 1; y < size_; ++y) {
        if (get(x, y) == run_color) {
          ++run_len;
          if (run_len == 5) {
            score += 3;
          } else if (run_len > 5) {
            score += 1;
          }
        } else {
          run_color = !run_color;
          run_len = 1;
        }
      }
    }
    // Rule 2: 2x2 blocks of same color
    for (int y = 0; y + 1 < size_; ++y) {
      for (int x = 0; x + 1 < size_; ++x) {
        const bool c = get(x, y);
        if (c == get(x + 1, y) && c == get(x, y + 1) && c == get(x + 1, y + 1)) {
          score += 3;
        }
      }
    }
    // Rule 4: dark/light balance
    int dark = 0;
    for (uint8_t m : modules_) {
      if (m != 0u) {
        ++dark;
      }
    }
    const int total = size_ * size_;
    const int k = std::abs(dark * 20 - total * 10) / total;
    score += k * 10;
    return score;
  }

  const std::vector<uint8_t>& modules() const { return modules_; }

 private:
  void draw_finder(int cx, int cy) {
    for (int dy = -4; dy <= 4; ++dy) {
      for (int dx = -4; dx <= 4; ++dx) {
        const int dist = std::max(std::abs(dx), std::abs(dy));
        const int x = cx + dx;
        const int y = cy + dy;
        if (x >= 0 && y >= 0 && x < size_ && y < size_) {
          set_function(x, y, dist != 2 && dist != 4);
        }
      }
    }
  }

  void draw_alignment(int cx, int cy) {
    for (int dy = -2; dy <= 2; ++dy) {
      for (int dx = -2; dx <= 2; ++dx) {
        const int dist = std::max(std::abs(dx), std::abs(dy));
        set_function(cx + dx, cy + dy, dist != 1);
      }
    }
  }

  void draw_version_bits() {
    int rem = version_;
    for (int i = 0; i < 12; ++i) {
      rem = (rem << 1) ^ (((rem >> 11) & 1) * 0x1F25);
    }
    const int bits = (version_ << 12) | rem;
    for (int i = 0; i < 18; ++i) {
      const bool dark = ((bits >> i) & 1) != 0;
      const int a = size_ - 11 + (i % 3);
      const int b = i / 3;
      set_function(a, b, dark);
      set_function(b, a, dark);
    }
  }

  int version_ = 1;
  int size_ = 21;
  std::vector<uint8_t> modules_;
  std::vector<uint8_t> is_function_;
};

}  // namespace

bool encode_qr_code(const std::string& text, QrCodeMatrix* out) {
  if (out == nullptr || text.empty()) {
    return false;
  }

  // Pick smallest version (1..10) that fits Byte mode payload.
  const QrVersionSpec* chosen = nullptr;
  for (const auto& spec : kSpecsM) {
    const int count_bits = spec.version <= 9 ? 8 : 16;
    const int needed_bits = 4 + count_bits + static_cast<int>(text.size()) * 8;
    if (needed_bits <= spec.data_codewords * 8) {
      chosen = &spec;
      break;
    }
  }
  if (chosen == nullptr) {
    const int needed_bits = 4 + 16 + static_cast<int>(text.size()) * 8;
    if (needed_bits <= kSpecL10.data_codewords * 8) {
      chosen = &kSpecL10;
    } else {
      return false;
    }
  }

  std::vector<uint8_t> bits;
  bits.reserve(static_cast<std::size_t>(chosen->data_codewords * 8));
  append_bits(bits, 0x4u, 4);  // Byte mode
  append_bits(bits, static_cast<uint32_t>(text.size()), chosen->version <= 9 ? 8 : 16);
  for (unsigned char ch : text) {
    append_bits(bits, ch, 8);
  }

  const std::size_t capacity_bits = static_cast<std::size_t>(chosen->data_codewords * 8);
  const std::size_t terminator = std::min<std::size_t>(4, capacity_bits - bits.size());
  for (std::size_t i = 0; i < terminator; ++i) {
    bits.push_back(0);
  }
  while ((bits.size() % 8) != 0) {
    bits.push_back(0);
  }

  std::vector<uint8_t> data_codewords;
  data_codewords.reserve(static_cast<std::size_t>(chosen->data_codewords));
  for (std::size_t i = 0; i < bits.size(); i += 8) {
    uint8_t b = 0;
    for (std::size_t j = 0; j < 8; ++j) {
      b = static_cast<uint8_t>((b << 1u) | bits[i + j]);
    }
    data_codewords.push_back(b);
  }

  uint8_t pad = 0xECu;
  while (static_cast<int>(data_codewords.size()) < chosen->data_codewords) {
    data_codewords.push_back(pad);
    pad = (pad == 0xECu) ? 0x11u : 0xECu;
  }

  // Split into RS blocks and interleave.
  const int num_blocks = chosen->num_blocks;
  const int short_block_data_len = chosen->data_codewords / num_blocks;
  const int num_long_blocks = chosen->data_codewords % num_blocks;
  const int num_short_blocks = num_blocks - num_long_blocks;
  const auto gen = rs_generator_poly(chosen->ecc_per_block);

  std::vector<std::vector<uint8_t>> data_blocks;
  std::vector<std::vector<uint8_t>> ecc_blocks;
  data_blocks.reserve(static_cast<std::size_t>(num_blocks));
  ecc_blocks.reserve(static_cast<std::size_t>(num_blocks));

  std::size_t offset = 0;
  for (int i = 0; i < num_blocks; ++i) {
    const int len = short_block_data_len + (i >= num_short_blocks ? 1 : 0);
    std::vector<uint8_t> block(data_codewords.begin() + static_cast<std::ptrdiff_t>(offset),
                               data_codewords.begin() + static_cast<std::ptrdiff_t>(offset + len));
    offset += static_cast<std::size_t>(len);
    ecc_blocks.push_back(rs_compute_remainder(block, gen));
    data_blocks.push_back(std::move(block));
  }

  std::vector<uint8_t> all_codewords;
  all_codewords.reserve(static_cast<std::size_t>(chosen->total_codewords));
  const int max_data_len = short_block_data_len + (num_long_blocks > 0 ? 1 : 0);
  for (int i = 0; i < max_data_len; ++i) {
    for (int b = 0; b < num_blocks; ++b) {
      if (i < static_cast<int>(data_blocks[static_cast<std::size_t>(b)].size())) {
        all_codewords.push_back(data_blocks[static_cast<std::size_t>(b)][static_cast<std::size_t>(i)]);
      }
    }
  }
  for (int i = 0; i < chosen->ecc_per_block; ++i) {
    for (int b = 0; b < num_blocks; ++b) {
      all_codewords.push_back(ecc_blocks[static_cast<std::size_t>(b)][static_cast<std::size_t>(i)]);
    }
  }

  QrGrid grid(chosen->version);
  grid.draw_function_patterns(chosen->format_ecc_bits);
  grid.draw_codewords(all_codewords);

  int best_mask = 0;
  int best_penalty = std::numeric_limits<int>::max();
  for (int mask = 0; mask < 8; ++mask) {
    grid.apply_mask(mask);
    grid.draw_format_bits(chosen->format_ecc_bits, mask);
    const int penalty = grid.penalty_score();
    if (penalty < best_penalty) {
      best_penalty = penalty;
      best_mask = mask;
    }
    grid.apply_mask(mask);  // Undo mask
  }

  grid.apply_mask(best_mask);
  grid.draw_format_bits(chosen->format_ecc_bits, best_mask);

  out->version = chosen->version;
  out->size = grid.size();
  out->modules = grid.modules();
  return true;
}

}  // namespace deskmate::windows
