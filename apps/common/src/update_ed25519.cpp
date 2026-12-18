#include "deskmate/platform/update_crypto.hpp"

#include <array>
#include <cstring>
#include <vector>

namespace deskmate::platform {
namespace {

// --- Portable TweetNaCl-style Ed25519 verification (no __int128) ---

using gf = std::int64_t[16];

constexpr gf kGfZero = {0};
constexpr gf kGfOne = {1};
constexpr gf kCurveD = {
    0x78a3, 0x1359, 0x4dca, 0x75eb, 0xd8ab, 0x4141, 0x0a4d, 0x0070,
    0xe898, 0x7779, 0x4079, 0x8cc7, 0xfe73, 0x2b6f, 0x6cee, 0x5203,
};
constexpr gf kCurveD2 = {
    0xf159, 0x26b2, 0x9b94, 0xebd6, 0xb156, 0x8283, 0x149a, 0x00e0,
    0xd130, 0xeef3, 0x80f2, 0x198e, 0xfce7, 0x56df, 0xd9dc, 0x2406,
};
constexpr gf kCurveX = {
    0xd51a, 0x8f25, 0x2d60, 0xc956, 0xa7b2, 0x9525, 0xc760, 0x692c,
    0xdc5c, 0xfdd6, 0xe231, 0xc0a4, 0x53fe, 0xcd6e, 0x36d3, 0x2169,
};
constexpr gf kCurveY = {
    0x6658, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666,
    0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666,
};
constexpr gf kSqrtM1 = {
    0xa0b0, 0x4a0e, 0x1b27, 0xc4ee, 0xe478, 0xad2f, 0x1806, 0x2f43,
    0xd7a7, 0x3dfb, 0x0099, 0x2b4d, 0xdf0b, 0x4fc1, 0x2480, 0x2b83,
};

void gf_set(gf o, const gf a) noexcept {
  for (int i = 0; i < 16; ++i) {
    o[i] = a[i];
  }
}

void gf_add(gf o, const gf a, const gf b) noexcept {
  for (int i = 0; i < 16; ++i) {
    o[i] = a[i] + b[i];
  }
}

void gf_sub(gf o, const gf a, const gf b) noexcept {
  for (int i = 0; i < 16; ++i) {
    o[i] = a[i] - b[i];
  }
}

void gf_carry(gf o) noexcept {
  for (int i = 0; i < 16; ++i) {
    o[i] += (1LL << 16);
    const std::int64_t c = o[i] >> 16;
    o[(i + 1) * (i < 15)] += c - 1 + 37 * (c - 1) * (i == 15);
    o[i] -= c << 16;
  }
}

void gf_sel(gf p, gf q, int b) noexcept {
  const std::int64_t c = ~(static_cast<std::int64_t>(b) - 1);
  for (int i = 0; i < 16; ++i) {
    const std::int64_t t = c & (p[i] ^ q[i]);
    p[i] ^= t;
    q[i] ^= t;
  }
}

void gf_mul(gf o, const gf a, const gf b) noexcept {
  std::int64_t t[31]{};
  for (int i = 0; i < 16; ++i) {
    for (int j = 0; j < 16; ++j) {
      t[i + j] += a[i] * b[j];
    }
  }
  for (int i = 0; i < 15; ++i) {
    t[i] += 38 * t[i + 16];
  }
  for (int i = 0; i < 16; ++i) {
    o[i] = t[i];
  }
  gf_carry(o);
  gf_carry(o);
}

void gf_sq(gf o, const gf a) noexcept { gf_mul(o, a, a); }

void gf_inv(gf o, const gf i_in) noexcept {
  gf c;
  gf_set(c, i_in);
  for (int a = 253; a >= 0; --a) {
    gf_sq(c, c);
    if (a != 2 && a != 4) {
      gf_mul(c, c, i_in);
    }
  }
  gf_set(o, c);
}

void gf_pow2523(gf o, const gf i_in) noexcept {
  gf c;
  gf_set(c, i_in);
  for (int a = 250; a >= 0; --a) {
    gf_sq(c, c);
    if (a != 1) {
      gf_mul(c, c, i_in);
    }
  }
  gf_set(o, c);
}

void gf_pack(std::uint8_t* o, const gf n) noexcept {
  gf m, t;
  gf_set(t, n);
  gf_carry(t);
  gf_carry(t);
  gf_carry(t);
  for (int j = 0; j < 2; ++j) {
    m[0] = t[0] - 0xffed;
    for (int i = 1; i < 15; ++i) {
      m[i] = t[i] - 0xffff - ((m[i - 1] >> 16) & 1);
      m[i - 1] &= 0xffff;
    }
    m[15] = t[15] - 0x7fff - ((m[14] >> 16) & 1);
    const int b = static_cast<int>((m[15] >> 16) & 1);
    m[14] &= 0xffff;
    gf_sel(t, m, 1 - b);
  }
  for (int i = 0; i < 16; ++i) {
    o[2 * i] = static_cast<std::uint8_t>(t[i] & 0xff);
    o[2 * i + 1] = static_cast<std::uint8_t>((t[i] >> 8) & 0xff);
  }
}

void gf_unpack(gf o, const std::uint8_t* n) noexcept {
  for (int i = 0; i < 16; ++i) {
    o[i] = static_cast<std::int64_t>(n[2 * i]) +
           (static_cast<std::int64_t>(n[2 * i + 1]) << 8);
  }
  o[15] &= 0x7fff;
}

int gf_neq(const gf a, const gf b) noexcept {
  std::uint8_t c[32]{};
  std::uint8_t d[32]{};
  gf_pack(c, a);
  gf_pack(d, b);
  std::uint8_t diff = 0;
  for (int i = 0; i < 32; ++i) {
    diff |= static_cast<std::uint8_t>(c[i] ^ d[i]);
  }
  return diff != 0 ? 1 : 0;
}

int gf_parity(const gf a) noexcept {
  std::uint8_t d[32]{};
  gf_pack(d, a);
  return d[0] & 1;
}

void point_add(gf p[4], const gf q[4]) noexcept {
  gf a, b, c, d, t, e, f, g, h;
  gf_sub(a, p[1], p[0]);
  gf_sub(t, q[1], q[0]);
  gf_mul(a, a, t);
  gf_add(b, p[0], p[1]);
  gf_add(t, q[0], q[1]);
  gf_mul(b, b, t);
  gf_mul(c, p[3], q[3]);
  gf_mul(c, c, kCurveD2);
  gf_mul(d, p[2], q[2]);
  gf_add(d, d, d);
  gf_sub(e, b, a);
  gf_sub(f, d, c);
  gf_add(g, d, c);
  gf_add(h, b, a);

  gf_mul(p[0], e, f);
  gf_mul(p[1], h, g);
  gf_mul(p[2], g, f);
  gf_mul(p[3], e, h);
}

void point_cswap(gf p[4], gf q[4], int b) noexcept {
  for (int i = 0; i < 4; ++i) {
    gf_sel(p[i], q[i], b);
  }
}

void point_pack(std::uint8_t* r, const gf p[4]) noexcept {
  gf tx, ty, zi;
  gf_inv(zi, p[2]);
  gf_mul(tx, p[0], zi);
  gf_mul(ty, p[1], zi);
  gf_pack(r, ty);
  r[31] ^= static_cast<std::uint8_t>(gf_parity(tx) << 7);
}

void point_scalarmult(gf p[4], const gf q[4], const std::uint8_t* s) noexcept {
  gf q_copy[4];
  for (int i = 0; i < 4; ++i) {
    gf_set(q_copy[i], q[i]);
  }
  gf_set(p[0], kGfZero);
  gf_set(p[1], kGfOne);
  gf_set(p[2], kGfOne);
  gf_set(p[3], kGfZero);
  for (int i = 255; i >= 0; --i) {
    const int b = (s[i / 8] >> (i & 7)) & 1;
    point_cswap(p, q_copy, b);
    point_add(q_copy, p);
    point_add(p, p);
    point_cswap(p, q_copy, b);
  }
}

void point_scalarbase(gf p[4], const std::uint8_t* s) noexcept {
  gf q[4];
  gf_set(q[0], kCurveX);
  gf_set(q[1], kCurveY);
  gf_set(q[2], kGfOne);
  gf_mul(q[3], kCurveX, kCurveY);
  point_scalarmult(p, q, s);
}

// RFC 8032 canonical y < 2^255 - 19 check on 32-byte little-endian point encoding.
bool encoded_y_is_canonical(const std::uint8_t* enc) noexcept {
  std::uint8_t y[32]{};
  std::memcpy(y, enc, 32);
  y[31] &= 0x7fu;
  // p = 2^255 - 19: in LE bytes, [0]=0xed, [1..30]=0xff, [31]=0x7f
  static constexpr std::array<std::uint8_t, 32> kPrimeLE = {
      0xed, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
      0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
      0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x7f,
  };
  for (int i = 31; i >= 0; --i) {
    if (y[i] < kPrimeLE[i]) {
      return true;
    }
    if (y[i] > kPrimeLE[i]) {
      return false;
    }
  }
  return false;  // equal to p
}

// Unpacks encoded point into r = -A (negated x) per TweetNaCl verification.
bool point_unpackneg(gf r[4], const std::uint8_t* p) noexcept {
  if (!encoded_y_is_canonical(p)) {
    return false;
  }
  gf t, chk, num, den, den2, den4, den6;
  gf_set(r[2], kGfOne);
  gf_unpack(r[1], p);
  gf_sq(num, r[1]);
  gf_mul(den, num, kCurveD);
  gf_sub(num, num, r[2]);
  gf_add(den, r[2], den);

  gf_sq(den2, den);
  gf_sq(den4, den2);
  gf_mul(den6, den4, den2);
  gf_mul(t, den6, den);
  gf_mul(t, t, num);

  gf_pow2523(t, t);
  gf_mul(t, t, num);
  gf_mul(t, t, den);
  gf_mul(t, t, den);
  gf_mul(r[0], t, den);

  gf_sq(chk, r[0]);
  gf_mul(chk, chk, den);
  if (gf_neq(chk, num) != 0) {
    gf_mul(r[0], r[0], kSqrtM1);
  }

  gf_sq(chk, r[0]);
  gf_mul(chk, chk, den);
  if (gf_neq(chk, num) != 0) {
    return false;
  }

  const int sign = p[31] >> 7;
  if (gf_neq(r[0], kGfZero) == 0 && sign == 1) {
    return false;
  }
  if (gf_parity(r[0]) == sign) {
    gf_sub(r[0], kGfZero, r[0]);
  }
  gf_mul(r[3], r[0], r[1]);
  return true;
}

bool scalar_is_canonical(const std::uint8_t* s) noexcept {
  // L = 2^252 + 27742317777372353535851937790883648493 in little-endian:
  static constexpr std::array<std::uint8_t, 32> kOrderLE = {
      0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58, 0xd6, 0x9c, 0xf7,
      0xa2, 0xde, 0xf9, 0xde, 0x14, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10,
  };
  for (int i = 31; i >= 0; --i) {
    if (s[i] < kOrderLE[i]) {
      return true;
    }
    if (s[i] > kOrderLE[i]) {
      return false;
    }
  }
  return false;  // equal to L
}

void reduce_mod_l(std::uint8_t* r, std::int64_t x[64]) noexcept {
  static constexpr std::uint8_t kL[32] = {
      0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58, 0xd6, 0x9c, 0xf7,
      0xa2, 0xde, 0xf9, 0xde, 0x14, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10,
  };
  for (int i = 63; i >= 32; --i) {
    std::int64_t carry = 0;
    const int j_end = i - 12;
    for (int j = i - 32; j < j_end; ++j) {
      x[j] += carry - 16 * x[i] * static_cast<std::int64_t>(kL[j - (i - 32)]);
      carry = (x[j] + 128) >> 8;
      x[j] -= carry * 256;
    }
    x[j_end] += carry;
    x[i] = 0;
  }
  std::int64_t carry = 0;
  for (int j = 0; j < 32; ++j) {
    x[j] += carry - (x[31] >> 4) * static_cast<std::int64_t>(kL[j]);
    carry = x[j] >> 8;
    x[j] &= 255;
  }
  for (int j = 0; j < 32; ++j) {
    x[j] -= carry * static_cast<std::int64_t>(kL[j]);
  }
  for (int i = 0; i < 32; ++i) {
    x[i + 1] += x[i] >> 8;
    r[i] = static_cast<std::uint8_t>(x[i] & 255);
  }
}

void mod_l(std::uint8_t* r, const std::uint8_t* h64) noexcept {
  std::int64_t x[64]{};
  for (int i = 0; i < 64; ++i) {
    x[i] = static_cast<std::int64_t>(h64[i]);
  }
  reduce_mod_l(r, x);
}

}  // namespace

bool ed25519_verify(std::span<const std::uint8_t, 32> pubkey,
                    std::span<const std::uint8_t> message,
                    std::span<const std::uint8_t, 64> signature) noexcept {
  if (!scalar_is_canonical(signature.data() + 32)) {
    return false;
  }
  if (!encoded_y_is_canonical(signature.data())) {
    return false;
  }

  gf p[4], q[4];
  if (!point_unpackneg(q, pubkey.data())) {
    return false;
  }

  std::vector<std::uint8_t> h_input;
  h_input.reserve(64 + message.size());
  h_input.insert(h_input.end(), signature.data(), signature.data() + 32);
  h_input.insert(h_input.end(), pubkey.data(), pubkey.data() + 32);
  h_input.insert(h_input.end(), message.begin(), message.end());
  const auto h_digest = sha512(h_input);

  std::uint8_t h_mod_l[32]{};
  mod_l(h_mod_l, h_digest.data());

  point_scalarmult(p, q, h_mod_l);
  point_scalarbase(q, signature.data() + 32);
  point_add(p, q);

  std::uint8_t r_check[32]{};
  point_pack(r_check, p);
  std::uint8_t diff = 0;
  for (int i = 0; i < 32; ++i) {
    diff |= static_cast<std::uint8_t>(r_check[i] ^ signature[i]);
  }
  return diff == 0;
}

}  // namespace deskmate::platform
