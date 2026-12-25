#include "deskmate/platform/update_crypto.hpp"
#include "deskmate/platform/utf8_path.hpp"

#include <array>
#include <fstream>

namespace deskmate::platform {

void Sha256Hasher::update(std::span<const std::uint8_t> data) noexcept {
  if (data.empty()) {
    return;
  }
  hasher_.update(data);
}

std::array<std::uint8_t, 32> Sha256Hasher::finalize() noexcept {
  return hasher_.finalize();
}

std::array<std::uint8_t, 32> sha256(
    std::span<const std::uint8_t> data) noexcept {
  return deskmate::lan::sha256(data);
}

bool sha256_file(const std::string& path,
                 std::array<std::uint8_t, 32>& out_hash,
                 std::uint64_t& out_size) {
  std::ifstream in(utf8_to_fs_path(path), std::ios::binary);
  if (!in.is_open()) {
    return false;
  }
  Sha256Hasher hasher;
  out_size = 0;
  std::array<std::uint8_t, 65536> buf{};
  while (in) {
    in.read(reinterpret_cast<char*>(buf.data()),
            static_cast<std::streamsize>(buf.size()));
    const std::streamsize got = in.gcount();
    if (got > 0) {
      out_size += static_cast<std::uint64_t>(got);
      hasher.update(std::span<const std::uint8_t>(
          buf.data(), static_cast<std::size_t>(got)));
    }
  }
  if (in.bad() || !in.eof()) {
    return false;
  }
  out_hash = hasher.finalize();
  return true;
}

std::array<std::uint8_t, 64> sha512(
    std::span<const std::uint8_t> data) noexcept {
  return deskmate::lan::sha512(data);
}

bool ed25519_verify(std::span<const std::uint8_t, 32> pubkey,
                    std::span<const std::uint8_t> message,
                    std::span<const std::uint8_t, 64> signature) noexcept {
  return deskmate::lan::ed25519_verify(pubkey, message, signature);
}

std::string hex_encode(std::span<const std::uint8_t> bytes) {
  return deskmate::lan::hex_encode(bytes);
}

bool hex_decode(std::string_view hex, std::vector<std::uint8_t>& out) {
  return deskmate::lan::hex_decode(hex, out);
}

}  // namespace deskmate::platform
