#include "qr_decoder.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace {

int g_failures = 0;

void check(bool cond, const char* msg) {
  if (!cond) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    ++g_failures;
  }
}

// ==================== Reference ISO 18004 V1..V10 Encoder ====================
struct Gf {
  std::array<std::uint8_t, 512> exp{};
  std::array<std::uint8_t, 256> log{};
  constexpr Gf() {
    int x = 1;
    for (int i = 0; i < 255; ++i) {
      exp[i] = static_cast<std::uint8_t>(x);
      exp[i + 255] = static_cast<std::uint8_t>(x);
      log[x] = static_cast<std::uint8_t>(i);
      x <<= 1;
      if (x & 0x100) x ^= 0x11D;
    }
  }
  constexpr std::uint8_t mul(std::uint8_t a, std::uint8_t b) const {
    return (a == 0 || b == 0) ? 0 : exp[log[a] + log[b]];
  }
};
constexpr Gf kGf{};

struct BlockSpec {
  int ec_per_block;
  int g1_blocks;
  int g1_data;
  int g2_blocks;
  int g2_data;
};

// V1..V10 x {L=0, M=1, Q=2, H=3}
constexpr BlockSpec kSpecs[10][4] = {
    {{7, 1, 19, 0, 0}, {10, 1, 16, 0, 0}, {13, 1, 13, 0, 0}, {17, 1, 9, 0, 0}},
    {{10, 1, 34, 0, 0}, {16, 1, 28, 0, 0}, {22, 1, 22, 0, 0}, {28, 1, 16, 0, 0}},
    {{15, 1, 55, 0, 0}, {26, 1, 44, 0, 0}, {18, 2, 17, 0, 0}, {22, 2, 13, 0, 0}},
    {{20, 1, 80, 0, 0}, {18, 2, 32, 0, 0}, {26, 2, 24, 0, 0}, {16, 4, 9, 0, 0}},
    {{26, 1, 108, 0, 0}, {24, 2, 43, 0, 0}, {18, 2, 15, 2, 16}, {22, 2, 11, 2, 12}},
    {{18, 2, 68, 0, 0}, {16, 4, 27, 0, 0}, {24, 4, 19, 0, 0}, {28, 4, 15, 0, 0}},
    {{20, 2, 78, 0, 0}, {18, 4, 31, 0, 0}, {18, 2, 14, 4, 15}, {26, 4, 13, 1, 14}},
    {{24, 2, 97, 0, 0}, {22, 2, 38, 2, 39}, {22, 4, 18, 2, 19}, {26, 4, 14, 2, 15}},
    {{30, 2, 116, 0, 0}, {22, 3, 36, 2, 37}, {20, 4, 16, 4, 17}, {24, 4, 12, 4, 13}},
    {{18, 2, 68, 2, 69}, {26, 4, 43, 1, 44}, {24, 6, 19, 2, 20}, {28, 6, 15, 2, 16}},
};

constexpr int kAlign[10][3] = {
    {0, 0, 0},    {6, 18, 0},  {6, 22, 0},  {6, 26, 0},  {6, 30, 0},
    {6, 34, 0},   {6, 22, 38}, {6, 24, 42}, {6, 26, 46}, {6, 28, 50},
};

std::vector<std::uint8_t> rs_gen_poly(int deg) {
  std::vector<std::uint8_t> p{1};
  for (int i = 0; i < deg; ++i) {
    std::vector<std::uint8_t> next(p.size() + 1, 0);
    const std::uint8_t root = kGf.exp[i];
    for (std::size_t j = 0; j < p.size(); ++j) {
      next[j] ^= p[j];
      next[j + 1] ^= kGf.mul(p[j], root);
    }
    p = std::move(next);
  }
  return p;
}

std::vector<std::uint8_t> rs_remainder(const std::vector<std::uint8_t>& data,
                                       int n_ec) {
  const auto gen = rs_gen_poly(n_ec);
  std::vector<std::uint8_t> rem(static_cast<std::size_t>(n_ec), 0);
  for (std::uint8_t b : data) {
    const std::uint8_t factor = b ^ rem[0];
    std::move(rem.begin() + 1, rem.end(), rem.begin());
    rem.back() = 0;
    for (int i = 0; i < n_ec; ++i) {
      rem[static_cast<std::size_t>(i)] ^=
          kGf.mul(gen[static_cast<std::size_t>(i + 1)], factor);
    }
  }
  return rem;
}

struct QrMatrix {
  int dim{0};
  std::vector<std::uint8_t> mod;  // 1=dark, 0=light
};

