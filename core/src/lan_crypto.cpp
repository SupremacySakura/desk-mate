#include "deskmate/lan_crypto.hpp"

#include <algorithm>
#include <cstring>

#if defined(__aarch64__) || defined(__ARM_NEON)
#include <arm_neon.h>
#define DESKMATE_CHACHA_NEON 1
#elif defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#include <emmintrin.h>
#define DESKMATE_CHACHA_SSE2 1
#endif

namespace deskmate::lan {
namespace {

constexpr std::array<std::uint32_t, 64> kSha256K = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu,
    0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u, 0xd807aa98u, 0x12835b01u,
    0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u,
    0xc19bf174u, 0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
    0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau, 0x983e5152u,
    0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u,
    0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu,
    0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u,
    0xd6990624u, 0xf40e3585u, 0x106aa070u, 0x19a4c116u, 0x1e376c08u,
    0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu,
    0x682e6ff3u, 0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
    0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
};

constexpr std::array<std::uint64_t, 80> kSha512K = {
    0x428a2f98d728ae22ULL, 0x7137449123ef65cdULL, 0xb5c0fbcfec4d3b2fULL,
    0xe9b5dba58189dbbcULL, 0x3956c25bf348b538ULL, 0x59f111f1b605d019ULL,
    0x923f82a4af194f9bULL, 0xab1c5ed5da6d8118ULL, 0xd807aa98a3030242ULL,
    0x12835b0145706fbeULL, 0x243185be4ee4b28cULL, 0x550c7dc3d5ffb4e2ULL,
    0x72be5d74f27b896fULL, 0x80deb1fe3b1696b1ULL, 0x9bdc06a725c71235ULL,
    0xc19bf174cf692694ULL, 0xe49b69c19ef14ad2ULL, 0xefbe4786384f25e3ULL,
    0x0fc19dc68b8cd5b5ULL, 0x240ca1cc77ac9c65ULL, 0x2de92c6f592b0275ULL,
    0x4a7484aa6ea6e483ULL, 0x5cb0a9dcbd41fbd4ULL, 0x76f988da831153b5ULL,
    0x983e5152ee66dfabULL, 0xa831c66d2db43210ULL, 0xb00327c898fb213fULL,
    0xbf597fc7beef0ee4ULL, 0xc6e00bf33da88fc2ULL, 0xd5a79147930aa725ULL,
    0x06ca6351e003826fULL, 0x142929670a0e6e70ULL, 0x27b70a8546d22ffcULL,
    0x2e1b21385c26c926ULL, 0x4d2c6dfc5ac42aedULL, 0x53380d139d95b3dfULL,
    0x650a73548baf63deULL, 0x766a0abb3c77b2a8ULL, 0x81c2c92e47edaee6ULL,
    0x92722c851482353bULL, 0xa2bfe8a14cf10364ULL, 0xa81a664bbc423001ULL,
    0xc24b8b70d0f89791ULL, 0xc76c51a30654be30ULL, 0xd192e819d6ef5218ULL,
    0xd69906245565a910ULL, 0xf40e35855771202aULL, 0x106aa07032bbd1b8ULL,
    0x19a4c116b8d2d0c8ULL, 0x1e376c085141ab53ULL, 0x2748774cdf8eeb99ULL,
    0x34b0bcb5e19b48a8ULL, 0x391c0cb3c5c95a63ULL, 0x4ed8aa4ae3418acbULL,
    0x5b9cca4f7763e373ULL, 0x682e6ff3d6b2b8a3ULL, 0x748f82ee5defb2fcULL,
    0x78a5636f43172f60ULL, 0x84c87814a1f0ab72ULL, 0x8cc702081a6439ecULL,
    0x90befffa23631e28ULL, 0xa4506cebde82bde9ULL, 0xbef9a3f7b2c67915ULL,
    0xc67178f2e372532bULL, 0xca273eceea26619cULL, 0xd186b8c721c0c207ULL,
    0xeada7dd6cde0eb1eULL, 0xf57d4f7fee6ed178ULL, 0x06f067aa72176fbaULL,
    0x0a637dc5a2c898a6ULL, 0x113f9804bef90daeULL, 0x1b710b35131c471bULL,
    0x28db77f523047d84ULL, 0x32caab7b40c72493ULL, 0x3c9ebe0a15c9bebcULL,
    0x431d67c49c100d4cULL, 0x4cc5d4becb3e42b6ULL, 0x597f299cfc657e2aULL,
    0x5fcb6fab3ad6faecULL, 0x6c44198c4a475817ULL,
};

inline std::uint32_t rotl32(std::uint32_t x, std::uint32_t n) noexcept {
  return (x << n) | (x >> (32u - n));
}

inline std::uint32_t rotr32(std::uint32_t x, std::uint32_t n) noexcept {
  return (x >> n) | (x << (32u - n));
}

inline std::uint64_t rotr64(std::uint64_t x, std::uint64_t n) noexcept {
  return (x >> n) | (x << (64u - n));
}

inline std::uint32_t load_be32(const std::uint8_t* p) noexcept {
  return (static_cast<std::uint32_t>(p[0]) << 24) |
         (static_cast<std::uint32_t>(p[1]) << 16) |
         (static_cast<std::uint32_t>(p[2]) << 8) |
         static_cast<std::uint32_t>(p[3]);
}

inline std::uint64_t load_be64(const std::uint8_t* p) noexcept {
  return (static_cast<std::uint64_t>(p[0]) << 56) |
         (static_cast<std::uint64_t>(p[1]) << 48) |
         (static_cast<std::uint64_t>(p[2]) << 40) |
         (static_cast<std::uint64_t>(p[3]) << 32) |
         (static_cast<std::uint64_t>(p[4]) << 24) |
         (static_cast<std::uint64_t>(p[5]) << 16) |
         (static_cast<std::uint64_t>(p[6]) << 8) |
         static_cast<std::uint64_t>(p[7]);
}

inline std::uint32_t load_le32(const std::uint8_t* p) noexcept {
  return static_cast<std::uint32_t>(p[0]) |
         (static_cast<std::uint32_t>(p[1]) << 8) |
         (static_cast<std::uint32_t>(p[2]) << 16) |
         (static_cast<std::uint32_t>(p[3]) << 24);
}

inline void store_le32(std::uint8_t* p, std::uint32_t v) noexcept {
  p[0] = static_cast<std::uint8_t>(v & 0xffu);
  p[1] = static_cast<std::uint8_t>((v >> 8) & 0xffu);
  p[2] = static_cast<std::uint8_t>((v >> 16) & 0xffu);
  p[3] = static_cast<std::uint8_t>((v >> 24) & 0xffu);
}

inline void store_le64(std::uint8_t* p, std::uint64_t v) noexcept {
  for (int i = 0; i < 8; ++i) {
    p[i] = static_cast<std::uint8_t>((v >> (i * 8)) & 0xffu);
  }
}

// --- ChaCha20 (RFC 8439) ---

inline void chacha_quarter_round(std::uint32_t& a, std::uint32_t& b,
                                 std::uint32_t& c, std::uint32_t& d) noexcept {
  a += b;
  d ^= a;
  d = rotl32(d, 16);
  c += d;
  b ^= c;
  b = rotl32(b, 12);
  a += b;
  d ^= a;
  d = rotl32(d, 8);
  c += d;
  b ^= c;
  b = rotl32(b, 7);
}

void chacha20_block(const std::uint8_t key[32], const std::uint8_t nonce[12],
                    std::uint32_t counter, std::uint8_t out[64]) noexcept {
  std::uint32_t state[16] = {
      0x61707865u, 0x3320646eu, 0x79622d32u, 0x6b206574u,
      load_le32(key + 0),  load_le32(key + 4),  load_le32(key + 8),
      load_le32(key + 12), load_le32(key + 16), load_le32(key + 20),
      load_le32(key + 24), load_le32(key + 28), counter,
      load_le32(nonce + 0), load_le32(nonce + 4), load_le32(nonce + 8),
  };

  std::uint32_t working[16];
  std::memcpy(working, state, sizeof(state));

  for (int i = 0; i < 10; ++i) {
    chacha_quarter_round(working[0], working[4], working[8], working[12]);
    chacha_quarter_round(working[1], working[5], working[9], working[13]);
    chacha_quarter_round(working[2], working[6], working[10], working[14]);
    chacha_quarter_round(working[3], working[7], working[11], working[15]);

    chacha_quarter_round(working[0], working[5], working[10], working[15]);
    chacha_quarter_round(working[1], working[6], working[11], working[12]);
    chacha_quarter_round(working[2], working[7], working[8], working[13]);
    chacha_quarter_round(working[3], working[4], working[9], working[14]);
  }

  for (int i = 0; i < 16; ++i) {
    store_le32(out + i * 4, working[i] + state[i]);
  }
  secure_zero(state, sizeof(state));
  secure_zero(working, sizeof(working));
}

// --- Portable 26-bit limb Poly1305 (RFC 8439, no __int128) ---

class Poly1305 {
 public:
  explicit Poly1305(const std::uint8_t key[32]) noexcept {
    // Clamp r per RFC 8439 §2.5.
    r_[0] = (load_le32(key + 0)) & 0x03ffffffu;
    r_[1] = (load_le32(key + 3) >> 2) & 0x03ffff03u;
    r_[2] = (load_le32(key + 6) >> 4) & 0x03ffc0ffu;
    r_[3] = (load_le32(key + 9) >> 6) & 0x03f03fffu;
    r_[4] = (load_le32(key + 12) >> 8) & 0x000fffffu;

    pad_[0] = load_le32(key + 16);
    pad_[1] = load_le32(key + 20);
    pad_[2] = load_le32(key + 24);
    pad_[3] = load_le32(key + 28);
  }

