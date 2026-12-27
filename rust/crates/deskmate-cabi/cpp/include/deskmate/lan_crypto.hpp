#pragma once

#include "deskmate/detail/cabi_helpers.hpp"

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

inline void secure_zero(void* ptr, std::size_t len) noexcept {
  dm_lan_secure_zero(static_cast<std::uint8_t*>(ptr), len);
}

[[nodiscard]] inline bool constant_time_equal(
    std::span<const std::uint8_t> a,
    std::span<const std::uint8_t> b) noexcept {
  return dm_lan_constant_time_equal(cabi_detail::to_slice(a),
                                    cabi_detail::to_slice(b));
}

class Sha256 {
 public:
  Sha256() noexcept : handle_(dm_lan_sha256_new()) {}
  ~Sha256() noexcept { dm_lan_sha256_free(handle_); }
  Sha256(const Sha256&) = delete;
  Sha256& operator=(const Sha256&) = delete;

  void update(std::span<const std::uint8_t> data) noexcept {
    dm_lan_sha256_update(handle_, cabi_detail::to_slice(data));
  }
  [[nodiscard]] std::array<std::uint8_t, kSha256DigestSize> finalize() noexcept {
    std::array<std::uint8_t, kSha256DigestSize> out{};
    (void)dm_lan_sha256_finalize(handle_, out.data());
    return out;
  }

 private:
  DmSha256* handle_{nullptr};
};

class Sha512 {
 public:
  Sha512() noexcept : handle_(dm_lan_sha512_new()) {}
  ~Sha512() noexcept { dm_lan_sha512_free(handle_); }
  Sha512(const Sha512&) = delete;
  Sha512& operator=(const Sha512&) = delete;

  void update(std::span<const std::uint8_t> data) noexcept {
    dm_lan_sha512_update(handle_, cabi_detail::to_slice(data));
  }
  [[nodiscard]] std::array<std::uint8_t, kSha512DigestSize> finalize() noexcept {
    std::array<std::uint8_t, kSha512DigestSize> out{};
    (void)dm_lan_sha512_finalize(handle_, out.data());
    return out;
  }

 private:
  DmSha512* handle_{nullptr};
};

[[nodiscard]] inline std::array<std::uint8_t, kSha256DigestSize> sha256(
    std::span<const std::uint8_t> data) noexcept {
  std::array<std::uint8_t, kSha256DigestSize> out{};
  (void)dm_lan_sha256_oneshot(cabi_detail::to_slice(data), out.data());
  return out;
}

[[nodiscard]] inline std::array<std::uint8_t, kSha512DigestSize> sha512(
    std::span<const std::uint8_t> data) noexcept {
  std::array<std::uint8_t, kSha512DigestSize> out{};
  (void)dm_lan_sha512_oneshot(cabi_detail::to_slice(data), out.data());
  return out;
}

[[nodiscard]] inline std::array<std::uint8_t, kSha256DigestSize> hmac_sha256(
    std::span<const std::uint8_t> key,
    std::span<const std::uint8_t> data) noexcept {
  std::array<std::uint8_t, kSha256DigestSize> out{};
  (void)dm_lan_hmac_sha256(cabi_detail::to_slice(key),
                           cabi_detail::to_slice(data), out.data());
  return out;
}

[[nodiscard]] inline std::array<std::uint8_t, kSha256DigestSize>
hkdf_sha256_extract(std::span<const std::uint8_t> salt,
                    std::span<const std::uint8_t> ikm) noexcept {
  std::array<std::uint8_t, kSha256DigestSize> out{};
  (void)dm_lan_hkdf_sha256_extract(cabi_detail::to_slice(salt),
                                   cabi_detail::to_slice(ikm), out.data());
  return out;
}

[[nodiscard]] inline bool hkdf_sha256_expand(
    std::span<const std::uint8_t, kSha256DigestSize> prk,
    std::span<const std::uint8_t> info,
    std::span<std::uint8_t> okm) noexcept {
  return dm_lan_hkdf_sha256_expand(prk.data(), cabi_detail::to_slice(info),
                                   okm.data(), okm.size());
}

[[nodiscard]] inline bool hkdf_sha256(std::span<const std::uint8_t> salt,
                                      std::span<const std::uint8_t> ikm,
                                      std::span<const std::uint8_t> info,
                                      std::span<std::uint8_t> okm) noexcept {
  return dm_lan_hkdf_sha256(cabi_detail::to_slice(salt),
                            cabi_detail::to_slice(ikm),
                            cabi_detail::to_slice(info), okm.data(), okm.size());
}

[[nodiscard]] inline bool pbkdf2_hmac_sha256(
    std::span<const std::uint8_t> password, std::span<const std::uint8_t> salt,
    std::uint32_t iterations, std::span<std::uint8_t> derived_key) noexcept {
  return dm_lan_pbkdf2_hmac_sha256(
      cabi_detail::to_slice(password), cabi_detail::to_slice(salt), iterations,
      derived_key.data(), derived_key.size());
}

