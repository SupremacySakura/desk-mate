#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace deskmate::lan {

inline constexpr std::size_t kSha256DigestSize = 32;
inline constexpr std::size_t kSha512DigestSize = 64;
inline constexpr std::size_t kAeadKeySize = 32;
inline constexpr std::size_t kAeadNonceSize = 12;
inline constexpr std::size_t kAeadTagSize = 16;
inline constexpr std::size_t kX25519KeySize = 32;
inline constexpr std::size_t kEd25519SeedSize = 32;
inline constexpr std::size_t kEd25519PublicKeySize = 32;
inline constexpr std::size_t kEd25519SignatureSize = 64;
inline constexpr std::size_t kDeviceFingerprintHexLen = 16;

// Erases sensitive memory in a way that cannot be optimized away.
void secure_zero(void* ptr, std::size_t len) noexcept;

// Constant-time byte comparison; returns false if lengths differ.
[[nodiscard]] bool constant_time_equal(
    std::span<const std::uint8_t> a,
    std::span<const std::uint8_t> b) noexcept;

class Sha256 {
 public:
  Sha256() noexcept;
  ~Sha256() noexcept;

  void update(std::span<const std::uint8_t> data) noexcept;
  [[nodiscard]] std::array<std::uint8_t, kSha256DigestSize> finalize() noexcept;

 private:
  void process_block(const std::uint8_t* block) noexcept;

  std::array<std::uint32_t, 8> state_{};
  std::array<std::uint8_t, 64> buffer_{};
  std::size_t buffer_used_{0};
  std::uint64_t total_bytes_{0};
};

class Sha512 {
 public:
  Sha512() noexcept;
  ~Sha512() noexcept;

  void update(std::span<const std::uint8_t> data) noexcept;
  [[nodiscard]] std::array<std::uint8_t, kSha512DigestSize> finalize() noexcept;

 private:
  void process_block(const std::uint8_t* block) noexcept;

  std::array<std::uint64_t, 8> state_{};
  std::array<std::uint8_t, 128> buffer_{};
  std::size_t buffer_used_{0};
  std::uint64_t total_bytes_lo_{0};
  std::uint64_t total_bytes_hi_{0};
};

[[nodiscard]] std::array<std::uint8_t, kSha256DigestSize> sha256(
    std::span<const std::uint8_t> data) noexcept;

[[nodiscard]] std::array<std::uint8_t, kSha512DigestSize> sha512(
    std::span<const std::uint8_t> data) noexcept;

[[nodiscard]] std::array<std::uint8_t, kSha256DigestSize> hmac_sha256(
    std::span<const std::uint8_t> key,
    std::span<const std::uint8_t> data) noexcept;

// RFC 5869 HKDF-SHA256.
[[nodiscard]] std::array<std::uint8_t, kSha256DigestSize> hkdf_sha256_extract(
    std::span<const std::uint8_t> salt,
    std::span<const std::uint8_t> ikm) noexcept;

[[nodiscard]] bool hkdf_sha256_expand(
    std::span<const std::uint8_t, kSha256DigestSize> prk,
    std::span<const std::uint8_t> info,
    std::span<std::uint8_t> okm) noexcept;

[[nodiscard]] bool hkdf_sha256(
    std::span<const std::uint8_t> salt,
    std::span<const std::uint8_t> ikm,
    std::span<const std::uint8_t> info,
    std::span<std::uint8_t> okm) noexcept;

// RFC 8018 PBKDF2-HMAC-SHA256.
[[nodiscard]] bool pbkdf2_hmac_sha256(
    std::span<const std::uint8_t> password,
    std::span<const std::uint8_t> salt,
    std::uint32_t iterations,
    std::span<std::uint8_t> derived_key) noexcept;

// RFC 8439 ChaCha20 stream cipher & ChaCha20-Poly1305 AEAD.
void chacha20_xor(std::span<const std::uint8_t, kAeadKeySize> key,
                  std::span<const std::uint8_t, kAeadNonceSize> nonce,
                  std::uint32_t initial_counter,
                  std::span<const std::uint8_t> input,
                  std::span<std::uint8_t> output) noexcept;

void aead_seal(std::span<const std::uint8_t, kAeadKeySize> key,
               std::span<const std::uint8_t, kAeadNonceSize> nonce,
               std::span<const std::uint8_t> aad,
               std::span<const std::uint8_t> plaintext,
               std::span<std::uint8_t> ciphertext,
               std::span<std::uint8_t, kAeadTagSize> tag) noexcept;

// Verifies the Poly1305 tag in constant time. On failure, zeroes `plaintext`
// and returns false.
[[nodiscard]] bool aead_open(
    std::span<const std::uint8_t, kAeadKeySize> key,
    std::span<const std::uint8_t, kAeadNonceSize> nonce,
    std::span<const std::uint8_t> aad,
    std::span<const std::uint8_t> ciphertext,
    std::span<const std::uint8_t, kAeadTagSize> tag,
    std::span<std::uint8_t> plaintext) noexcept;

// RFC 7748 X25519 ECDH (portable int64_t[16], no __int128).
// Returns false and zeroes `shared_secret` if the result is the all-zero point.
[[nodiscard]] bool x25519(
    std::span<const std::uint8_t, kX25519KeySize> scalar,
    std::span<const std::uint8_t, kX25519KeySize> peer_public,
    std::span<std::uint8_t, kX25519KeySize> shared_secret) noexcept;

void x25519_public_key(
    std::span<const std::uint8_t, kX25519KeySize> private_key,
    std::span<std::uint8_t, kX25519KeySize> public_key) noexcept;

// RFC 8032 Ed25519 (portable int64_t[16], no __int128).
void ed25519_derive_public_key(
    std::span<const std::uint8_t, kEd25519SeedSize> seed,
    std::span<std::uint8_t, kEd25519PublicKeySize> public_key) noexcept;

void ed25519_sign(
    std::span<const std::uint8_t, kEd25519SeedSize> seed,
    std::span<const std::uint8_t, kEd25519PublicKeySize> public_key,
    std::span<const std::uint8_t> message,
    std::span<std::uint8_t, kEd25519SignatureSize> signature) noexcept;

[[nodiscard]] bool ed25519_verify(
    std::span<const std::uint8_t, kEd25519PublicKeySize> public_key,
    std::span<const std::uint8_t> message,
    std::span<const std::uint8_t, kEd25519SignatureSize> signature) noexcept;

// First 8 bytes of SHA-256(ed25519_pub) formatted as 16 lowercase hex chars.
[[nodiscard]] std::string compute_device_fingerprint(
    std::span<const std::uint8_t, kEd25519PublicKeySize> ed25519_pub);

[[nodiscard]] std::string hex_encode(std::span<const std::uint8_t> bytes);
[[nodiscard]] bool hex_decode(std::string_view hex,
                              std::vector<std::uint8_t>& out);

}  // namespace deskmate::lan