  ~Poly1305() noexcept {
    secure_zero(r_, sizeof(r_));
    secure_zero(h_, sizeof(h_));
    secure_zero(pad_, sizeof(pad_));
    secure_zero(buf_, sizeof(buf_));
  }

  void update(std::span<const std::uint8_t> data) noexcept {
    const std::uint8_t* ptr = data.data();
    std::size_t rem = data.size();

    if (leftover_ > 0) {
      const std::size_t want = std::min<std::size_t>(16 - leftover_, rem);
      std::memcpy(buf_ + leftover_, ptr, want);
      leftover_ += want;
      ptr += want;
      rem -= want;
      if (leftover_ < 16) {
        return;
      }
      process_block(buf_, false);
      leftover_ = 0;
    }

    while (rem >= 16) {
      process_block(ptr, false);
      ptr += 16;
      rem -= 16;
    }

    if (rem > 0) {
      std::memcpy(buf_, ptr, rem);
      leftover_ = rem;
    }
  }

  void finalize(std::uint8_t mac[16]) noexcept {
    if (leftover_ > 0) {
      buf_[leftover_] = 1;
      for (std::size_t i = leftover_ + 1; i < 16; ++i) {
        buf_[i] = 0;
      }
      process_block(buf_, true);
      leftover_ = 0;
    }

    // Full carry chain.
    std::uint32_t h0 = h_[0];
    std::uint32_t h1 = h_[1];
    std::uint32_t h2 = h_[2];
    std::uint32_t h3 = h_[3];
    std::uint32_t h4 = h_[4];

    std::uint32_t c = h1 >> 26;
    h1 &= 0x03ffffffu;
    h2 += c;
    c = h2 >> 26;
    h2 &= 0x03ffffffu;
    h3 += c;
    c = h3 >> 26;
    h3 &= 0x03ffffffu;
    h4 += c;
    c = h4 >> 26;
    h4 &= 0x03ffffffu;
    h0 += c * 5u;
    c = h0 >> 26;
    h0 &= 0x03ffffffu;
    h1 += c;

    // Compute h + (-p) = h + 5 - 2^130.
    std::uint32_t g0 = h0 + 5u;
    c = g0 >> 26;
    g0 &= 0x03ffffffu;
    std::uint32_t g1 = h1 + c;
    c = g1 >> 26;
    g1 &= 0x03ffffffu;
    std::uint32_t g2 = h2 + c;
    c = g2 >> 26;
    g2 &= 0x03ffffffu;
    std::uint32_t g3 = h3 + c;
    c = g3 >> 26;
    g3 &= 0x03ffffffu;
    std::uint32_t g4 = h4 + c - (1u << 26);

    // Select h if h < p, or g if h >= p.
    std::uint32_t mask = (g4 >> 31) - 1u;
    g0 &= mask;
    g1 &= mask;
    g2 &= mask;
    g3 &= mask;
    g4 &= mask;
    mask = ~mask;
    h0 = (h0 & mask) | g0;
    h1 = (h1 & mask) | g1;
    h2 = (h2 & mask) | g2;
    h3 = (h3 & mask) | g3;
    h4 = (h4 & mask) | g4;

    // Convert 26-bit limbs to 32-bit words.
    h0 = (h0 | (h1 << 26)) & 0xffffffffu;
    h1 = ((h1 >> 6) | (h2 << 20)) & 0xffffffffu;
    h2 = ((h2 >> 12) | (h3 << 14)) & 0xffffffffu;
    h3 = ((h3 >> 18) | (h4 << 8)) & 0xffffffffu;

    // mac = (h + pad) mod 2^128.
    std::uint64_t f = static_cast<std::uint64_t>(h0) + pad_[0];
    h0 = static_cast<std::uint32_t>(f);
    f = static_cast<std::uint64_t>(h1) + pad_[1] + (f >> 32);
    h1 = static_cast<std::uint32_t>(f);
    f = static_cast<std::uint64_t>(h2) + pad_[2] + (f >> 32);
    h2 = static_cast<std::uint32_t>(f);
    f = static_cast<std::uint64_t>(h3) + pad_[3] + (f >> 32);
    h3 = static_cast<std::uint32_t>(f);

    store_le32(mac + 0, h0);
    store_le32(mac + 4, h1);
    store_le32(mac + 8, h2);
    store_le32(mac + 12, h3);
  }

