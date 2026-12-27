#pragma once

#include "deskmate/detail/cabi_helpers.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace deskmate::lan {

inline constexpr std::uint16_t kDefaultLanControlPort = 19820;
inline constexpr std::uint16_t kDefaultLanVideoUdpPort = 19821;
inline constexpr std::uint16_t kDefaultLanDiscoveryUdpPort = 19822;
inline constexpr std::string_view kLanMdnsServiceType = "_deskmate._tcp.local.";

enum class LanPolicyError : std::uint8_t {
  Ok = 0,
  InvalidAddress = 1,
  PublicAddressForbidden = 2,
  InvalidPort = 3,
  InvalidPairingUri = 4,
};

enum class LanAddressFamily : std::uint8_t {
  Unknown = 0,
  IPv4 = 1,
  IPv6 = 2,
};

struct ValidatedLanAddress {
  LanAddressFamily family{LanAddressFamily::Unknown};
  std::string address;
  std::string zone_id;
  bool is_loopback{false};
};

struct LanPairingEndpoint {
  std::string ip;
  std::uint16_t port{kDefaultLanControlPort};
  std::string fingerprint_hex;
  std::array<std::uint8_t, 16> token{};
  std::string name;

  friend bool operator==(const LanPairingEndpoint&,
                         const LanPairingEndpoint&) = default;
};

[[nodiscard]] inline std::string_view lan_policy_error_name(
    LanPolicyError error) noexcept {
  return cabi_detail::to_string_view(
      dm_lan_policy_error_name(static_cast<std::uint8_t>(error)));
}

[[nodiscard]] inline LanPolicyError validate_lan_address(
    std::string_view ip, bool allow_loopback = false,
    ValidatedLanAddress* out = nullptr) noexcept {
  std::uint8_t family = 0;
  bool is_loopback = false;
  cabi_detail::OwnedBytesGuard addr;
  cabi_detail::OwnedBytesGuard zone;
  const std::uint8_t err = dm_lan_validate_address_full(
      cabi_detail::to_slice(ip), allow_loopback, &family, &addr.buf, &zone.buf,
      &is_loopback);
  if (out != nullptr) {
    out->family = static_cast<LanAddressFamily>(family);
    out->address = addr.to_string();
    out->zone_id = zone.to_string();
    out->is_loopback = is_loopback;
  }
  return static_cast<LanPolicyError>(err);
}

[[nodiscard]] inline bool is_cgnat_lan_ipv4(std::string_view ip) noexcept {
  return dm_lan_is_cgnat_ipv4(cabi_detail::to_slice(ip));
}

[[nodiscard]] inline std::string encode_pairing_uri(
    const LanPairingEndpoint& endpoint, bool allow_loopback = false) {
  DmLanPairingEndpoint c{};
  c.ip = cabi_detail::to_slice(endpoint.ip);
  c.port = endpoint.port;
  c.fingerprint_hex = cabi_detail::to_slice(endpoint.fingerprint_hex);
  for (std::size_t i = 0; i < 16; ++i) {
    c.token[i] = endpoint.token[i];
  }
  c.name = cabi_detail::to_slice(endpoint.name);
  cabi_detail::OwnedBytesGuard uri;
  (void)dm_lan_encode_pairing_uri(&c, allow_loopback, &uri.buf);
  return uri.to_string();
}

[[nodiscard]] inline LanPolicyError parse_pairing_uri(
    std::string_view uri, LanPairingEndpoint& out,
    bool allow_loopback = false) {
  auto cb = [](void* ctx, const DmLanPairingEndpoint* ep) {
    auto* dst = static_cast<LanPairingEndpoint*>(ctx);
    dst->ip = cabi_detail::to_string(ep->ip);
    dst->port = ep->port;
    dst->fingerprint_hex = cabi_detail::to_string(ep->fingerprint_hex);
    for (std::size_t i = 0; i < 16; ++i) {
      dst->token[i] = ep->token[i];
    }
    dst->name = cabi_detail::to_string(ep->name);
  };
  return static_cast<LanPolicyError>(dm_lan_parse_pairing_uri(
      cabi_detail::to_slice(uri), allow_loopback, &out, cb));
}

}  // namespace deskmate::lan