inline void chacha20_xor(std::span<const std::uint8_t, kAeadKeySize> key,
                         std::span<const std::uint8_t, kAeadNonceSize> nonce,
                         std::uint32_t initial_counter,
                         std::span<const std::uint8_t> input,
                         std::span<std::uint8_t> output) noexcept {
  if (output.size() < input.size()) {
    return;
  }
  (void)dm_lan_chacha20_xor(key.data(), nonce.data(), initial_counter,
                            cabi_detail::to_slice(input), output.data(),
                            output.size());
}

inline void aead_seal(std::span<const std::uint8_t, kAeadKeySize> key,
                      std::span<const std::uint8_t, kAeadNonceSize> nonce,
                      std::span<const std::uint8_t> aad,
                      std::span<const std::uint8_t> plaintext,
                      std::span<std::uint8_t> ciphertext,
                      std::span<std::uint8_t, kAeadTagSize> tag) noexcept {
  if (ciphertext.size() < plaintext.size()) {
    return;
  }
  (void)dm_lan_aead_seal(key.data(), nonce.data(), cabi_detail::to_slice(aad),
                         cabi_detail::to_slice(plaintext), ciphertext.data(),
                         tag.data());
}

[[nodiscard]] inline bool aead_open(
    std::span<const std::uint8_t, kAeadKeySize> key,
    std::span<const std::uint8_t, kAeadNonceSize> nonce,
    std::span<const std::uint8_t> aad,
    std::span<const std::uint8_t> ciphertext,
    std::span<const std::uint8_t, kAeadTagSize> tag,
    std::span<std::uint8_t> plaintext) noexcept {
  if (plaintext.size() < ciphertext.size()) {
    return false;
  }
  return dm_lan_aead_open(key.data(), nonce.data(), cabi_detail::to_slice(aad),
                          cabi_detail::to_slice(ciphertext), tag.data(),
                          plaintext.data());
}

[[nodiscard]] inline bool x25519(
    std::span<const std::uint8_t, kX25519KeySize> scalar,
    std::span<const std::uint8_t, kX25519KeySize> peer_public,
    std::span<std::uint8_t, kX25519KeySize> shared_secret) noexcept {
  return dm_lan_x25519(scalar.data(), peer_public.data(), shared_secret.data());
}

inline void x25519_public_key(
    std::span<const std::uint8_t, kX25519KeySize> private_key,
    std::span<std::uint8_t, kX25519KeySize> public_key) noexcept {
  (void)dm_lan_x25519_public_key(private_key.data(), public_key.data());
}

inline void ed25519_derive_public_key(
    std::span<const std::uint8_t, kEd25519SeedSize> seed,
    std::span<std::uint8_t, kEd25519PublicKeySize> public_key) noexcept {
  (void)dm_lan_ed25519_derive_public_key(seed.data(), public_key.data());
}

inline void ed25519_sign(
    std::span<const std::uint8_t, kEd25519SeedSize> seed,
    std::span<const std::uint8_t, kEd25519PublicKeySize> public_key,
    std::span<const std::uint8_t> message,
    std::span<std::uint8_t, kEd25519SignatureSize> signature) noexcept {
  (void)dm_lan_ed25519_sign(seed.data(), public_key.data(),
                            cabi_detail::to_slice(message), signature.data());
}

[[nodiscard]] inline bool ed25519_verify(
    std::span<const std::uint8_t, kEd25519PublicKeySize> public_key,
    std::span<const std::uint8_t> message,
    std::span<const std::uint8_t, kEd25519SignatureSize> signature) noexcept {
  return dm_lan_ed25519_verify(public_key.data(), cabi_detail::to_slice(message),
                               signature.data());
}

[[nodiscard]] inline std::string compute_device_fingerprint(
    std::span<const std::uint8_t, kEd25519PublicKeySize> ed25519_pub) {
  cabi_detail::OwnedBytesGuard out;
  (void)dm_lan_compute_device_fingerprint(ed25519_pub.data(), &out.buf);
  return out.to_string();
}

[[nodiscard]] inline std::string hex_encode(
    std::span<const std::uint8_t> bytes) {
  cabi_detail::OwnedBytesGuard out;
  (void)dm_lan_hex_encode(cabi_detail::to_slice(bytes), &out.buf);
  return out.to_string();
}

[[nodiscard]] inline bool hex_decode(std::string_view hex,
                                     std::vector<std::uint8_t>& out) {
  cabi_detail::OwnedBytesGuard buf;
  if (!dm_lan_hex_decode(cabi_detail::to_slice(hex), &buf.buf)) {
    return false;
  }
  out = buf.to_vector();
  return true;
}

}  // namespace deskmate::lan