 private:
  void process_block(const std::uint8_t block[16], bool is_final) noexcept {
    const std::uint32_t hibit = is_final ? 0u : (1u << 24);
    const std::uint32_t r0 = r_[0];
    const std::uint32_t r1 = r_[1];
    const std::uint32_t r2 = r_[2];
    const std::uint32_t r3 = r_[3];
    const std::uint32_t r4 = r_[4];

    const std::uint32_t s1 = r1 * 5u;
    const std::uint32_t s2 = r2 * 5u;
    const std::uint32_t s3 = r3 * 5u;
    const std::uint32_t s4 = r4 * 5u;

    std::uint32_t h0 = h_[0] + ((load_le32(block + 0)) & 0x03ffffffu);
    std::uint32_t h1 = h_[1] + ((load_le32(block + 3) >> 2) & 0x03ffffffu);
    std::uint32_t h2 = h_[2] + ((load_le32(block + 6) >> 4) & 0x03ffffffu);
    std::uint32_t h3 = h_[3] + ((load_le32(block + 9) >> 6) & 0x03ffffffu);
    std::uint32_t h4 = h_[4] + ((load_le32(block + 12) >> 8) | hibit);

    const std::uint64_t d0 =
        static_cast<std::uint64_t>(h0) * r0 +
        static_cast<std::uint64_t>(h1) * s4 +
        static_cast<std::uint64_t>(h2) * s3 +
        static_cast<std::uint64_t>(h3) * s2 +
        static_cast<std::uint64_t>(h4) * s1;
    std::uint64_t d1 =
        static_cast<std::uint64_t>(h0) * r1 +
        static_cast<std::uint64_t>(h1) * r0 +
        static_cast<std::uint64_t>(h2) * s4 +
        static_cast<std::uint64_t>(h3) * s3 +
        static_cast<std::uint64_t>(h4) * s2;
    std::uint64_t d2 =
        static_cast<std::uint64_t>(h0) * r2 +
        static_cast<std::uint64_t>(h1) * r1 +
        static_cast<std::uint64_t>(h2) * r0 +
        static_cast<std::uint64_t>(h3) * s4 +
        static_cast<std::uint64_t>(h4) * s3;
    std::uint64_t d3 =
        static_cast<std::uint64_t>(h0) * r3 +
        static_cast<std::uint64_t>(h1) * r2 +
        static_cast<std::uint64_t>(h2) * r1 +
        static_cast<std::uint64_t>(h3) * r0 +
        static_cast<std::uint64_t>(h4) * s4;
    std::uint64_t d4 =
        static_cast<std::uint64_t>(h0) * r4 +
        static_cast<std::uint64_t>(h1) * r3 +
        static_cast<std::uint64_t>(h2) * r2 +
        static_cast<std::uint64_t>(h3) * r1 +
        static_cast<std::uint64_t>(h4) * r0;

    std::uint32_t c = static_cast<std::uint32_t>(d0 >> 26);
    h0 = static_cast<std::uint32_t>(d0) & 0x03ffffffu;
    d1 += c;
    c = static_cast<std::uint32_t>(d1 >> 26);
    h1 = static_cast<std::uint32_t>(d1) & 0x03ffffffu;
    d2 += c;
    c = static_cast<std::uint32_t>(d2 >> 26);
    h2 = static_cast<std::uint32_t>(d2) & 0x03ffffffu;
    d3 += c;
    c = static_cast<std::uint32_t>(d3 >> 26);
    h3 = static_cast<std::uint32_t>(d3) & 0x03ffffffu;
    d4 += c;
    c = static_cast<std::uint32_t>(d4 >> 26);
    h4 = static_cast<std::uint32_t>(d4) & 0x03ffffffu;
    h0 += c * 5u;
    c = h0 >> 26;
    h0 &= 0x03ffffffu;
    h1 += c;

    h_[0] = h0;
    h_[1] = h1;
    h_[2] = h2;
    h_[3] = h3;
    h_[4] = h4;
  }

  std::uint32_t r_[5]{};
  std::uint32_t h_[5]{};
  std::uint32_t pad_[4]{};
  std::uint8_t buf_[16]{};
  std::size_t leftover_{0};
};

void compute_aead_tag(std::span<const std::uint8_t, kAeadKeySize> key,
                      std::span<const std::uint8_t, kAeadNonceSize> nonce,
                      std::span<const std::uint8_t> aad,
                      std::span<const std::uint8_t> ciphertext,
                      std::span<std::uint8_t, kAeadTagSize> tag) noexcept {
  std::uint8_t otk_block[64]{};
  chacha20_block(key.data(), nonce.data(), 0, otk_block);

  Poly1305 poly(otk_block);
  secure_zero(otk_block, sizeof(otk_block));

  static constexpr std::uint8_t kZeros[16]{};
  if (!aad.empty()) {
    poly.update(aad);
    const std::size_t rem = aad.size() & 15u;
    if (rem != 0) {
      poly.update(std::span<const std::uint8_t>(kZeros, 16u - rem));
    }
  }
  if (!ciphertext.empty()) {
    poly.update(ciphertext);
    const std::size_t rem = ciphertext.size() & 15u;
    if (rem != 0) {
      poly.update(std::span<const std::uint8_t>(kZeros, 16u - rem));
    }
  }

  std::uint8_t lengths[16]{};
  store_le64(lengths + 0, static_cast<std::uint64_t>(aad.size()));
  store_le64(lengths + 8, static_cast<std::uint64_t>(ciphertext.size()));
  poly.update(lengths);
  poly.finalize(tag.data());
}

// --- Portable Curve25519 / Ed25519 field arithmetic (int64_t[16], no __int128) ---

using gf = std::int64_t[16];

constexpr gf kGfZero = {0};
constexpr gf kGfOne = {1};
constexpr gf kGf121665 = {0xdb41, 1};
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

bool encoded_y_is_canonical(const std::uint8_t* enc) noexcept {
  std::uint8_t y[32]{};
  std::memcpy(y, enc, 32);
  y[31] &= 0x7fu;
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
  return false;
}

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
  return false;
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

int hex_nibble(char ch) noexcept {
  if (ch >= '0' && ch <= '9') {
    return ch - '0';
  }
  if (ch >= 'a' && ch <= 'f') {
    return ch - 'a' + 10;
  }
  if (ch >= 'A' && ch <= 'F') {
    return ch - 'A' + 10;
  }
  return -1;
}

}  // namespace

void secure_zero(void* ptr, std::size_t len) noexcept {
  if (ptr == nullptr || len == 0) {
    return;
  }
  volatile auto* p = static_cast<volatile std::uint8_t*>(ptr);
  for (std::size_t i = 0; i < len; ++i) {
    p[i] = 0;
  }
}

bool constant_time_equal(std::span<const std::uint8_t> a,
                         std::span<const std::uint8_t> b) noexcept {
  if (a.size() != b.size()) {
    return false;
  }
  std::uint8_t diff = 0;
  for (std::size_t i = 0; i < a.size(); ++i) {
    diff |= static_cast<std::uint8_t>(a[i] ^ b[i]);
  }
  return diff == 0;
}

// --- SHA-256 ---

Sha256::Sha256() noexcept
    : state_{0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
             0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u} {}

Sha256::~Sha256() noexcept {
  secure_zero(state_.data(), sizeof(state_));
  secure_zero(buffer_.data(), sizeof(buffer_));
}