QrMatrix encode_qr_byte(const std::string& text, int version, int ec_level,
                        int mask) {
  const BlockSpec& spec = kSpecs[version - 1][ec_level];
  const int total_data =
      spec.g1_blocks * spec.g1_data + spec.g2_blocks * spec.g2_data;

  // Build bit stream: Byte mode (0100) + length (8 or 16 bits) + data + terminator + pad
  std::vector<std::uint8_t> bits;
  auto push_bits = [&](int val, int n) {
    for (int i = n - 1; i >= 0; --i) {
      bits.push_back(static_cast<std::uint8_t>((val >> i) & 1));
    }
  };
  push_bits(0b0100, 4);
  push_bits(static_cast<int>(text.size()), version <= 9 ? 8 : 16);
  for (unsigned char ch : text) {
    push_bits(ch, 8);
  }
  const int cap_bits = total_data * 8;
  const int term = std::min(4, cap_bits - static_cast<int>(bits.size()));
  push_bits(0, term);
  while (bits.size() % 8 != 0) {
    bits.push_back(0);
  }
  const std::uint8_t pads[2] = {0xEC, 0x11};
  int pad_i = 0;
  while (static_cast<int>(bits.size()) < cap_bits) {
    push_bits(pads[pad_i & 1], 8);
    ++pad_i;
  }

  std::vector<std::uint8_t> data_cw(static_cast<std::size_t>(total_data), 0);
  for (int i = 0; i < total_data; ++i) {
    std::uint8_t b = 0;
    for (int k = 0; k < 8; ++k) {
      b = static_cast<std::uint8_t>((b << 1) | bits[static_cast<std::size_t>(i * 8 + k)]);
    }
    data_cw[static_cast<std::size_t>(i)] = b;
  }

  // Split into blocks & compute EC
  const int total_blocks = spec.g1_blocks + spec.g2_blocks;
  std::vector<std::vector<std::uint8_t>> dblocks(static_cast<std::size_t>(total_blocks));
  std::vector<std::vector<std::uint8_t>> eblocks(static_cast<std::size_t>(total_blocks));
  std::size_t off = 0;
  for (int b = 0; b < total_blocks; ++b) {
    const int dlen = (b < spec.g1_blocks) ? spec.g1_data : spec.g2_data;
    dblocks[static_cast<std::size_t>(b)].assign(data_cw.begin() + off,
                                              data_cw.begin() + off + dlen);
    off += static_cast<std::size_t>(dlen);
    eblocks[static_cast<std::size_t>(b)] =
        rs_remainder(dblocks[static_cast<std::size_t>(b)], spec.ec_per_block);
  }

  // Interleave
  std::vector<std::uint8_t> final_cw;
  const int max_d = std::max(spec.g1_data, spec.g2_data);
  for (int i = 0; i < max_d; ++i) {
    for (int b = 0; b < total_blocks; ++b) {
      if (i < static_cast<int>(dblocks[static_cast<std::size_t>(b)].size())) {
        final_cw.push_back(dblocks[static_cast<std::size_t>(b)][static_cast<std::size_t>(i)]);
      }
    }
  }
  for (int i = 0; i < spec.ec_per_block; ++i) {
    for (int b = 0; b < total_blocks; ++b) {
      final_cw.push_back(eblocks[static_cast<std::size_t>(b)][static_cast<std::size_t>(i)]);
    }
  }

  const int dim = version * 4 + 17;
  QrMatrix qr{dim, std::vector<std::uint8_t>(static_cast<std::size_t>(dim * dim), 0)};
  std::vector<bool> fn(static_cast<std::size_t>(dim * dim), false);
  auto set_fn = [&](int x, int y, bool dark) {
    if (x >= 0 && y >= 0 && x < dim && y < dim) {
      qr.mod[static_cast<std::size_t>(y * dim + x)] = dark ? 1 : 0;
      fn[static_cast<std::size_t>(y * dim + x)] = true;
    }
  };
  auto draw_finder = [&](int x0, int y0) {
    for (int dy = -1; dy <= 7; ++dy) {
      for (int dx = -1; dx <= 7; ++dx) {
        const int x = x0 + dx;
        const int y = y0 + dy;
        if (x < 0 || y < 0 || x >= dim || y >= dim) continue;
        bool dark = false;
        if (dx >= 0 && dx <= 6 && dy >= 0 && dy <= 6) {
          if (dx == 0 || dx == 6 || dy == 0 || dy == 6 ||
              (dx >= 2 && dx <= 4 && dy >= 2 && dy <= 4)) {
            dark = true;
          }
        }
        set_fn(x, y, dark);
      }
    }
  };
  draw_finder(0, 0);
  draw_finder(dim - 7, 0);
  draw_finder(0, dim - 7);

  for (int i = 8; i < dim - 8; ++i) {
    set_fn(i, 6, (i & 1) == 0);
    set_fn(6, i, (i & 1) == 0);
  }
  set_fn(8, dim - 8, true);  // Dark module

  // Reserve format info
  for (int i = 0; i < 9; ++i) {
    if (i != 6) {
      fn[static_cast<std::size_t>(8 * dim + i)] = true;
      fn[static_cast<std::size_t>(i * dim + 8)] = true;
    }
  }
  for (int i = dim - 8; i < dim; ++i) {
    fn[static_cast<std::size_t>(8 * dim + i)] = true;
    fn[static_cast<std::size_t>(i * dim + 8)] = true;
  }

  // Alignment patterns
  for (int cy : kAlign[version - 1]) {
    if (cy == 0) break;
    for (int cx : kAlign[version - 1]) {
      if (cx == 0) break;
      if ((cx == 6 && cy == 6) || (cx == 6 && cy == dim - 7) ||
          (cx == dim - 7 && cy == 6)) {
        continue;
      }
      for (int dy = -2; dy <= 2; ++dy) {
        for (int dx = -2; dx <= 2; ++dx) {
          const bool dark = (std::abs(dx) == 2 || std::abs(dy) == 2 || (dx == 0 && dy == 0));
          set_fn(cx + dx, cy + dy, dark);
        }
      }
    }
  }

  // Version info for V7+
  if (version >= 7) {
    int d = version << 12;
    for (int i = 17; i >= 12; --i) {
      if (d & (1 << i)) d ^= (0x1F25 << (i - 12));
    }
    const int ver_bits = (version << 12) | d;
    for (int i = 0; i < 18; ++i) {
      const bool dark = ((ver_bits >> i) & 1) != 0;
      const int x = i / 3;
      const int y = dim - 11 + (i % 3);
      set_fn(x, y, dark);
      set_fn(y, x, dark);
    }
  }

  // Format info
  const int ec_map[4] = {1, 0, 3, 2};
  const int data5 = (ec_map[ec_level] << 3) | (mask & 7);
  int fd = data5 << 10;
  for (int i = 14; i >= 10; --i) {
    if (fd & (1 << i)) fd ^= (0x537 << (i - 10));
  }
  const int fmt_bits = ((data5 << 10) | fd) ^ 0x5412;
  for (int i = 0; i <= 5; ++i) set_fn(8, i, ((fmt_bits >> i) & 1) != 0);
  set_fn(8, 7, ((fmt_bits >> 6) & 1) != 0);
  set_fn(8, 8, ((fmt_bits >> 7) & 1) != 0);
  set_fn(7, 8, ((fmt_bits >> 8) & 1) != 0);
  for (int i = 9; i < 15; ++i) set_fn(14 - i, 8, ((fmt_bits >> i) & 1) != 0);
  for (int i = 0; i < 8; ++i) set_fn(dim - 1 - i, 8, ((fmt_bits >> i) & 1) != 0);
  for (int i = 8; i < 15; ++i) set_fn(8, dim - 15 + i, ((fmt_bits >> i) & 1) != 0);

  // Place data bits + apply mask
  auto eval_mask = [&](int r, int c) -> bool {
    switch (mask) {
      case 0: return ((r + c) & 1) == 0;
      case 1: return (r & 1) == 0;
      case 2: return (c % 3) == 0;
      case 3: return ((r + c) % 3) == 0;
      case 4: return (((r >> 1) + (c / 3)) & 1) == 0;
      case 5: return (((r * c) & 1) + ((r * c) % 3)) == 0;
      case 6: return ((((r * c) & 1) + ((r * c) % 3)) & 1) == 0;
      case 7: return ((((r + c) & 1) + ((r * c) % 3)) & 1) == 0;
      default: return false;
    }
  };

  std::size_t bit_idx = 0;
  const std::size_t total_bits = final_cw.size() * 8;
  bool up = true;
  for (int right = dim - 1; right > 0; right -= 2) {
    if (right == 6) --right;
    for (int step = 0; step < dim; ++step) {
      const int row = up ? (dim - 1 - step) : step;
      for (int dc = 0; dc < 2; ++dc) {
        const int col = right - dc;
        if (fn[static_cast<std::size_t>(row * dim + col)]) continue;
        int bit = 0;
        if (bit_idx < total_bits) {
          bit = (final_cw[bit_idx >> 3] >> (7 - (bit_idx & 7))) & 1;
          ++bit_idx;
        }
        if (eval_mask(row, col)) bit ^= 1;
        qr.mod[static_cast<std::size_t>(row * dim + col)] = static_cast<std::uint8_t>(bit);
      }
    }
    up = !up;
  }
  return qr;
}

