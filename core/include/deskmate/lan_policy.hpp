#pragma once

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

[[nodiscard]] std::string_view lan_policy_error_name(
    LanPolicyError error) noexcept;

// Strictly parses and validates an IP literal against the private-LAN
// whitelist without invoking DNS / getaddrinfo.
[[nodiscard]] LanPolicyError validate_lan_address(
    std::string_view ip, bool allow_loopback = false,
    ValidatedLanAddress* out = nullptr) noexcept;

// Returns true iff `ip` is a strict dotted-quad IPv4 literal in RFC 6598
// CGNAT / Tailscale mesh range (100.64.0.0/10, rejecting leading zeros,
// malformed strings, IPv6, and non-CGNAT addresses).
[[nodiscard]] bool is_cgnat_lan_ipv4(std::string_view ip) noexcept;

// Encodes an offline LAN pairing QR URI:
// deskmate://pair?v=2&ip=<ip>&port=<1..65535>&fp=<16hex>&tok=<32hex>&name=<encoded>
// Returns empty string if `endpoint` fails validation (or invalid fields).
[[nodiscard]] std::string encode_pairing_uri(
    const LanPairingEndpoint& endpoint, bool allow_loopback = false);

// Parses and validates an offline LAN pairing QR URI.
[[nodiscard]] LanPolicyError parse_pairing_uri(std::string_view uri,
                                               LanPairingEndpoint& out,
                                               bool allow_loopback = false);

}  // namespace deskmate::lan