void Sha256::process_block(const std::uint8_t* block) noexcept {
  std::uint32_t w[64]{};
  for (int i = 0; i < 16; ++i) {
    w[i] = load_be32(block + i * 4);
  }
  for (int i = 16; i < 64; ++i) {
    const std::uint32_t s0 =
        rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
    const std::uint32_t s1 =
        rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
    w[i] = w[i - 16] + s0 + w[i - 7] + s1;
  }

  std::uint32_t a = state_[0];
  std::uint32_t b = state_[1];
  std::uint32_t c = state_[2];
  std::uint32_t d = state_[3];
  std::uint32_t e = state_[4];
  std::uint32_t f = state_[5];
  std::uint32_t g = state_[6];
  std::uint32_t h = state_[7];

  for (int i = 0; i < 64; ++i) {
    const std::uint32_t S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
    const std::uint32_t ch = (e & f) ^ ((~e) & g);
    const std::uint32_t temp1 = h + S1 + ch + kSha256K[i] + w[i];
    const std::uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
    const std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
    const std::uint32_t temp2 = S0 + maj;

    h = g;
    g = f;
    f = e;
    e = d + temp1;
    d = c;
    c = b;
    b = a;
    a = temp1 + temp2;
  }

  state_[0] += a;
  state_[1] += b;
  state_[2] += c;
  state_[3] += d;
  state_[4] += e;
  state_[5] += f;
  state_[6] += g;
  state_[7] += h;
}

void Sha256::update(std::span<const std::uint8_t> data) noexcept {
  if (data.empty()) {
    return;
  }
  const std::uint8_t* ptr = data.data();
  std::size_t rem = data.size();
  total_bytes_ += static_cast<std::uint64_t>(rem);

  if (buffer_used_ > 0) {
    const std::size_t take = std::min<std::size_t>(rem, 64 - buffer_used_);
    std::memcpy(buffer_.data() + buffer_used_, ptr, take);
    buffer_used_ += take;
    ptr += take;
    rem -= take;
    if (buffer_used_ == 64) {
      process_block(buffer_.data());
      buffer_used_ = 0;
    }
  }
  while (rem >= 64) {
    process_block(ptr);
    ptr += 64;
    rem -= 64;
  }
  if (rem > 0) {
    std::memcpy(buffer_.data(), ptr, rem);
    buffer_used_ = rem;
  }
}

std::array<std::uint8_t, kSha256DigestSize> Sha256::finalize() noexcept {
  const std::uint64_t bit_len = total_bytes_ * 8ULL;
  buffer_[buffer_used_++] = 0x80u;
  if (buffer_used_ > 56) {
    std::memset(buffer_.data() + buffer_used_, 0, 64 - buffer_used_);
    process_block(buffer_.data());
    buffer_used_ = 0;
  }
  std::memset(buffer_.data() + buffer_used_, 0, 56 - buffer_used_);
  for (int i = 0; i < 8; ++i) {
    buffer_[56 + i] =
        static_cast<std::uint8_t>((bit_len >> (56 - i * 8)) & 0xffu);
  }
  process_block(buffer_.data());

  std::array<std::uint8_t, kSha256DigestSize> digest{};
  for (int i = 0; i < 8; ++i) {
    digest[i * 4 + 0] = static_cast<std::uint8_t>((state_[i] >> 24) & 0xffu);
    digest[i * 4 + 1] = static_cast<std::uint8_t>((state_[i] >> 16) & 0xffu);
    digest[i * 4 + 2] = static_cast<std::uint8_t>((state_[i] >> 8) & 0xffu);
    digest[i * 4 + 3] = static_cast<std::uint8_t>(state_[i] & 0xffu);
  }
  return digest;
}

// --- SHA-512 ---

Sha512::Sha512() noexcept
    : state_{0x6a09e667f3bcc908ULL, 0xbb67ae8584caa73bULL,
             0x3c6ef372fe94f82bULL, 0xa54ff53a5f1d36f1ULL,
             0x510e527fade682d1ULL, 0x9b05688c2b3e6c1fULL,
             0x1f83d9abfb41bd6bULL, 0x5be0cd19137e2179ULL} {}

Sha512::~Sha512() noexcept {
  secure_zero(state_.data(), sizeof(state_));
  secure_zero(buffer_.data(), sizeof(buffer_));
}

void Sha512::process_block(const std::uint8_t* block) noexcept {
  std::uint64_t w[80]{};
  for (int i = 0; i < 16; ++i) {
    w[i] = load_be64(block + i * 8);
  }
  for (int i = 16; i < 80; ++i) {
    const std::uint64_t s0 =
        rotr64(w[i - 15], 1) ^ rotr64(w[i - 15], 8) ^ (w[i - 15] >> 7);
    const std::uint64_t s1 =
        rotr64(w[i - 2], 19) ^ rotr64(w[i - 2], 61) ^ (w[i - 2] >> 6);
    w[i] = w[i - 16] + s0 + w[i - 7] + s1;
  }

  std::uint64_t a = state_[0];
  std::uint64_t b = state_[1];
  std::uint64_t c = state_[2];
  std::uint64_t d = state_[3];
  std::uint64_t e = state_[4];
  std::uint64_t f = state_[5];
  std::uint64_t g = state_[6];
  std::uint64_t h = state_[7];

  for (int i = 0; i < 80; ++i) {
    const std::uint64_t S1 = rotr64(e, 14) ^ rotr64(e, 18) ^ rotr64(e, 41);
    const std::uint64_t ch = (e & f) ^ ((~e) & g);
    const std::uint64_t temp1 = h + S1 + ch + kSha512K[i] + w[i];
    const std::uint64_t S0 = rotr64(a, 28) ^ rotr64(a, 34) ^ rotr64(a, 39);
    const std::uint64_t maj = (a & b) ^ (a & c) ^ (b & c);
    const std::uint64_t temp2 = S0 + maj;

    h = g;
    g = f;
    f = e;
    e = d + temp1;
    d = c;
    c = b;
    b = a;
    a = temp1 + temp2;
  }

  state_[0] += a;
  state_[1] += b;
  state_[2] += c;
  state_[3] += d;
  state_[4] += e;
  state_[5] += f;
  state_[6] += g;
  state_[7] += h;
  secure_zero(w, sizeof(w));
}

void Sha512::update(std::span<const std::uint8_t> data) noexcept {
  if (data.empty()) {
    return;
  }
  const std::uint8_t* ptr = data.data();
  std::size_t rem = data.size();
  const std::uint64_t prev_lo = total_bytes_lo_;
  total_bytes_lo_ += static_cast<std::uint64_t>(rem);
  if (total_bytes_lo_ < prev_lo) {
    ++total_bytes_hi_;
  }

  if (buffer_used_ > 0) {
    const std::size_t take = std::min<std::size_t>(rem, 128 - buffer_used_);
    std::memcpy(buffer_.data() + buffer_used_, ptr, take);
    buffer_used_ += take;
    ptr += take;
    rem -= take;
    if (buffer_used_ == 128) {
      process_block(buffer_.data());
      buffer_used_ = 0;
    }
  }
  while (rem >= 128) {
    process_block(ptr);
    ptr += 128;
    rem -= 128;
  }
  if (rem > 0) {
    std::memcpy(buffer_.data(), ptr, rem);
    buffer_used_ = rem;
  }
}