int pick_min_version(int payload_len, int ec_level) {
  for (int v = 1; v <= 10; ++v) {
    const BlockSpec& spec = kSpecs[v - 1][ec_level];
    const int data_bytes =
        spec.g1_blocks * spec.g1_data + spec.g2_blocks * spec.g2_data;
    const int overhead_bits = 4 + (v <= 9 ? 8 : 16);
    const int avail_bytes = (data_bytes * 8 - overhead_bits) / 8;
    if (payload_len <= avail_bytes) {
      return v;
    }
  }
  return 10;
}

// Render QR matrix into a grayscale frame with rotation (deg), scaling,
// padding, optional lighting gradient, and optional stride padding.
struct GrayImage {
  int width{0};
  int height{0};
  int stride{0};
  std::vector<std::uint8_t> data;
};

GrayImage render_qr_frame(const QrMatrix& qr, int frame_w, int frame_h,
                          int extra_stride, float mod_px, float angle_deg,
                          bool lighting_gradient, float perspective_skew) {
  GrayImage img;
  img.width = frame_w;
  img.height = frame_h;
  img.stride = frame_w + extra_stride;
  img.data.assign(static_cast<std::size_t>(img.stride * frame_h), 235);

  const double rad = static_cast<double>(angle_deg) * 3.14159265358979323846 / 180.0;
  const double cos_a = std::cos(rad);
  const double sin_a = std::sin(rad);
  const double cx_img = frame_w * 0.5;
  const double cy_img = frame_h * 0.5;
  const double half_qr = (qr.dim * mod_px) * 0.5;

  for (int y = 0; y < frame_h; ++y) {
    for (int x = 0; x < frame_w; ++x) {
      const double dx = x - cx_img;
      const double dy = y - cy_img;
      // Inverse transform with optional subtle perspective
      const double denom = 1.0 + perspective_skew * (dx / frame_w);
      const double rx = (dx * cos_a + dy * sin_a) / denom;
      const double ry = (-dx * sin_a + dy * cos_a) / denom;
      const double u = (rx + half_qr) / mod_px;
      const double v = (ry + half_qr) / mod_px;
      const int iu = static_cast<int>(std::floor(u));
      const int iv = static_cast<int>(std::floor(v));

      double shade = 1.0;
      if (lighting_gradient) {
        shade = 0.55 + 0.45 * (static_cast<double>(x) / frame_w);
      }

      std::uint8_t val = static_cast<std::uint8_t>(240.0 * shade);
      if (iu >= 0 && iu < qr.dim && iv >= 0 && iv < qr.dim) {
        const bool dark = qr.mod[static_cast<std::size_t>(iv * qr.dim + iu)] != 0;
        val = static_cast<std::uint8_t>((dark ? 22.0 : 240.0) * shade);
      }
      img.data[static_cast<std::size_t>(y * img.stride + x)] = val;
    }
  }
  return img;
}

}  // namespace

