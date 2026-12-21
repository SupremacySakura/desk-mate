#include "deskmate/lan_policy.hpp"

#include "deskmate/lan_crypto.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <vector>

namespace deskmate::lan {
namespace {

bool is_ascii_digit(char c) noexcept { return c >= '0' && c <= '9'; }

int hex_val(char c) noexcept {
  if (c >= '0' && c <= '9') {
    return c - '0';
  }
  if (c >= 'a' && c <= 'f') {
    return c - 'a' + 10;
  }
  if (c >= 'A' && c <= 'F') {
    return c - 'A' + 10;
  }
  return -1;
}

bool is_valid_zone_id(std::string_view zone) noexcept {
  if (zone.empty() || zone.size() > 32) {
    return false;
  }
  for (const char c : zone) {
    const bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') ||
                    (c >= 'A' && c <= 'Z') || c == '_' || c == '-' || c == '.';
    if (!ok) {
      return false;
    }
  }
  return true;
}

// Strict dotted-quad IPv4 parser: no leading zeros, no spaces, no signs.
bool parse_ipv4_literal(std::string_view text,
                        std::array<std::uint8_t, 4>& out) noexcept {
  if (text.empty() || text.size() > 15) {
    return false;
  }
  std::size_t pos = 0;
  for (int part = 0; part < 4; ++part) {
    if (pos >= text.size()) {
      return false;
    }
    const std::size_t start = pos;
    while (pos < text.size() && text[pos] != '.') {
      if (!is_ascii_digit(text[pos])) {
        return false;
      }
      ++pos;
    }
    const std::size_t len = pos - start;
    if (len == 0 || len > 3) {
      return false;
    }
    if (len > 1 && text[start] == '0') {
      return false;  // Reject leading zeros (e.g. 010.0.0.1).
    }
    unsigned int val = 0;
    for (std::size_t i = start; i < pos; ++i) {
      val = val * 10u + static_cast<unsigned int>(text[i] - '0');
    }
    if (val > 255u) {
      return false;
    }
    out[static_cast<std::size_t>(part)] = static_cast<std::uint8_t>(val);
    if (part < 3) {
      if (pos >= text.size() || text[pos] != '.') {
        return false;
      }
      ++pos;
    }
  }
  return pos == text.size();
}

LanPolicyError classify_ipv4(const std::array<std::uint8_t, 4>& octets,
                             bool allow_loopback, bool& is_loopback) noexcept {
  is_loopback = false;
  const std::uint8_t a = octets[0];
  const std::uint8_t b = octets[1];

  // Unspecified (0.0.0.0/8), multicast (224.0.0.0/4), reserved/broadcast (240.0.0.0/4).
  if (a == 0u || a >= 224u) {
    return LanPolicyError::PublicAddressForbidden;
  }
  // Loopback 127.0.0.0/8.
  if (a == 127u) {
    if (allow_loopback) {
      is_loopback = true;
      return LanPolicyError::Ok;
    }
    return LanPolicyError::PublicAddressForbidden;
  }
  // RFC 1918: 10.0.0.0/8
  if (a == 10u) {
    return LanPolicyError::Ok;
  }
  // RFC 1918: 172.16.0.0/12
  if (a == 172u && b >= 16u && b <= 31u) {
    return LanPolicyError::Ok;
  }
  // RFC 1918: 192.168.0.0/16
  if (a == 192u && b == 168u) {
    return LanPolicyError::Ok;
  }
  // RFC 3927 Link-Local: 169.254.0.0/16
  if (a == 169u && b == 254u) {
    return LanPolicyError::Ok;
  }
  // RFC 6598 CGNAT / Tailscale-style local mesh: 100.64.0.0/10
  if (a == 100u && b >= 64u && b <= 127u) {
    return LanPolicyError::Ok;
  }
  return LanPolicyError::PublicAddressForbidden;
}

// Strict RFC 4291 IPv6 literal parser (without zone id or brackets).
bool parse_ipv6_literal(std::string_view text,
                        std::array<std::uint8_t, 16>& out) noexcept {
  if (text.size() < 2 || text.size() > 45) {
    return false;
  }
  std::uint16_t head[8]{};
  std::uint16_t tail[8]{};
  int head_count = 0;
  int tail_count = 0;
  bool seen_double_colon = false;

  std::size_t pos = 0;
  if (text[0] == ':') {
    if (text[1] != ':') {
      return false;
    }
    seen_double_colon = true;
    pos = 2;
    if (pos == text.size()) {
      out.fill(0);
      return true;  // "::"
    }
  }

  while (pos < text.size()) {
    const std::size_t token_start = pos;
    while (pos < text.size() && text[pos] != ':') {
      ++pos;
    }
    const std::string_view token = text.substr(token_start, pos - token_start);
    if (token.empty()) {
      return false;
    }

    // Check if this token is an embedded IPv4 address (only valid at the end).
    if (token.find('.') != std::string_view::npos) {
      if (pos != text.size()) {
        return false;
      }
      std::array<std::uint8_t, 4> v4{};
      if (!parse_ipv4_literal(token, v4)) {
        return false;
      }
      const std::uint16_t hi = static_cast<std::uint16_t>(
          (static_cast<std::uint16_t>(v4[0]) << 8) | v4[1]);
      const std::uint16_t lo = static_cast<std::uint16_t>(
          (static_cast<std::uint16_t>(v4[2]) << 8) | v4[3]);
      if (seen_double_colon) {
        if (head_count + tail_count + 2 > 7) {
          return false;
        }
        tail[tail_count++] = hi;
        tail[tail_count++] = lo;
      } else {
        if (head_count + 2 != 8) {
          return false;
        }
        head[head_count++] = hi;
        head[head_count++] = lo;
      }
      break;
    }

    if (token.size() > 4) {
      return false;
    }
    std::uint16_t group = 0;
    for (const char c : token) {
      const int v = hex_val(c);
      if (v < 0) {
        return false;
      }
      group = static_cast<std::uint16_t>((group << 4) | v);
    }

    if (seen_double_colon) {
      if (head_count + tail_count >= 7) {
        return false;
      }
      tail[tail_count++] = group;
    } else {
      if (head_count >= 8) {
        return false;
      }
      head[head_count++] = group;
    }

    if (pos == text.size()) {
      break;
    }
    // Consume ':'
    ++pos;
    if (pos == text.size()) {
      return false;  // Trailing single ':'
    }
    if (text[pos] == ':') {
      if (seen_double_colon) {
        return false;  // Multiple "::"
      }
      seen_double_colon = true;
      ++pos;
      if (pos == text.size()) {
        break;  // Ends with "::"
      }
    }
  }

  if (!seen_double_colon && head_count != 8) {
    return false;
  }
  if (seen_double_colon && head_count + tail_count > 7) {
    return false;
  }

  std::uint16_t groups[8]{};
  for (int i = 0; i < head_count; ++i) {
    groups[i] = head[i];
  }
  const int zeros = 8 - head_count - tail_count;
  for (int i = 0; i < tail_count; ++i) {
    groups[head_count + zeros + i] = tail[i];
  }
  for (int i = 0; i < 8; ++i) {
    out[static_cast<std::size_t>(i * 2)] =
        static_cast<std::uint8_t>((groups[i] >> 8) & 0xffu);
    out[static_cast<std::size_t>(i * 2 + 1)] =
        static_cast<std::uint8_t>(groups[i] & 0xffu);
  }
  return true;
}

std::string percent_encode(std::string_view input) {
  static constexpr char kHex[] = "0123456789ABCDEF";
  std::string out;
  out.reserve(input.size());
  for (const unsigned char c : input) {
    const bool unreserved =
        (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
        (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~';
    if (unreserved) {
      out.push_back(static_cast<char>(c));
    } else {
      out.push_back('%');
      out.push_back(kHex[(c >> 4) & 0x0fu]);
      out.push_back(kHex[c & 0x0fu]);
    }
  }
  return out;
}

bool percent_decode(std::string_view input, std::string& out) {
  out.clear();
  out.reserve(input.size());
  for (std::size_t i = 0; i < input.size(); ++i) {
    if (input[i] == '%') {
      if (i + 2 >= input.size()) {
        return false;
      }
      const int hi = hex_val(input[i + 1]);
      const int lo = hex_val(input[i + 2]);
      if (hi < 0 || lo < 0) {
        return false;
      }
      out.push_back(static_cast<char>((hi << 4) | lo));
      i += 2;
    } else {
      out.push_back(input[i]);
    }
  }
  return true;
}

bool parse_port(std::string_view text, std::uint16_t& port) noexcept {
  if (text.empty() || text.size() > 5) {
    return false;
  }
  if (text.size() > 1 && text[0] == '0') {
    return false;
  }
  unsigned int val = 0;
  for (const char c : text) {
    if (!is_ascii_digit(c)) {
      return false;
    }
    val = val * 10u + static_cast<unsigned int>(c - '0');
  }
  if (val == 0 || val > 65535u) {
    return false;
  }
  port = static_cast<std::uint16_t>(val);
  return true;
}

bool is_hex_string(std::string_view s, std::size_t expected_len) noexcept {
  if (s.size() != expected_len) {
    return false;
  }
  for (const char c : s) {
    if (hex_val(c) < 0) {
      return false;
    }
  }
  return true;
}

}  // namespace

std::string_view lan_policy_error_name(LanPolicyError error) noexcept {
  switch (error) {
    case LanPolicyError::Ok:
      return "ok";
    case LanPolicyError::InvalidAddress:
      return "invalid_address";
    case LanPolicyError::PublicAddressForbidden:
      return "public_address_forbidden";
    case LanPolicyError::InvalidPort:
      return "invalid_port";
    case LanPolicyError::InvalidPairingUri:
      return "invalid_pairing_uri";
  }
  return "unknown";
}

bool is_cgnat_lan_ipv4(std::string_view ip) noexcept {
  std::array<std::uint8_t, 4> v4{};
  if (!parse_ipv4_literal(ip, v4)) {
    return false;
  }
  return v4[0] == 100u && v4[1] >= 64u && v4[1] <= 127u;
}

LanPolicyError validate_lan_address(std::string_view ip, bool allow_loopback,
                                    ValidatedLanAddress* out) noexcept {
  if (ip.empty()) {
    return LanPolicyError::InvalidAddress;
  }

  // Strip optional RFC 3986 IPv6 brackets if present.
  if (ip.front() == '[' && ip.back() == ']') {
    ip = ip.substr(1, ip.size() - 2);
    if (ip.find(':') == std::string_view::npos) {
      return LanPolicyError::InvalidAddress;
    }
  }

  // Try IPv4 first when there is no ':'.
  if (ip.find(':') == std::string_view::npos) {
    std::array<std::uint8_t, 4> v4{};
    if (!parse_ipv4_literal(ip, v4)) {
      return LanPolicyError::InvalidAddress;
    }
    bool loopback = false;
    const LanPolicyError err = classify_ipv4(v4, allow_loopback, loopback);
    if (err != LanPolicyError::Ok) {
      return err;
    }
    if (out != nullptr) {
      out->family = LanAddressFamily::IPv4;
      out->address = std::string(ip);
      out->zone_id.clear();
      out->is_loopback = loopback;
    }
    return LanPolicyError::Ok;
  }

  // IPv6 (with optional %zone_id).
  std::string_view addr_part = ip;
  std::string_view zone_part;
  const std::size_t pct = ip.find('%');
  if (pct != std::string_view::npos) {
    addr_part = ip.substr(0, pct);
    zone_part = ip.substr(pct + 1);
    if (!is_valid_zone_id(zone_part)) {
      return LanPolicyError::InvalidAddress;
    }
  }

  std::array<std::uint8_t, 16> v6{};
  if (!parse_ipv6_literal(addr_part, v6)) {
    return LanPolicyError::InvalidAddress;
  }

  // Check IPv4-mapped IPv6 ::ffff:a.b.c.d
  bool is_v4_mapped = true;
  for (std::size_t i = 0; i < 10; ++i) {
    if (v6[i] != 0) {
      is_v4_mapped = false;
      break;
    }
  }
  if (is_v4_mapped && v6[10] == 0xffu && v6[11] == 0xffu) {
    if (!zone_part.empty()) {
      return LanPolicyError::InvalidAddress;
    }
    const std::array<std::uint8_t, 4> embedded = {v6[12], v6[13], v6[14],
                                                  v6[15]};
    bool loopback = false;
    const LanPolicyError err = classify_ipv4(embedded, allow_loopback, loopback);
    if (err != LanPolicyError::Ok) {
      return err;
    }
    if (out != nullptr) {
      out->family = LanAddressFamily::IPv6;
      out->address = std::string(addr_part);
      out->zone_id.clear();
      out->is_loopback = loopback;
    }
    return LanPolicyError::Ok;
  }

  // Check unspecified "::"
  bool all_zero = true;
  for (const std::uint8_t b : v6) {
    if (b != 0) {
      all_zero = false;
      break;
    }
  }
  if (all_zero) {
    return LanPolicyError::PublicAddressForbidden;
  }

  // Check loopback "::1"
  bool is_v6_loopback = (v6[15] == 1u);
  for (std::size_t i = 0; i < 15 && is_v6_loopback; ++i) {
    if (v6[i] != 0) {
      is_v6_loopback = false;
    }
  }
  if (is_v6_loopback) {
    if (!allow_loopback || !zone_part.empty()) {
      return zone_part.empty() ? LanPolicyError::PublicAddressForbidden
                               : LanPolicyError::InvalidAddress;
    }
    if (out != nullptr) {
      out->family = LanAddressFamily::IPv6;
      out->address = std::string(addr_part);
      out->zone_id.clear();
      out->is_loopback = true;
    }
    return LanPolicyError::Ok;
  }

  // Check Link-Local fe80::/10
  const bool is_link_local = (v6[0] == 0xfeu) && ((v6[1] & 0xc0u) == 0x80u);
  if (is_link_local) {
    if (out != nullptr) {
      out->family = LanAddressFamily::IPv6;
      out->address = std::string(addr_part);
      out->zone_id = std::string(zone_part);
      out->is_loopback = false;
    }
    return LanPolicyError::Ok;
  }

  // Zone ID is only valid on link-local IPv6 addresses.
  if (!zone_part.empty()) {
    return LanPolicyError::InvalidAddress;
  }

  // Check ULA fc00::/7
  const bool is_ula = (v6[0] & 0xfeu) == 0xfcu;
  if (is_ula) {
    if (out != nullptr) {
      out->family = LanAddressFamily::IPv6;
      out->address = std::string(addr_part);
      out->zone_id.clear();
      out->is_loopback = false;
    }
    return LanPolicyError::Ok;
  }

  return LanPolicyError::PublicAddressForbidden;
}

std::string encode_pairing_uri(const LanPairingEndpoint& endpoint,
                               bool allow_loopback) {
  if (endpoint.port == 0 ||
      validate_lan_address(endpoint.ip, allow_loopback) != LanPolicyError::Ok ||
      !is_hex_string(endpoint.fingerprint_hex, kDeviceFingerprintHexLen) ||
      endpoint.name.size() > 128) {
    return {};
  }
  std::string fp_lower = endpoint.fingerprint_hex;
  for (char& c : fp_lower) {
    if (c >= 'A' && c <= 'F') {
      c = static_cast<char>(c - 'A' + 'a');
    }
  }
  // Percent-encode '%' inside IPv6 zone_id if present.
  std::string ip_encoded;
  ip_encoded.reserve(endpoint.ip.size());
  for (const char c : endpoint.ip) {
    if (c == '%') {
      ip_encoded += "%25";
    } else {
      ip_encoded.push_back(c);
    }
  }
  const std::string tok_hex = hex_encode(endpoint.token);
  return "deskmate://pair?v=2&ip=" + ip_encoded +
         "&port=" + std::to_string(endpoint.port) + "&fp=" + fp_lower +
         "&tok=" + tok_hex + "&name=" + percent_encode(endpoint.name);
}

LanPolicyError parse_pairing_uri(std::string_view uri, LanPairingEndpoint& out,
                                 bool allow_loopback) {
  static constexpr std::string_view kPrefix = "deskmate://pair?";
  if (!uri.starts_with(kPrefix)) {
    return LanPolicyError::InvalidPairingUri;
  }
  const std::string_view query = uri.substr(kPrefix.size());
  if (query.empty()) {
    return LanPolicyError::InvalidPairingUri;
  }

  bool has_v = false;
  bool has_ip = false;
  bool has_port = false;
  bool has_fp = false;
  bool has_tok = false;
  bool has_name = false;

  std::string ip_val;
  std::uint16_t port_val = 0;
  std::string fp_val;
  std::array<std::uint8_t, 16> tok_val{};
  std::string name_val;

  std::size_t pos = 0;
  while (pos < query.size()) {
    const std::size_t amp = query.find('&', pos);
    const std::string_view pair = (amp == std::string_view::npos)
                                      ? query.substr(pos)
                                      : query.substr(pos, amp - pos);
    const std::size_t eq = pair.find('=');
    if (eq == std::string_view::npos) {
      return LanPolicyError::InvalidPairingUri;
    }
    const std::string_view key = pair.substr(0, eq);
    const std::string_view val = pair.substr(eq + 1);

    if (key == "v") {
      if (has_v || val != "2") {
        return LanPolicyError::InvalidPairingUri;
      }
      has_v = true;
    } else if (key == "ip") {
      if (has_ip || !percent_decode(val, ip_val)) {
        return LanPolicyError::InvalidPairingUri;
      }
      has_ip = true;
    } else if (key == "port") {
      if (has_port) {
        return LanPolicyError::InvalidPairingUri;
      }
      if (!parse_port(val, port_val)) {
        return LanPolicyError::InvalidPort;
      }
      has_port = true;
    } else if (key == "fp") {
      if (has_fp || !is_hex_string(val, kDeviceFingerprintHexLen)) {
        return LanPolicyError::InvalidPairingUri;
      }
      fp_val = std::string(val);
      for (char& c : fp_val) {
        if (c >= 'A' && c <= 'F') {
          c = static_cast<char>(c - 'A' + 'a');
        }
      }
      has_fp = true;
    } else if (key == "tok") {
      if (has_tok || !is_hex_string(val, 32)) {
        return LanPolicyError::InvalidPairingUri;
      }
      std::vector<std::uint8_t> decoded;
      if (!hex_decode(val, decoded) || decoded.size() != 16) {
        return LanPolicyError::InvalidPairingUri;
      }
      std::memcpy(tok_val.data(), decoded.data(), 16);
      has_tok = true;
    } else if (key == "name") {
      if (has_name || !percent_decode(val, name_val) || name_val.size() > 128) {
        return LanPolicyError::InvalidPairingUri;
      }
      has_name = true;
    } else {
      return LanPolicyError::InvalidPairingUri;
    }

    if (amp == std::string_view::npos) {
      break;
    }
    pos = amp + 1;
    if (pos == query.size()) {
      return LanPolicyError::InvalidPairingUri;  // Trailing '&'
    }
  }

  if (!has_v || !has_ip || !has_port || !has_fp || !has_tok || !has_name) {
    return LanPolicyError::InvalidPairingUri;
  }

  const LanPolicyError ip_err = validate_lan_address(ip_val, allow_loopback);
  if (ip_err != LanPolicyError::Ok) {
    return ip_err;
  }

  out.ip = std::move(ip_val);
  out.port = port_val;
  out.fingerprint_hex = std::move(fp_val);
  out.token = tok_val;
  out.name = std::move(name_val);
  return LanPolicyError::Ok;
}

}  // namespace deskmate::lan