std::array<std::uint8_t, kSha512DigestSize> Sha512::finalize() noexcept {
  const std::uint64_t bit_hi = (total_bytes_hi_ << 3) | (total_bytes_lo_ >> 61);
  const std::uint64_t bit_lo = total_bytes_lo_ << 3;

  buffer_[buffer_used_++] = 0x80u;
  if (buffer_used_ > 112) {
    std::memset(buffer_.data() + buffer_used_, 0, 128 - buffer_used_);
    process_block(buffer_.data());
    buffer_used_ = 0;
  }
  std::memset(buffer_.data() + buffer_used_, 0, 112 - buffer_used_);
  for (int i = 0; i < 8; ++i) {
    buffer_[112 + i] =
        static_cast<std::uint8_t>((bit_hi >> (56 - i * 8)) & 0xffu);
    buffer_[120 + i] =
        static_cast<std::uint8_t>((bit_lo >> (56 - i * 8)) & 0xffu);
  }
  process_block(buffer_.data());

  std::array<std::uint8_t, kSha512DigestSize> digest{};
  for (int i = 0; i < 8; ++i) {
    for (int j = 0; j < 8; ++j) {
      digest[i * 8 + j] =
          static_cast<std::uint8_t>((state_[i] >> (56 - j * 8)) & 0xffu);
    }
  }
  return digest;
}

std::array<std::uint8_t, kSha256DigestSize> sha256(
    std::span<const std::uint8_t> data) noexcept {
  Sha256 h;
  h.update(data);
  return h.finalize();
}

std::array<std::uint8_t, kSha512DigestSize> sha512(
    std::span<const std::uint8_t> data) noexcept {
  Sha512 h;
  h.update(data);
  return h.finalize();
}

// --- HMAC-SHA256 ---

std::array<std::uint8_t, kSha256DigestSize> hmac_sha256(
    std::span<const std::uint8_t> key,
    std::span<const std::uint8_t> data) noexcept {
  std::array<std::uint8_t, 64> key_block{};
  if (key.size() > 64) {
    const auto hashed = sha256(key);
    std::memcpy(key_block.data(), hashed.data(), hashed.size());
  } else if (!key.empty()) {
    std::memcpy(key_block.data(), key.data(), key.size());
  }

  std::array<std::uint8_t, 64> ipad{};
  std::array<std::uint8_t, 64> opad{};
  for (std::size_t i = 0; i < 64; ++i) {
    ipad[i] = static_cast<std::uint8_t>(key_block[i] ^ 0x36u);
    opad[i] = static_cast<std::uint8_t>(key_block[i] ^ 0x5cu);
  }

  Sha256 inner;
  inner.update(ipad);
  inner.update(data);
  auto inner_hash = inner.finalize();

  Sha256 outer;
  outer.update(opad);
  outer.update(inner_hash);
  const auto mac = outer.finalize();

  secure_zero(key_block.data(), key_block.size());
  secure_zero(ipad.data(), ipad.size());
  secure_zero(opad.data(), opad.size());
  secure_zero(inner_hash.data(), inner_hash.size());
  return mac;
}

// --- HKDF-SHA256 (RFC 5869) ---

std::array<std::uint8_t, kSha256DigestSize> hkdf_sha256_extract(
    std::span<const std::uint8_t> salt,
    std::span<const std::uint8_t> ikm) noexcept {
  static constexpr std::array<std::uint8_t, kSha256DigestSize> kZeroSalt{};
  const auto effective_salt =
      salt.empty() ? std::span<const std::uint8_t>(kZeroSalt) : salt;
  return hmac_sha256(effective_salt, ikm);
}

bool hkdf_sha256_expand(std::span<const std::uint8_t, kSha256DigestSize> prk,
                        std::span<const std::uint8_t> info,
                        std::span<std::uint8_t> okm) noexcept {
  if (okm.size() > 255u * kSha256DigestSize) {
    return false;
  }
  if (okm.empty()) {
    return true;
  }

  std::array<std::uint8_t, kSha256DigestSize> t{};
  std::size_t t_len = 0;
  std::size_t offset = 0;
  std::uint8_t counter = 1;

  std::vector<std::uint8_t> msg;
  msg.reserve(kSha256DigestSize + info.size() + 1);

  while (offset < okm.size()) {
    msg.clear();
    if (t_len > 0) {
      msg.insert(msg.end(), t.data(), t.data() + t_len);
    }
    msg.insert(msg.end(), info.begin(), info.end());
    msg.push_back(counter);
    t = hmac_sha256(prk, msg);
    t_len = kSha256DigestSize;

    const std::size_t take =
        std::min<std::size_t>(kSha256DigestSize, okm.size() - offset);
    std::memcpy(okm.data() + offset, t.data(), take);
    offset += take;
    ++counter;
  }

  secure_zero(t.data(), t.size());
  if (!msg.empty()) {
    secure_zero(msg.data(), msg.size());
  }
  return true;
}

bool hkdf_sha256(std::span<const std::uint8_t> salt,
                 std::span<const std::uint8_t> ikm,
                 std::span<const std::uint8_t> info,
                 std::span<std::uint8_t> okm) noexcept {
  auto prk = hkdf_sha256_extract(salt, ikm);
  const bool ok = hkdf_sha256_expand(prk, info, okm);
  secure_zero(prk.data(), prk.size());
  return ok;
}

// --- PBKDF2-HMAC-SHA256 ---

bool pbkdf2_hmac_sha256(std::span<const std::uint8_t> password,
                        std::span<const std::uint8_t> salt,
                        std::uint32_t iterations,
                        std::span<std::uint8_t> derived_key) noexcept {
  if (iterations == 0 || derived_key.empty()) {
    return false;
  }

  std::vector<std::uint8_t> salt_block(salt.size() + 4);
  if (!salt.empty()) {
    std::memcpy(salt_block.data(), salt.data(), salt.size());
  }

  std::size_t offset = 0;
  std::uint32_t block_index = 1;
  while (offset < derived_key.size()) {
    salt_block[salt.size() + 0] =
        static_cast<std::uint8_t>((block_index >> 24) & 0xffu);
    salt_block[salt.size() + 1] =
        static_cast<std::uint8_t>((block_index >> 16) & 0xffu);
    salt_block[salt.size() + 2] =
        static_cast<std::uint8_t>((block_index >> 8) & 0xffu);
    salt_block[salt.size() + 3] = static_cast<std::uint8_t>(block_index & 0xffu);

    auto u = hmac_sha256(password, salt_block);
    auto acc = u;
    for (std::uint32_t iter = 1; iter < iterations; ++iter) {
      u = hmac_sha256(password, u);
      for (std::size_t j = 0; j < kSha256DigestSize; ++j) {
        acc[j] ^= u[j];
      }
    }

    const std::size_t take =
        std::min<std::size_t>(kSha256DigestSize, derived_key.size() - offset);
    std::memcpy(derived_key.data() + offset, acc.data(), take);
    offset += take;
    ++block_index;

    secure_zero(u.data(), u.size());
    secure_zero(acc.data(), acc.size());
  }

  secure_zero(salt_block.data(), salt_block.size());
  return true;
}

// --- ChaCha20-Poly1305 AEAD ---

#if defined(DESKMATE_CHACHA_NEON)
inline uint32x4_t chacha_rotl_neon(uint32x4_t x, int n) noexcept {
  if (n == 16) {
    return vreinterpretq_u32_u16(vrev32q_u16(vreinterpretq_u16_u32(x)));
  }
  switch (n) {
    case 12:
      return vorrq_u32(vshlq_n_u32(x, 12), vshrq_n_u32(x, 20));
    case 8:
      return vorrq_u32(vshlq_n_u32(x, 8), vshrq_n_u32(x, 24));
    default:
      return vorrq_u32(vshlq_n_u32(x, 7), vshrq_n_u32(x, 25));
  }
}