int main() {
  // 1. Test V1..V10 across all ECC levels L/M/Q/H and all masks 0..7
  for (int ver = 1; ver <= 10; ++ver) {
    for (int ec = 0; ec < 4; ++ec) {
      const BlockSpec& spec = kSpecs[ver - 1][ec];
      const int cap = (spec.g1_blocks * spec.g1_data + spec.g2_blocks * spec.g2_data) - 3;
      std::string payload =
          "deskmate://pair?v=2&ip=192.168.50.12&port=19820&fp=0123456789abcdef";
      if (static_cast<int>(payload.size()) > cap) {
        payload.resize(static_cast<std::size_t>(std::max(4, cap)));
      } else {
        while (static_cast<int>(payload.size()) < std::min(cap, ver * 14)) {
          payload.push_back(static_cast<char>('a' + (payload.size() % 26)));
        }
      }
      const int mask = (ver + ec) % 8;
      const QrMatrix qr = encode_qr_byte(payload, ver, ec, mask);
      const GrayImage frame = render_qr_frame(qr, 480, 480, 16, 5.0f, 0.0f, false, 0.0f);
      const std::string decoded = deskmate::android::qr::decode_qr_luma(
          frame.data.data(), frame.width, frame.height, frame.stride);
      if (decoded != payload) {
        std::fprintf(stderr, "FAIL V%d EC=%d mask=%d got='%s' expected='%s'\n",
                     ver, ec, mask, decoded.c_str(), payload.c_str());
        ++g_failures;
      }
    }
  }

  // 2. Real DeskMate v2 pairing URI with rotation 0 / 90 / 180 / 270 & tilts & scale
  const std::string dm_uri =
      "deskmate://pair?v=2&ip=192.168.31.88&port=19820&fp=c49b9e5d64a1b2c3"
      "&tok=9f8e7d6c5b4a39281716151413121110&name=Supremacy%27s%20MacBook%20Air";
  const int dm_ver = pick_min_version(static_cast<int>(dm_uri.size()), 1 /* M */);
  const QrMatrix dm_qr = encode_qr_byte(dm_uri, dm_ver, 1, 3);

  const float angles[] = {0.0f, 90.0f, 180.0f, 270.0f, 11.0f, -13.0f};
  for (float ang : angles) {
    const GrayImage frame = render_qr_frame(dm_qr, 640, 480, 32, 6.0f, ang, false, 0.0f);
    const std::string decoded = deskmate::android::qr::decode_qr_luma(
        frame.data.data(), frame.width, frame.height, frame.stride);
    if (decoded != dm_uri) {
      std::fprintf(stderr, "FAIL angle=%.1f got='%s'\n", ang, decoded.c_str());
      ++g_failures;
    }
  }

  // 3. High-resolution camera frame (1280x720 -> triggers downsampler) + uneven lighting + perspective skew
  {
    const GrayImage frame = render_qr_frame(dm_qr, 1280, 720, 64, 9.0f, 5.0f, true, 0.14f);
    const std::string decoded = deskmate::android::qr::decode_qr_luma(
        frame.data.data(), frame.width, frame.height, frame.stride);
    check(decoded == dm_uri, "1280x720 downsampled + gradient lighting + perspective");
  }

  // 4a. Small scale (3.2 px/module) + gradient lighting
  {
    const QrMatrix q_qr = encode_qr_byte(dm_uri, pick_min_version(static_cast<int>(dm_uri.size()), 2), 2 /* Q */, 5);
    const GrayImage frame = render_qr_frame(q_qr, 400, 400, 0, 3.2f, 0.0f, true, 0.0f);
    const std::string decoded = deskmate::android::qr::decode_qr_luma(
        frame.data.data(), frame.width, frame.height, frame.stride);
    check(decoded == dm_uri, "small scale 3.2px/module + gradient lighting");
  }

  // 4b. Reed-Solomon error correction under module corruption
  {
    const int q_ver = pick_min_version(static_cast<int>(dm_uri.size()), 2);
    QrMatrix noisy_qr = encode_qr_byte(dm_uri, q_ver, 2 /* Q */, 5);
    // Flip 8 data modules near the middle (well within Q-level RS correction capacity)
    for (int k = 0; k < 8; ++k) {
      const int idx = (noisy_qr.dim / 2) * noisy_qr.dim + (10 + k * 2);
      noisy_qr.mod[static_cast<std::size_t>(idx)] ^= 1;
    }
    const GrayImage frame = render_qr_frame(noisy_qr, 480, 480, 0, 5.0f, 0.0f, false, 0.0f);
    const std::string decoded = deskmate::android::qr::decode_qr_luma(
        frame.data.data(), frame.width, frame.height, frame.stride);
    check(decoded == dm_uri, "RS bit-error recovery");
  }

  // 5. Negative cases (must safely return empty without crashing)
  {
    std::vector<std::uint8_t> blank(640 * 480, 255);
    check(deskmate::android::qr::decode_qr_luma(blank.data(), 640, 480, 640).empty(),
          "blank frame returns empty");
    check(deskmate::android::qr::decode_qr_luma(nullptr, 640, 480, 640).empty(),
          "null pointer returns empty");
    check(deskmate::android::qr::decode_qr_luma(blank.data(), 16, 16, 16).empty(),
          "tiny frame returns empty");
    std::vector<std::uint8_t> noise(320 * 240);
    std::uint32_t rng = 0x12345678u;
    for (auto& b : noise) {
      rng = rng * 1664525u + 1013904223u;
      b = static_cast<std::uint8_t>(rng >> 24);
    }
    check(deskmate::android::qr::decode_qr_luma(noise.data(), 320, 240, 320).empty(),
          "random noise returns empty");
  }

  if (g_failures > 0) {
    std::fprintf(stderr, "qr_decoder_test FAILED with %d failure(s)\n", g_failures);
    return 1;
  }
  std::printf("qr_decoder_test PASS (V1-V10 all ECC/masks, rotations, 1280x720 downscale, RS error recovery)\n");
  return 0;
}
