#include "deskmate_cabi.h"

#include "deskmate/protocol_core.hpp"

#include <array>
#include <cassert>
#include <cstring>
#include <string>

int main() {
  assert(dm_cabi_protocol_version() == deskmate::protocol::kWireVersion);

  // Annex-B conversion
  std::array<std::uint8_t, 11> access_unit{0, 0, 0, 2, 0x67, 0x11, 0, 0, 0, 1, 0x68};
  const std::array<std::uint8_t, 11> annex_b{0, 0, 0, 1, 0x67, 0x11, 0, 0, 0, 1, 0x68};
  std::array<std::uint8_t, 11> destination{};
  assert(!dm_cabi_to_annex_b(access_unit.data(), access_unit.size(),
                             destination.data(), destination.size() - 1));
  assert((destination == std::array<std::uint8_t, 11>{}));
  assert(dm_cabi_to_annex_b(access_unit.data(), access_unit.size(),
                            destination.data(), destination.size()));
  assert(destination == annex_b);
  assert(dm_cabi_to_annex_b(access_unit.data(), access_unit.size(),
                            access_unit.data(), access_unit.size()));
  assert(access_unit == annex_b);
  assert(dm_cabi_to_annex_b(nullptr, 0, nullptr, 0));
  assert(!dm_cabi_to_annex_b(nullptr, 1, destination.data(), destination.size()));

  // LAN address policy, CGNAT, USB subnet & directed broadcast
  const std::string priv_ip = "192.168.1.42";
  const std::string pub_ip = "8.8.8.8";
  const std::string cgnat_ip = "100.64.1.2";
  const std::string usb_ip = "172.31.198.1";
  bool is_loopback = true;
  assert(dm_cabi_validate_lan_address(
             reinterpret_cast<const std::uint8_t *>(priv_ip.data()),
             priv_ip.size(), false, &is_loopback) == 0);
  assert(!is_loopback);
  assert(dm_cabi_validate_lan_address(
             reinterpret_cast<const std::uint8_t *>(pub_ip.data()),
             pub_ip.size(), false, nullptr) == 2);
  assert(dm_cabi_is_cgnat_lan_ipv4(
      reinterpret_cast<const std::uint8_t *>(cgnat_ip.data()), cgnat_ip.size()));
  assert(!dm_cabi_is_cgnat_lan_ipv4(
      reinterpret_cast<const std::uint8_t *>(priv_ip.data()), priv_ip.size()));
  assert(dm_cabi_is_usb_lan_ipv4(
      reinterpret_cast<const std::uint8_t *>(usb_ip.data()), usb_ip.size()));

  std::array<std::uint8_t, 32> bcast_buf{};
  std::size_t bcast_len = 0;
  const std::string mask = "255.255.255.0";
  assert(dm_cabi_compute_subnet_broadcast_ipv4(
      reinterpret_cast<const std::uint8_t *>(priv_ip.data()), priv_ip.size(),
      reinterpret_cast<const std::uint8_t *>(mask.data()), mask.size(),
      bcast_buf.data(), bcast_buf.size(), &bcast_len));
  assert(std::string(reinterpret_cast<const char *>(bcast_buf.data()), bcast_len) ==
         "192.168.1.255");

  std::int32_t timeout_ms = 0;
  std::uint16_t max_shard = 0;
  assert(dm_cabi_resolve_lan_connect_params(
      reinterpret_cast<const std::uint8_t *>(cgnat_ip.data()), cgnat_ip.size(),
      3000, 0, &timeout_ms, &max_shard));
  assert(timeout_ms == 6000);
  assert(max_shard == 1120);

  // SHA-256, ChaCha20-Poly1305 AEAD, DMBD UDP bind packet & FEC policy
  std::array<std::uint8_t, 32> digest{};
  assert(dm_cabi_sha256(nullptr, 0, digest.data()));
  assert(digest[0] == 0xe3 && digest[1] == 0xb0 && digest[31] == 0x55);

  std::array<std::uint8_t, 32> key{};
  key.fill(0x5A);
  std::array<std::uint8_t, 12> nonce{};
  nonce.fill(0x22);
  const std::string aad = "hdr";
  const std::string pt = "hello deskmate cabi";
  std::array<std::uint8_t, 32> ct{};
  std::array<std::uint8_t, 16> tag{};
  std::array<std::uint8_t, 32> dec{};
  assert(dm_cabi_aead_seal(
      key.data(), nonce.data(),
      reinterpret_cast<const std::uint8_t *>(aad.data()), aad.size(),
      reinterpret_cast<const std::uint8_t *>(pt.data()), pt.size(),
      ct.data(), tag.data()));
  assert(dm_cabi_aead_open(
      key.data(), nonce.data(),
      reinterpret_cast<const std::uint8_t *>(aad.data()), aad.size(),
      ct.data(), pt.size(), tag.data(), dec.data()));
  assert(std::memcmp(dec.data(), pt.data(), pt.size()) == 0);
  tag[0] ^= 0x01;
  assert(!dm_cabi_aead_open(
      key.data(), nonce.data(),
      reinterpret_cast<const std::uint8_t *>(aad.data()), aad.size(),
      ct.data(), pt.size(), tag.data(), dec.data()));

  std::array<std::uint8_t, 24> bind_pkt{};
  assert(dm_cabi_build_udp_bind_packet(key.data(), 0x12345678u, bind_pkt.data()));
  assert(dm_cabi_verify_udp_bind_packet(key.data(), 0x12345678u, bind_pkt.data(),
                                        bind_pkt.size()));
  assert(!dm_cabi_verify_udp_bind_packet(key.data(), 0x12345679u, bind_pkt.data(),
                                         bind_pkt.size()));

  assert(dm_cabi_select_lan_fec_parity_shards(10, true, 0) > 0);

  // Clipboard FNV-1a, UTF-8 & SemVer
  const std::string clip = "DeskMate Clipboard";
  assert(dm_cabi_clipboard_hash_fnv1a(
             reinterpret_cast<const std::uint8_t *>(clip.data()), clip.size()) != 0);
  assert(dm_cabi_is_valid_utf8(
      reinterpret_cast<const std::uint8_t *>(clip.data()), clip.size()));
  const std::array<std::uint8_t, 2> bad_utf8{0xFF, 0xFE};
  assert(!dm_cabi_is_valid_utf8(bad_utf8.data(), bad_utf8.size()));

  const std::string v1 = "2.1.0";
  const std::string v2 = "2.2.0";
  assert(dm_cabi_compare_semver(
             reinterpret_cast<const std::uint8_t *>(v1.data()), v1.size(),
             reinterpret_cast<const std::uint8_t *>(v2.data()), v2.size()) == -1);
  return 0;
}