inline void chacha_qr_neon(uint32x4_t& a, uint32x4_t& b, uint32x4_t& c,
                           uint32x4_t& d) noexcept {
  a = vaddq_u32(a, b);
  d = veorq_u32(d, a);
  d = chacha_rotl_neon(d, 16);
  c = vaddq_u32(c, d);
  b = veorq_u32(b, c);
  b = chacha_rotl_neon(b, 12);
  a = vaddq_u32(a, b);
  d = veorq_u32(d, a);
  d = chacha_rotl_neon(d, 8);
  c = vaddq_u32(c, d);
  b = veorq_u32(b, c);
  b = chacha_rotl_neon(b, 7);
}

inline void chacha_xor_transpose4_neon(uint32x4_t w0, uint32x4_t w1,
                                       uint32x4_t w2, uint32x4_t w3,
                                       const std::uint8_t* in,
                                       std::uint8_t* out,
                                       std::size_t col_offset) noexcept {
  const uint32x4x2_t t01 = vtrnq_u32(w0, w1);
  const uint32x4x2_t t23 = vtrnq_u32(w2, w3);
  const uint32x4_t r0 =
      vcombine_u32(vget_low_u32(t01.val[0]), vget_low_u32(t23.val[0]));
  const uint32x4_t r1 =
      vcombine_u32(vget_low_u32(t01.val[1]), vget_low_u32(t23.val[1]));
  const uint32x4_t r2 =
      vcombine_u32(vget_high_u32(t01.val[0]), vget_high_u32(t23.val[0]));
  const uint32x4_t r3 =
      vcombine_u32(vget_high_u32(t01.val[1]), vget_high_u32(t23.val[1]));

  const uint8x16_t k0 = vreinterpretq_u8_u32(r0);
  const uint8x16_t k1 = vreinterpretq_u8_u32(r1);
  const uint8x16_t k2 = vreinterpretq_u8_u32(r2);
  const uint8x16_t k3 = vreinterpretq_u8_u32(r3);

  vst1q_u8(out + 0 * 64 + col_offset,
           veorq_u8(vld1q_u8(in + 0 * 64 + col_offset), k0));
  vst1q_u8(out + 1 * 64 + col_offset,
           veorq_u8(vld1q_u8(in + 1 * 64 + col_offset), k1));
  vst1q_u8(out + 2 * 64 + col_offset,
           veorq_u8(vld1q_u8(in + 2 * 64 + col_offset), k2));
  vst1q_u8(out + 3 * 64 + col_offset,
           veorq_u8(vld1q_u8(in + 3 * 64 + col_offset), k3));
}

void chacha20_xor_4blocks_neon(const std::uint8_t key[32],
                               const std::uint8_t nonce[12],
                               std::uint32_t counter,
                               const std::uint8_t* input,
                               std::uint8_t* output) noexcept {
  const std::uint32_t init_ctr[4] = {
      counter,
      static_cast<std::uint32_t>(counter + 1u),
      static_cast<std::uint32_t>(counter + 2u),
      static_cast<std::uint32_t>(counter + 3u),
  };
  uint32x4_t s[16] = {
      vdupq_n_u32(0x61707865u),         vdupq_n_u32(0x3320646eu),
      vdupq_n_u32(0x79622d32u),         vdupq_n_u32(0x6b206574u),
      vdupq_n_u32(load_le32(key + 0)),  vdupq_n_u32(load_le32(key + 4)),
      vdupq_n_u32(load_le32(key + 8)),  vdupq_n_u32(load_le32(key + 12)),
      vdupq_n_u32(load_le32(key + 16)), vdupq_n_u32(load_le32(key + 20)),
      vdupq_n_u32(load_le32(key + 24)), vdupq_n_u32(load_le32(key + 28)),
      vld1q_u32(init_ctr),              vdupq_n_u32(load_le32(nonce + 0)),
      vdupq_n_u32(load_le32(nonce + 4)), vdupq_n_u32(load_le32(nonce + 8)),
  };

  uint32x4_t w[16];
  for (int i = 0; i < 16; ++i) {
    w[i] = s[i];
  }
  for (int i = 0; i < 10; ++i) {
    chacha_qr_neon(w[0], w[4], w[8], w[12]);
    chacha_qr_neon(w[1], w[5], w[9], w[13]);
    chacha_qr_neon(w[2], w[6], w[10], w[14]);
    chacha_qr_neon(w[3], w[7], w[11], w[15]);

    chacha_qr_neon(w[0], w[5], w[10], w[15]);
    chacha_qr_neon(w[1], w[6], w[11], w[12]);
    chacha_qr_neon(w[2], w[7], w[8], w[13]);
    chacha_qr_neon(w[3], w[4], w[9], w[14]);
  }
  for (int i = 0; i < 16; ++i) {
    w[i] = vaddq_u32(w[i], s[i]);
  }
  chacha_xor_transpose4_neon(w[0], w[1], w[2], w[3], input, output, 0);
  chacha_xor_transpose4_neon(w[4], w[5], w[6], w[7], input, output, 16);
  chacha_xor_transpose4_neon(w[8], w[9], w[10], w[11], input, output, 32);
  chacha_xor_transpose4_neon(w[12], w[13], w[14], w[15], input, output, 48);
  secure_zero(s, sizeof(s));
  secure_zero(w, sizeof(w));
}
#elif defined(DESKMATE_CHACHA_SSE2)
inline __m128i chacha_rotl_sse2(__m128i x, int n) noexcept {
  switch (n) {
    case 16:
      return _mm_or_si128(_mm_slli_epi32(x, 16), _mm_srli_epi32(x, 16));
    case 12:
      return _mm_or_si128(_mm_slli_epi32(x, 12), _mm_srli_epi32(x, 20));
    case 8:
      return _mm_or_si128(_mm_slli_epi32(x, 8), _mm_srli_epi32(x, 24));
    default:
      return _mm_or_si128(_mm_slli_epi32(x, 7), _mm_srli_epi32(x, 25));
  }
}

inline void chacha_qr_sse2(__m128i& a, __m128i& b, __m128i& c,
                           __m128i& d) noexcept {
  a = _mm_add_epi32(a, b);
  d = _mm_xor_si128(d, a);
  d = chacha_rotl_sse2(d, 16);
  c = _mm_add_epi32(c, d);
  b = _mm_xor_si128(b, c);
  b = chacha_rotl_sse2(b, 12);
  a = _mm_add_epi32(a, b);
  d = _mm_xor_si128(d, a);
  d = chacha_rotl_sse2(d, 8);
  c = _mm_add_epi32(c, d);
  b = _mm_xor_si128(b, c);
  b = chacha_rotl_sse2(b, 7);
}

