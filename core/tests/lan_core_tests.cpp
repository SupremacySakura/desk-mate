#include "deskmate/lan_crypto.hpp"
#include "deskmate/lan_fec.hpp"
#include "deskmate/lan_policy.hpp"
#include "deskmate/lan_transport.hpp"
#include "deskmate/lan_video.hpp"
#include "deskmate/protocol.hpp"
#include "deskmate/session.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <iostream>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using namespace deskmate::lan;
using namespace deskmate::protocol;

int g_failures = 0;

void fail_check(const char* expr, int line, const std::string& detail = {}) {
  ++g_failures;
  std::cerr << "[FAIL] line " << line << ": " << expr;
  if (!detail.empty()) {
    std::cerr << " (" << detail << ")";
  }
  std::cerr << "\n";
}

#define CHECK(expr)                          \
  do {                                       \
    if (!(expr)) {                           \
      fail_check(#expr, __LINE__);           \
    }                                        \
  } while (false)

#define CHECK_EQ(lhs, rhs)                                              \
  do {                                                                  \
    const auto _l = (lhs);                                              \
    const auto _r = (rhs);                                              \
    if (!(_l == _r)) {                                                  \
      fail_check(#lhs " == " #rhs, __LINE__);                           \
    }                                                                   \
  } while (false)

std::vector<std::uint8_t> from_hex(std::string_view hex) {
  std::vector<std::uint8_t> out;
  CHECK(hex_decode(hex, out));
  return out;
}

template <std::size_t N>
std::array<std::uint8_t, N> from_hex_arr(std::string_view hex) {
  const auto v = from_hex(hex);
  CHECK_EQ(v.size(), N);
  std::array<std::uint8_t, N> out{};
  if (v.size() == N) {
    std::memcpy(out.data(), v.data(), N);
  }
  return out;
}

std::span<const std::uint8_t> as_bytes(std::string_view sv) {
  return {reinterpret_cast<const std::uint8_t*>(sv.data()), sv.size()};
}

// In-memory duplex pipe with optional chunk limits and WouldBlock simulation.
struct MemoryPipe {
  std::deque<std::uint8_t> a_to_b;
  std::deque<std::uint8_t> b_to_a;
  std::size_t max_read_chunk{0};   // 0 = unlimited
  std::size_t max_write_chunk{0};  // 0 = unlimited
  bool closed{false};

  class Endpoint final : public ByteIo {
   public:
    Endpoint(MemoryPipe& pipe, bool is_a) : pipe_(pipe), is_a_(is_a) {}

    IoResult read(std::span<std::uint8_t> dst) override {
      if (pipe_.closed) {
        return {IoStatus::Closed, 0};
      }
      auto& q = is_a_ ? pipe_.b_to_a : pipe_.a_to_b;
      if (q.empty()) {
        return {IoStatus::WouldBlock, 0};
      }
      std::size_t n = std::min(dst.size(), q.size());
      if (pipe_.max_read_chunk > 0) {
        n = std::min(n, pipe_.max_read_chunk);
      }
      for (std::size_t i = 0; i < n; ++i) {
        dst[i] = q.front();
        q.pop_front();
      }
      return {IoStatus::Ok, n};
    }

    IoResult write(std::span<const std::uint8_t> src) override {
      if (pipe_.closed) {
        return {IoStatus::Closed, 0};
      }
      if (src.empty()) {
        return {IoStatus::Ok, 0};
      }
      auto& q = is_a_ ? pipe_.a_to_b : pipe_.b_to_a;
      std::size_t n = src.size();
      if (pipe_.max_write_chunk > 0) {
        n = std::min(n, pipe_.max_write_chunk);
      }
      for (std::size_t i = 0; i < n; ++i) {
        q.push_back(src[i]);
      }
      return {IoStatus::Ok, n};
    }

    void cancel() override {}

   private:
    MemoryPipe& pipe_;
    bool is_a_;
  };

  Endpoint end_a() { return Endpoint(*this, true); }
  Endpoint end_b() { return Endpoint(*this, false); }
};

class ManualClock final : public MonotonicClock {
 public:
  std::uint64_t now_ns() const noexcept override { return now_ns_; }
  void advance_ns(std::uint64_t delta) { now_ns_ += delta; }
  void advance_ms(std::uint64_t ms) { now_ns_ += ms * 1'000'000ULL; }

 private:
  std::uint64_t now_ns_{1'000'000'000ULL};
};

// ============================================================================
// 1. Cryptography RFC Official Test Vectors
// ============================================================================

void test_sha_hmac_hkdf_pbkdf2() {
  // SHA-256("abc")
  const auto h_abc = sha256(as_bytes("abc"));
  CHECK_EQ(hex_encode(h_abc),
           "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  // SHA-256("")
  const auto h_empty = sha256({});
  CHECK_EQ(hex_encode(h_empty),
           "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");

  // SHA-512("abc")
  const auto h512 = sha512(as_bytes("abc"));
  CHECK_EQ(hex_encode(h512),
           "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a"
           "2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f");

  // RFC 4231 Test Case 2: HMAC-SHA256("Jefe", "what do ya want for nothing?")
  const auto mac =
      hmac_sha256(as_bytes("Jefe"), as_bytes("what do ya want for nothing?"));
  CHECK_EQ(hex_encode(mac),
           "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");

  // RFC 5869 Appendix A.1 Test Case 1
  const auto ikm = from_hex("0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b");
  const auto salt = from_hex("000102030405060708090a0b0c");
  const auto info = from_hex("f0f1f2f3f4f5f6f7f8f9");
  const auto prk = hkdf_sha256_extract(salt, ikm);
  CHECK_EQ(hex_encode(prk),
           "077709362c2e32df0ddc3f0dc47bba6390b6c73bb50f9c3122ec844ad7c2b3e5");
  std::array<std::uint8_t, 42> okm{};
  CHECK(hkdf_sha256_expand(prk, info, okm));
  CHECK_EQ(hex_encode(okm),
           "3cb25f25faacd57a90434f64d0362f2a2d2d0a90cf1a5a4c5db02d56ecc4c5bf"
           "34007208d5b887185865");

  // PBKDF2-HMAC-SHA256("password", "salt", 1, 32)
  std::array<std::uint8_t, 32> dk{};
  CHECK(pbkdf2_hmac_sha256(as_bytes("password"), as_bytes("salt"), 1, dk));
  CHECK_EQ(hex_encode(dk),
           "120fb6cffcf8b32c43e7225256c4f837a86548c92ccc35480805987cb70be17b");

  // PBKDF2-HMAC-SHA256("password", "salt", 2, 32)
  CHECK(pbkdf2_hmac_sha256(as_bytes("password"), as_bytes("salt"), 2, dk));
  CHECK_EQ(hex_encode(dk),
           "ae4d0c95af6b46d32d0adff928f06dd02a303f8ef3c251dfd6e2d85a95474c43");
}

void test_chacha20_poly1305_rfc8439() {
  // RFC 8439 Section 2.8.2 official AEAD test vector.
  const auto key = from_hex_arr<32>(
      "808182838485868788898a8b8c8d8e8f909192939495969798999a9b9c9d9e9f");
  const auto nonce = from_hex_arr<12>("070000004041424344454647");
  const auto aad = from_hex("50515253c0c1c2c3c4c5c6c7");
  const std::string_view pt_str =
      "Ladies and Gentlemen of the class of '99: If I could offer you only one "
      "tip for the future, sunscreen would be it.";
  const auto pt = as_bytes(pt_str);

  std::vector<std::uint8_t> ct(pt.size());
  std::array<std::uint8_t, 16> tag{};
  aead_seal(key, nonce, aad, pt, ct, tag);

  const std::string expected_ct =
      "d31a8d34648e60db7b86afbc53ef7ec2a4aded51296e08fea9e2b5a736ee62d6"
      "3dbea45e8ca9671282fafb69da92728b1a71de0a9e060b2905d6a5b67ecd3b36"
      "92ddbd7f2d778b8c9803aee328091b58fab324e4fad675945585808b4831d7bc"
      "3ff4def08e4b7a9de576d26586cec64b6116";
  const std::string expected_tag = "1ae10b594f09e26a7e902ecbd0600691";

  CHECK_EQ(hex_encode(ct), expected_ct);
  CHECK_EQ(hex_encode(tag), expected_tag);

  // Decrypt happy path.
  std::vector<std::uint8_t> dec(ct.size(), 0xAA);
  CHECK(aead_open(key, nonce, aad, ct, tag, dec));
  CHECK(std::equal(dec.begin(), dec.end(), pt.begin(), pt.end()));

  // Tamper ciphertext -> must fail and zero plaintext buffer.
  auto bad_ct = ct;
  bad_ct[10] ^= 0x01;
  std::fill(dec.begin(), dec.end(), 0xCC);
  CHECK(!aead_open(key, nonce, aad, bad_ct, tag, dec));
  for (std::uint8_t b : dec) {
    CHECK_EQ(b, 0U);
  }

  // Tamper tag -> must fail.
  auto bad_tag = tag;
  bad_tag[15] ^= 0x80;
  CHECK(!aead_open(key, nonce, aad, ct, bad_tag, dec));

  // Tamper AAD -> must fail.
  auto bad_aad = aad;
  bad_aad[0] ^= 0x01;
  CHECK(!aead_open(key, nonce, bad_aad, ct, tag, dec));
}

void test_x25519_rfc7748() {
  // RFC 7748 Section 6.1 official Diffie-Hellman test vector.
  const auto alice_priv = from_hex_arr<32>(
      "77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a");
  const auto expected_alice_pub =
      "8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a";
  const auto bob_priv = from_hex_arr<32>(
      "5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb");
  const auto expected_bob_pub =
      "de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f";
  const auto expected_shared =
      "4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742";

  std::array<std::uint8_t, 32> alice_pub{};
  std::array<std::uint8_t, 32> bob_pub{};
  x25519_public_key(alice_priv, alice_pub);
  x25519_public_key(bob_priv, bob_pub);
  CHECK_EQ(hex_encode(alice_pub), expected_alice_pub);
  CHECK_EQ(hex_encode(bob_pub), expected_bob_pub);

  std::array<std::uint8_t, 32> s1{};
  std::array<std::uint8_t, 32> s2{};
  CHECK(x25519(alice_priv, bob_pub, s1));
  CHECK(x25519(bob_priv, alice_pub, s2));
  CHECK_EQ(hex_encode(s1), expected_shared);
  CHECK_EQ(hex_encode(s2), expected_shared);

  // Low-order all-zero peer key must be rejected.
  std::array<std::uint8_t, 32> zero_pub{};
  std::array<std::uint8_t, 32> s_zero{};
  CHECK(!x25519(alice_priv, zero_pub, s_zero));
}

void test_ed25519_rfc8032() {
  // RFC 8032 Section 7.1 TEST 1 (empty message).
  const auto seed1 = from_hex_arr<32>(
      "9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60");
  const std::string expected_pub1 =
      "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a";
  const std::string expected_sig1 =
      "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e06522490155"
      "5fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b";

  std::array<std::uint8_t, 32> pub1{};
  ed25519_derive_public_key(seed1, pub1);
  CHECK_EQ(hex_encode(pub1), expected_pub1);

  std::array<std::uint8_t, 64> sig1{};
  ed25519_sign(seed1, pub1, {}, sig1);
  CHECK_EQ(hex_encode(sig1), expected_sig1);
  CHECK(ed25519_verify(pub1, {}, sig1));

  // RFC 8032 Section 7.1 TEST 2 (1-byte message 0x72).
  const auto seed2 = from_hex_arr<32>(
      "4ccd089b28ff96da9db6c346ec114e0f5b8a319f35aba624da8cf6ed4fb8a6fb");
  const std::string expected_pub2 =
      "3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c";
  const std::string expected_sig2 =
      "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da"
      "085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00";

  std::array<std::uint8_t, 32> pub2{};
  ed25519_derive_public_key(seed2, pub2);
  CHECK_EQ(hex_encode(pub2), expected_pub2);

  const std::array<std::uint8_t, 1> msg2{0x72};
  std::array<std::uint8_t, 64> sig2{};
  ed25519_sign(seed2, pub2, msg2, sig2);
  CHECK_EQ(hex_encode(sig2), expected_sig2);
  CHECK(ed25519_verify(pub2, msg2, sig2));

  // Tampered signature / message must fail.
  auto bad_sig = sig2;
  bad_sig[0] ^= 0x01;
  CHECK(!ed25519_verify(pub2, msg2, bad_sig));
  const std::array<std::uint8_t, 1> wrong_msg{0x73};
  CHECK(!ed25519_verify(pub2, wrong_msg, sig2));

  // Non-canonical S >= L (top bit set) must be rejected.
  auto non_canon = sig2;
  non_canon[63] |= 0x80;
  CHECK(!ed25519_verify(pub2, msg2, non_canon));

  // Fingerprint is 16 lowercase hex chars.
  const std::string fp = compute_device_fingerprint(pub1);
  CHECK_EQ(fp.size(), 16U);
  for (char c : fp) {
    CHECK((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'));
  }
}

// ============================================================================
// 2. Private-LAN Address Whitelist & Offline QR Pairing URI
// ============================================================================

void test_lan_policy_and_qr_uri() {
  ValidatedLanAddress parsed{};

  // Allowed IPv4 private ranges.
  CHECK_EQ(validate_lan_address("10.0.0.1", false, &parsed), LanPolicyError::Ok);
  CHECK_EQ(parsed.family, LanAddressFamily::IPv4);
  CHECK_EQ(validate_lan_address("172.16.0.1", false), LanPolicyError::Ok);
  CHECK_EQ(validate_lan_address("172.31.255.254", false), LanPolicyError::Ok);
  CHECK_EQ(validate_lan_address("192.168.1.100", false), LanPolicyError::Ok);
  CHECK_EQ(validate_lan_address("169.254.10.20", false), LanPolicyError::Ok);
  CHECK_EQ(validate_lan_address("100.64.0.1", false), LanPolicyError::Ok);
  CHECK_EQ(validate_lan_address("100.127.255.254", false), LanPolicyError::Ok);

  // Loopback gated by allow_loopback.
  CHECK_EQ(validate_lan_address("127.0.0.1", false),
           LanPolicyError::PublicAddressForbidden);
  CHECK_EQ(validate_lan_address("127.0.0.1", true, &parsed), LanPolicyError::Ok);
  CHECK(parsed.is_loopback);

  // Allowed IPv6 private ranges (ULA, Link-Local with zone, IPv4-mapped private).
  CHECK_EQ(validate_lan_address("fc00::1", false), LanPolicyError::Ok);
  CHECK_EQ(validate_lan_address("fd12:3456:789a::42", false), LanPolicyError::Ok);
  CHECK_EQ(validate_lan_address("fe80::1%en0", false, &parsed),
           LanPolicyError::Ok);
  CHECK_EQ(parsed.zone_id, "en0");
  CHECK_EQ(validate_lan_address("::ffff:192.168.1.5", false), LanPolicyError::Ok);
  CHECK_EQ(validate_lan_address("::1", false),
           LanPolicyError::PublicAddressForbidden);
  CHECK_EQ(validate_lan_address("::1", true), LanPolicyError::Ok);

  // Forbidden public / unspecified / multicast / broadcast / IPv4-mapped public.
  CHECK_EQ(validate_lan_address("8.8.8.8", false),
           LanPolicyError::PublicAddressForbidden);
  CHECK_EQ(validate_lan_address("1.1.1.1", true),
           LanPolicyError::PublicAddressForbidden);
  CHECK_EQ(validate_lan_address("172.15.255.255", false),
           LanPolicyError::PublicAddressForbidden);
  CHECK_EQ(validate_lan_address("172.32.0.1", false),
           LanPolicyError::PublicAddressForbidden);
  CHECK_EQ(validate_lan_address("100.63.255.255", false),
           LanPolicyError::PublicAddressForbidden);
  CHECK_EQ(validate_lan_address("100.128.0.1", false),
           LanPolicyError::PublicAddressForbidden);
  CHECK_EQ(validate_lan_address("0.0.0.0", true),
           LanPolicyError::PublicAddressForbidden);
  CHECK_EQ(validate_lan_address("255.255.255.255", true),
           LanPolicyError::PublicAddressForbidden);
  CHECK_EQ(validate_lan_address("224.0.0.1", true),
           LanPolicyError::PublicAddressForbidden);
  CHECK_EQ(validate_lan_address("::", true),
           LanPolicyError::PublicAddressForbidden);
  CHECK_EQ(validate_lan_address("2001:4860:4860::8888", true),
           LanPolicyError::PublicAddressForbidden);
  CHECK_EQ(validate_lan_address("ff02::1", true),
           LanPolicyError::PublicAddressForbidden);
  CHECK_EQ(validate_lan_address("::ffff:8.8.8.8", true),
           LanPolicyError::PublicAddressForbidden);

  // Invalid syntax / hostnames / leading zeros.
  CHECK_EQ(validate_lan_address("example.com", true),
           LanPolicyError::InvalidAddress);
  CHECK_EQ(validate_lan_address("192.168.01.1", true),
           LanPolicyError::InvalidAddress);
  CHECK_EQ(validate_lan_address("256.0.0.1", true),
           LanPolicyError::InvalidAddress);
  CHECK_EQ(validate_lan_address("", true), LanPolicyError::InvalidAddress);
  CHECK_EQ(validate_lan_address("192.168.1.1:19820", true),
           LanPolicyError::InvalidAddress);

  // RFC 6598 CGNAT / Tailscale classification and MTU constant.
  CHECK(is_cgnat_lan_ipv4("100.64.0.0"));
  CHECK(is_cgnat_lan_ipv4("100.64.0.1"));
  CHECK(is_cgnat_lan_ipv4("100.100.100.100"));
  CHECK(is_cgnat_lan_ipv4("100.127.255.255"));
  CHECK(!is_cgnat_lan_ipv4("100.63.255.255"));
  CHECK(!is_cgnat_lan_ipv4("100.128.0.0"));
  CHECK(!is_cgnat_lan_ipv4("192.168.1.10"));
  CHECK(!is_cgnat_lan_ipv4("10.0.0.1"));
  CHECK(!is_cgnat_lan_ipv4("172.16.0.1"));
  CHECK(!is_cgnat_lan_ipv4("169.254.1.1"));
  CHECK(!is_cgnat_lan_ipv4("8.8.8.8"));
  CHECK(!is_cgnat_lan_ipv4("100.064.0.1"));
  CHECK(!is_cgnat_lan_ipv4("100.64.0.01"));
  CHECK(!is_cgnat_lan_ipv4("100.64.0.1:19820"));
  CHECK(!is_cgnat_lan_ipv4("::ffff:100.64.0.1"));
  CHECK(!is_cgnat_lan_ipv4(""));
  CHECK(!is_cgnat_lan_ipv4("node.ts.net"));
  static_assert(kTailscaleLanShardPayload == 1120);
  static_assert(kTailscaleLanShardPayload + kLanVideoShardHeaderSize +
                    kLanVideoShardTagSize + 8 + 20 <
                1280);

  // Offline QR URI roundtrip (including UTF-8 + spaces).
  LanPairingEndpoint ep;
  ep.ip = "192.168.50.12";
  ep.port = 19820;
  ep.fingerprint_hex = "0123456789abcdef";
  ep.token = from_hex_arr<16>("00112233445566778899aabbccddeeff");
  ep.name = "MacBook Air 桌伴";

  const std::string uri = encode_pairing_uri(ep);
  CHECK(!uri.empty());
  CHECK(uri.find("deskmate://pair?v=2&ip=192.168.50.12&port=19820") == 0);

  LanPairingEndpoint decoded;
  CHECK_EQ(parse_pairing_uri(uri, decoded), LanPolicyError::Ok);
  CHECK(decoded == ep);

  // Reject public IP in QR URI.
  const std::string bad_public_uri =
      "deskmate://pair?v=2&ip=8.8.8.8&port=19820&fp=0123456789abcdef"
      "&tok=00112233445566778899aabbccddeeff&name=Evil";
  CHECK_EQ(parse_pairing_uri(bad_public_uri, decoded),
           LanPolicyError::PublicAddressForbidden);

  // Reject IPv4-mapped public IP in QR URI.
  const std::string bad_mapped_uri =
      "deskmate://pair?v=2&ip=::ffff:8.8.8.8&port=19820&fp=0123456789abcdef"
      "&tok=00112233445566778899aabbccddeeff&name=Evil";
  CHECK_EQ(parse_pairing_uri(bad_mapped_uri, decoded),
           LanPolicyError::PublicAddressForbidden);

  // Reject wrong version / port / token length.
  CHECK_EQ(parse_pairing_uri(
               "deskmate://pair?v=1&ip=192.168.1.2&port=19820&fp=0123456789abcdef"
               "&tok=00112233445566778899aabbccddeeff&name=X",
               decoded),
           LanPolicyError::InvalidPairingUri);
  CHECK_EQ(parse_pairing_uri(
               "deskmate://pair?v=2&ip=192.168.1.2&port=0&fp=0123456789abcdef"
               "&tok=00112233445566778899aabbccddeeff&name=X",
               decoded),
           LanPolicyError::InvalidPort);
}

// ============================================================================
// 3. Handshake, PinAttemptGuard, EncryptedByteIo & HostSession/DeviceSession
// ============================================================================

struct KeyBundle {
  std::array<std::uint8_t, 32> ed_seed{};
  std::array<std::uint8_t, 32> ed_pub{};
  std::array<std::uint8_t, 32> x_priv{};
  std::array<std::uint8_t, 32> nonce{};
};

KeyBundle make_keys(std::uint8_t seed_byte) {
  KeyBundle kb{};
  for (std::size_t i = 0; i < 32; ++i) {
    kb.ed_seed[i] = static_cast<std::uint8_t>(seed_byte + i);
    kb.x_priv[i] = static_cast<std::uint8_t>(seed_byte + 0x40 + i);
    kb.nonce[i] = static_cast<std::uint8_t>(seed_byte + 0x80 + i);
  }
  ed25519_derive_public_key(kb.ed_seed, kb.ed_pub);
  return kb;
}

void pump_handshakes(LanHandshake& a, LanHandshake& b, int max_steps = 64) {
  for (int i = 0; i < max_steps; ++i) {
    a.pump();
    b.pump();
    if ((a.state() == LanHandshakeState::Completed ||
         a.state() == LanHandshakeState::Failed) &&
        (b.state() == LanHandshakeState::Completed ||
         b.state() == LanHandshakeState::Failed)) {
      break;
    }
  }
}

void test_handshake_and_pin_guard() {
  const auto host_kb = make_keys(0x11);
  const auto dev_kb = make_keys(0x55);

  // Mode A: 6-digit PIN pairing (small PBKDF2 iterations for fast unit test).
  {
    MemoryPipe pipe;
    pipe.max_read_chunk = 19;  // force fragmented WouldBlock handling
    pipe.max_write_chunk = 23;
    auto io_h = pipe.end_a();
    auto io_d = pipe.end_b();

    LanHandshakeConfig hc;
    hc.role = LanHandshakeRole::Host;
    hc.mode = LanHandshakeMode::FirstPairPin;
    hc.ed25519_seed = host_kb.ed_seed;
    hc.ed25519_public = host_kb.ed_pub;
    hc.ephemeral_x25519_private = host_kb.x_priv;
    hc.random_nonce = host_kb.nonce;
    hc.device_name = "MyMac";
    hc.platform = ClientPlatform::MacOS;
    hc.pin = "482913";
    hc.pbkdf2_iterations = 1000;

    LanHandshakeConfig dc;
    dc.role = LanHandshakeRole::Device;
    dc.mode = LanHandshakeMode::FirstPairPin;
    dc.ed25519_seed = dev_kb.ed_seed;
    dc.ed25519_public = dev_kb.ed_pub;
    dc.ephemeral_x25519_private = dev_kb.x_priv;
    dc.random_nonce = dev_kb.nonce;
    dc.device_name = "MatePad";
    dc.platform = ClientPlatform::HarmonyOS;
    dc.pin = "482913";
    dc.pbkdf2_iterations = 1000;

    LanHandshake h(io_h, hc);
    LanHandshake d(io_d, dc);
    h.start();
    d.start();
    pump_handshakes(h, d);

    CHECK_EQ(h.state(), LanHandshakeState::Completed);
    CHECK_EQ(d.state(), LanHandshakeState::Completed);
    CHECK(h.session_keys().has_value());
    CHECK(d.session_keys().has_value());
    CHECK(h.session_keys()->k_tcp_h2c == d.session_keys()->k_tcp_h2c);
    CHECK(h.session_keys()->k_tcp_c2h == d.session_keys()->k_tcp_c2h);
    CHECK(h.session_keys()->k_udp_video == d.session_keys()->k_udp_video);
    CHECK_EQ(h.session_keys()->session_nonce, d.session_keys()->session_nonce);
    CHECK(h.session_keys()->session_nonce != 0);
    CHECK_EQ(h.session_keys()->peer.device_name, "MatePad");
    CHECK_EQ(h.session_keys()->peer.platform, ClientPlatform::HarmonyOS);
    CHECK_EQ(d.session_keys()->peer.device_name, "MyMac");
    CHECK_EQ(d.session_keys()->peer.platform, ClientPlatform::MacOS);
  }

  // Mode A: QR 128-bit token pairing.
  {
    MemoryPipe pipe;
    auto io_h = pipe.end_a();
    auto io_d = pipe.end_b();
    const auto qr_tok = from_hex_arr<16>("a1b2c3d4e5f60718293a4b5c6d7e8f90");

    LanHandshakeConfig hc;
    hc.role = LanHandshakeRole::Host;
    hc.mode = LanHandshakeMode::FirstPairQr;
    hc.ed25519_seed = host_kb.ed_seed;
    hc.ed25519_public = host_kb.ed_pub;
    hc.ephemeral_x25519_private = host_kb.x_priv;
    hc.random_nonce = host_kb.nonce;
    hc.device_name = "HostWin";
    hc.platform = ClientPlatform::Windows;
    hc.qr_token = qr_tok;

    LanHandshakeConfig dc;
    dc.role = LanHandshakeRole::Device;
    dc.mode = LanHandshakeMode::FirstPairQr;
    dc.ed25519_seed = dev_kb.ed_seed;
    dc.ed25519_public = dev_kb.ed_pub;
    dc.ephemeral_x25519_private = dev_kb.x_priv;
    dc.random_nonce = dev_kb.nonce;
    dc.device_name = "PixelTab";
    dc.platform = ClientPlatform::Android;
    dc.qr_token = qr_tok;

    LanHandshake h(io_h, hc);
    LanHandshake d(io_d, dc);
    h.start();
    d.start();
    pump_handshakes(h, d);

    CHECK_EQ(h.state(), LanHandshakeState::Completed);
    CHECK_EQ(d.state(), LanHandshakeState::Completed);
    CHECK(h.session_keys()->k_udp_video == d.session_keys()->k_udp_video);
  }

  // PinAttemptGuard: 5 consecutive wrong PIN attempts -> PIN invalidated + 30s lockout.
  {
    ManualClock clock;
    PinAttemptGuard guard(clock);

    for (int attempt = 0; attempt < 5; ++attempt) {
      CHECK(guard.can_attempt());
      MemoryPipe pipe;
      auto io_h = pipe.end_a();
      auto io_d = pipe.end_b();

      LanHandshakeConfig hc;
      hc.role = LanHandshakeRole::Host;
      hc.mode = LanHandshakeMode::FirstPairPin;
      hc.ed25519_seed = host_kb.ed_seed;
      hc.ed25519_public = host_kb.ed_pub;
      hc.ephemeral_x25519_private = host_kb.x_priv;
      hc.random_nonce = host_kb.nonce;
      hc.pin = "123456";
      hc.pbkdf2_iterations = 100;
      hc.pin_guard = &guard;

      LanHandshakeConfig dc = hc;
      dc.role = LanHandshakeRole::Device;
      dc.ed25519_seed = dev_kb.ed_seed;
      dc.ed25519_public = dev_kb.ed_pub;
      dc.ephemeral_x25519_private = dev_kb.x_priv;
      dc.random_nonce = dev_kb.nonce;
      dc.pin = "000000";  // wrong PIN
      dc.pin_guard = nullptr;

      LanHandshake h(io_h, hc);
      LanHandshake d(io_d, dc);
      h.start();
      d.start();
      pump_handshakes(h, d);
      CHECK_EQ(h.state(), LanHandshakeState::Failed);
      CHECK_EQ(h.error(), LanHandshakeError::AuthenticationFailed);
    }

    CHECK(guard.is_locked_out());
    CHECK(guard.pin_invalidated());
    CHECK(!guard.can_attempt());
    clock.advance_ms(29'000);
    CHECK(guard.is_locked_out());
    CHECK(!guard.can_attempt());

    // 6th attempt during cooldown fails immediately with PinLockedOut.
    {
      MemoryPipe pipe;
      auto io_h = pipe.end_a();
      LanHandshakeConfig hc;
      hc.role = LanHandshakeRole::Host;
      hc.mode = LanHandshakeMode::FirstPairPin;
      hc.ed25519_seed = host_kb.ed_seed;
      hc.ed25519_public = host_kb.ed_pub;
      hc.ephemeral_x25519_private = host_kb.x_priv;
      hc.random_nonce = host_kb.nonce;
      hc.pin = "123456";
      hc.pbkdf2_iterations = 100;
      hc.pin_guard = &guard;
      LanHandshake h(io_h, hc);
      h.start();
      CHECK_EQ(h.state(), LanHandshakeState::Failed);
      CHECK_EQ(h.error(), LanHandshakeError::PinLockedOut);
    }

    clock.advance_ms(1'500);
    CHECK(!guard.is_locked_out());
    // Still requires resetting for a new PIN.
    CHECK(!guard.can_attempt());
    guard.reset_for_new_pin();
    CHECK(guard.can_attempt());
  }

  // Mode B: TrustedReconnect 1-RTT + untrusted peer rejection.
  {
    MemoryPipe pipe;
    auto io_h = pipe.end_a();
    auto io_d = pipe.end_b();

    LanHandshakeConfig hc;
    hc.role = LanHandshakeRole::Host;
    hc.mode = LanHandshakeMode::TrustedReconnect;
    hc.ed25519_seed = host_kb.ed_seed;
    hc.ed25519_public = host_kb.ed_pub;
    hc.ephemeral_x25519_private = host_kb.x_priv;
    hc.random_nonce = host_kb.nonce;
    hc.device_name = "MyMac";
    hc.platform = ClientPlatform::MacOS;
    hc.trust_verifier =
        [&](std::span<const std::uint8_t, kEd25519PublicKeySize> pub) {
          return std::equal(pub.begin(), pub.end(), dev_kb.ed_pub.begin());
        };

    LanHandshakeConfig dc;
    dc.role = LanHandshakeRole::Device;
    dc.mode = LanHandshakeMode::TrustedReconnect;
    dc.ed25519_seed = dev_kb.ed_seed;
    dc.ed25519_public = dev_kb.ed_pub;
    dc.ephemeral_x25519_private = dev_kb.x_priv;
    dc.random_nonce = dev_kb.nonce;
    dc.device_name = "MatePad";
    dc.platform = ClientPlatform::HarmonyOS;
    dc.trust_verifier =
        [&](std::span<const std::uint8_t, kEd25519PublicKeySize> pub) {
          return std::equal(pub.begin(), pub.end(), host_kb.ed_pub.begin());
        };

    LanHandshake h(io_h, hc);
    LanHandshake d(io_d, dc);
    h.start();
    d.start();
    pump_handshakes(h, d);
    CHECK_EQ(h.state(), LanHandshakeState::Completed);
    CHECK_EQ(d.state(), LanHandshakeState::Completed);
    CHECK(h.session_keys()->k_tcp_h2c == d.session_keys()->k_tcp_h2c);
    CHECK(h.session_keys()->k_tcp_c2h == d.session_keys()->k_tcp_c2h);
    CHECK(h.session_keys()->k_udp_video == d.session_keys()->k_udp_video);

    // Untrusted peer must be rejected.
    MemoryPipe pipe2;
    auto io_h2 = pipe2.end_a();
    auto io_d2 = pipe2.end_b();
    hc.trust_verifier =
        [](std::span<const std::uint8_t, kEd25519PublicKeySize>) {
          return false;
        };
    LanHandshake h2(io_h2, hc);
    LanHandshake d2(io_d2, dc);
    h2.start();
    d2.start();
    pump_handshakes(h2, d2);
    CHECK_EQ(h2.state(), LanHandshakeState::Failed);
    CHECK_EQ(h2.error(), LanHandshakeError::UntrustedPeer);
  }
}

void test_encrypted_byte_io_and_full_session() {
  // 1) Tamper & replay detection on EncryptedByteIo.
  {
    MemoryPipe pipe;
    auto raw_a = pipe.end_a();
    auto raw_b = pipe.end_b();

    std::array<std::uint8_t, 32> k1{};
    std::array<std::uint8_t, 32> k2{};
    k1.fill(0x31);
    k2.fill(0x62);

    EncryptedByteIo enc_a(raw_a, k1, k2, 0x12345678U);
    EncryptedByteIo enc_b(raw_b, k2, k1, 0x12345678U);

    const auto msg = as_bytes("hello encrypted world");
    const auto wr = enc_a.write(msg);
    CHECK_EQ(wr.status, IoStatus::Ok);
    CHECK_EQ(wr.bytes, msg.size());

    // Flip 1 bit in ciphertext on the wire.
    CHECK(pipe.a_to_b.size() > 20);
    pipe.a_to_b[pipe.a_to_b.size() - 1] ^= 0x01;

    std::array<std::uint8_t, 64> buf{};
    const auto rd = enc_b.read(buf);
    CHECK_EQ(rd.status, IoStatus::Error);
    CHECK(enc_b.failed());
    // Subsequent calls remain locked in error state.
    CHECK_EQ(enc_b.read(buf).status, IoStatus::Error);
  }

  // 2) Full HostSession <-> DeviceSession over paired EncryptedByteIo with
  //    fragmented reads/writes and WouldBlock.
  {
    const auto host_kb = make_keys(0x22);
    const auto dev_kb = make_keys(0x77);
    MemoryPipe pipe;
    pipe.max_read_chunk = 37;
    pipe.max_write_chunk = 29;
    auto raw_h = pipe.end_a();
    auto raw_d = pipe.end_b();

    // First run 1-RTT handshake to derive real session keys.
    LanHandshakeConfig hc;
    hc.role = LanHandshakeRole::Host;
    hc.mode = LanHandshakeMode::TrustedReconnect;
    hc.ed25519_seed = host_kb.ed_seed;
    hc.ed25519_public = host_kb.ed_pub;
    hc.ephemeral_x25519_private = host_kb.x_priv;
    hc.random_nonce = host_kb.nonce;
    hc.trust_verifier =
        [&](std::span<const std::uint8_t, kEd25519PublicKeySize> pub) {
          return std::equal(pub.begin(), pub.end(), dev_kb.ed_pub.begin());
        };
    LanHandshakeConfig dc = hc;
    dc.role = LanHandshakeRole::Device;
    dc.ed25519_seed = dev_kb.ed_seed;
    dc.ed25519_public = dev_kb.ed_pub;
    dc.ephemeral_x25519_private = dev_kb.x_priv;
    dc.random_nonce = dev_kb.nonce;
    dc.trust_verifier =
        [&](std::span<const std::uint8_t, kEd25519PublicKeySize> pub) {
          return std::equal(pub.begin(), pub.end(), host_kb.ed_pub.begin());
        };

    LanHandshake hh(raw_h, hc);
    LanHandshake dh(raw_d, dc);
    hh.start();
    dh.start();
    pump_handshakes(hh, dh);
    CHECK_EQ(hh.state(), LanHandshakeState::Completed);
    CHECK_EQ(dh.state(), LanHandshakeState::Completed);

    const auto& keys = *hh.session_keys();
    EncryptedByteIo enc_h(raw_h, keys.k_tcp_h2c, keys.k_tcp_c2h,
                          keys.session_nonce);
    EncryptedByteIo enc_d(raw_d, keys.k_tcp_c2h, keys.k_tcp_h2c,
                          keys.session_nonce);

    ManualClock clock;
    CapabilitySet caps;
    caps.encoders = {VideoEncoder::H264};
    caps.pixel_formats = {PixelFormat::Nv12};
    caps.resolutions = {DisplayResolution{1920, 1080, 60}};

    HostSessionConfig hcfg;
    hcfg.capabilities = caps;
    hcfg.video_stream_id = 7;
    hcfg.host_capabilities.host_os = HostOs::MacOS;
    hcfg.host_capabilities.input_capabilities =
        kInputCapClipboardSync | kInputCapLanUdpFec;

    DeviceSessionConfig dcfg;
    dcfg.session_nonce = keys.session_nonce;
    dcfg.capabilities = caps;
    dcfg.client_platform = ClientPlatform::HarmonyOS;

    HostSession host(enc_h, clock, hcfg);
    DeviceSession device(enc_d, clock, dcfg);
    host.start();
    device.start();

    auto pump_both = [&](int steps = 128) {
      for (int i = 0; i < steps; ++i) {
        host.pump();
        (void)enc_h.flush_tx();
        device.pump();
        (void)enc_d.flush_tx();
      }
    };

    pump_both(200);
    CHECK_EQ(host.state(), SessionState::Streaming);
    CHECK_EQ(device.state(), SessionState::AwaitingFirstIdr);
    CHECK((device.host_capabilities().input_capabilities & kInputCapLanUdpFec) !=
          0);

    // Send first IDR video frame + audio frame from Host -> Device.
    std::vector<std::uint8_t> idr(1024, 0x5A);
    CHECK_EQ(host.send_video_frame(idr, 1000, true), VideoSendStatus::Sent);

    AudioFrame audio;
    audio.codec = AudioCodec::PcmS16Le;
    audio.sample_rate_hz = 48000;
    audio.channels = 2;
    audio.data.assign(480 * 4, 0x12);
    CHECK_EQ(host.send_audio_frame(audio, 2000), AudioSendStatus::Sent);

    pump_both(300);
    CHECK_EQ(device.state(), SessionState::Streaming);
    const auto vframes = device.take_video_frames();
    CHECK_EQ(vframes.size(), 1U);
    CHECK_EQ(vframes[0].payload.size(), idr.size());
    const auto aframes = device.take_audio_frames();
    CHECK_EQ(aframes.size(), 1U);

    // Send InputEvent + 0x1B LanVideoConfig + 0x1C LanTransportFeedback.
    InputEvent inp;
    inp.kind = InputKind::TouchMove;
    inp.x = 0.5f;
    inp.y = 0.3f;
    CHECK_EQ(device.send_input(inp), SessionCommandStatus::Ok);

    LanVideoConfigMessage lvc;
    lvc.udp_port = 19821;
    lvc.max_shard_payload = 1200;
    lvc.fec_mode = LanFecMode::Auto;
    lvc.key_epoch = 1;
    lvc.video_stream_id = 7;
    CHECK_EQ(host.send_lan_video_config(lvc), SessionCommandStatus::Ok);

    LanTransportFeedbackMessage fb;
    fb.rtt_us = 3500;
    fb.jitter_us = 900;
    fb.loss_ppm = 12000;
    fb.fec_recovered_frames = 3;
    fb.unrecoverable_frames = 0;
    fb.rx_bitrate_kbps = 28000;
    CHECK_EQ(device.send_lan_transport_feedback(fb), SessionCommandStatus::Ok);

    pump_both(200);
    const auto inps = host.take_input_events();
    CHECK_EQ(inps.size(), 1U);
    CHECK_EQ(inps[0].x, 0.5f);

    const auto dev_lvc = device.take_lan_video_config_messages();
    CHECK_EQ(dev_lvc.size(), 1U);
    CHECK(dev_lvc[0] == lvc);
    CHECK(device.lan_video_config().has_value());
    CHECK_EQ(device.lan_video_config_revision(), 1U);

    const auto host_fb = host.take_lan_transport_feedback_messages();
    CHECK_EQ(host_fb.size(), 1U);
    CHECK(host_fb[0] == fb);
    CHECK(host.last_lan_transport_feedback().has_value());
  }
}

// ============================================================================
// 4. GF(2^8) RS-FEC & UDP Video Plane (Loss Simulation + Stale + ABR)
// ============================================================================

void test_rs_fec_and_policy() {
  // Policy checks.
  CHECK_EQ(LanFecPolicy::compute_parity_shards(20, false, 0, LanFecMode::Off), 0);
  // Wi-Fi 2-parity floor for P-frames with k >= 2 (k == 1 keeps 1 parity).
  CHECK_EQ(LanFecPolicy::compute_parity_shards(1, false, 0, LanFecMode::Auto), 1);
  CHECK_EQ(LanFecPolicy::compute_parity_shards(2, false, 0, LanFecMode::Auto), 2);
  CHECK_EQ(LanFecPolicy::compute_parity_shards(10, false, 0, LanFecMode::Auto), 2);
  CHECK_EQ(LanFecPolicy::compute_parity_shards(10, false, 10000, LanFecMode::Auto),
           2);
  CHECK_EQ(LanFecPolicy::compute_parity_shards(10, false, 35000, LanFecMode::Auto),
           3);
  // Keyframe Auto: >= 25% (30% when loss >= 5000 ppm), floor 3 for k >= 4 (2 for k < 4).
  CHECK_EQ(LanFecPolicy::compute_parity_shards(2, true, 0, LanFecMode::Auto), 2);
  CHECK_EQ(LanFecPolicy::compute_parity_shards(4, true, 0, LanFecMode::Auto), 3);
  CHECK_EQ(LanFecPolicy::compute_parity_shards(20, true, 0, LanFecMode::Auto), 5);
  CHECK_EQ(LanFecPolicy::compute_parity_shards(20, true, 5000, LanFecMode::Auto), 6);
  // High mode: P=30% (>=2), I=40% (>=3) across k = 1, 10, 20, 200.
  CHECK_EQ(LanFecPolicy::compute_parity_shards(1, false, 0, LanFecMode::High), 2);
  CHECK_EQ(LanFecPolicy::compute_parity_shards(1, true, 0, LanFecMode::High), 3);
  CHECK_EQ(LanFecPolicy::compute_parity_shards(10, false, 0, LanFecMode::High), 3);
  CHECK_EQ(LanFecPolicy::compute_parity_shards(10, true, 0, LanFecMode::High), 4);
  CHECK_EQ(LanFecPolicy::compute_parity_shards(20, false, 0, LanFecMode::High), 6);
  CHECK_EQ(LanFecPolicy::compute_parity_shards(20, true, 0, LanFecMode::High), 8);
  // Truncation to min(55, 255 - k).
  CHECK_EQ(LanFecPolicy::compute_parity_shards(200, false, 0, LanFecMode::High),
           55);
  CHECK_EQ(LanFecPolicy::compute_parity_shards(200, true, 50000, LanFecMode::High),
           55);
  // High mode parity must be >= Auto mode parity at every loss rate.
  for (std::uint8_t k : {std::uint8_t{1}, std::uint8_t{10}, std::uint8_t{20},
                         std::uint8_t{200}}) {
    for (std::uint32_t loss : {0U, 5000U, 10000U, 30000U, 50000U, 100000U}) {
      for (bool is_kf : {false, true}) {
        const auto high_m = LanFecPolicy::compute_parity_shards(
            k, is_kf, loss, LanFecMode::High);
        const auto auto_m = LanFecPolicy::compute_parity_shards(
            k, is_kf, loss, LanFecMode::Auto);
        CHECK(high_m >= auto_m);
        CHECK(static_cast<std::size_t>(k) + high_m <= kMaxFecTotalShards);
        CHECK(high_m <= kMaxLanFecParityShards);
      }
    }
  }

  // Systematic Cauchy encode + fast path + multi-shard recovery.
  const std::size_t k = 12;
  const std::size_t m = 4;
  const std::size_t sz = 257;
  std::vector<std::vector<std::uint8_t>> orig(k, std::vector<std::uint8_t>(sz));
  for (std::size_t i = 0; i < k; ++i) {
    for (std::size_t j = 0; j < sz; ++j) {
      orig[i][j] = static_cast<std::uint8_t>((i * 37 + j * 13 + 7) & 0xFF);
    }
  }

  std::vector<std::vector<std::uint8_t>> shards(k + m,
                                                std::vector<std::uint8_t>(sz));
  for (std::size_t i = 0; i < k; ++i) {
    shards[i] = orig[i];
  }
  std::vector<std::span<const std::uint8_t>> data_spans(k);
  for (std::size_t i = 0; i < k; ++i) data_spans[i] = shards[i];
  std::vector<std::span<std::uint8_t>> parity_spans(m);
  for (std::size_t i = 0; i < m; ++i) parity_spans[i] = shards[k + i];
  CHECK(encode_parity(data_spans, parity_spans, sz));

  // Zero-loss fast path.
  {
    std::vector<std::span<std::uint8_t>> all_spans(k + m);
    for (std::size_t i = 0; i < k + m; ++i) all_spans[i] = shards[i];
    std::array<bool, k + m> present{};
    present.fill(true);
    FecDecodeStats st{};
    CHECK(decode_missing(all_spans, present, k, m, sz, &st));
    CHECK(st.used_fast_path);
    CHECK_EQ(st.recovered_shards, 0U);
  }

  // Drop 4 data shards (indices 0, 3, 7, 11) and recover using all 4 parity shards.
  {
    auto work = shards;
    std::array<bool, k + m> present{};
    present.fill(true);
    for (std::size_t idx : {0U, 3U, 7U, 11U}) {
      std::fill(work[idx].begin(), work[idx].end(), 0);
      present[idx] = false;
    }
    std::vector<std::span<std::uint8_t>> all_spans(k + m);
    for (std::size_t i = 0; i < k + m; ++i) all_spans[i] = work[i];
    FecDecodeStats st{};
    CHECK(decode_missing(all_spans, present, k, m, sz, &st));
    CHECK(!st.used_fast_path);
    CHECK_EQ(st.recovered_shards, 4U);
    for (std::size_t i = 0; i < k; ++i) {
      CHECK(work[i] == orig[i]);
    }
  }

  // Drop 5 shards (> m) -> must fail.
  {
    auto work = shards;
    std::array<bool, k + m> present{};
    present.fill(true);
    for (std::size_t idx : {0U, 1U, 2U, 3U, 4U}) {
      present[idx] = false;
    }
    std::vector<std::span<std::uint8_t>> all_spans(k + m);
    for (std::size_t i = 0; i < k + m; ++i) all_spans[i] = work[i];
    CHECK(!decode_missing(all_spans, present, k, m, sz));
  }
}

void test_udp_video_plane_loss_simulation() {
  std::array<std::uint8_t, 32> key{};
  for (std::size_t i = 0; i < 32; ++i) key[i] = static_cast<std::uint8_t>(i + 1);
  const std::uint32_t nonce = 0xCAFEBABEU;
  const std::uint32_t stream_id = 42;

  LanVideoFragmenter frag(key, nonce, stream_id, 1, 1200);

  // >240KB frame must return ExceedsUdpBlockLimit.
  {
    std::vector<std::uint8_t> huge(240'001, 0xAB);
    const auto r = frag.fragment_and_encrypt(huge, 1, 1000, true, false, 0,
                                             LanFecMode::Auto);
    CHECK_EQ(r.status, LanFragmentStatus::ExceedsUdpBlockLimit);
  }

  // Default shard payload is 1260B (Wi-Fi/PPPoE/VLAN MTU-safe: 1260 + 36 + 16 + 8 + 20 = 1340).
  static_assert(kDefaultLanShardPayload == 1260);
  static_assert(kDefaultLanShardPayload + kLanVideoShardHeaderSize +
                    kLanVideoShardTagSize + 8 + 20 <
                1500);
  static_assert(kMaxInFlightLanVideoFrames == 8);

  // Pacing check: <=kLanPacingShardThreshold shards -> 0; >threshold -> evenly spread within kLanPacingMaxSpreadUs.
  {
    std::vector<std::uint8_t> small_frame(6000, 0x11);
    const auto rs = frag.fragment_and_encrypt(small_frame, 1, 1000, false, false,
                                              0, LanFecMode::Auto);
    CHECK_EQ(rs.status, LanFragmentStatus::Ok);
    CHECK_EQ(rs.pacing_interval_us, 0U);

    std::vector<std::uint8_t> big_frame(30'000, 0x22);
    const auto rb = frag.fragment_and_encrypt(big_frame, 2, 2000, true, false,
                                              0, LanFecMode::Auto);
    CHECK_EQ(rb.status, LanFragmentStatus::Ok);
    CHECK(rb.datagrams.size() > kLanPacingShardThreshold);
    CHECK(rb.pacing_interval_us > 0);
    CHECK(rb.pacing_interval_us * (rb.datagrams.size() - 1) <=
          kLanPacingMaxSpreadUs);
  }

  // Loss simulation across 0%, 5%, 10%, 15%, 20% random packet loss + shuffle + duplicates.
  const std::array<int, 5> loss_pcts = {0, 5, 10, 15, 20};
  for (int pct : loss_pcts) {
    LanVideoReassembler reasm(key, nonce, stream_id, 1);
    // Self-contained xorshift64* PRNG for bit-identical sampling across libc++,
    // libstdc++, and MSVC STL.
    std::uint64_t rng_state =
        0x9E3779B97F4A7C15ULL ^
        (static_cast<std::uint64_t>(pct) * 0xBF58476D1CE4E5B9ULL);
    if (rng_state == 0) {
      rng_state = 0x9E3779B97F4A7C15ULL;
    }
    auto next_u64 = [&]() -> std::uint64_t {
      rng_state ^= rng_state >> 12;
      rng_state ^= rng_state << 25;
      rng_state ^= rng_state >> 27;
      return rng_state * 0x2545F4914F6CDD1DULL;
    };

    const std::uint32_t total_frames = 100;
    std::uint32_t delivered = 0;
    std::uint32_t expected_recoverable = 0;
    std::uint64_t expected_unrecoverable = 0;
    std::uint64_t now_us = 100'000;

    for (std::uint32_t f = 1; f <= total_frames; ++f) {
      const bool is_kf = (f % 10 == 1);
      std::vector<std::uint8_t> frame(is_kf ? 24'000 : 12'000);
      for (std::size_t b = 0; b < frame.size(); ++b) {
        frame[b] = static_cast<std::uint8_t>((f * 17 + b * 31) & 0xFF);
      }

      const std::uint32_t loss_ppm = static_cast<std::uint32_t>(pct) * 10'000U;
      const LanFecMode mode = (pct >= 15) ? LanFecMode::High : LanFecMode::Auto;
      const auto fr = frag.fragment_and_encrypt(frame, f, now_us, is_kf, false,
                                                loss_ppm, mode);
      CHECK_EQ(fr.status, LanFragmentStatus::Ok);

      std::vector<std::vector<std::uint8_t>> transit;
      for (const auto& dgram : fr.datagrams) {
        if (pct == 0 ||
            (next_u64() % 100ULL) >= static_cast<std::uint64_t>(pct)) {
          transit.push_back(dgram);
        }
      }
      const std::size_t survived_unique = transit.size();

      // For >0% loss, Fisher-Yates shuffle & inject duplicate shard to verify
      // out-of-order + dedup. For 0% loss, preserve send order for fast path.
      if (pct > 0 && transit.size() > 1) {
        for (std::size_t i = transit.size() - 1; i > 0; --i) {
          const std::size_t j = static_cast<std::size_t>(
              next_u64() % static_cast<std::uint64_t>(i + 1));
          std::swap(transit[i], transit[j]);
        }
      }
      if (!transit.empty()) {
        transit.push_back(transit.front());
      }

      bool got_frame = false;
      for (const auto& dgram : transit) {
        const auto res = reasm.feed_datagram(dgram, now_us + 200);
        if (res.status == LanReassembleStatus::Completed) {
          CHECK(res.frame.has_value());
          CHECK(res.frame->payload == frame);
          if (pct == 0) {
            CHECK(res.used_fast_path);
          }
          got_frame = true;
        }
      }

      const bool recoverable = (survived_unique >= fr.data_shards);
      CHECK_EQ(got_frame, recoverable);
      if (recoverable) {
        ++expected_recoverable;
      } else if (survived_unique > 0) {
        ++expected_unrecoverable;
      }

      if (got_frame) {
        ++delivered;
      } else {
        (void)reasm.expire_stale_frames(now_us + 30'000, 16'666);
      }
      now_us += 16'666;
    }

    std::printf("[SIM] loss=%2d%% delivered=%u/%u fast_path=%llu fec_rec=%llu unrec=%llu\n",
                pct, delivered, total_frames,
                static_cast<unsigned long long>(reasm.stats().fast_path_frames),
                static_cast<unsigned long long>(reasm.stats().fec_recovered_frames),
                static_cast<unsigned long long>(reasm.stats().unrecoverable_frames));

    CHECK_EQ(delivered, expected_recoverable);
    CHECK_EQ(reasm.stats().unrecoverable_frames, expected_unrecoverable);

    if (pct == 0) {
      CHECK_EQ(delivered, total_frames);
      CHECK_EQ(reasm.stats().fast_path_frames, total_frames);
      CHECK_EQ(reasm.stats().fec_recovered_frames, 0U);
    } else if (pct <= 10) {
      CHECK(delivered >= 90);
    } else if (pct == 15) {
      CHECK(delivered >= 80);
    } else {
      CHECK(delivered >= 65);
    }
  }

  // Tampered shard, stale stream_id, 25ms expire, and 250ms IDR throttle.
  {
    LanVideoReassembler reasm(key, nonce, stream_id, 1);
    std::vector<std::uint8_t> frame(12'000, 0x7E);
    const auto fr = frag.fragment_and_encrypt(frame, 100, 500'000, false, false,
                                              0, LanFecMode::Auto);
    CHECK_EQ(fr.status, LanFragmentStatus::Ok);

    // Tamper 1 byte -> rejected.
    auto bad = fr.datagrams[0];
    bad.back() ^= 0xFF;
    CHECK_EQ(reasm.feed_datagram(bad, 500'100).status,
             LanReassembleStatus::Dropped);
    CHECK_EQ(reasm.stats().rejected_shards, 1U);
    CHECK_EQ(reasm.stats().accepted_datagrams, 0U);
    CHECK_EQ(reasm.stats().accepted_bytes, 0U);

    // Feed only 1 valid shard, then expire after 25ms -> triggers IDR once.
    CHECK_EQ(reasm.feed_datagram(fr.datagrams[0], 500'100).status,
             LanReassembleStatus::Incomplete);
    CHECK_EQ(reasm.stats().accepted_datagrams, 1U);
    CHECK_EQ(reasm.stats().accepted_bytes, fr.datagrams[0].size());
    CHECK_EQ(reasm.stats().accepted_data_bytes, fr.datagrams[0].size());
    CHECK_EQ(reasm.stats().accepted_fec_bytes, 0U);
    CHECK(!reasm.expire_stale_frames(530'000, 16'666));
    CHECK(reasm.expire_stale_frames(536'000, 16'666));
    CHECK_EQ(reasm.stats().unrecoverable_frames, 1U);

    // Another expiry within 250ms must be throttled (returns false).
    const auto fr2 = frag.fragment_and_encrypt(frame, 101, 550'000, false,
                                               false, 0, LanFecMode::Auto);
    CHECK_EQ(reasm.feed_datagram(fr2.datagrams[0], 550'100).status,
             LanReassembleStatus::Incomplete);
    CHECK_EQ(reasm.stats().accepted_datagrams, 2U);
    CHECK_EQ(reasm.stats().accepted_bytes,
             fr.datagrams[0].size() + fr2.datagrams[0].size());
    CHECK(!reasm.expire_stale_frames(590'000, 16'666));

    // After 250ms has elapsed since 536'000 (> 786'000), IDR fires again.
    const auto fr3 = frag.fragment_and_encrypt(frame, 102, 800'000, false,
                                               false, 0, LanFecMode::Auto);
    CHECK_EQ(reasm.feed_datagram(fr3.datagrams[0], 800'100).status,
             LanReassembleStatus::Incomplete);
    CHECK(reasm.expire_stale_frames(840'000, 16'666));

    // Stale stream_id after reset_stream is dropped.
    reasm.reset_stream(stream_id + 1, 2);
    CHECK_EQ(reasm.feed_datagram(fr.datagrams[0], 900'000).status,
             LanReassembleStatus::Dropped);
  }

  // AIMD ABR controller (25ms jitter threshold, 0.85x cut, 4 good windows +10%).
  {
    LanAbrController abr(20'000, 40'000, 6'000);
    LanTransportFeedbackMessage bad_fb;
    bad_fb.loss_ppm = 45'000;
    bad_fb.jitter_us = 10'000;

    // 1 bad window does not cut yet.
    CHECK_EQ(abr.update(bad_fb), 20'000U);
    // 2nd consecutive bad window cuts by 0.85x (17/20) -> 17,000.
    CHECK_EQ(abr.update(bad_fb), 17'000U);

    // 4 consecutive good windows (~1s) -> +10% (18,700).
    LanTransportFeedbackMessage good_fb;
    good_fb.loss_ppm = 1'000;
    good_fb.jitter_us = 2'000;
    for (int i = 0; i < 3; ++i) {
      CHECK_EQ(abr.update(good_fb), 17'000U);
    }
    CHECK_EQ(abr.update(good_fb), 18'700U);

    // Jitter between 15ms and 25ms must not trigger a bad window on Wi-Fi.
    LanTransportFeedbackMessage mild_jitter_fb;
    mild_jitter_fb.loss_ppm = 0;
    mild_jitter_fb.jitter_us = 20'000;
    mild_jitter_fb.rx_bitrate_kbps = 18'700;
    CHECK_EQ(abr.update(mild_jitter_fb), 18'700U);
    CHECK_EQ(abr.update(mild_jitter_fb), 18'700U);
  }
}

void test_lan_feedback_order_and_abr() {
  // Feed the actual fragmenter, reassembler, wire codec and controller. A
  // transport can be lossless even when the decoder needed a parity shard.
  for (const std::size_t k : {1U, 3U}) {
    for (const bool parity_first : {false, true}) {
      LanVideoFragmenter tx({}, 1, 1);
      LanVideoReassembler rx({}, 1, 1);
      LanAbrController abr(24000, 80000);
      std::vector<std::uint8_t> payload(1200 * k - 10, 0x61);
      std::uint32_t loss = 0;
      std::uint32_t seq = 0;
      for (unsigned w = 0; w < 4; ++w) {
        for (unsigned n = 0; n < 36; ++n) {
          const auto now = 250000ULL * w + n * 6944ULL;
          const auto f = tx.fragment_and_encrypt(
              payload, ++seq, now, false, false, loss, LanFecMode::Auto);
          const std::size_t expected_m = (k >= 2U) ? 2U : 1U;
          CHECK_EQ(f.data_shards, k);
          CHECK_EQ(f.parity_shards, expected_m);
          const std::size_t total = k + expected_m;
          for (std::size_t i = 0; i < total; ++i) {
            const auto index = parity_first ? (total - 1U - i) : i;
            const auto r = rx.feed_datagram(f.datagrams[index], now + i);
            CHECK_EQ(r.frame.has_value(), i + 1 == k);
            if (r.frame) {
              CHECK_EQ(r.frame->payload, payload);
              CHECK_EQ(r.frame->recovered_by_fec, parity_first);
            }
          }
        }
        const auto fb = rx.take_window_feedback(0, 5000);
        loss = fb.loss_ppm;
        CHECK_EQ(loss, 0U);
        CHECK_EQ(fb.fec_recovered_frames, parity_first ? 36U : 0U);
        CHECK_EQ(fb.unrecoverable_frames, 0U);
        const auto wire = encode_lan_transport_feedback(fb);
        const auto decoded = decode_lan_transport_feedback(wire.value());
        CHECK_EQ(abr.update(decoded.value()), w == 3 ? 26400U : 24000U);
      }
      const std::size_t expected_m = (k >= 2U) ? 2U : 1U;
      CHECK_EQ(rx.stats().completed_frames, 144U);
      CHECK_EQ(rx.stats().received_shards, 144U * (k + expected_m));
      CHECK_EQ(rx.stats().expected_shards, rx.stats().received_shards);
    }
  }
}

void test_lan_missing_udp_reference() {
  LanVideoFragmenter tx({}, 1, 1);
  LanVideoReassembler rx({}, 1, 1);
  const std::vector<std::uint8_t> payload(800, 0x41);
  auto receive = [&](std::uint32_t seq, std::uint64_t now, bool key = false) {
    const auto f = tx.fragment_and_encrypt(
        payload, seq, now, key, false, 0, LanFecMode::Off);
    return rx.feed_datagram(f.datagrams.front(), now);
  };
  CHECK(!receive(0xffff'ffffU, 1000).should_request_idr);
  CHECK(!receive(0, 8000).should_request_idr);
  (void)rx.take_window_feedback(0, 500);
  // No shard of either preceding frame arrived. Don't invent shard counts.
  CHECK(receive(3, 29000).should_request_idr);
  CHECK(!receive(2, 30000).frame);
  CHECK(!receive(5, 43000).should_request_idr);  // 250 ms throttle
  const auto fb = rx.take_window_feedback(0, 500);
  CHECK_EQ(fb.unrecoverable_frames, 3U);
  CHECK_EQ(fb.loss_ppm, 0U);
  CHECK_EQ(rx.stats().expected_shards, 4U);
  CHECK(!receive(7, 320000, true).should_request_idr);
  CHECK_EQ(rx.stats().unrecoverable_frames, 4U);
  CHECK(receive(9, 335000).should_request_idr);
  rx.note_tcp_frame();
  CHECK(!receive(11, 650000).should_request_idr);
  CHECK_EQ(rx.stats().unrecoverable_frames, 5U);
  CHECK(!receive(10, 660000).frame);  // TCP didn't reset replay checks.
  // One completely absent frame and one partial frame count once each.
  const auto partial = tx.fragment_and_encrypt(
      std::vector<std::uint8_t>(1800, 0x41), 13, 670000, false, false, 0,
      LanFecMode::Off);
  CHECK(!rx.feed_datagram(partial.datagrams.front(), 670000).frame);
  CHECK(receive(14, 677000).should_request_idr);
  CHECK_EQ(rx.stats().unrecoverable_frames, 7U);
}

void test_lan_feedback_loss_and_windows() {
  LanVideoFragmenter tx({}, 1, 1);
  LanVideoReassembler rx({}, 1, 1);
  LanAbrController abr(24000, 80000);
  const std::vector<std::uint8_t> payload(3000, 0x31);
  std::uint32_t seq = 0;
  const auto make = [&](std::uint64_t now, LanFecMode mode) {
    return tx.fragment_and_encrypt(payload, ++seq, now, false, false, 0, mode);
  };

  // Data, duplicates and the final shard straddle multiple sample boundaries.
  // With 1260B shards and 2-parity Wi-Fi floor: 3000B -> k=3, m=2 (5 shards).
  auto f = make(250000, LanFecMode::Auto);
  CHECK_EQ(f.data_shards, 3U);
  CHECK_EQ(f.parity_shards, 2U);
  (void)rx.feed_datagram(f.datagrams[1], 250000);
  (void)rx.feed_datagram(f.datagrams[1], 250001);
  (void)rx.feed_datagram(f.datagrams[0], 250002);
  CHECK_EQ(rx.take_window_feedback(0, 90).loss_ppm, 0U);
  CHECK(rx.feed_datagram(f.datagrams[2], 250003).frame.has_value());
  CHECK_EQ(rx.take_window_feedback(0, 40).loss_ppm, 0U);
  (void)rx.feed_datagram(f.datagrams[2], 250004);
  auto corrupt = f.datagrams[3];
  corrupt.back() ^= 1;
  (void)rx.feed_datagram(corrupt, 250005);
  CHECK_EQ(rx.stats().duplicate_shards, 2U);
  CHECK_EQ(rx.stats().rejected_shards, 1U);
  auto next = make(256000, LanFecMode::Off);
  (void)rx.feed_datagram(next.datagrams[2], 256000);
  (void)rx.feed_datagram(next.datagrams[1], 256001);
  CHECK(rx.feed_datagram(next.datagrams[0], 256002).frame.has_value());
  CHECK(!rx.feed_datagram(f.datagrams[3], 256003).frame.has_value());
  (void)rx.feed_datagram(f.datagrams[3], 256004);
  (void)rx.feed_datagram(f.datagrams[4], 256005);
  CHECK_EQ(rx.take_window_feedback(0, 100).loss_ppm, 0U);
  CHECK_EQ(rx.stats().received_shards, 8U);
  CHECK_EQ(rx.stats().expected_shards, 8U);

  // Actual loss, first data then parity. Recovery still produces a frame,
  // and both losses count after the bounded accounting grace period.
  for (unsigned w = 0; w < 2; ++w) {
    const auto now = 500000ULL + w * 250000ULL;
    f = make(now, LanFecMode::Auto);
    const unsigned missing = w == 0 ? 0 : 3;
    for (unsigned i = 0; i < 5; ++i) {
      if (i != missing) (void)rx.feed_datagram(f.datagrams[i], now);
    }
    CHECK(!rx.expire_stale_frames(now + 31000, 6944));
    const auto fb = rx.take_window_feedback(0, 100);
    CHECK_EQ(fb.loss_ppm, 200000U);
    CHECK_EQ(fb.fec_recovered_frames, w == 0 ? 1U : 0U);
    CHECK_EQ(fb.unrecoverable_frames, 0U);
    CHECK_EQ(abr.update(fb), w == 0 ? 24000U : 20400U);
    CHECK(!rx.feed_datagram(f.datagrams[missing], now + 32000).frame);
  }
  CHECK_EQ(rx.stats().completed_frames, 4U);
  CHECK_EQ(rx.stats().received_shards, 16U);
  CHECK_EQ(rx.stats().expected_shards, 18U);

  // Empty windows (including stale jitter) cannot raise or lower the target.
  for (int i = 0; i < 6; ++i) {
    auto fb = rx.take_window_feedback(0, 0);
    if (i >= 4) fb.jitter_us = 30000;
    CHECK_EQ(abr.update(fb), 20400U);
  }
  for (unsigned w = 0; w < 4; ++w) {
    const auto now = 1000000ULL + w * 250000ULL;
    f = make(now, LanFecMode::Off);
    (void)rx.feed_datagram(f.datagrams[0], now);
    (void)rx.feed_datagram(f.datagrams[1], now);
    CHECK_EQ(rx.take_window_feedback(0, 80).loss_ppm, 0U);
    CHECK(rx.feed_datagram(f.datagrams[2], now + 1).frame.has_value());
    const auto fb = rx.take_window_feedback(0, 40);
    CHECK_EQ(fb.loss_ppm, 0U);
    CHECK_EQ(abr.update(fb), w == 3 ? 22440U : 20400U);
  }

  // Timeout without FEC must charge 1/3 once, even if the last data arrives.
  // Floor at 144Hz is 25ms, so 15ms does not expire yet while 26ms does.
  f = make(4000000, LanFecMode::Off);
  (void)rx.feed_datagram(f.datagrams[0], 4000000);
  (void)rx.feed_datagram(f.datagrams[1], 4000000);
  (void)rx.take_window_feedback(0, 80);
  CHECK(!rx.expire_stale_frames(4015000, 6944));
  CHECK(rx.expire_stale_frames(4026000, 6944));
  const auto fb = rx.take_window_feedback(0, 0);
  CHECK_EQ(fb.loss_ppm, 333333U);
  CHECK_EQ(fb.unrecoverable_frames, 1U);
  (void)rx.feed_datagram(f.datagrams[2], 4027000);
  (void)rx.expire_stale_frames(4060000, 6944);
  CHECK_EQ(rx.stats().unrecoverable_frames, 1U);

  // Reset discards in-flight masks, pending loss samples and stale jitter.
  f = make(4100000, LanFecMode::Auto);
  (void)rx.feed_datagram(f.datagrams[3], 4100000);
  (void)rx.feed_datagram(f.datagrams[1], 4100001);
  CHECK(rx.feed_datagram(f.datagrams[2], 4100002).frame.has_value());
  CHECK(!rx.has_window_samples());
  rx.reset_stream(2, 0);
  CHECK(!rx.feed_datagram(f.datagrams[0], 4100010).frame);
  (void)rx.expire_stale_frames(4200000, 6944);
  CHECK(!rx.has_window_samples());
  CHECK_EQ(rx.stats().jitter_us, 0U);
  CHECK_EQ(rx.take_window_feedback(0, 0).fec_recovered_frames, 0U);
}

// ============================================================================
// 5. Protocol 0x1B / 0x1C Validation & DeviceTransportArbiter
// ============================================================================

void test_simd_gf256_bit_exact() {
  // Verify gf256_mul & gf256_inv algebraic identities for all 256 elements.
  for (int a = 0; a < 256; ++a) {
    CHECK_EQ(gf256_mul(static_cast<std::uint8_t>(a), 0), 0U);
    CHECK_EQ(gf256_mul(static_cast<std::uint8_t>(a), 1),
             static_cast<std::uint8_t>(a));
    if (a != 0) {
      const std::uint8_t inv = gf256_inv(static_cast<std::uint8_t>(a));
      CHECK_EQ(gf256_mul(static_cast<std::uint8_t>(a), inv), 1U);
    }
  }

  // Reference scalar Cauchy parity encoder using gf256_mul directly.
  const auto ref_cauchy = [](std::size_t k, std::size_t r, std::size_t c) {
    return gf256_inv(static_cast<std::uint8_t>((k + r) ^ c));
  };

  // Test across unaligned sizes, exact SIMD boundaries, and MTU payload size.
  const std::array<std::size_t, 12> sizes = {1, 7, 15, 16, 17, 31,
                                             32, 33, 63, 64, 65, 1380};
  for (std::size_t sz : sizes) {
    const std::size_t k = 16;
    const std::size_t m = 5;
    std::vector<std::vector<std::uint8_t>> orig(k, std::vector<std::uint8_t>(sz));
    for (std::size_t i = 0; i < k; ++i) {
      for (std::size_t j = 0; j < sz; ++j) {
        orig[i][j] = static_cast<std::uint8_t>((i * 53 + j * 29 + 11) & 0xFF);
      }
    }

    std::vector<std::vector<std::uint8_t>> shards(k + m,
                                                  std::vector<std::uint8_t>(sz));
    for (std::size_t i = 0; i < k; ++i) {
      shards[i] = orig[i];
    }
    std::vector<std::span<const std::uint8_t>> data_spans(k);
    for (std::size_t i = 0; i < k; ++i) data_spans[i] = shards[i];
    std::vector<std::span<std::uint8_t>> parity_spans(m);
    for (std::size_t r = 0; r < m; ++r) parity_spans[r] = shards[k + r];
    CHECK(encode_parity(data_spans, parity_spans, sz));

    // Bit-exact check against pure scalar reference.
    for (std::size_t r = 0; r < m; ++r) {
      for (std::size_t j = 0; j < sz; ++j) {
        std::uint8_t expected = 0;
        for (std::size_t c = 0; c < k; ++c) {
          expected ^= gf256_mul(ref_cauchy(k, r, c), orig[c][j]);
        }
        CHECK_EQ(shards[k + r][j], expected);
      }
    }

    // Recover m dropped data shards using all m parity shards.
    auto work = shards;
    std::array<bool, k + m> present{};
    present.fill(true);
    for (std::size_t idx : {0U, 3U, 8U, 12U, 15U}) {
      std::fill(work[idx].begin(), work[idx].end(), 0xEE);
      present[idx] = false;
    }
    std::vector<std::span<std::uint8_t>> all_spans(k + m);
    for (std::size_t i = 0; i < k + m; ++i) all_spans[i] = work[i];
    FecDecodeStats st{};
    CHECK(decode_missing(all_spans, present, k, m, sz, &st));
    CHECK(!st.used_fast_path);
    CHECK_EQ(st.recovered_shards, m);
    for (std::size_t i = 0; i < k; ++i) {
      CHECK(work[i] == orig[i]);
    }
  }

  // Test k = 32 (stack matrix boundary) and k = 80 (TLS matrix path).
  for (std::size_t k : {std::size_t{32}, std::size_t{80}}) {
    const std::size_t m = 4;
    const std::size_t sz = 1380;
    std::vector<std::vector<std::uint8_t>> shards(k + m,
                                                  std::vector<std::uint8_t>(sz));
    for (std::size_t i = 0; i < k; ++i) {
      for (std::size_t j = 0; j < sz; ++j) {
        shards[i][j] = static_cast<std::uint8_t>((i * 41 + j * 17 + 3) & 0xFF);
      }
    }
    auto orig = shards;
    std::vector<std::span<const std::uint8_t>> data_spans(k);
    for (std::size_t i = 0; i < k; ++i) data_spans[i] = shards[i];
    std::vector<std::span<std::uint8_t>> parity_spans(m);
    for (std::size_t r = 0; r < m; ++r) parity_spans[r] = shards[k + r];
    CHECK(encode_parity(data_spans, parity_spans, sz));

    bool present_arr[kMaxFecTotalShards]{};
    std::fill_n(present_arr, k + m, true);
    for (std::size_t idx : {std::size_t{1}, k / 3, k / 2, k - 1}) {
      std::fill(shards[idx].begin(), shards[idx].end(), 0);
      present_arr[idx] = false;
    }
    std::vector<std::span<std::uint8_t>> all_spans(k + m);
    for (std::size_t i = 0; i < k + m; ++i) all_spans[i] = shards[i];
    FecDecodeStats st{};
    CHECK(decode_missing(all_spans, std::span<const bool>(present_arr, k + m), k,
                         m, sz, &st));
    CHECK(!st.used_fast_path);
    CHECK_EQ(st.recovered_shards, 4U);
    for (std::size_t i = 0; i < k; ++i) {
      CHECK(shards[i] == orig[i]);
    }
  }
}

void test_chacha20_multiblock_vectors() {
  // Independent scalar RFC 8439 ChaCha20 XOR reference.
  auto ref_load_le32 = [](const std::uint8_t* p) -> std::uint32_t {
    return static_cast<std::uint32_t>(p[0]) |
           (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) |
           (static_cast<std::uint32_t>(p[3]) << 24);
  };
  auto ref_rotl = [](std::uint32_t x, std::uint32_t n) -> std::uint32_t {
    return (x << n) | (x >> (32u - n));
  };
  auto ref_qr = [&](std::uint32_t& a, std::uint32_t& b, std::uint32_t& c,
                    std::uint32_t& d) {
    a += b; d ^= a; d = ref_rotl(d, 16);
    c += d; b ^= c; b = ref_rotl(b, 12);
    a += b; d ^= a; d = ref_rotl(d, 8);
    c += d; b ^= c; b = ref_rotl(b, 7);
  };
  auto ref_chacha20_xor = [&](const std::array<std::uint8_t, 32>& key,
                              const std::array<std::uint8_t, 12>& nonce,
                              std::uint32_t ctr,
                              std::span<const std::uint8_t> pt) {
    std::vector<std::uint8_t> out(pt.size());
    for (std::size_t off = 0; off < pt.size(); off += 64, ++ctr) {
      std::uint32_t s[16] = {
          0x61707865u, 0x3320646eu, 0x79622d32u, 0x6b206574u,
          ref_load_le32(key.data() + 0),  ref_load_le32(key.data() + 4),
          ref_load_le32(key.data() + 8),  ref_load_le32(key.data() + 12),
          ref_load_le32(key.data() + 16), ref_load_le32(key.data() + 20),
          ref_load_le32(key.data() + 24), ref_load_le32(key.data() + 28),
          ctr,
          ref_load_le32(nonce.data() + 0), ref_load_le32(nonce.data() + 4),
          ref_load_le32(nonce.data() + 8),
      };
      std::uint32_t w[16];
      std::memcpy(w, s, sizeof(s));
      for (int i = 0; i < 10; ++i) {
        ref_qr(w[0], w[4], w[8], w[12]);
        ref_qr(w[1], w[5], w[9], w[13]);
        ref_qr(w[2], w[6], w[10], w[14]);
        ref_qr(w[3], w[7], w[11], w[15]);
        ref_qr(w[0], w[5], w[10], w[15]);
        ref_qr(w[1], w[6], w[11], w[12]);
        ref_qr(w[2], w[7], w[8], w[13]);
        ref_qr(w[3], w[4], w[9], w[14]);
      }
      std::uint8_t ks[64]{};
      for (int i = 0; i < 16; ++i) {
        const std::uint32_t v = w[i] + s[i];
        ks[i * 4 + 0] = static_cast<std::uint8_t>(v & 0xffu);
        ks[i * 4 + 1] = static_cast<std::uint8_t>((v >> 8) & 0xffu);
        ks[i * 4 + 2] = static_cast<std::uint8_t>((v >> 16) & 0xffu);
        ks[i * 4 + 3] = static_cast<std::uint8_t>((v >> 24) & 0xffu);
      }
      const std::size_t take = std::min<std::size_t>(64, pt.size() - off);
      for (std::size_t i = 0; i < take; ++i) {
        out[off + i] = static_cast<std::uint8_t>(pt[off + i] ^ ks[i]);
      }
    }
    return out;
  };

  std::array<std::uint8_t, 32> key{};
  for (std::size_t i = 0; i < 32; ++i) key[i] = static_cast<std::uint8_t>(i * 7 + 3);
  std::array<std::uint8_t, 12> nonce{};
  for (std::size_t i = 0; i < 12; ++i) nonce[i] = static_cast<std::uint8_t>(0xA0 + i);
  const auto aad = as_bytes("simd-chacha20-aad");

  const std::array<std::size_t, 15> lengths = {
      0, 1, 15, 16, 63, 64, 65, 255, 256, 257, 511, 512, 1024, 1380, 4096};
  for (std::size_t len : lengths) {
    std::vector<std::uint8_t> pt(len);
    for (std::size_t i = 0; i < len; ++i) {
      pt[i] = static_cast<std::uint8_t>((i * 37 + len * 13 + 5) & 0xFF);
    }
    const auto expected_ct = ref_chacha20_xor(key, nonce, 1u, pt);
    std::vector<std::uint8_t> ct(len);
    std::array<std::uint8_t, 16> tag{};
    aead_seal(key, nonce, aad, pt, ct, tag);
    CHECK(ct == expected_ct);

    std::vector<std::uint8_t> dec(len, 0x55);
    CHECK(aead_open(key, nonce, aad, ct, tag, dec));
    CHECK(dec == pt);

    // In-place encrypt & decrypt check.
    std::vector<std::uint8_t> inplace = pt;
    std::array<std::uint8_t, 16> tag2{};
    aead_seal(key, nonce, aad, inplace, inplace, tag2);
    CHECK(inplace == expected_ct);
    CHECK(tag2 == tag);
    CHECK(aead_open(key, nonce, aad, inplace, tag2, inplace));
    CHECK(inplace == pt);
  }
}

void test_multiblock_udp_v2() {
  // Capability flag & config roundtrip.
  CHECK_EQ(kLanVideoConfigFlagMultiBlockUdp, 0x04U);
  CHECK((kLanVideoConfigValidFlagsMask & kLanVideoConfigFlagMultiBlockUdp) != 0);
  LanVideoConfigMessage cfg;
  cfg.flags = kLanVideoConfigFlagAck | kLanVideoConfigFlagMultiBlockUdp;
  cfg.udp_port = 19821;
  cfg.max_shard_payload = kDefaultLanShardPayload;
  cfg.fec_mode = LanFecMode::Auto;
  cfg.key_epoch = 2;
  cfg.video_stream_id = 77;
  const auto enc_cfg = encode_lan_video_config(cfg);
  CHECK(enc_cfg.has_value());
  const auto dec_cfg = decode_lan_video_config(enc_cfg.value());
  CHECK(dec_cfg.has_value());
  CHECK(dec_cfg.value() == cfg);

  // MTU safety static checks for 36-byte v2 header.
  static_assert(kLanVideoShardHeaderSizeV2 == 36);
  static_assert(kDefaultLanShardPayload + kLanVideoShardHeaderSizeV2 +
                    kLanVideoShardTagSize + 8 + 20 <
                1500);
  static_assert(kTailscaleLanShardPayload + kLanVideoShardHeaderSizeV2 +
                    kLanVideoShardTagSize + 8 + 20 <
                1280);

  // Malformed v2 header rejections.
  {
    LanVideoShardHeader h;
    h.version = kLanVideoShardVersionV2;
    h.session_nonce = 123;
    h.video_stream_id = 456;
    h.frame_seq = 1;
    h.shard_index = 0;
    h.data_shards = 16;
    h.parity_shards = 4;
    h.frame_total_bytes = 50000;
    h.timestamp_us = 1000;
    h.block_index = 0;
    h.block_total = 2;
    h.block_payload_bytes = 20000;
    const auto raw = encode_shard_header_v2(h);
    const auto dec = decode_shard_header(raw);
    CHECK(dec.has_value());
    CHECK(dec.value() == h);

    // Truncated 35 bytes rejected.
    CHECK(!decode_shard_header(std::span<const std::uint8_t>(raw).first(35))
               .has_value());
    // block_total == 0 rejected.
    auto bad = raw;
    bad[33] = 0;
    CHECK(!decode_shard_header(bad).has_value());
    // block_total > 64 rejected.
    bad = raw;
    bad[33] = kMaxLanV2BlocksPerFrame + 1;
    CHECK(!decode_shard_header(bad).has_value());
    // block_index >= block_total rejected.
    bad = raw;
    bad[32] = 2;
    CHECK(!decode_shard_header(bad).has_value());
    // data_shards > 32 rejected for v2.
    bad = raw;
    bad[17] = kMaxLanV2BlockDataShards + 1;
    CHECK(!decode_shard_header(bad).has_value());
    // block_payload_bytes == 0 rejected.
    bad = raw;
    bad[34] = 0;
    bad[35] = 0;
    CHECK(!decode_shard_header(bad).has_value());
  }

  // Nonce uniqueness across blocks and disjointness from v1.
  {
    std::set<std::array<std::uint8_t, kAeadNonceSize>> seen;
    for (std::uint8_t b = 0; b < kMaxLanV2BlocksPerFrame; ++b) {
      for (std::uint8_t s = 0; s < 36; ++s) {
        const auto nv2 = build_shard_nonce_v2(0x11223344U, 1, 99, b, s);
        const auto nv1 = build_shard_nonce(0x11223344U, 1, 99, s);
        CHECK(nv2 != nv1);
        CHECK(seen.insert(nv2).second);
      }
    }
  }

  std::array<std::uint8_t, 32> key{};
  for (std::size_t i = 0; i < 32; ++i) key[i] = static_cast<std::uint8_t>(i + 9);
  const std::uint32_t session_nonce = 0xDEADBEEFU;
  const std::uint32_t stream_id = 77;

  LanVideoFragmenter frag(key, session_nonce, stream_id, 2,
                          kDefaultLanShardPayload);
  CHECK(!frag.multi_block_enabled());
  CHECK_EQ(frag.max_udp_frame_bytes(),
           static_cast<std::size_t>(kMaxLanDataShards) *
               kDefaultLanShardPayload);

  // Default v1 mode rejects 600 KB frame.
  std::vector<std::uint8_t> idr_600k(600 * 1024);
  for (std::size_t i = 0; i < idr_600k.size(); ++i) {
    idr_600k[i] = static_cast<std::uint8_t>((i * 29 + (i >> 8) * 17) & 0xFF);
  }
  CHECK_EQ(frag.fragment_and_encrypt(idr_600k, 1, 1000, true, false, 0,
                                     LanFecMode::Auto)
               .status,
           LanFragmentStatus::ExceedsUdpBlockLimit);

  // Enable v2 multi-block UDP.
  frag.set_multi_block_enabled(true);
  CHECK_EQ(frag.max_udp_frame_bytes(),
           static_cast<std::size_t>(kMaxLanV2BlocksPerFrame) *
               kMaxLanV2BlockDataShards * kDefaultLanShardPayload);

  // Oversized frame > max_udp_frame_bytes() still returns ExceedsUdpBlockLimit.
  {
    std::vector<std::uint8_t> too_big(frag.max_udp_frame_bytes() + 1, 0x77);
    CHECK_EQ(frag.fragment_and_encrypt(too_big, 1, 1000, true, false, 0,
                                       LanFecMode::Auto)
                 .status,
             LanFragmentStatus::ExceedsUdpBlockLimit);
  }

  // 1) 600 KB IDR keyframe: balanced blocks (<= 32 shards each), fast path,
  //    multi-block loss + out-of-order + duplicate recovery, and tamper reject.
  {
    const auto fr = frag.fragment_and_encrypt(idr_600k, 10, 100'000, true,
                                              false, 0, LanFecMode::Auto);
    CHECK_EQ(fr.status, LanFragmentStatus::Ok);
    CHECK(fr.block_count > 1);
    CHECK(fr.block_count <= kMaxLanV2BlocksPerFrame);
    CHECK(fr.total_data_shards > kMaxLanDataShards);

    // Every datagram must be v2 with data_shards <= 32 and MTU-safe size.
    for (const auto& d : fr.datagrams) {
      const auto h = decode_shard_header(d);
      CHECK(h.has_value());
      CHECK_EQ(h->version, kLanVideoShardVersionV2);
      CHECK(h->data_shards <= kMaxLanV2BlockDataShards);
      CHECK(d.size() + 8 + 20 < 1500);
    }

    // 0% loss fast path.
    {
      LanVideoReassembler reasm(key, session_nonce, stream_id, 2);
      bool completed = false;
      for (const auto& d : fr.datagrams) {
        const auto r = reasm.feed_datagram(d, 100'500);
        if (r.status == LanReassembleStatus::Completed) {
          CHECK(r.frame.has_value());
          CHECK(r.frame->payload == idr_600k);
          CHECK(!r.frame->recovered_by_fec);
          CHECK(r.used_fast_path);
          CHECK(r.frame->is_keyframe);
          completed = true;
        }
      }
      CHECK(completed);
      CHECK_EQ(reasm.stats().fast_path_frames, 1U);
      CHECK_EQ(reasm.stats().fec_recovered_frames, 0U);
    }

    // Multi-block loss (drop 2 data shards from EVERY block!) + full shuffle
    // + duplicates + tampered v2 header fields.
    {
      LanVideoReassembler reasm(key, session_nonce, stream_id, 2);

      // Tamper block_index, block_total, block_payload_bytes -> all rejected.
      for (std::size_t byte_pos : {std::size_t{32}, std::size_t{33},
                                   std::size_t{34}, std::size_t{35}}) {
        auto bad = fr.datagrams[0];
        bad[byte_pos] ^= 0x01;
        CHECK_EQ(reasm.feed_datagram(bad, 100'100).status,
                 LanReassembleStatus::Dropped);
      }
      CHECK_EQ(reasm.stats().rejected_shards, 4U);

      std::vector<std::vector<std::uint8_t>> transit;
      for (const auto& d : fr.datagrams) {
        const auto h = decode_shard_header(d);
        CHECK(h.has_value());
        // Drop data shards 0 and 1 in every single block (all recoverable
        // because keyframe Auto mode guarantees >= 2 parity shards per block).
        if (h->shard_index == 0 || h->shard_index == 1) {
          continue;
        }
        transit.push_back(d);
      }
      // Inject a duplicate of the first surviving shard.
      transit.push_back(transit.front());

      // Deterministic Fisher-Yates shuffle across all blocks.
      std::uint64_t rng = 0x123456789ABCDEF0ULL;
      auto next_u64 = [&]() {
        rng ^= rng >> 12;
        rng ^= rng << 25;
        rng ^= rng >> 27;
        return rng * 0x2545F4914F6CDD1DULL;
      };
      for (std::size_t i = transit.size() - 1; i > 0; --i) {
        const std::size_t j =
            static_cast<std::size_t>(next_u64() % (i + 1));
        std::swap(transit[i], transit[j]);
      }

      const auto t0 = std::chrono::steady_clock::now();
      bool completed = false;
      for (const auto& d : transit) {
        const auto r = reasm.feed_datagram(d, 101'000);
        if (r.status == LanReassembleStatus::Completed) {
          CHECK(r.frame.has_value());
          CHECK(r.frame->payload == idr_600k);
          CHECK(r.frame->recovered_by_fec);
          CHECK(!r.used_fast_path);
          completed = true;
        }
      }
      const auto t1 = std::chrono::steady_clock::now();
      const auto us =
          std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0)
              .count();
      std::printf("[V2] 600KB IDR blocks=%u data=%u parity=%u drop=2/block "
                  "total_rx=%lldus\n",
                  static_cast<unsigned>(fr.block_count),
                  static_cast<unsigned>(fr.total_data_shards),
                  static_cast<unsigned>(fr.total_parity_shards),
                  static_cast<long long>(us));
      CHECK(completed);
      CHECK_EQ(reasm.stats().fec_recovered_frames, 1U);
      CHECK_EQ(reasm.stats().duplicate_shards, 1U);
    }
  }

  // 2) 1.5 MB frame round-trip with multi-block packet loss + shuffle.
  {
    std::vector<std::uint8_t> big_1_5m(1536 * 1024);
    for (std::size_t i = 0; i < big_1_5m.size(); ++i) {
      big_1_5m[i] = static_cast<std::uint8_t>((i * 19 + (i >> 9) * 43) & 0xFF);
    }
    const auto fr = frag.fragment_and_encrypt(big_1_5m, 11, 200'000, true,
                                              false, 0, LanFecMode::Auto);
    CHECK_EQ(fr.status, LanFragmentStatus::Ok);
    CHECK(fr.block_count > 1);
    CHECK(fr.block_count <= kMaxLanV2BlocksPerFrame);

    std::vector<std::vector<std::uint8_t>> transit;
    for (const auto& d : fr.datagrams) {
      const auto h = decode_shard_header(d);
      CHECK(h.has_value());
      if (h->shard_index == static_cast<std::uint8_t>(h->block_index % h->data_shards)) {
        continue;  // drop 1 data shard per block at varying indices
      }
      transit.push_back(d);
    }
    std::reverse(transit.begin(), transit.end());

    LanVideoReassembler reasm(key, session_nonce, stream_id, 2);
    bool completed = false;
    for (const auto& d : transit) {
      const auto r = reasm.feed_datagram(d, 201'000);
      if (r.status == LanReassembleStatus::Completed) {
        CHECK(r.frame.has_value());
        CHECK(r.frame->payload == big_1_5m);
        CHECK(r.frame->recovered_by_fec);
        completed = true;
      }
    }
    CHECK(completed);
    std::printf("[V2] 1.5MB IDR blocks=%u data=%u parity=%u recovered=OK\n",
                static_cast<unsigned>(fr.block_count),
                static_cast<unsigned>(fr.total_data_shards),
                static_cast<unsigned>(fr.total_parity_shards));
  }

  // 3) Backward compatibility: single reassembler accepts v1, then v2, then v1.
  {
    LanVideoReassembler reasm(key, session_nonce, stream_id, 2);
    std::vector<std::uint8_t> small_v1(10'000, 0x33);
    std::vector<std::uint8_t> small_v2(12'000, 0x44);
    std::vector<std::uint8_t> small_v1_b(8'000, 0x55);

    frag.set_multi_block_enabled(false);
    const auto f1 = frag.fragment_and_encrypt(small_v1, 100, 300'000, false,
                                              false, 0, LanFecMode::Auto);
    CHECK_EQ(f1.status, LanFragmentStatus::Ok);
    CHECK_EQ(decode_shard_header(f1.datagrams[0])->version,
             kLanVideoShardVersion);

    frag.set_multi_block_enabled(true);
    const auto f2 = frag.fragment_and_encrypt(small_v2, 101, 316'000, false,
                                              false, 0, LanFecMode::Auto);
    CHECK_EQ(f2.status, LanFragmentStatus::Ok);
    CHECK_EQ(f2.block_count, 1);
    CHECK_EQ(decode_shard_header(f2.datagrams[0])->version,
             kLanVideoShardVersionV2);

    frag.set_multi_block_enabled(false);
    const auto f3 = frag.fragment_and_encrypt(small_v1_b, 102, 332'000, false,
                                              false, 0, LanFecMode::Auto);
    CHECK_EQ(f3.status, LanFragmentStatus::Ok);

    auto feed_all = [&](const LanFragmentResult& f,
                        const std::vector<std::uint8_t>& expected,
                        std::uint64_t ts) {
      bool done = false;
      for (const auto& d : f.datagrams) {
        const auto r = reasm.feed_datagram(d, ts);
        if (r.status == LanReassembleStatus::Completed) {
          CHECK(r.frame.has_value());
          CHECK(r.frame->payload == expected);
          done = true;
        }
      }
      CHECK(done);
    };
    feed_all(f1, small_v1, 300'100);
    feed_all(f2, small_v2, 316'100);
    feed_all(f3, small_v1_b, 332'100);
    CHECK_EQ(reasm.stats().completed_frames, 3U);
  }
}

void test_lan_reorder_grace_window() {
  std::array<std::uint8_t, 32> key{};
  for (std::size_t i = 0; i < key.size(); ++i) {
    key[i] = static_cast<std::uint8_t>(i + 3);
  }
  LanVideoFragmenter tx(key, 0x12345678U, 9, 1);

  // 1) Late data shard for N arrives 2ms after N+1 completes -> [N, N+1] in order,
  //    zero unrecoverable, no IDR request.
  {
    LanVideoReassembler rx(key, 0x12345678U, 9, 1);
    rx.set_reorder_grace_us(kDefaultLanReorderGraceUs);
    CHECK_EQ(rx.reorder_grace_us(), 12'000ULL);
    const std::vector<std::uint8_t> p1(4000, 0x11);
    const std::vector<std::uint8_t> p2(900, 0x22);
    const auto f1 = tx.fragment_and_encrypt(p1, 10, 10000, false, false, 0,
                                            LanFecMode::Auto);
    const auto f2 = tx.fragment_and_encrypt(p2, 11, 12000, false, false, 0,
                                            LanFecMode::Auto);
    CHECK(f1.data_shards >= 3);
    CHECK(f1.parity_shards >= 2);
    // Arrive all but last data shard of frame 10.
    for (std::size_t i = 0; i + 1 < f1.data_shards; ++i) {
      CHECK(!rx.feed_datagram(f1.datagrams[i], 10000 + i).frame.has_value());
    }
    // Frame 11 completes before frame 10 finishes -> must be held!
    const auto r_hold = rx.feed_datagram(f2.datagrams[0], 11000);
    CHECK_EQ(r_hold.status, LanReassembleStatus::Incomplete);
    CHECK(!r_hold.frame.has_value());
    CHECK(!r_hold.should_request_idr);
    // Late shard (parity or data) for held frame 11 must NOT duplicate-emit it.
    const auto r_dup = rx.feed_datagram(f2.datagrams[1], 11100);
    CHECK(!r_dup.frame.has_value());
    CHECK(r_dup.extra_frames.empty());
    // Frame 10's missing data shard arrives at 12000 (2ms <= 12ms grace).
    const auto r_done = rx.feed_datagram(f1.datagrams[f1.data_shards - 1], 12000);
    CHECK_EQ(r_done.status, LanReassembleStatus::Completed);
    CHECK(r_done.frame.has_value());
    CHECK_EQ(r_done.frame->frame_seq, 10U);
    CHECK_EQ(r_done.frame->payload, p1);
    CHECK_EQ(r_done.extra_frames.size(), 1U);
    CHECK_EQ(r_done.extra_frames[0].frame_seq, 11U);
    CHECK_EQ(r_done.extra_frames[0].payload, p2);
    CHECK(!r_done.should_request_idr);
    CHECK_EQ(rx.stats().unrecoverable_frames, 0U);
    CHECK_EQ(rx.stats().completed_frames, 2U);
  }

  // 2) RS-FEC recovery of N (2-shard burst loss) while N+1 is held -> [N, N+1]
  //    in order, fec_recovered_frames == 1, unrecoverable == 0.
  {
    LanVideoReassembler rx(key, 0x12345678U, 9, 1);
    rx.set_reorder_grace_us(kDefaultLanReorderGraceUs);
    const std::vector<std::uint8_t> p1(4000, 0x33);
    const std::vector<std::uint8_t> p2(900, 0x44);
    const auto f1 = tx.fragment_and_encrypt(p1, 20, 20000, false, false, 0,
                                            LanFecMode::Auto);
    const auto f2 = tx.fragment_and_encrypt(p2, 21, 22000, false, false, 0,
                                            LanFecMode::Auto);
    CHECK(f1.parity_shards >= 2U);
    // Drop data shards 0 and 1 of frame 20 (2-packet Wi-Fi burst loss!).
    for (std::size_t i = 2; i < f1.data_shards; ++i) {
      CHECK(!rx.feed_datagram(f1.datagrams[i], 20000).frame.has_value());
    }
    // Frame 21 completes first -> held.
    CHECK(!rx.feed_datagram(f2.datagrams[0], 21000).frame.has_value());
    // First parity shard arrives -> still 1 shard short.
    CHECK(!rx.feed_datagram(f1.datagrams[f1.data_shards], 21500).frame.has_value());
    // Second parity shard recovers frame 20 via RS-FEC and releases [20, 21]!
    const auto r_rec = rx.feed_datagram(f1.datagrams[f1.data_shards + 1], 22000);
    CHECK_EQ(r_rec.status, LanReassembleStatus::Completed);
    CHECK(r_rec.frame.has_value());
    CHECK_EQ(r_rec.frame->frame_seq, 20U);
    CHECK(r_rec.frame->recovered_by_fec);
    CHECK_EQ(r_rec.frame->payload, p1);
    CHECK_EQ(r_rec.extra_frames.size(), 1U);
    CHECK_EQ(r_rec.extra_frames[0].frame_seq, 21U);
    CHECK_EQ(r_rec.extra_frames[0].payload, p2);
    CHECK(!r_rec.should_request_idr);
    CHECK_EQ(rx.stats().fec_recovered_frames, 1U);
    CHECK_EQ(rx.stats().unrecoverable_frames, 0U);
  }

  // 3) Keyframe bypasses reorder hold immediately (zero-HOL for keyframes).
  {
    LanVideoReassembler rx(key, 0x12345678U, 9, 1);
    rx.set_reorder_grace_us(kDefaultLanReorderGraceUs);
    const std::vector<std::uint8_t> p1(4000, 0x55);
    const std::vector<std::uint8_t> idr(1000, 0x66);
    const auto f1 = tx.fragment_and_encrypt(p1, 30, 30000, false, false, 0,
                                            LanFecMode::Auto);
    const auto fk = tx.fragment_and_encrypt(idr, 31, 31000, true, true, 0,
                                            LanFecMode::Off);
    CHECK(!rx.feed_datagram(f1.datagrams[0], 30000).frame.has_value());
    const auto rk = rx.feed_datagram(fk.datagrams[0], 31000);
    CHECK_EQ(rk.status, LanReassembleStatus::Completed);
    CHECK(rk.frame.has_value());
    CHECK_EQ(rk.frame->frame_seq, 31U);
    CHECK(rk.frame->is_keyframe);
    CHECK(rk.frame->is_recovery_idr);
    CHECK(!rk.should_request_idr);
    CHECK_EQ(rx.stats().unrecoverable_frames, 1U);
  }

  // 4) Truly lost frame N expires after reorder_grace_us (12ms) and releases N+1.
  {
    LanVideoReassembler rx(key, 0x12345678U, 9, 1);
    rx.set_reorder_grace_us(kDefaultLanReorderGraceUs);
    const std::vector<std::uint8_t> p1(4000, 0x77);
    const std::vector<std::uint8_t> p2(900, 0x88);
    const auto f1 = tx.fragment_and_encrypt(p1, 40, 40000, false, false, 0,
                                            LanFecMode::Off);
    const auto f2 = tx.fragment_and_encrypt(p2, 41, 41000, false, false, 0,
                                            LanFecMode::Off);
    CHECK(!rx.feed_datagram(f1.datagrams[0], 40000).frame.has_value());
    CHECK(!rx.feed_datagram(f2.datagrams[0], 41000).frame.has_value());
    // At +10ms still inside 12ms grace window.
    CHECK(!rx.expire_stale_frames(50000, 6944));
    bool req_idr = false;
    CHECK(rx.drain_ready_held_frames(50000, req_idr).empty());
    CHECK(!req_idr);
    // At +13ms past 12ms grace window: evict frame 40, request IDR, release 41.
    CHECK(rx.expire_stale_frames(53000, 6944));
    const auto ready = rx.drain_ready_held_frames(53000, req_idr);
    CHECK_EQ(ready.size(), 1U);
    CHECK_EQ(ready[0].frame_seq, 41U);
    CHECK_EQ(ready[0].payload, p2);
    CHECK_EQ(rx.stats().unrecoverable_frames, 1U);
  }

  // 5) Keyframe evicting complete held P-frames in reorder_grace_us mode must
  //    NOT miscount those complete held frames as unrecoverable_frames.
  {
    LanVideoReassembler rx(key, 0x12345678U, 9, 1);
    rx.set_reorder_grace_us(kDefaultLanReorderGraceUs);
    const std::vector<std::uint8_t> init_idr(800, 0x10);
    const std::vector<std::uint8_t> p1(4000, 0x20);
    const std::vector<std::uint8_t> p2(900, 0x30);
    const std::vector<std::uint8_t> p3(900, 0x40);
    const std::vector<std::uint8_t> fresh_idr(800, 0x50);

    const auto f0 = tx.fragment_and_encrypt(init_idr, 50, 50000, true, false, 0,
                                            LanFecMode::Off);
    const auto f1 = tx.fragment_and_encrypt(p1, 51, 51000, false, false, 0,
                                            LanFecMode::Off);
    const auto f2 = tx.fragment_and_encrypt(p2, 52, 52000, false, false, 0,
                                            LanFecMode::Off);
    const auto f3 = tx.fragment_and_encrypt(p3, 53, 53000, false, false, 0,
                                            LanFecMode::Off);
    const auto f4 = tx.fragment_and_encrypt(fresh_idr, 54, 54000, true, true, 0,
                                            LanFecMode::Off);

    // Retire seq 50 cleanly so last_retired_seq_ = 50.
    CHECK(rx.feed_datagram(f0.datagrams[0], 50000).frame.has_value());
    // Leave seq 51 incomplete; complete seq 52 and 53 so they enter held_frames_.
    CHECK(!rx.feed_datagram(f1.datagrams[0], 51000).frame.has_value());
    CHECK(!rx.feed_datagram(f2.datagrams[0], 52000).frame.has_value());
    CHECK(!rx.feed_datagram(f3.datagrams[0], 53000).frame.has_value());
    // Keyframe seq 54 arrives: gap=3 (51,52,53), cleared_held=2 (52,53),
    // incomplete slot=1 (51) => ONLY 1 unrecoverable frame (51), NOT 3!
    const auto rk = rx.feed_datagram(f4.datagrams[0], 54000);
    CHECK_EQ(rk.status, LanReassembleStatus::Completed);
    CHECK_EQ(rx.stats().unrecoverable_frames, 1U);
  }

  // 5) Full hold queue (3 held frames) emits strictly in ascending order.
  {
    LanVideoReassembler rx(key, 0x12345678U, 9, 1);
    rx.set_reorder_grace_us(kDefaultLanReorderGraceUs);
    const std::vector<std::uint8_t> big(4000, 0x99);
    const std::vector<std::uint8_t> small(800, 0xAA);
    const auto f50 = tx.fragment_and_encrypt(big, 50, 50000, false, false, 0,
                                             LanFecMode::Off);
    CHECK(!rx.feed_datagram(f50.datagrams[0], 50000).frame.has_value());
    for (std::uint32_t seq = 51; seq <= 53; ++seq) {
      const auto f = tx.fragment_and_encrypt(small, seq, seq * 1000ULL, false,
                                             false, 0, LanFecMode::Off);
      CHECK(!rx.feed_datagram(f.datagrams[0], seq * 1000ULL).frame.has_value());
    }
    const auto f54 = tx.fragment_and_encrypt(small, 54, 54000, false, false, 0,
                                             LanFecMode::Off);
    const auto r54 = rx.feed_datagram(f54.datagrams[0], 54000);
    CHECK_EQ(r54.status, LanReassembleStatus::Completed);
    CHECK(r54.frame.has_value());
    CHECK_EQ(r54.frame->frame_seq, 51U);
    CHECK_EQ(r54.extra_frames.size(), 3U);
    CHECK_EQ(r54.extra_frames[0].frame_seq, 52U);
    CHECK_EQ(r54.extra_frames[1].frame_seq, 53U);
    CHECK_EQ(r54.extra_frames[2].frame_seq, 54U);
    CHECK_EQ(rx.stats().unrecoverable_frames, 1U);
  }
}

void test_protocol_0x1b_0x1c_and_arbiter() {
  CHECK_EQ(kInputCapLanUdpFec, 0x1000U);

  // 0x1B LanVideoConfig roundtrip + FallbackTcp + rejection.
  LanVideoConfigMessage cfg;
  cfg.flags = kLanVideoConfigFlagAck;
  cfg.udp_port = 19821;
  cfg.max_shard_payload = 1200;
  cfg.fec_mode = LanFecMode::High;
  cfg.key_epoch = 3;
  cfg.video_stream_id = 99;
  const auto enc_cfg = encode_lan_video_config(cfg);
  CHECK(enc_cfg.has_value());
  CHECK_EQ(enc_cfg.value().size(), 12U);
  const auto dec_cfg = decode_lan_video_config(enc_cfg.value());
  CHECK(dec_cfg.has_value());
  CHECK(dec_cfg.value() == cfg);

  // FallbackTcp allows udp_port=0 and max_shard_payload=0.
  LanVideoConfigMessage tcp_fb;
  tcp_fb.flags = kLanVideoConfigFlagFallbackTcp;
  tcp_fb.udp_port = 0;
  tcp_fb.max_shard_payload = 0;
  tcp_fb.fec_mode = LanFecMode::Off;
  CHECK(encode_lan_video_config(tcp_fb).has_value());

  // Invalid shard payload / truncated body / invalid version rejected.
  LanVideoConfigMessage bad_cfg = cfg;
  bad_cfg.max_shard_payload = 100;  // < 256
  CHECK(!encode_lan_video_config(bad_cfg).has_value());
  CHECK(!decode_lan_video_config(
             std::span<const std::uint8_t>(enc_cfg.value()).first(11))
             .has_value());
  auto bad_ver = enc_cfg.value();
  bad_ver[0] = 2;
  CHECK(!decode_lan_video_config(bad_ver).has_value());

  // 0x1C LanTransportFeedback roundtrip + validation.
  LanTransportFeedbackMessage fb;
  fb.rtt_us = 2100;
  fb.jitter_us = 450;
  fb.loss_ppm = 25000;
  fb.fec_recovered_frames = 12;
  fb.unrecoverable_frames = 1;
  fb.rx_bitrate_kbps = 32000;
  const auto enc_fb = encode_lan_transport_feedback(fb);
  CHECK(enc_fb.has_value());
  CHECK_EQ(enc_fb.value().size(), 28U);
  const auto dec_fb = decode_lan_transport_feedback(enc_fb.value());
  CHECK(dec_fb.has_value());
  CHECK(dec_fb.value() == fb);

  LanTransportFeedbackMessage bad_fb = fb;
  bad_fb.loss_ppm = 1'000'001U;
  CHECK(!encode_lan_transport_feedback(bad_fb).has_value());
  CHECK(!decode_lan_transport_feedback(
             std::span<const std::uint8_t>(enc_fb.value()).first(27))
             .has_value());

  // DeviceTransportArbiter: USB-first deduplication.
  DeviceTransportArbiter arb;
  const std::string dev = "0123456789abcdef";

  // LAN connects first -> ActivateLan.
  CHECK_EQ(arb.on_lan_connected(dev), ArbiterAction::ActivateLan);
  CHECK_EQ(arb.active_transport(dev), TransportKind::Lan);
  CHECK(!arb.is_lan_silenced(dev));

  // USB plugs in -> SwitchLanToUsb & LAN silenced.
  CHECK_EQ(arb.on_usb_connected(dev), ArbiterAction::SwitchLanToUsb);
  CHECK_EQ(arb.active_transport(dev), TransportKind::Usb);
  CHECK(arb.is_lan_silenced(dev));

  // USB unplugs with auto_fallback_lan=false -> Disconnect.
  CHECK_EQ(arb.on_usb_disconnected(dev, false), ArbiterAction::Disconnect);
  CHECK_EQ(arb.active_transport(dev), TransportKind::None);

  // USB reconnects then unplugs with auto_fallback_lan=true -> SwitchUsbToLan.
  CHECK_EQ(arb.on_usb_connected(dev), ArbiterAction::ActivateUsb);
  CHECK_EQ(arb.on_usb_disconnected(dev, true), ArbiterAction::SwitchUsbToLan);
  CHECK_EQ(arb.active_transport(dev), TransportKind::Lan);
  CHECK(!arb.is_lan_silenced(dev));

  // Explicit preference override: LanPreferred keeps LAN even when USB connects.
  CHECK_EQ(arb.set_preference(dev, TransportPreference::LanPreferred),
           ArbiterAction::NoChange);
  CHECK_EQ(arb.on_usb_connected(dev), ArbiterAction::NoChange);
  CHECK_EQ(arb.active_transport(dev), TransportKind::Lan);
}

// Deterministic restricted ByteIo that writes strictly 1..3 bytes per allowed
// call and alternates returning WouldBlock on every other write().
class TrickleWouldBlockIo final : public ByteIo {
 public:
  explicit TrickleWouldBlockIo(ByteIo& inner, bool throttle_writes = true)
      : inner_(inner), throttle_writes_(throttle_writes) {}

  void set_throttle_writes(bool enabled) { throttle_writes_ = enabled; }
  void set_track_reads(bool enabled) { track_reads_ = enabled; }
  [[nodiscard]] std::size_t tracked_read_calls() const {
    return tracked_read_calls_;
  }
  [[nodiscard]] std::size_t total_written() const { return total_written_; }

  IoResult read(std::span<std::uint8_t> dst) override {
    if (track_reads_) {
      ++tracked_read_calls_;
    }
    return inner_.read(dst);
  }

  IoResult write(std::span<const std::uint8_t> src) override {
    if (src.empty()) {
      return {IoStatus::Ok, 0};
    }
    if (!throttle_writes_) {
      const auto res = inner_.write(src);
      if (res.status == IoStatus::Ok) {
        total_written_ += res.bytes;
      }
      return res;
    }
    ++write_call_index_;
    if ((write_call_index_ % 2U) == 0U) {
      return {IoStatus::WouldBlock, 0};
    }
    // Cycle deterministic chunk sizes 1, 2, 3 bytes.
    const std::size_t chunk = ((write_call_index_ / 2U) % 3U) + 1U;
    const std::size_t n = std::min(chunk, src.size());
    const auto res = inner_.write(src.first(n));
    if (res.status == IoStatus::Ok) {
      total_written_ += res.bytes;
    }
    return res;
  }

  void cancel() override { inner_.cancel(); }

 private:
  ByteIo& inner_;
  bool throttle_writes_{true};
  bool track_reads_{false};
  std::size_t tracked_read_calls_{0};
  std::size_t write_call_index_{0};
  std::size_t total_written_{0};
};

void test_handshake_final_flush_and_no_steal_read() {
  const auto host_kb = make_keys(0x33);
  const auto dev_kb = make_keys(0x88);

  // 1) Mode A (FirstPairPin): client proves first; host emits ONLY PairHello
  //    (69B) until device PairProof arrives and verifies, and then host's
  //    final PairProof (124B) is throttled to 1..3B with alternating WouldBlock.
  {
    MemoryPipe pipe;
    auto raw_h = pipe.end_a();
    auto raw_d = pipe.end_b();
    TrickleWouldBlockIo host_io(raw_h, true);
    TrickleWouldBlockIo dev_io(raw_d, false);

    LanHandshakeConfig hc;
    hc.role = LanHandshakeRole::Host;
    hc.mode = LanHandshakeMode::FirstPairPin;
    hc.ed25519_seed = host_kb.ed_seed;
    hc.ed25519_public = host_kb.ed_pub;
    hc.ephemeral_x25519_private = host_kb.x_priv;
    hc.random_nonce = host_kb.nonce;
    hc.device_name = "HostMac";
    hc.platform = ClientPlatform::MacOS;
    hc.pin = "654321";
    hc.pbkdf2_iterations = 200;

    LanHandshakeConfig dc;
    dc.role = LanHandshakeRole::Device;
    dc.mode = LanHandshakeMode::FirstPairPin;
    dc.ed25519_seed = dev_kb.ed_seed;
    dc.ed25519_public = dev_kb.ed_pub;
    dc.ephemeral_x25519_private = dev_kb.x_priv;
    dc.random_nonce = dev_kb.nonce;
    dc.device_name = "TabPro";
    dc.platform = ClientPlatform::HarmonyOS;
    dc.pin = "654321";
    dc.pbkdf2_iterations = 200;

    LanHandshake h(host_io, hc);
    LanHandshake d(dev_io, dc);
    h.start();
    d.start();

    // Device sends PairHello (69 bytes). Host MUST respond with ONLY PairHello
    // (69 bytes) and wait for Device's PairProof before emitting Host PairProof.
    d.pump();
    for (int step = 0; step < 100 && host_io.total_written() < 69U; ++step) {
      h.pump();
    }
    CHECK_EQ(host_io.total_written(), 69U);
    // Extra host pumps without Device PairProof must not emit more bytes.
    h.pump();
    h.pump();
    CHECK_EQ(host_io.total_written(), 69U);
    CHECK_EQ(h.state(), LanHandshakeState::InProgress);
    CHECK(!h.session_keys().has_value());

    // Now pump Device so it reads Host PairHello and emits its PairProof.
    d.pump();
    CHECK(dev_io.total_written() > 69U);

    // Host verifies Device PairProof, queues Host PairProof (124B), and enters
    // FlushFinalTx while trickling bytes out.
    h.pump();
    CHECK(pipe.b_to_a.empty());
    CHECK_EQ(h.state(), LanHandshakeState::InProgress);
    CHECK(!h.session_keys().has_value());

    host_io.set_track_reads(true);
    int flush_in_progress_pumps = 0;
    for (int step = 0; step < 500; ++step) {
      if (h.state() == LanHandshakeState::InProgress &&
          !h.session_keys().has_value()) {
        ++flush_in_progress_pumps;
      }
      h.pump();
      d.pump();
      if (h.state() == LanHandshakeState::Completed &&
          d.state() == LanHandshakeState::Completed) {
        break;
      }
    }
    CHECK(flush_in_progress_pumps > 5);
    // During FlushFinalTx, host must NEVER call io.read().
    CHECK_EQ(host_io.tracked_read_calls(), 0U);
    CHECK_EQ(h.state(), LanHandshakeState::Completed);
    CHECK_EQ(d.state(), LanHandshakeState::Completed);
    CHECK(h.session_keys().has_value());
    CHECK(d.session_keys().has_value());
    CHECK(h.session_keys()->k_tcp_c2h == d.session_keys()->k_tcp_c2h);

    // Immediately send first EncryptedByteIo ciphertext record from Device;
    // extra pump() on completed LanHandshake must not steal any bytes.
    const auto& dkeys = *d.session_keys();
    const auto& hkeys = *h.session_keys();
    EncryptedByteIo enc_d(raw_d, dkeys.k_tcp_c2h, dkeys.k_tcp_h2c,
                          dkeys.session_nonce);
    EncryptedByteIo enc_h(raw_h, hkeys.k_tcp_h2c, hkeys.k_tcp_c2h,
                          hkeys.session_nonce);
    const auto msg = as_bytes("mode-a-first-encrypted-record");
    const auto wr = enc_d.write(msg);
    CHECK_EQ(wr.status, IoStatus::Ok);
    CHECK_EQ(wr.bytes, msg.size());
    h.pump();  // must be a no-op

    std::array<std::uint8_t, 64> out{};
    const auto rd = enc_h.read(out);
    CHECK_EQ(rd.status, IoStatus::Ok);
    CHECK_EQ(rd.bytes, msg.size());
    CHECK(std::equal(out.begin(), out.begin() + rd.bytes, msg.begin(),
                     msg.end()));
  }

  // 2) Mode B (TrustedReconnect v3): host's ReconnectAck is throttled to 1..3B
  //    and host MUST stay InProgress until BOTH ReconnectAck is flushed AND
  //    client's ReconnectConfirm (0x05) is received and verified.
  {
    MemoryPipe pipe;
    auto raw_h = pipe.end_a();
    auto raw_d = pipe.end_b();
    TrickleWouldBlockIo host_io(raw_h, true);
    TrickleWouldBlockIo dev_io(raw_d, false);

    LanHandshakeConfig hc;
    hc.role = LanHandshakeRole::Host;
    hc.mode = LanHandshakeMode::TrustedReconnect;
    hc.ed25519_seed = host_kb.ed_seed;
    hc.ed25519_public = host_kb.ed_pub;
    hc.ephemeral_x25519_private = host_kb.x_priv;
    hc.random_nonce = host_kb.nonce;
    hc.device_name = "HostMac";
    hc.platform = ClientPlatform::MacOS;
    hc.trust_verifier =
        [&](std::span<const std::uint8_t, kEd25519PublicKeySize> pub) {
          return std::equal(pub.begin(), pub.end(), dev_kb.ed_pub.begin());
        };

    LanHandshakeConfig dc;
    dc.role = LanHandshakeRole::Device;
    dc.mode = LanHandshakeMode::TrustedReconnect;
    dc.ed25519_seed = dev_kb.ed_seed;
    dc.ed25519_public = dev_kb.ed_pub;
    dc.ephemeral_x25519_private = dev_kb.x_priv;
    dc.random_nonce = dev_kb.nonce;
    dc.device_name = "TabPro";
    dc.platform = ClientPlatform::HarmonyOS;
    dc.trust_verifier =
        [&](std::span<const std::uint8_t, kEd25519PublicKeySize> pub) {
          return std::equal(pub.begin(), pub.end(), host_kb.ed_pub.begin());
        };

    LanHandshake h(host_io, hc);
    LanHandshake d(dev_io, dc);
    h.start();
    d.start();

    // Device flushes ReconnectHello in one go.
    d.pump();
    CHECK(!pipe.b_to_a.empty());

    // Host reads ReconnectHello, queues ReconnectAck, and begins trickling.
    h.pump();
    CHECK(pipe.b_to_a.empty());
    CHECK_EQ(h.state(), LanHandshakeState::InProgress);
    CHECK(!h.session_keys().has_value());

    // ReconnectAck wire size = 2 (len) + 1 (type) + 163 + 7 ("HostMac") = 173B.
    constexpr std::size_t kExpectedAckBytes = 173U;
    CHECK(host_io.total_written() < kExpectedAckBytes);

    // Finish flushing ReconnectAck WITHOUT pumping Device yet: Host MUST
    // remain InProgress waiting for ReconnectConfirm (0x05).
    for (int step = 0; step < 500 && host_io.total_written() < kExpectedAckBytes;
         ++step) {
      CHECK_EQ(h.state(), LanHandshakeState::InProgress);
      CHECK(!h.session_keys().has_value());
      h.pump();
    }
    CHECK_EQ(host_io.total_written(), kExpectedAckBytes);
    h.pump();
    CHECK_EQ(h.state(), LanHandshakeState::InProgress);
    CHECK(!h.session_keys().has_value());

    // Device reads ReconnectAck, sends ReconnectConfirm (36B), and completes.
    // Throttle Device's ReconnectConfirm to verify Device waits for full flush.
    dev_io.set_throttle_writes(true);
    d.pump();
    CHECK_EQ(d.state(), LanHandshakeState::InProgress);
    CHECK(!d.session_keys().has_value());
    dev_io.set_track_reads(true);
    for (int step = 0; step < 200 && d.state() != LanHandshakeState::Completed;
         ++step) {
      d.pump();
    }
    CHECK_EQ(dev_io.tracked_read_calls(), 0U);
    CHECK_EQ(d.state(), LanHandshakeState::Completed);
    CHECK(d.session_keys().has_value());

    // Device immediately writes first EncryptedByteIo ciphertext record.
    const auto& dkeys = *d.session_keys();
    EncryptedByteIo enc_d(raw_d, dkeys.k_tcp_c2h, dkeys.k_tcp_h2c,
                          dkeys.session_nonce);
    const auto msg = as_bytes("mode-b-first-encrypted-record");
    const auto wr = enc_d.write(msg);
    CHECK_EQ(wr.status, IoStatus::Ok);
    CHECK_EQ(wr.bytes, msg.size());

    // Host receives ReconnectConfirm, completes without stealing ciphertext.
    h.pump();
    CHECK_EQ(h.state(), LanHandshakeState::Completed);
    CHECK(h.session_keys().has_value());

    const auto& hkeys = *h.session_keys();
    EncryptedByteIo enc_h(raw_h, hkeys.k_tcp_h2c, hkeys.k_tcp_c2h,
                          hkeys.session_nonce);

    // Verify EncryptedByteIo decrypts the immediate post-handshake record.
    std::array<std::uint8_t, 64> out{};
    const auto rd = enc_h.read(out);
    CHECK_EQ(rd.status, IoStatus::Ok);
    CHECK_EQ(rd.bytes, msg.size());
    CHECK(std::equal(out.begin(), out.begin() + rd.bytes, msg.begin(),
                     msg.end()));
  }

  // 3) EncryptedByteIo::read() returns Closed immediately if flush_tx() hits Closed.
  {
    MemoryPipe pipe;
    auto raw_a = pipe.end_a();
    TrickleWouldBlockIo throttled(raw_a, true);
    std::array<std::uint8_t, 32> k1{};
    std::array<std::uint8_t, 32> k2{};
    k1.fill(0x11);
    k2.fill(0x22);
    EncryptedByteIo enc(throttled, k1, k2, 42U);

    const auto msg = as_bytes("pending-tx-before-close");
    const auto wr = enc.write(msg);
    CHECK_EQ(wr.status, IoStatus::Ok);
    CHECK(enc.has_pending_tx());

    throttled.set_throttle_writes(false);
    pipe.closed = true;
    std::array<std::uint8_t, 16> dst{};
    const auto rd = enc.read(dst);
    CHECK_EQ(rd.status, IoStatus::Closed);
    CHECK_EQ(rd.bytes, 0U);
    CHECK(enc.failed());
  }
}

void test_first_pair_pin_client_first_and_guard_bypasses() {
  const auto host_kb = make_keys(0x19);
  const auto dev_kb = make_keys(0x59);
  ManualClock clock;
  PinAttemptGuard guard(clock);

  auto make_host_cfg = [&]() {
    LanHandshakeConfig hc;
    hc.role = LanHandshakeRole::Host;
    hc.mode = LanHandshakeMode::FirstPairPin;
    hc.ed25519_seed = host_kb.ed_seed;
    hc.ed25519_public = host_kb.ed_pub;
    hc.ephemeral_x25519_private = host_kb.x_priv;
    hc.random_nonce = host_kb.nonce;
    hc.device_name = "HostMac";
    hc.platform = ClientPlatform::MacOS;
    hc.pin = "482913";
    hc.pbkdf2_iterations = 200;
    hc.pin_guard = &guard;
    return hc;
  };
  auto make_dev_cfg = [&](std::string pin) {
    LanHandshakeConfig dc;
    dc.role = LanHandshakeRole::Device;
    dc.mode = LanHandshakeMode::FirstPairPin;
    dc.ed25519_seed = dev_kb.ed_seed;
    dc.ed25519_public = dev_kb.ed_pub;
    dc.ephemeral_x25519_private = dev_kb.x_priv;
    dc.random_nonce = dev_kb.nonce;
    dc.device_name = "Tab";
    dc.platform = ClientPlatform::HarmonyOS;
    dc.pin = std::move(pin);
    dc.pbkdf2_iterations = 200;
    return dc;
  };

  // 1) Host MUST emit only PairHello (69B) and NO PairProof before Client proves.
  //    Disconnecting after PairHello MUST increment failure count (IoError).
  {
    MemoryPipe pipe;
    auto io_h = pipe.end_a();
    auto io_d = pipe.end_b();
    LanHandshake h(io_h, make_host_cfg());
    LanHandshake d(io_d, make_dev_cfg("000000"));
    h.start();
    d.start();
    d.pump();
    h.pump();
    CHECK_EQ(pipe.a_to_b.size(), 69U);  // ONLY PairHello, zero PairProof bytes
    CHECK_EQ(h.state(), LanHandshakeState::InProgress);
    pipe.closed = true;
    h.pump();
    CHECK_EQ(h.state(), LanHandshakeState::Failed);
    CHECK_EQ(h.error(), LanHandshakeError::IoError);
    CHECK_EQ(guard.failed_attempts(), 1U);
  }

  // 2) Short / malformed PairProof after PairHello increments failure count.
  {
    MemoryPipe pipe;
    auto io_h = pipe.end_a();
    auto io_d = pipe.end_b();
    LanHandshake h(io_h, make_host_cfg());
    LanHandshake d(io_d, make_dev_cfg("000000"));
    h.start();
    d.start();
    d.pump();
    h.pump();
    CHECK_EQ(pipe.a_to_b.size(), 69U);
    // Inject truncated PairProof frame (len=5, type=0x02, 4 junk bytes).
    const std::uint8_t bad_proof[] = {0x05, 0x00, 0x02, 0xAA, 0xBB, 0xCC, 0xDD};
    pipe.b_to_a.insert(pipe.b_to_a.end(), std::begin(bad_proof),
                       std::end(bad_proof));
    h.pump();
    CHECK_EQ(h.state(), LanHandshakeState::Failed);
    CHECK_EQ(h.error(), LanHandshakeError::MalformedMessage);
    CHECK_EQ(guard.failed_attempts(), 2U);
  }

  // 3) Timeout abort after PairHello increments failure count.
  {
    MemoryPipe pipe;
    auto io_h = pipe.end_a();
    auto io_d = pipe.end_b();
    LanHandshake h(io_h, make_host_cfg());
    LanHandshake d(io_d, make_dev_cfg("000000"));
    h.start();
    d.start();
    d.pump();
    h.pump();
    h.abort(LanHandshakeError::Timeout);
    CHECK_EQ(h.state(), LanHandshakeState::Failed);
    CHECK_EQ(h.error(), LanHandshakeError::Timeout);
    CHECK_EQ(guard.failed_attempts(), 3U);
  }

  // 4) cancel_pin_session() (PIN refresh) must NOT charge failure count.
  {
    MemoryPipe pipe;
    auto io_h = pipe.end_a();
    auto io_d = pipe.end_b();
    LanHandshake h(io_h, make_host_cfg());
    LanHandshake d(io_d, make_dev_cfg("000000"));
    h.start();
    d.start();
    d.pump();
    h.pump();
    h.cancel_pin_session();
    CHECK_EQ(h.state(), LanHandshakeState::Failed);
    CHECK_EQ(guard.failed_attempts(), 3U);
  }

  // 5) Wrong PairProof + another wrong PairProof reach lockout (5 total).
  for (int i = 0; i < 2; ++i) {
    MemoryPipe pipe;
    auto io_h = pipe.end_a();
    auto io_d = pipe.end_b();
    LanHandshake h(io_h, make_host_cfg());
    LanHandshake d(io_d, make_dev_cfg("999999"));
    h.start();
    d.start();
    pump_handshakes(h, d);
    CHECK_EQ(h.state(), LanHandshakeState::Failed);
    CHECK_EQ(h.error(), LanHandshakeError::AuthenticationFailed);
  }
  CHECK_EQ(guard.failed_attempts(), 5U);
  CHECK(guard.is_locked_out());
  CHECK(guard.pin_invalidated());
  CHECK(!guard.can_attempt());

  // 6) Verified PIN followed by write error while flushing Host PairProof must
  //    NOT increment failure count (settled on record_success()).
  clock.advance_ns(kPinCooldownNs + 1'000'000ULL);
  guard.reset_for_new_pin();
  {
    MemoryPipe pipe;
    auto raw_h = pipe.end_a();
    auto raw_d = pipe.end_b();
    TrickleWouldBlockIo host_io(raw_h, false);
    LanHandshake h(host_io, make_host_cfg());
    LanHandshake d(raw_d, make_dev_cfg("482913"));
    h.start();
    d.start();
    d.pump();  // Device sends PairHello
    h.pump();  // Host sends PairHello
    d.pump();  // Device reads PairHello, sends valid PairProof
    host_io.set_throttle_writes(true);
    h.pump();  // Host verifies PairProof (record_success), queues Host PairProof
    CHECK_EQ(guard.failed_attempts(), 0U);
    pipe.closed = true;
    h.pump();  // Fails flushing Host PairProof
    CHECK_EQ(h.state(), LanHandshakeState::Failed);
    CHECK_EQ(h.error(), LanHandshakeError::IoError);
    CHECK_EQ(guard.failed_attempts(), 0U);
  }
}

void test_trusted_reconnect_replay_and_metadata_tampering() {
  const auto host_kb = make_keys(0x2A);
  const auto dev_kb = make_keys(0x6A);

  auto make_host_cfg = [&]() {
    LanHandshakeConfig hc;
    hc.role = LanHandshakeRole::Host;
    hc.mode = LanHandshakeMode::TrustedReconnect;
    hc.ed25519_seed = host_kb.ed_seed;
    hc.ed25519_public = host_kb.ed_pub;
    hc.ephemeral_x25519_private = host_kb.x_priv;
    hc.random_nonce = host_kb.nonce;
    hc.device_name = "MyMac";
    hc.platform = ClientPlatform::MacOS;
    hc.trust_verifier =
        [&](std::span<const std::uint8_t, kEd25519PublicKeySize> pub) {
          return std::equal(pub.begin(), pub.end(), dev_kb.ed_pub.begin());
        };
    return hc;
  };
  auto make_dev_cfg = [&]() {
    LanHandshakeConfig dc;
    dc.role = LanHandshakeRole::Device;
    dc.mode = LanHandshakeMode::TrustedReconnect;
    dc.ed25519_seed = dev_kb.ed_seed;
    dc.ed25519_public = dev_kb.ed_pub;
    dc.ephemeral_x25519_private = dev_kb.x_priv;
    dc.random_nonce = dev_kb.nonce;
    dc.device_name = "MatePad";
    dc.platform = ClientPlatform::HarmonyOS;
    dc.trust_verifier =
        [&](std::span<const std::uint8_t, kEd25519PublicKeySize> pub) {
          return std::equal(pub.begin(), pub.end(), host_kb.ed_pub.begin());
        };
    return dc;
  };

  // Capture a genuine ReconnectHello frame.
  std::vector<std::uint8_t> captured_hello;
  {
    MemoryPipe pipe;
    auto io_d = pipe.end_b();
    LanHandshake d(io_d, make_dev_cfg());
    d.start();
    d.pump();
    captured_hello.assign(pipe.b_to_a.begin(), pipe.b_to_a.end());
    CHECK(captured_hello.size() > 166U);
  }

  // 1) Replay ReconnectHello WITHOUT ReconnectConfirm -> Host MUST NOT complete.
  {
    MemoryPipe pipe;
    auto io_h = pipe.end_a();
    LanHandshake h(io_h, make_host_cfg());
    h.start();
    pipe.b_to_a.insert(pipe.b_to_a.end(), captured_hello.begin(),
                       captured_hello.end());
    h.pump();
    h.pump();
    CHECK_EQ(h.state(), LanHandshakeState::InProgress);
    CHECK(!h.session_keys().has_value());
    CHECK(!pipe.a_to_b.empty());  // Host sent ReconnectAck

    // Inject bogus ReconnectConfirm (0x05) with flipped tag -> AuthenticationFailed.
    std::vector<std::uint8_t> bad_confirm(2 + 1 + 1 + kSha256DigestSize, 0);
    bad_confirm[0] = static_cast<std::uint8_t>(1 + 1 + kSha256DigestSize);
    bad_confirm[1] = 0;
    bad_confirm[2] = 0x05;
    bad_confirm[3] = kLanHandshakeVersion;
    bad_confirm[4] = 0xFF;
    pipe.b_to_a.insert(pipe.b_to_a.end(), bad_confirm.begin(),
                       bad_confirm.end());
    h.pump();
    CHECK_EQ(h.state(), LanHandshakeState::Failed);
    CHECK_EQ(h.error(), LanHandshakeError::AuthenticationFailed);
    CHECK(!h.session_keys().has_value());
  }

  // 2) Tamper device_name in ReconnectHello -> AuthenticationFailed.
  {
    MemoryPipe pipe;
    auto io_h = pipe.end_a();
    LanHandshake h(io_h, make_host_cfg());
    h.start();
    auto tampered = captured_hello;
    tampered.back() ^= 0x01;
    pipe.b_to_a.insert(pipe.b_to_a.end(), tampered.begin(), tampered.end());
    h.pump();
    CHECK_EQ(h.state(), LanHandshakeState::Failed);
    CHECK_EQ(h.error(), LanHandshakeError::AuthenticationFailed);
  }

  // 3) Tamper platform byte in ReconnectHello -> AuthenticationFailed.
  {
    MemoryPipe pipe;
    auto io_h = pipe.end_a();
    LanHandshake h(io_h, make_host_cfg());
    h.start();
    auto tampered = captured_hello;
    // Frame header: 2B len + 1B type + 161B offset = 164.
    tampered[164] ^= 0x01;
    pipe.b_to_a.insert(pipe.b_to_a.end(), tampered.begin(), tampered.end());
    h.pump();
    CHECK_EQ(h.state(), LanHandshakeState::Failed);
    CHECK_EQ(h.error(), LanHandshakeError::AuthenticationFailed);
  }

  // 4) Tamper device_name in ReconnectAck -> Device fails AuthenticationFailed.
  {
    MemoryPipe pipe;
    auto io_h = pipe.end_a();
    auto io_d = pipe.end_b();
    LanHandshake h(io_h, make_host_cfg());
    LanHandshake d(io_d, make_dev_cfg());
    h.start();
    d.start();
    d.pump();
    h.pump();
    CHECK(!pipe.a_to_b.empty());
    pipe.a_to_b.back() ^= 0x01;
    d.pump();
    CHECK_EQ(d.state(), LanHandshakeState::Failed);
    CHECK_EQ(d.error(), LanHandshakeError::AuthenticationFailed);
  }

  // 5) Tamper platform byte in ReconnectAck -> Device fails AuthenticationFailed.
  {
    MemoryPipe pipe;
    auto io_h = pipe.end_a();
    auto io_d = pipe.end_b();
    LanHandshake h(io_h, make_host_cfg());
    LanHandshake d(io_d, make_dev_cfg());
    h.start();
    d.start();
    d.pump();
    h.pump();
    CHECK(pipe.a_to_b.size() > 164U);
    pipe.a_to_b[164] ^= 0x01;
    d.pump();
    CHECK_EQ(d.state(), LanHandshakeState::Failed);
    CHECK_EQ(d.error(), LanHandshakeError::AuthenticationFailed);
  }
}

void test_sha_empty_update_and_recovery_id_hygiene() {
  // Empty span updates must be safe under UBSan (no memcpy(dst, nullptr, 0)).
  Sha256 s256;
  s256.update(std::span<const std::uint8_t>{});
  CHECK(s256.finalize() == sha256(std::span<const std::uint8_t>{}));
  Sha512 s512;
  s512.update(std::span<const std::uint8_t>{});
  CHECK(s512.finalize() == sha512(std::span<const std::uint8_t>{}));

  // High-bit unsolicited recovery IDs must not push DeviceRecoveryGate into
  // the 0x80000000+ namespace.
  ManualClock clock;
  DeviceRecoveryGate gate(clock);
  gate.accept_unsolicited_recovery(0x80000001U);
  CHECK(gate.begin_recovery());
  CHECK_EQ(gate.recovery_id().value_or(0U), 1U);
  // Low-bit unsolicited IDs still advance last_recovery_id_ normally.
  gate.reset();
  gate.accept_unsolicited_recovery(10U);
  CHECK(gate.begin_recovery());
  CHECK_EQ(gate.recovery_id().value_or(0U), 11U);
}

void test_encrypted_byte_io_partial_tx_and_flush_pending() {
  class PartialWriteIo final : public ByteIo {
   public:
    explicit PartialWriteIo(ByteIo& inner) : inner_(inner) {}

    IoResult read(std::span<std::uint8_t> dst) override {
      return inner_.read(dst);
    }

    IoResult write(std::span<const std::uint8_t> src) override {
      if (allow_bytes_ == 0) {
        return {IoStatus::WouldBlock, 0};
      }
      const std::size_t n = std::min(src.size(), allow_bytes_);
      const auto res = inner_.write(src.first(n));
      if (res.status == IoStatus::Ok) {
        allow_bytes_ -= res.bytes;
      }
      return res;
    }

    void cancel() override { inner_.cancel(); }
    void set_allow_bytes(std::size_t n) { allow_bytes_ = n; }

   private:
    ByteIo& inner_;
    std::size_t allow_bytes_{0};
  };

  MemoryPipe pipe;
  auto raw_a = pipe.end_a();
  auto raw_b = pipe.end_b();
  PartialWriteIo partial(raw_a);

  std::array<std::uint8_t, 32> k1{};
  std::array<std::uint8_t, 32> k2{};
  k1.fill(0x41);
  k2.fill(0x82);

  EncryptedByteIo enc_a(partial, k1, k2, 0xCAFEBABEU);
  EncryptedByteIo enc_b(raw_b, k2, k1, 0xCAFEBABEU);

  const auto msg = as_bytes("partial-tx-encrypted-audio-packet-payload");
  bool completion_called = false;
  IoStatus completion_status = IoStatus::Error;
  std::size_t completion_bytes = 0;

  // Allow only 7 bytes of the encrypted record header+tag+ciphertext.
  partial.set_allow_bytes(7);
  const auto wr = enc_a.write_with_completion(
      msg, [&](WriteCompletion c) {
        completion_called = true;
        completion_status = c.status;
        completion_bytes = c.completed_bytes;
      });
  CHECK_EQ(wr.status, IoStatus::Ok);
  CHECK_EQ(wr.bytes, msg.size());
  CHECK(enc_a.has_pending_tx());
  CHECK(!completion_called);

  // Calling flush_pending_tx() while still blocked keeps has_pending_tx() true.
  CHECK_EQ(enc_a.flush_pending_tx(), IoStatus::WouldBlock);
  CHECK(enc_a.has_pending_tx());
  CHECK(!completion_called);

  // Trickle out another 12 bytes -> still pending.
  partial.set_allow_bytes(12);
  CHECK_EQ(enc_a.flush_pending_tx(), IoStatus::WouldBlock);
  CHECK(enc_a.has_pending_tx());
  CHECK(!completion_called);

  // Unblock socket -> flush_pending_tx() completes and clears has_pending_tx().
  partial.set_allow_bytes(1024);
  CHECK_EQ(enc_a.flush_pending_tx(), IoStatus::Ok);
  CHECK(!enc_a.has_pending_tx());
  CHECK(completion_called);
  CHECK_EQ(completion_status, IoStatus::Ok);
  CHECK_EQ(completion_bytes, msg.size());

  // Peer decrypts the exact plaintext message.
  std::array<std::uint8_t, 128> rx{};
  const auto rd = enc_b.read(rx);
  CHECK_EQ(rd.status, IoStatus::Ok);
  CHECK_EQ(rd.bytes, msg.size());
  CHECK(std::equal(rx.begin(), rx.begin() + rd.bytes, msg.begin(), msg.end()));
}

void test_udp_audio_codec_and_receiver() {
  // 1) Capability flag & config round-trip.
  CHECK_EQ(kLanVideoConfigFlagUdpAudio, 0x08U);
  CHECK((kLanVideoConfigValidFlagsMask & kLanVideoConfigFlagUdpAudio) != 0);
  LanVideoConfigMessage cfg;
  cfg.flags = kLanVideoConfigFlagAck | kLanVideoConfigFlagMultiBlockUdp |
              kLanVideoConfigFlagUdpAudio;
  cfg.udp_port = 19821;
  cfg.max_shard_payload = kDefaultLanShardPayload;
  cfg.fec_mode = LanFecMode::Auto;
  cfg.key_epoch = 3;
  cfg.video_stream_id = 42;
  const auto enc_cfg = encode_lan_video_config(cfg);
  CHECK(enc_cfg.has_value());
  const auto dec_cfg = decode_lan_video_config(enc_cfg.value());
  CHECK(dec_cfg.has_value());
  CHECK(dec_cfg.value() == cfg);

  // 2) MTU safety checks for 5 ms 48 kHz stereo S16LE PCM (960 B).
  static_assert(kLanUdpAudioHeaderSize == 28);
  static_assert(kLanUdpAudioTagSize == 16);
  static_assert(kLanUdpAudioHeaderSize + 960 + kLanUdpAudioTagSize == 1004);
  static_assert(1004 < kTailscaleLanShardPayload);
  static_assert(1004 < kDefaultLanShardPayload);
  static_assert(1004 + 8 + 20 < 1280);

  // 3) Header encode/decode round-trip & malformed rejection.
  LanUdpAudioHeader hdr;
  hdr.flags = kLanUdpAudioFlagRedundant;
  hdr.key_epoch = 5;
  hdr.channels = 2;
  hdr.sample_rate_hz = 48000;
  hdr.seq = 0x12345678U;
  hdr.timestamp_us = 0x0102030405060708ULL;
  hdr.payload_bytes = 960;
  const auto encoded_hdr = encode_audio_datagram_header(hdr);
  const auto decoded_hdr = decode_audio_datagram_header(encoded_hdr);
  CHECK(decoded_hdr.has_value());
  CHECK(decoded_hdr.value() == hdr);

  auto bad_hdr = encoded_hdr;
  bad_hdr[0] = 'X';
  CHECK(!decode_audio_datagram_header(bad_hdr).has_value());
  bad_hdr = encoded_hdr;
  bad_hdr[1] = 'V';
  CHECK(!decode_audio_datagram_header(bad_hdr).has_value());
  bad_hdr = encoded_hdr;
  bad_hdr[2] = 2;
  CHECK(!decode_audio_datagram_header(bad_hdr).has_value());
  bad_hdr = encoded_hdr;
  bad_hdr[3] = 0x02;  // unknown flag
  CHECK(!decode_audio_datagram_header(bad_hdr).has_value());
  bad_hdr = encoded_hdr;
  bad_hdr[5] = 3;  // invalid channels
  CHECK(!decode_audio_datagram_header(bad_hdr).has_value());
  bad_hdr = encoded_hdr;
  bad_hdr[6] = 1;  // reserved != 0
  CHECK(!decode_audio_datagram_header(bad_hdr).has_value());
  bad_hdr = encoded_hdr;
  bad_hdr[24] = 0;  // payload_bytes == 0
  bad_hdr[25] = 0;
  CHECK(!decode_audio_datagram_header(bad_hdr).has_value());
  bad_hdr = encoded_hdr;
  bad_hdr[24] = 1;  // misaligned S16LE stereo payload
  bad_hdr[25] = 0;
  CHECK(!decode_audio_datagram_header(bad_hdr).has_value());
  bad_hdr = encoded_hdr;
  bad_hdr[26] = 1;  // reserved2 != 0
  CHECK(!decode_audio_datagram_header(bad_hdr).has_value());

  // 4) Nonce uniqueness between primary, redundant, video v1, and video v2.
  const std::uint32_t session_nonce = 0xA5B6C7D8U;
  const auto n_pri = build_audio_nonce(session_nonce, 1, 100, false);
  const auto n_red = build_audio_nonce(session_nonce, 1, 100, true);
  const auto n_next = build_audio_nonce(session_nonce, 1, 101, false);
  const auto n_ep = build_audio_nonce(session_nonce, 2, 100, false);
  const auto n_v1 = build_shard_nonce(session_nonce, 1, 100, 0);
  const auto n_v2 = build_shard_nonce_v2(session_nonce, 1, 100, 0, 0);
  CHECK(n_pri != n_red);
  CHECK(n_pri != n_next);
  CHECK(n_pri != n_ep);
  CHECK(n_pri != n_v1);
  CHECK(n_red != n_v1);
  CHECK(n_pri != n_v2);
  CHECK(n_red != n_v2);
  CHECK_EQ(n_pri[10], 0x00U);
  CHECK_EQ(n_pri[11], 0x40U);
  CHECK_EQ(n_v1[10], 0x00U);
  CHECK_EQ(n_v1[11], 0x00U);
  CHECK((n_v2[11] & 0x80U) != 0);

  // 5) AEAD encrypt/decrypt round-trip + tamper/wrong-key/epoch rejections.
  std::array<std::uint8_t, kAeadKeySize> key{};
  for (std::size_t i = 0; i < key.size(); ++i) {
    key[i] = static_cast<std::uint8_t>(0x30U + i);
  }
  std::array<std::uint8_t, kAeadKeySize> wrong_key = key;
  wrong_key[0] ^= 0xFFU;

  auto make_audio_frame = [](std::uint8_t seed) {
    AudioFrame f;
    f.codec = AudioCodec::PcmS16Le;
    f.channels = 2;
    f.sample_rate_hz = 48000;
    f.data.resize(960);
    for (std::size_t i = 0; i < f.data.size(); ++i) {
      f.data[i] = static_cast<std::uint8_t>((seed + i * 7U) & 0xFFU);
    }
    return f;
  };

  const AudioFrame f1 = make_audio_frame(1);
  const auto dg1 = encrypt_lan_udp_audio_datagram(
      key, session_nonce, 0, 1, false, 10'000ULL, f1);
  CHECK(dg1.has_value());
  CHECK_EQ(dg1->size(), 1004U);
  CHECK(is_lan_udp_audio_datagram(*dg1));

  // Reject wrong key.
  {
    LanUdpAudioReceiver rx(wrong_key, session_nonce, 0);
    CHECK(rx.feed_datagram(*dg1, 1'000'000ULL).empty());
    CHECK_EQ(rx.stats().rejected_datagrams, 1U);
  }
  // Reject wrong session nonce.
  {
    LanUdpAudioReceiver rx(key, session_nonce ^ 1U, 0);
    CHECK(rx.feed_datagram(*dg1, 1'000'000ULL).empty());
    CHECK_EQ(rx.stats().rejected_datagrams, 1U);
  }
  // Reject wrong key epoch.
  {
    LanUdpAudioReceiver rx(key, session_nonce, 1);
    CHECK(rx.feed_datagram(*dg1, 1'000'000ULL).empty());
    CHECK_EQ(rx.stats().rejected_datagrams, 1U);
  }
  // Reject tampered header (AAD), tag, ciphertext, wrong magic.
  {
    LanUdpAudioReceiver rx(key, session_nonce, 0);
    auto bad_aad = *dg1;
    bad_aad[12] ^= 0x01U;  // seq bit
    CHECK(rx.feed_datagram(bad_aad, 1'000'000ULL).empty());
    auto bad_tag = *dg1;
    bad_tag[kLanUdpAudioHeaderSize] ^= 0x80U;
    CHECK(rx.feed_datagram(bad_tag, 1'000'000ULL).empty());
    auto bad_ct = *dg1;
    bad_ct[bad_ct.size() - 1] ^= 0x01U;
    CHECK(rx.feed_datagram(bad_ct, 1'000'000ULL).empty());
    auto bad_magic = *dg1;
    bad_magic[1] = 'V';
    CHECK(!is_lan_udp_audio_datagram(bad_magic));
    CHECK(rx.feed_datagram(bad_magic, 1'000'000ULL).empty());
    CHECK_EQ(rx.stats().rejected_datagrams, 4U);
  }

  // 6) Zero-loss dedup: primary + redundant for seq 1..4 emit [1,2,3,4].
  {
    LanUdpAudioReceiver rx(key, session_nonce, 0);
    std::vector<std::uint32_t> emitted_seqs;
    for (std::uint32_t s = 1; s <= 4; ++s) {
      const auto f = make_audio_frame(static_cast<std::uint8_t>(s));
      const auto pri = encrypt_lan_udp_audio_datagram(
          key, session_nonce, 0, s, false, s * 5000ULL, f);
      CHECK(pri.has_value());
      for (const auto& r : rx.feed_datagram(*pri, s * 5'000'000ULL)) {
        emitted_seqs.push_back(r.header.seq);
        CHECK(r.frame.data == f.data);
        CHECK_EQ(r.header.timestamp_us, s * 5000ULL);
      }
      if (s > 1) {
        const auto pf = make_audio_frame(static_cast<std::uint8_t>(s - 1));
        const auto red = encrypt_lan_udp_audio_datagram(
            key, session_nonce, 0, s - 1, true, (s - 1) * 5000ULL, pf);
        CHECK(red.has_value());
        CHECK(rx.feed_datagram(*red, s * 5'000'000ULL + 100'000ULL).empty());
      }
    }
    CHECK((emitted_seqs == std::vector<std::uint32_t>{1, 2, 3, 4}));
    CHECK_EQ(rx.stats().duplicates_dropped, 3U);
    CHECK_EQ(rx.stats().recovered_frames, 0U);
  }

  // 7) Single-packet loss recovery via redundant frame 5 ms later.
  {
    LanUdpAudioReceiver rx(key, session_nonce, 0);
    const auto p1 = encrypt_lan_udp_audio_datagram(
        key, session_nonce, 0, 1, false, 5000ULL, make_audio_frame(1));
    // Primary 2 is LOST.
    const auto p3 = encrypt_lan_udp_audio_datagram(
        key, session_nonce, 0, 3, false, 15000ULL, make_audio_frame(3));
    const auto r2 = encrypt_lan_udp_audio_datagram(
        key, session_nonce, 0, 2, true, 10000ULL, make_audio_frame(2));
    const auto o1 = rx.feed_datagram(*p1, 5'000'000ULL);
    CHECK_EQ(o1.size(), 1U);
    CHECK_EQ(o1[0].header.seq, 1U);
    // Primary 3 is stashed in 1-slot pending buffer.
    CHECK(rx.feed_datagram(*p3, 15'000'000ULL).empty());
    // Redundant 2 fills gap -> emits [2, 3] immediately!
    const auto o23 = rx.feed_datagram(*r2, 15'100'000ULL);
    CHECK_EQ(o23.size(), 2U);
    CHECK_EQ(o23[0].header.seq, 2U);
    CHECK_EQ(o23[1].header.seq, 3U);
    CHECK(o23[0].frame.data == make_audio_frame(2).data);
    CHECK(o23[1].frame.data == make_audio_frame(3).data);
    CHECK_EQ(rx.stats().recovered_frames, 1U);
  }

  // 8) Double-loss fast-forward (both with empty and occupied pending slot).
  {
    LanUdpAudioReceiver rx(key, session_nonce, 0);
    const auto p1 = encrypt_lan_udp_audio_datagram(
        key, session_nonce, 0, 1, false, 5000ULL, make_audio_frame(1));
    // 2 and 3 lost -> 4 arrives -> immediate fast-forward to 4.
    const auto p4 = encrypt_lan_udp_audio_datagram(
        key, session_nonce, 0, 4, false, 20000ULL, make_audio_frame(4));
    const auto r3 = encrypt_lan_udp_audio_datagram(
        key, session_nonce, 0, 3, true, 15000ULL, make_audio_frame(3));
    CHECK_EQ(rx.feed_datagram(*p1, 5'000'000ULL).size(), 1U);
    const auto o4 = rx.feed_datagram(*p4, 20'000'000ULL);
    CHECK_EQ(o4.size(), 1U);
    CHECK_EQ(o4[0].header.seq, 4U);
    CHECK(rx.feed_datagram(*r3, 20'100'000ULL).empty());
    CHECK_EQ(rx.stats().duplicates_dropped, 1U);

    // Now 5 lost, 6 stashed, 7 arrives -> flush [6, 7] immediately.
    const auto p6 = encrypt_lan_udp_audio_datagram(
        key, session_nonce, 0, 6, false, 30000ULL, make_audio_frame(6));
    const auto p7 = encrypt_lan_udp_audio_datagram(
        key, session_nonce, 0, 7, false, 35000ULL, make_audio_frame(7));
    CHECK(rx.feed_datagram(*p6, 30'000'000ULL).empty());
    const auto o67 = rx.feed_datagram(*p7, 35'000'000ULL);
    CHECK_EQ(o67.size(), 2U);
    CHECK_EQ(o67[0].header.seq, 6U);
    CHECK_EQ(o67[1].header.seq, 7U);
  }

  // 9) Timeout flush (>12 ms wait on pending slot).
  {
    LanUdpAudioReceiver rx(key, session_nonce, 0);
    const auto p1 = encrypt_lan_udp_audio_datagram(
        key, session_nonce, 0, 1, false, 5000ULL, make_audio_frame(1));
    const auto p3 = encrypt_lan_udp_audio_datagram(
        key, session_nonce, 0, 3, false, 15000ULL, make_audio_frame(3));
    const auto late_r2 = encrypt_lan_udp_audio_datagram(
        key, session_nonce, 0, 2, true, 10000ULL, make_audio_frame(2));
    CHECK_EQ(rx.feed_datagram(*p1, 1'000'000ULL).size(), 1U);
    CHECK(rx.feed_datagram(*p3, 10'000'000ULL).empty());
    CHECK(rx.poll_timeout(20'000'000ULL).empty());
    const auto flushed = rx.poll_timeout(22'000'001ULL);
    CHECK_EQ(flushed.size(), 1U);
    CHECK_EQ(flushed[0].header.seq, 3U);
    CHECK_EQ(rx.stats().timeout_flushes, 1U);
    CHECK(rx.feed_datagram(*late_r2, 23'000'000ULL).empty());
    CHECK_EQ(rx.stats().duplicates_dropped, 1U);
  }

  // 10) 32-bit sequence wrap-around including recovery.
  {
    LanUdpAudioReceiver rx(key, session_nonce, 0);
    const std::uint32_t s0 = 0xFFFFFFFEU;
    const std::uint32_t s1 = 0xFFFFFFFFU;
    const std::uint32_t s2 = 0U;
    const auto p0 = encrypt_lan_udp_audio_datagram(
        key, session_nonce, 0, s0, false, 1000ULL, make_audio_frame(10));
    const auto p2 = encrypt_lan_udp_audio_datagram(
        key, session_nonce, 0, s2, false, 11000ULL, make_audio_frame(12));
    const auto r1 = encrypt_lan_udp_audio_datagram(
        key, session_nonce, 0, s1, true, 6000ULL, make_audio_frame(11));
    CHECK_EQ(rx.feed_datagram(*p0, 1'000'000ULL)[0].header.seq, s0);
    CHECK(rx.feed_datagram(*p2, 11'000'000ULL).empty());
    const auto out = rx.feed_datagram(*r1, 11'100'000ULL);
    CHECK_EQ(out.size(), 2U);
    CHECK_EQ(out[0].header.seq, s1);
    CHECK_EQ(out[1].header.seq, s2);
    CHECK_EQ(rx.stats().recovered_frames, 1U);
  }
}

}  // namespace

int main() {
  struct TestCase {
    const char* name;
    void (*fn)();
  };
  const TestCase tests[] = {
      {"sha_hmac_hkdf_pbkdf2", test_sha_hmac_hkdf_pbkdf2},
      {"chacha20_poly1305_rfc8439", test_chacha20_poly1305_rfc8439},
      {"x25519_rfc7748", test_x25519_rfc7748},
      {"ed25519_rfc8032", test_ed25519_rfc8032},
      {"lan_policy_and_qr_uri", test_lan_policy_and_qr_uri},
      {"handshake_and_pin_guard", test_handshake_and_pin_guard},
      {"handshake_final_flush_and_no_steal_read",
       test_handshake_final_flush_and_no_steal_read},
      {"first_pair_pin_client_first_and_guard_bypasses",
       test_first_pair_pin_client_first_and_guard_bypasses},
      {"trusted_reconnect_replay_and_metadata_tampering",
       test_trusted_reconnect_replay_and_metadata_tampering},
      {"sha_empty_update_and_recovery_id_hygiene",
       test_sha_empty_update_and_recovery_id_hygiene},
      {"encrypted_byte_io_and_full_session",
       test_encrypted_byte_io_and_full_session},
      {"encrypted_byte_io_partial_tx_and_flush_pending",
       test_encrypted_byte_io_partial_tx_and_flush_pending},
      {"rs_fec_and_policy", test_rs_fec_and_policy},
      {"simd_gf256_bit_exact", test_simd_gf256_bit_exact},
      {"chacha20_multiblock_vectors", test_chacha20_multiblock_vectors},
      {"multiblock_udp_v2", test_multiblock_udp_v2},
      {"udp_video_plane_loss_simulation", test_udp_video_plane_loss_simulation},
      {"lan_feedback_order_and_abr", test_lan_feedback_order_and_abr},
      {"lan_missing_udp_reference", test_lan_missing_udp_reference},
      {"lan_feedback_loss_and_windows", test_lan_feedback_loss_and_windows},
      {"lan_reorder_grace_window", test_lan_reorder_grace_window},
      {"protocol_0x1b_0x1c_and_arbiter", test_protocol_0x1b_0x1c_and_arbiter},
      {"udp_audio_codec_and_receiver", test_udp_audio_codec_and_receiver},
  };

  for (const auto& t : tests) {
    const int before = g_failures;
    t.fn();
    if (g_failures == before) {
      std::cout << "[PASS] " << t.name << "\n";
    }
  }

  if (g_failures != 0) {
    std::cerr << "lan_core_tests FAILED with " << g_failures << " failure(s)\n";
    return 1;
  }
  std::cout << "lan_core_tests PASSED (" << (sizeof(tests) / sizeof(tests[0]))
            << " suites)\n";
  return 0;
}