inline void chacha_xor_transpose4_sse2(__m128i w0, __m128i w1, __m128i w2,
                                       __m128i w3, const std::uint8_t* in,
                                       std::uint8_t* out,
                                       std::size_t col_offset) noexcept {
  const __m128i t0 = _mm_unpacklo_epi32(w0, w1);
  const __m128i t1 = _mm_unpackhi_epi32(w0, w1);
  const __m128i t2 = _mm_unpacklo_epi32(w2, w3);
  const __m128i t3 = _mm_unpackhi_epi32(w2, w3);
  const __m128i k0 = _mm_unpacklo_epi64(t0, t2);
  const __m128i k1 = _mm_unpackhi_epi64(t0, t2);
  const __m128i k2 = _mm_unpacklo_epi64(t1, t3);
  const __m128i k3 = _mm_unpackhi_epi64(t1, t3);

  const auto xor_store = [&](std::size_t block_idx, __m128i ks) noexcept {
    const std::size_t off = block_idx * 64 + col_offset;
    const __m128i src =
        _mm_loadu_si128(reinterpret_cast<const __m128i*>(in + off));
    _mm_storeu_si128(reinterpret_cast<__m128i*>(out + off),
                     _mm_xor_si128(src, ks));
  };
  xor_store(0, k0);
  xor_store(1, k1);
  xor_store(2, k2);
  xor_store(3, k3);
}

void chacha20_xor_4blocks_sse2(const std::uint8_t key[32],
                               const std::uint8_t nonce[12],
                               std::uint32_t counter,
                               const std::uint8_t* input,
                               std::uint8_t* output) noexcept {
  const __m128i ctr = _mm_setr_epi32(
      static_cast<int>(counter),
      static_cast<int>(static_cast<std::uint32_t>(counter + 1u)),
      static_cast<int>(static_cast<std::uint32_t>(counter + 2u)),
      static_cast<int>(static_cast<std::uint32_t>(counter + 3u)));
  __m128i s[16] = {
      _mm_set1_epi32(static_cast<int>(0x61707865u)),
      _mm_set1_epi32(static_cast<int>(0x3320646eu)),
      _mm_set1_epi32(static_cast<int>(0x79622d32u)),
      _mm_set1_epi32(static_cast<int>(0x6b206574u)),
      _mm_set1_epi32(static_cast<int>(load_le32(key + 0))),
      _mm_set1_epi32(static_cast<int>(load_le32(key + 4))),
      _mm_set1_epi32(static_cast<int>(load_le32(key + 8))),
      _mm_set1_epi32(static_cast<int>(load_le32(key + 12))),
      _mm_set1_epi32(static_cast<int>(load_le32(key + 16))),
      _mm_set1_epi32(static_cast<int>(load_le32(key + 20))),
      _mm_set1_epi32(static_cast<int>(load_le32(key + 24))),
      _mm_set1_epi32(static_cast<int>(load_le32(key + 28))),
      ctr,
      _mm_set1_epi32(static_cast<int>(load_le32(nonce + 0))),
      _mm_set1_epi32(static_cast<int>(load_le32(nonce + 4))),
      _mm_set1_epi32(static_cast<int>(load_le32(nonce + 8))),
  };

  __m128i w[16];
  for (int i = 0; i < 16; ++i) {
    w[i] = s[i];
  }
  for (int i = 0; i < 10; ++i) {
    chacha_qr_sse2(w[0], w[4], w[8], w[12]);
    chacha_qr_sse2(w[1], w[5], w[9], w[13]);
    chacha_qr_sse2(w[2], w[6], w[10], w[14]);
    chacha_qr_sse2(w[3], w[7], w[11], w[15]);

    chacha_qr_sse2(w[0], w[5], w[10], w[15]);
    chacha_qr_sse2(w[1], w[6], w[11], w[12]);
    chacha_qr_sse2(w[2], w[7], w[8], w[13]);
    chacha_qr_sse2(w[3], w[4], w[9], w[14]);
  }
  for (int i = 0; i < 16; ++i) {
    w[i] = _mm_add_epi32(w[i], s[i]);
  }
  chacha_xor_transpose4_sse2(w[0], w[1], w[2], w[3], input, output, 0);
  chacha_xor_transpose4_sse2(w[4], w[5], w[6], w[7], input, output, 16);
  chacha_xor_transpose4_sse2(w[8], w[9], w[10], w[11], input, output, 32);
  chacha_xor_transpose4_sse2(w[12], w[13], w[14], w[15], input, output, 48);
  secure_zero(s, sizeof(s));
  secure_zero(w, sizeof(w));
}
#endif

void chacha20_xor(std::span<const std::uint8_t, kAeadKeySize> key,
                  std::span<const std::uint8_t, kAeadNonceSize> nonce,
                  std::uint32_t initial_counter,
                  std::span<const std::uint8_t> input,
                  std::span<std::uint8_t> output) noexcept {
  const std::size_t len = std::min(input.size(), output.size());
  std::uint32_t counter = initial_counter;
  std::size_t offset = 0;

#if defined(DESKMATE_CHACHA_NEON)
  while (len - offset >= 256) {
    chacha20_xor_4blocks_neon(key.data(), nonce.data(), counter,
                              input.data() + offset, output.data() + offset);
    counter += 4u;
    offset += 256;
  }
#elif defined(DESKMATE_CHACHA_SSE2)
  while (len - offset >= 256) {
    chacha20_xor_4blocks_sse2(key.data(), nonce.data(), counter,
                              input.data() + offset, output.data() + offset);
    counter += 4u;
    offset += 256;
  }
#endif

  std::uint8_t keystream[64]{};
  while (offset < len) {
    chacha20_block(key.data(), nonce.data(), counter++, keystream);
    const std::size_t take = std::min<std::size_t>(64, len - offset);
    for (std::size_t i = 0; i < take; ++i) {
      output[offset + i] =
          static_cast<std::uint8_t>(input[offset + i] ^ keystream[i]);
    }
    offset += take;
  }
  secure_zero(keystream, sizeof(keystream));
}

void aead_seal(std::span<const std::uint8_t, kAeadKeySize> key,
               std::span<const std::uint8_t, kAeadNonceSize> nonce,
               std::span<const std::uint8_t> aad,
               std::span<const std::uint8_t> plaintext,
               std::span<std::uint8_t> ciphertext,
               std::span<std::uint8_t, kAeadTagSize> tag) noexcept {
  chacha20_xor(key, nonce, 1, plaintext, ciphertext);
  compute_aead_tag(key, nonce, aad, ciphertext.first(plaintext.size()), tag);
}

bool aead_open(std::span<const std::uint8_t, kAeadKeySize> key,
               std::span<const std::uint8_t, kAeadNonceSize> nonce,
               std::span<const std::uint8_t> aad,
               std::span<const std::uint8_t> ciphertext,
               std::span<const std::uint8_t, kAeadTagSize> tag,
               std::span<std::uint8_t> plaintext) noexcept {
  if (plaintext.size() < ciphertext.size()) {
    secure_zero(plaintext.data(), plaintext.size());
    return false;
  }
  std::array<std::uint8_t, kAeadTagSize> expected_tag{};
  compute_aead_tag(key, nonce, aad, ciphertext, expected_tag);
  const bool valid = constant_time_equal(expected_tag, tag);
  secure_zero(expected_tag.data(), expected_tag.size());

  if (!valid) {
    secure_zero(plaintext.data(), ciphertext.size());
    return false;
  }
  chacha20_xor(key, nonce, 1, ciphertext, plaintext);
  return true;
}

// --- X25519 (RFC 7748) ---

bool x25519(std::span<const std::uint8_t, kX25519KeySize> scalar,
            std::span<const std::uint8_t, kX25519KeySize> peer_public,
            std::span<std::uint8_t, kX25519KeySize> shared_secret) noexcept {
  std::uint8_t k[32]{};
  std::memcpy(k, scalar.data(), 32);
  k[0] &= 248u;
  k[31] &= 127u;
  k[31] |= 64u;

  gf x1, x2, z2, x3, z3;
  gf_unpack(x1, peer_public.data());
  gf_set(x2, kGfOne);
  gf_set(z2, kGfZero);
  gf_set(x3, x1);
  gf_set(z3, kGfOne);

  gf a, aa, b, bb, e, c, d, da, cb, t1, t2;
  int swap = 0;
  for (int t = 254; t >= 0; --t) {
    const int kt = (k[t / 8] >> (t & 7)) & 1;
    swap ^= kt;
    gf_sel(x2, x3, swap);
    gf_sel(z2, z3, swap);
    swap = kt;

    gf_add(a, x2, z2);
    gf_sq(aa, a);
    gf_sub(b, x2, z2);
    gf_sq(bb, b);
    gf_sub(e, aa, bb);
    gf_add(c, x3, z3);
    gf_sub(d, x3, z3);
    gf_mul(da, d, a);
    gf_mul(cb, c, b);

    gf_add(t1, da, cb);
    gf_sq(x3, t1);
    gf_sub(t2, da, cb);
    gf_sq(t2, t2);
    gf_mul(z3, x1, t2);

    gf_mul(x2, aa, bb);
    gf_mul(t1, e, kGf121665);
    gf_add(t1, aa, t1);
    gf_mul(z2, e, t1);
  }
  gf_sel(x2, x3, swap);
  gf_sel(z2, z3, swap);

  gf z2_inv, res;
  gf_inv(z2_inv, z2);
  gf_mul(res, x2, z2_inv);
  gf_pack(shared_secret.data(), res);

  secure_zero(k, sizeof(k));

  std::uint8_t acc = 0;
  for (std::size_t i = 0; i < kX25519KeySize; ++i) {
    acc |= shared_secret[i];
  }
  if (acc == 0) {
    secure_zero(shared_secret.data(), shared_secret.size());
    return false;
  }
  return true;
}

void x25519_public_key(
    std::span<const std::uint8_t, kX25519KeySize> private_key,
    std::span<std::uint8_t, kX25519KeySize> public_key) noexcept {
  static constexpr std::array<std::uint8_t, kX25519KeySize> kBasepoint = {9};
  (void)x25519(private_key, kBasepoint, public_key);
}

// --- Ed25519 (RFC 8032) ---

void ed25519_derive_public_key(
    std::span<const std::uint8_t, kEd25519SeedSize> seed,
    std::span<std::uint8_t, kEd25519PublicKeySize> public_key) noexcept {
  auto h = sha512(seed);
  h[0] &= 248u;
  h[31] &= 127u;
  h[31] |= 64u;

  gf a[4];
  point_scalarbase(a, h.data());
  point_pack(public_key.data(), a);
  secure_zero(h.data(), h.size());
}

void ed25519_sign(
    std::span<const std::uint8_t, kEd25519SeedSize> seed,
    std::span<const std::uint8_t, kEd25519PublicKeySize> public_key,
    std::span<const std::uint8_t> message,
    std::span<std::uint8_t, kEd25519SignatureSize> signature) noexcept {
  auto az = sha512(seed);
  az[0] &= 248u;
  az[31] &= 127u;
  az[31] |= 64u;

  // r = SHA-512(az[32..63] || message) mod L
  Sha512 r_hasher;
  r_hasher.update(std::span<const std::uint8_t>(az.data() + 32, 32));
  r_hasher.update(message);
  auto r_digest = r_hasher.finalize();
  std::uint8_t r_mod[32]{};
  mod_l(r_mod, r_digest.data());

  // R = r * B
  gf r_point[4];
  point_scalarbase(r_point, r_mod);
  point_pack(signature.data(), r_point);

  // k = SHA-512(R || A || message) mod L
  Sha512 k_hasher;
  k_hasher.update(std::span<const std::uint8_t>(signature.data(), 32));
  k_hasher.update(public_key);
  k_hasher.update(message);
  auto k_digest = k_hasher.finalize();
  std::uint8_t k_mod[32]{};
  mod_l(k_mod, k_digest.data());

  // S = (r + k * a) mod L
  std::int64_t x[64]{};
  for (int i = 0; i < 32; ++i) {
    x[i] = static_cast<std::int64_t>(r_mod[i]);
  }
  for (int i = 0; i < 32; ++i) {
    for (int j = 0; j < 32; ++j) {
      x[i + j] += static_cast<std::int64_t>(k_mod[i]) *
                  static_cast<std::int64_t>(az[j]);
    }
  }
  reduce_mod_l(signature.data() + 32, x);

  secure_zero(az.data(), az.size());
  secure_zero(r_digest.data(), r_digest.size());
  secure_zero(r_mod, sizeof(r_mod));
  secure_zero(k_digest.data(), k_digest.size());
  secure_zero(k_mod, sizeof(k_mod));
  secure_zero(x, sizeof(x));
}

bool ed25519_verify(
    std::span<const std::uint8_t, kEd25519PublicKeySize> public_key,
    std::span<const std::uint8_t> message,
    std::span<const std::uint8_t, kEd25519SignatureSize> signature) noexcept {
  if (!scalar_is_canonical(signature.data() + 32)) {
    return false;
  }
  if (!encoded_y_is_canonical(signature.data())) {
    return false;
  }

  gf p[4], q[4];
  if (!point_unpackneg(q, public_key.data())) {
    return false;
  }

  Sha512 h_hasher;
  h_hasher.update(std::span<const std::uint8_t>(signature.data(), 32));
  h_hasher.update(public_key);
  h_hasher.update(message);
  const auto h_digest = h_hasher.finalize();

  std::uint8_t h_mod_l[32]{};
  mod_l(h_mod_l, h_digest.data());

  point_scalarmult(p, q, h_mod_l);
  point_scalarbase(q, signature.data() + 32);
  point_add(p, q);

  std::uint8_t r_check[32]{};
  point_pack(r_check, p);
  return constant_time_equal(
      std::span<const std::uint8_t>(r_check, 32),
      std::span<const std::uint8_t>(signature.data(), 32));
}

// --- Device Fingerprint & Hex ---

std::string compute_device_fingerprint(
    std::span<const std::uint8_t, kEd25519PublicKeySize> ed25519_pub) {
  const auto digest = sha256(ed25519_pub);
  return hex_encode(std::span<const std::uint8_t>(digest.data(), 8));
}

std::string hex_encode(std::span<const std::uint8_t> bytes) {
  static constexpr char kHex[] = "0123456789abcdef";
  std::string out;
  out.reserve(bytes.size() * 2);
  for (const std::uint8_t b : bytes) {
    out.push_back(kHex[(b >> 4) & 0x0fu]);
    out.push_back(kHex[b & 0x0fu]);
  }
  return out;
}

bool hex_decode(std::string_view hex, std::vector<std::uint8_t>& out) {
  if ((hex.size() % 2u) != 0) {
    return false;
  }
  out.clear();
  out.reserve(hex.size() / 2u);
  for (std::size_t i = 0; i < hex.size(); i += 2) {
    const int hi = hex_nibble(hex[i]);
    const int lo = hex_nibble(hex[i + 1]);
    if (hi < 0 || lo < 0) {
      out.clear();
      return false;
    }
    out.push_back(static_cast<std::uint8_t>((hi << 4) | lo));
  }
  return true;
}

}  // namespace deskmate::lan
