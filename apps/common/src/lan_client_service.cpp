#include "deskmate/platform/lan_client_service.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <limits>
#include <set>
#include <thread>
#include <unordered_map>
#if !defined(_WIN32)
#include <poll.h>
#endif
#if defined(__OHOS__) || defined(__linux__)
#include <sys/resource.h>
#endif

namespace deskmate::platform {
namespace {

std::int64_t current_epoch_ms() noexcept {
  const auto now = std::chrono::system_clock::now().time_since_epoch();
  return std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
}

void skip_ws(std::string_view s, std::size_t& pos) noexcept {
  while (pos < s.size() &&
         (s[pos] == ' ' || s[pos] == '\t' || s[pos] == '\r' ||
          s[pos] == '\n')) {
    ++pos;
  }
}

bool parse_json_string(std::string_view s, std::size_t& pos, std::string& out) {
  skip_ws(s, pos);
  if (pos >= s.size() || s[pos] != '"') {
    return false;
  }
  ++pos;
  out.clear();
  while (pos < s.size()) {
    const char c = s[pos++];
    if (c == '"') {
      return true;
    }
    if (c == '\\') {
      if (pos >= s.size()) {
        return false;
      }
      const char esc = s[pos++];
      switch (esc) {
        case '"':
          out.push_back('"');
          break;
        case '\\':
          out.push_back('\\');
          break;
        case '/':
          out.push_back('/');
          break;
        case 'b':
          out.push_back('\b');
          break;
        case 'f':
          out.push_back('\f');
          break;
        case 'n':
          out.push_back('\n');
          break;
        case 'r':
          out.push_back('\r');
          break;
        case 't':
          out.push_back('\t');
          break;
        case 'u': {
          if (pos + 4 > s.size()) {
            return false;
          }
          unsigned int code = 0;
          for (int i = 0; i < 4; ++i) {
            const char h = s[pos++];
            code <<= 4;
            if (h >= '0' && h <= '9') {
              code |= static_cast<unsigned int>(h - '0');
            } else if (h >= 'a' && h <= 'f') {
              code |= static_cast<unsigned int>(h - 'a' + 10);
            } else if (h >= 'A' && h <= 'F') {
              code |= static_cast<unsigned int>(h - 'A' + 10);
            } else {
              return false;
            }
          }
          if (code < 0x80u) {
            out.push_back(static_cast<char>(code));
          } else if (code < 0x800u) {
            out.push_back(static_cast<char>(0xC0u | (code >> 6)));
            out.push_back(static_cast<char>(0x80u | (code & 0x3Fu)));
          } else {
            out.push_back(static_cast<char>(0xE0u | (code >> 12)));
            out.push_back(static_cast<char>(0x80u | ((code >> 6) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (code & 0x3Fu)));
          }
          break;
        }
        default:
          return false;
      }
    } else {
      out.push_back(c);
    }
  }
  return false;
}

bool parse_json_int64(std::string_view s, std::size_t& pos, std::int64_t& out) {
  skip_ws(s, pos);
  if (pos >= s.size()) {
    return false;
  }
  bool neg = false;
  if (s[pos] == '-') {
    neg = true;
    ++pos;
  }
  if (pos >= s.size() || s[pos] < '0' || s[pos] > '9') {
    return false;
  }
  constexpr std::uint64_t kMaxPos =
      static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
  const std::uint64_t limit = neg ? (kMaxPos + 1ULL) : kMaxPos;
  std::uint64_t val = 0;
  while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9') {
    const std::uint64_t digit = static_cast<std::uint64_t>(s[pos] - '0');
    if (val > (limit - digit) / 10ULL) {
      return false;
    }
    val = val * 10ULL + digit;
    ++pos;
  }
  if (neg) {
    out = (val == kMaxPos + 1ULL) ? std::numeric_limits<std::int64_t>::min()
                                  : -static_cast<std::int64_t>(val);
  } else {
    out = static_cast<std::int64_t>(val);
  }
  return true;
}

bool parse_json_string_array(std::string_view s, std::size_t& pos,
                             std::vector<std::string>& out) {
  skip_ws(s, pos);
  if (pos >= s.size() || s[pos] != '[') {
    return false;
  }
  ++pos;
  out.clear();
  skip_ws(s, pos);
  if (pos < s.size() && s[pos] == ']') {
    ++pos;
    return true;
  }
  while (pos < s.size()) {
    std::string item;
    if (!parse_json_string(s, pos, item)) {
      return false;
    }
    out.push_back(std::move(item));
    skip_ws(s, pos);
    if (pos < s.size() && s[pos] == ',') {
      ++pos;
      continue;
    }
    if (pos < s.size() && s[pos] == ']') {
      ++pos;
      return true;
    }
    return false;
  }
  return false;
}

inline constexpr int kMaxJsonDepth = 32;

bool skip_json_value(std::string_view s, std::size_t& pos, int depth = 0);

bool skip_json_object(std::string_view s, std::size_t& pos, int depth) {
  if (depth >= kMaxJsonDepth) {
    return false;
  }
  skip_ws(s, pos);
  if (pos >= s.size() || s[pos] != '{') {
    return false;
  }
  ++pos;
  skip_ws(s, pos);
  if (pos < s.size() && s[pos] == '}') {
    ++pos;
    return true;
  }
  while (pos < s.size()) {
    std::string key;
    if (!parse_json_string(s, pos, key)) {
      return false;
    }
    skip_ws(s, pos);
    if (pos >= s.size() || s[pos] != ':') {
      return false;
    }
    ++pos;
    if (!skip_json_value(s, pos, depth + 1)) {
      return false;
    }
    skip_ws(s, pos);
    if (pos < s.size() && s[pos] == ',') {
      ++pos;
      continue;
    }
    if (pos < s.size() && s[pos] == '}') {
      ++pos;
      return true;
    }
    return false;
  }
  return false;
}

bool skip_json_array(std::string_view s, std::size_t& pos, int depth) {
  if (depth >= kMaxJsonDepth) {
    return false;
  }
  skip_ws(s, pos);
  if (pos >= s.size() || s[pos] != '[') {
    return false;
  }
  ++pos;
  skip_ws(s, pos);
  if (pos < s.size() && s[pos] == ']') {
    ++pos;
    return true;
  }
  while (pos < s.size()) {
    if (!skip_json_value(s, pos, depth + 1)) {
      return false;
    }
    skip_ws(s, pos);
    if (pos < s.size() && s[pos] == ',') {
      ++pos;
      continue;
    }
    if (pos < s.size() && s[pos] == ']') {
      ++pos;
      return true;
    }
    return false;
  }
  return false;
}

bool skip_json_value(std::string_view s, std::size_t& pos, int depth) {
  if (depth >= kMaxJsonDepth) {
    return false;
  }
  skip_ws(s, pos);
  if (pos >= s.size()) {
    return false;
  }
  const char c = s[pos];
  if (c == '"') {
    std::string tmp;
    return parse_json_string(s, pos, tmp);
  }
  if (c == '{') {
    return skip_json_object(s, pos, depth);
  }
  if (c == '[') {
    return skip_json_array(s, pos, depth);
  }
  if (s.substr(pos, 4) == "true") {
    pos += 4;
    return true;
  }
  if (s.substr(pos, 5) == "false") {
    pos += 5;
    return true;
  }
  if (s.substr(pos, 4) == "null") {
    pos += 4;
    return true;
  }
  while (pos < s.size() &&
         (s[pos] == '-' || s[pos] == '+' || s[pos] == '.' || s[pos] == 'e' ||
          s[pos] == 'E' || (s[pos] >= '0' && s[pos] <= '9'))) {
    ++pos;
  }
  return true;
}

bool parse_ipv4_octets_local(std::string_view ip,
                            std::array<std::uint8_t, 4>& out) noexcept {
  if (ip.empty()) {
    return false;
  }
  std::size_t idx = 0;
  std::size_t pos = 0;
  while (idx < 4) {
    if (pos >= ip.size() || ip[pos] < '0' || ip[pos] > '9') {
      return false;
    }
    unsigned int val = 0;
    std::size_t digits = 0;
    while (pos < ip.size() && ip[pos] >= '0' && ip[pos] <= '9') {
      val = val * 10u + static_cast<unsigned int>(ip[pos] - '0');
      ++pos;
      ++digits;
      if (digits > 3 || val > 255u) {
        return false;
      }
    }
    out[idx++] = static_cast<std::uint8_t>(val);
    if (idx < 4) {
      if (pos >= ip.size() || ip[pos] != '.') {
        return false;
      }
      ++pos;
    }
  }
  return pos == ip.size();
}

std::string format_ipv4_octets_local(const std::array<std::uint8_t, 4>& o) {
  return std::to_string(o[0]) + "." + std::to_string(o[1]) + "." +
         std::to_string(o[2]) + "." + std::to_string(o[3]);
}

bool ips_in_same_subnet(std::string_view ip_a, std::string_view mask,
                        std::string_view ip_b) noexcept {
  std::array<std::uint8_t, 4> a{};
  std::array<std::uint8_t, 4> b{};
  if (!parse_ipv4_octets_local(ip_a, a) || !parse_ipv4_octets_local(ip_b, b)) {
    return false;
  }
  std::array<std::uint8_t, 4> m{255, 255, 255, 0};
  if (!mask.empty()) {
    std::array<std::uint8_t, 4> parsed_m{};
    if (parse_ipv4_octets_local(mask, parsed_m) &&
        (parsed_m[0] != 0 || parsed_m[1] != 0 || parsed_m[2] != 0 ||
         parsed_m[3] != 0)) {
      m = parsed_m;
    }
  }
  for (std::size_t i = 0; i < 4; ++i) {
    if ((a[i] & m[i]) != (b[i] & m[i])) {
      return false;
    }
  }
  return true;
}

LanClientError map_policy_error(deskmate::lan::LanPolicyError err) noexcept {
  switch (err) {
    case deskmate::lan::LanPolicyError::Ok:
      return LanClientError::None;
    case deskmate::lan::LanPolicyError::InvalidAddress:
      return LanClientError::InvalidAddress;
    case deskmate::lan::LanPolicyError::PublicAddressForbidden:
      return LanClientError::PublicAddressForbidden;
    case deskmate::lan::LanPolicyError::InvalidPort:
      return LanClientError::InvalidPort;
    case deskmate::lan::LanPolicyError::InvalidPairingUri:
      return LanClientError::InvalidPairingUri;
  }
  return LanClientError::InvalidAddress;
}

}  // namespace

ResolvedLanConnectParams resolve_lan_connect_params(
    std::string_view target_ip, int requested_timeout_ms,
    std::uint16_t requested_max_shard_payload) noexcept {
  ResolvedLanConnectParams params;
  params.connect_timeout_ms = requested_timeout_ms;
  params.max_shard_payload =
      requested_max_shard_payload == 0
          ? static_cast<std::uint16_t>(deskmate::lan::kDefaultLanShardPayload)
          : requested_max_shard_payload;

  if (deskmate::lan::is_cgnat_lan_ipv4(target_ip)) {
    if (params.connect_timeout_ms <= 0 ||
        params.connect_timeout_ms == kDefaultLanConnectTimeoutMs) {
      params.connect_timeout_ms = kTailscaleConnectTimeoutMs;
    }
    if (requested_max_shard_payload == 0 ||
        requested_max_shard_payload ==
            static_cast<std::uint16_t>(deskmate::lan::kDefaultLanShardPayload)) {
      params.max_shard_payload =
          static_cast<std::uint16_t>(deskmate::lan::kTailscaleLanShardPayload);
    }
  }
  return params;
}

std::string_view lan_client_error_name(LanClientError error) noexcept {
  switch (error) {
    case LanClientError::None:
      return "none";
    case LanClientError::InvalidAddress:
      return "invalid_address";
    case LanClientError::PublicAddressForbidden:
      return "public_address_forbidden";
    case LanClientError::InvalidPort:
      return "invalid_port";
    case LanClientError::InvalidPairingUri:
      return "invalid_pairing_uri";
    case LanClientError::ConnectFailed:
      return "connect_failed";
    case LanClientError::HandshakeTimeout:
      return "handshake_timeout";
    case LanClientError::HandshakeFailed:
      return "handshake_failed";
    case LanClientError::PairingRequired:
      return "pairing_required";
    case LanClientError::FingerprintMismatch:
      return "fingerprint_mismatch";
    case LanClientError::PinLockedOut:
      return "pin_locked_out";
    case LanClientError::IdentityStoreError:
      return "identity_store_error";
    case LanClientError::IoError:
      return "io_error";
    case LanClientError::Cancelled:
      return "cancelled";
  }
  return "unknown";
}

std::string compute_subnet_broadcast_ipv4(std::string_view ipv4,
                                        std::string_view mask) noexcept {
  std::array<std::uint8_t, 4> ip_oct{};
  if (!parse_ipv4_octets_local(ipv4, ip_oct)) {
    return {};
  }
  std::array<std::uint8_t, 4> mask_oct{255, 255, 255, 0};
  if (!mask.empty()) {
    std::array<std::uint8_t, 4> parsed_mask{};
    if (parse_ipv4_octets_local(mask, parsed_mask) &&
        (parsed_mask[0] != 0 || parsed_mask[1] != 0 ||
         parsed_mask[2] != 0 || parsed_mask[3] != 0)) {
      mask_oct = parsed_mask;
    }
  }
  if (mask_oct[0] == 255 && mask_oct[1] == 255 && mask_oct[2] == 255 &&
      mask_oct[3] == 255) {
    return {};
  }
  std::array<std::uint8_t, 4> bcast{};
  for (std::size_t i = 0; i < 4; ++i) {
    bcast[i] = static_cast<std::uint8_t>((ip_oct[i] & mask_oct[i]) |
                                         (~mask_oct[i] & 0xFFu));
  }
  if (bcast == ip_oct) {
    return {};
  }
  return format_ipv4_octets_local(bcast);
}

// --- LanDiscoveryClient ---

std::optional<DiscoveredLanHost> LanDiscoveryClient::parse_discovery_response(
    std::string_view payload, std::string_view source_ip,
    bool allow_loopback) {
  if (deskmate::lan::validate_lan_address(source_ip, allow_loopback) !=
      deskmate::lan::LanPolicyError::Ok) {
    return std::nullopt;
  }
  if (payload.size() <= kLanDiscoveryResponsePrefix.size() ||
      payload.substr(0, kLanDiscoveryResponsePrefix.size()) !=
          kLanDiscoveryResponsePrefix) {
    return std::nullopt;
  }

  const std::string_view json =
      payload.substr(kLanDiscoveryResponsePrefix.size());
  std::size_t pos = 0;
  skip_ws(json, pos);
  if (pos >= json.size() || json[pos] != '{') {
    return std::nullopt;
  }
  ++pos;

  std::int64_t version = 0;
  std::int64_t port = 0;
  std::string fp;
  std::string id;
  std::string os_tag;
  std::string host_name;
  std::vector<std::string> advertised_usb_ips;

  skip_ws(json, pos);
  if (pos < json.size() && json[pos] == '}') {
    return std::nullopt;
  }

  while (pos < json.size()) {
    std::string key;
    if (!parse_json_string(json, pos, key)) {
      return std::nullopt;
    }
    skip_ws(json, pos);
    if (pos >= json.size() || json[pos] != ':') {
      return std::nullopt;
    }
    ++pos;

    if (key == "v") {
      if (!parse_json_int64(json, pos, version)) {
        return std::nullopt;
      }
    } else if (key == "port") {
      if (!parse_json_int64(json, pos, port)) {
        return std::nullopt;
      }
    } else if (key == "fp") {
      if (!parse_json_string(json, pos, fp)) {
        return std::nullopt;
      }
    } else if (key == "id") {
      if (!parse_json_string(json, pos, id)) {
        return std::nullopt;
      }
    } else if (key == "os") {
      if (!parse_json_string(json, pos, os_tag)) {
        return std::nullopt;
      }
    } else if (key == "name") {
      if (!parse_json_string(json, pos, host_name)) {
        return std::nullopt;
      }
    } else if (key == "usbIps") {
      std::vector<std::string> raw_usb_ips;
      if (!parse_json_string_array(json, pos, raw_usb_ips)) {
        return std::nullopt;
      }
      for (auto& usb_ip : raw_usb_ips) {
        if (deskmate::lan::validate_lan_address(usb_ip, allow_loopback) ==
                deskmate::lan::LanPolicyError::Ok &&
            std::find(advertised_usb_ips.begin(), advertised_usb_ips.end(),
                      usb_ip) == advertised_usb_ips.end()) {
          advertised_usb_ips.push_back(std::move(usb_ip));
        }
      }
    } else {
      if (!skip_json_value(json, pos)) {
        return std::nullopt;
      }
    }

    skip_ws(json, pos);
    if (pos < json.size() && json[pos] == ',') {
      ++pos;
      continue;
    }
    if (pos < json.size() && json[pos] == '}') {
      ++pos;
      break;
    }
    return std::nullopt;
  }

  if (version != 2 || port <= 0 || port > 65535) {
    return std::nullopt;
  }
  if (fp.empty()) {
    fp = id;
  }
  for (char& c : fp) {
    if (c >= 'A' && c <= 'F') {
      c = static_cast<char>(c - 'A' + 'a');
    }
  }

  DiscoveredLanHost host;
  host.ip = std::string(source_ip);
  host.tcp_port = static_cast<std::uint16_t>(port);
  host.host_name = host_name.empty() ? host.ip : std::move(host_name);
  host.os_tag = std::move(os_tag);
  host.fingerprint = std::move(fp);
  host.last_seen_ms = current_epoch_ms();
  host.advertised_usb_ips = std::move(advertised_usb_ips);
  host.is_usb_ip =
      std::find(host.advertised_usb_ips.begin(), host.advertised_usb_ips.end(),
                host.ip) != host.advertised_usb_ips.end();
  return host;
}

void LanDiscoveryClient::merge_discovered_host(
    std::vector<DiscoveredLanHost>& hosts, DiscoveredLanHost candidate) {
  const std::string key =
      !candidate.fingerprint.empty()
          ? candidate.fingerprint
          : (candidate.ip + ":" + std::to_string(candidate.tcp_port));
  for (auto& existing : hosts) {
    const std::string existing_key =
        !existing.fingerprint.empty()
            ? existing.fingerprint
            : (existing.ip + ":" + std::to_string(existing.tcp_port));
    if (existing_key != key) {
      continue;
    }
    if (existing.is_usb_ip && !candidate.is_usb_ip) {
      // Never downgrade an already-discovered USB-IP entry to Wi-Fi.
      existing.last_seen_ms =
          std::max(existing.last_seen_ms, candidate.last_seen_ms);
      return;
    }
    if (!existing.is_usb_ip && candidate.is_usb_ip) {
      // Upgrade Wi-Fi entry to USB-IP.
      existing = std::move(candidate);
      return;
    }
    const std::int64_t latest_seen =
        std::max(existing.last_seen_ms, candidate.last_seen_ms);
    existing = std::move(candidate);
    existing.last_seen_ms = latest_seen;
    return;
  }
  hosts.push_back(std::move(candidate));
}

std::vector<DiscoveredLanHost> LanDiscoveryClient::discover(
    std::uint32_t timeout_ms, std::uint16_t discovery_udp_port,
    bool allow_loopback, std::string_view explicit_target_ip,
    const std::vector<LocalLanInterface>& extra_local_ifaces) const {
  std::vector<DiscoveredLanHost> results;
  if (discovery_udp_port == 0) {
    return results;
  }

  if (!explicit_target_ip.empty() &&
      deskmate::lan::validate_lan_address(explicit_target_ip, allow_loopback) !=
          deskmate::lan::LanPolicyError::Ok) {
    return results;
  }

  const std::string_view bind_ip =
      (allow_loopback && explicit_target_ip == "127.0.0.1")
          ? std::string_view("127.0.0.1")
          : std::string_view{};

  UdpSocket udp;
  if (!udp.bind(0, /*allow_broadcast=*/true, bind_ip,
                /*enlarge_buffers=*/false)) {
    return results;
  }

  struct IfaceProbeSocket {
    std::string local_ip;
    std::string mask;
    std::string bcast;
    UdpSocket socket;
  };
  std::vector<IfaceProbeSocket> iface_sockets;
  std::set<std::string> seen_iface_ips;

  const std::span<const std::uint8_t> req_bytes(
      reinterpret_cast<const std::uint8_t*>(kLanDiscoveryRequestPrefix.data()),
      kLanDiscoveryRequestPrefix.size());

  auto merge_extra_ifaces = [&](LocalLanInterfaces& target) {
    if (extra_local_ifaces.empty()) {
      return;
    }
    for (const auto& extra : extra_local_ifaces) {
      if (extra.ipv4.empty()) {
        continue;
      }
      int prio = lan_ipv4_priority(extra.ipv4);
      if (prio <= 0) {
        continue;
      }
      const bool extra_is_usb =
          extra.is_usb_tether ||
          is_usb_network_interface(extra.name, extra.ipv4);
      bool found_existing = false;
      for (auto& existing : target.candidates) {
        if (existing.ipv4 == extra.ipv4) {
          found_existing = true;
          if (extra_is_usb && !existing.is_usb_tether) {
            existing.is_usb_tether = true;
            existing.priority = 250;
          }
          if (existing.name.empty() && !extra.name.empty()) {
            existing.name = extra.name;
          }
          if (existing.ipv4_mask.empty() && !extra.ipv4_mask.empty()) {
            existing.ipv4_mask = extra.ipv4_mask;
          }
          break;
        }
      }
      if (!found_existing) {
        LocalLanInterface merged = extra;
        merged.is_usb_tether = extra_is_usb;
        merged.priority =
            extra_is_usb ? 250 : (extra.priority > 0 ? extra.priority : prio);
        target.candidates.push_back(std::move(merged));
      }
    }
  };

  LocalLanInterfaces local_ifaces = enumerate_local_lan_ipv4();
  merge_extra_ifaces(local_ifaces);
  std::set<std::string> known_usb_ips;
  std::set<std::string> probed_usb_ips;

  auto sync_iface_sockets = [&]() {
    if (!explicit_target_ip.empty()) {
      return;
    }
    for (const auto& iface : local_ifaces.candidates) {
      if (iface.ipv4.empty() || iface.ipv4 == "127.0.0.1" ||
          seen_iface_ips.count(iface.ipv4) > 0) {
        continue;
      }
      const std::string bcast =
          compute_subnet_broadcast_ipv4(iface.ipv4, iface.ipv4_mask);
      if (bcast.empty()) {
        continue;
      }
      seen_iface_ips.insert(iface.ipv4);
      IfaceProbeSocket entry;
      entry.local_ip = iface.ipv4;
      entry.mask = iface.ipv4_mask;
      entry.bcast = bcast;
      if (entry.socket.bind(0, /*allow_broadcast=*/true, iface.ipv4,
                            /*enlarge_buffers=*/false)) {
        iface_sockets.push_back(std::move(entry));
      }
    }
  };

  auto send_probes = [&]() {
    local_ifaces = enumerate_local_lan_ipv4();
    merge_extra_ifaces(local_ifaces);
    if (!explicit_target_ip.empty()) {
      (void)udp.send_to(req_bytes, explicit_target_ip, discovery_udp_port,
                        allow_loopback);
      return;
    }
    sync_iface_sockets();
    (void)udp.send_limited_broadcast(req_bytes, discovery_udp_port);

    std::set<std::string> bcast_targets;
    for (const auto& iface : local_ifaces.candidates) {
      const std::string bcast =
          compute_subnet_broadcast_ipv4(iface.ipv4, iface.ipv4_mask);
      if (!bcast.empty() && bcast_targets.insert(bcast).second) {
        (void)udp.send_to(req_bytes, bcast, discovery_udp_port,
                          /*allow_loopback=*/false);
      }
    }
    for (auto& iface_sock : iface_sockets) {
      (void)iface_sock.socket.send_to(req_bytes, iface_sock.bcast,
                                      discovery_udp_port,
                                      /*allow_loopback=*/false);
      (void)iface_sock.socket.send_limited_broadcast(req_bytes,
                                                     discovery_udp_port);
    }
    const auto usb_arp_peers = enumerate_active_usb_arp_peers(local_ifaces);
    for (const auto& peer_ip : usb_arp_peers) {
      known_usb_ips.insert(peer_ip);
      (void)udp.send_to(req_bytes, peer_ip, discovery_udp_port,
                        /*allow_loopback=*/false);
      for (auto& iface_sock : iface_sockets) {
        if (ips_in_same_subnet(iface_sock.local_ip, iface_sock.mask, peer_ip)) {
          (void)iface_sock.socket.send_to(req_bytes, peer_ip,
                                          discovery_udp_port,
                                          /*allow_loopback=*/false);
        }
      }
    }
    if (allow_loopback) {
      (void)udp.send_to(req_bytes, "127.0.0.1", discovery_udp_port,
                        /*allow_loopback=*/true);
    }
  };

  send_probes();

  const std::uint32_t clamped_timeout_ms =
      std::clamp<std::uint32_t>(timeout_ms, 50U, 5000U);
  const auto start_tp = std::chrono::steady_clock::now();
  auto deadline = start_tp + std::chrono::milliseconds(clamped_timeout_ms);
  const auto second_probe_tp =
      start_tp + std::chrono::milliseconds(clamped_timeout_ms / 2U);
  bool sent_second_probe = (clamped_timeout_ms < 250U);
  bool extended_for_usb_probe = false;

  std::array<std::uint8_t, 1024> buf{};

  auto drain_socket = [&](UdpSocket& sock) -> bool {
    bool received_any = false;
    for (int i = 0; i < 32; ++i) {
      std::string peer_ip;
      std::uint16_t peer_port = 0;
      const auto res = sock.recv_from(buf, peer_ip, peer_port, allow_loopback);
      if (res.status != deskmate::protocol::IoStatus::Ok || res.bytes == 0) {
        break;
      }
      received_any = true;
      const std::string_view payload(
          reinterpret_cast<const char*>(buf.data()), res.bytes);
      auto parsed = parse_discovery_response(payload, peer_ip, allow_loopback);
      if (!parsed.has_value()) {
        continue;
      }
      for (const auto& usb_ip : parsed->advertised_usb_ips) {
        known_usb_ips.insert(usb_ip);
        if (probed_usb_ips.insert(usb_ip).second && usb_ip != peer_ip) {
          (void)udp.send_to(req_bytes, usb_ip, discovery_udp_port,
                            allow_loopback);
          for (auto& iface_sock : iface_sockets) {
            if (ips_in_same_subnet(iface_sock.local_ip, iface_sock.mask,
                                   usb_ip)) {
              (void)iface_sock.socket.send_to(req_bytes, usb_ip,
                                              discovery_udp_port,
                                              allow_loopback);
            }
          }
          if (!extended_for_usb_probe) {
            const auto now_tp = std::chrono::steady_clock::now();
            const auto min_deadline = now_tp + std::chrono::milliseconds(150);
            if (deadline < min_deadline) {
              deadline = min_deadline;
              extended_for_usb_probe = true;
            }
          }
        }
      }
      parsed->is_usb_ip = parsed->is_usb_ip ||
                          is_peer_on_usb_network(peer_ip, local_ifaces) ||
                          (known_usb_ips.count(peer_ip) > 0);
      merge_discovered_host(results, std::move(*parsed));
    }
    return received_any;
  };

  while (true) {
    const auto now = std::chrono::steady_clock::now();
    if (!sent_second_probe && now >= second_probe_tp) {
      send_probes();
      sent_second_probe = true;
    }

    bool received_any = drain_socket(udp);
    for (auto& iface_sock : iface_sockets) {
      if (drain_socket(iface_sock.socket)) {
        received_any = true;
      }
    }

    if (std::chrono::steady_clock::now() >= deadline) {
      break;
    }
    if (!received_any) {
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
  }

  for (auto& host : results) {
    if (!host.is_usb_ip && known_usb_ips.count(host.ip) > 0) {
      host.is_usb_ip = true;
    }
  }

  std::sort(results.begin(), results.end(),
            [](const DiscoveredLanHost& a, const DiscoveredLanHost& b) {
              if (a.is_usb_ip != b.is_usb_ip) {
                return a.is_usb_ip && !b.is_usb_ip;
              }
              if (a.host_name != b.host_name) {
                return a.host_name < b.host_name;
              }
              return a.ip < b.ip;
            });
  return results;
}

// --- LanClientSession ---

LanClientSession::LanClientSession(LanIdentityStore& identity_store)
    : identity_store_(identity_store) {}

LanClientSession::~LanClientSession() noexcept {
  disconnect();
  deskmate::lan::secure_zero(udp_key_.data(), udp_key_.size());
}

void LanClientSession::set_error(LanClientError err, std::string detail) {
  std::lock_guard<std::mutex> lock(stats_mutex_);
  stats_.last_error = err;
  stats_.last_error_detail = std::move(detail);
}

void LanClientSession::interrupt() noexcept {
  interrupted_.store(true, std::memory_order_release);
  std::lock_guard<std::mutex> lock(io_interrupt_mutex_);
  if (active_tcp_fd_ != kInvalidNativeSocket) {
    shutdown_native_socket_for_interrupt(active_tcp_fd_);
  }
  if (active_udp_fd_ != kInvalidNativeSocket) {
    shutdown_native_socket_for_interrupt(active_udp_fd_);
  }
}

LanClientError LanClientSession::connect(
    const LanConnectRequest& req, const std::atomic<bool>* cancel_flag) {
  disconnect();
  interrupted_.store(false, std::memory_order_release);
  const auto is_cancelled = [&]() noexcept {
    return interrupted_.load(std::memory_order_acquire) ||
           (cancel_flag != nullptr &&
            cancel_flag->load(std::memory_order_acquire));
  };

  std::string target_ip = req.host_ip;
  std::uint16_t target_port = req.tcp_port;
  std::string expected_fp = req.expected_fingerprint;
  deskmate::lan::LanHandshakeMode mode =
      deskmate::lan::LanHandshakeMode::TrustedReconnect;
  std::array<std::uint8_t, 16> qr_token{};

  if (!req.qr_uri.empty()) {
    deskmate::lan::LanPairingEndpoint parsed{};
    const auto perr =
        deskmate::lan::parse_pairing_uri(req.qr_uri, parsed, req.allow_loopback);
    if (perr != deskmate::lan::LanPolicyError::Ok) {
      const auto err = map_policy_error(perr);
      set_error(err, std::string(deskmate::lan::lan_policy_error_name(perr)));
      return err;
    }
    target_ip = parsed.ip;
    target_port = parsed.port;
    expected_fp = parsed.fingerprint_hex;
    qr_token = parsed.token;
    mode = deskmate::lan::LanHandshakeMode::FirstPairQr;
  } else {
    const auto addr_err =
        deskmate::lan::validate_lan_address(target_ip, req.allow_loopback);
    if (addr_err != deskmate::lan::LanPolicyError::Ok) {
      const auto err = map_policy_error(addr_err);
      set_error(err,
                std::string(deskmate::lan::lan_policy_error_name(addr_err)));
      return err;
    }
    if (target_port == 0) {
      set_error(LanClientError::InvalidPort, "invalid_port");
      return LanClientError::InvalidPort;
    }
    if (!req.pin.empty()) {
      mode = deskmate::lan::LanHandshakeMode::FirstPairPin;
    } else {
      mode = deskmate::lan::LanHandshakeMode::TrustedReconnect;
    }
  }

  for (char& c : expected_fp) {
    if (c >= 'A' && c <= 'F') {
      c = static_cast<char>(c - 'A' + 'a');
    }
  }

  if (!identity_store_.is_loaded()) {
    set_error(LanClientError::IdentityStoreError, "identity_store_not_loaded");
    return LanClientError::IdentityStoreError;
  }

  if (mode == deskmate::lan::LanHandshakeMode::TrustedReconnect) {
    const auto trusted = identity_store_.trusted_devices();
    bool has_match = !trusted.empty();
    if (!expected_fp.empty()) {
      has_match = false;
      for (const auto& d : trusted) {
        if (d.fingerprint == expected_fp) {
          has_match = true;
          break;
        }
      }
    }
    if (!has_match) {
      set_error(LanClientError::PairingRequired, "host_not_trusted");
      return LanClientError::PairingRequired;
    }
  }

  if (is_cancelled()) {
    set_error(LanClientError::Cancelled, "cancelled");
    return LanClientError::Cancelled;
  }

  const ResolvedLanConnectParams connect_params = resolve_lan_connect_params(
      target_ip, req.connect_timeout_ms, req.max_shard_payload);

  auto tcp = std::make_unique<TcpByteIo>();
  std::string connect_error_detail;
  if (!TcpByteIo::connect(target_ip, target_port, *tcp, req.allow_loopback,
                          connect_params.connect_timeout_ms, cancel_flag,
                          &interrupted_, &connect_error_detail)) {
    if (is_cancelled() || connect_error_detail == "cancelled") {
      set_error(LanClientError::Cancelled, "cancelled");
      return LanClientError::Cancelled;
    }
    set_error(LanClientError::ConnectFailed,
              connect_error_detail.empty() ? "tcp_connect_failed"
                                           : connect_error_detail);
    return LanClientError::ConnectFailed;
  }
  {
    std::lock_guard<std::mutex> lock(io_interrupt_mutex_);
    active_tcp_fd_ = tcp->native_handle();
  }
  auto clear_active_tcp_and_close = [&]() noexcept {
    {
      std::lock_guard<std::mutex> lock(io_interrupt_mutex_);
      active_tcp_fd_ = kInvalidNativeSocket;
    }
    tcp->close();
  };

  deskmate::lan::LanHandshakeConfig hs_cfg;
  hs_cfg.role = deskmate::lan::LanHandshakeRole::Device;
  hs_cfg.mode = mode;
  hs_cfg.ed25519_seed = identity_store_.host_seed();
  hs_cfg.ed25519_public = identity_store_.host_public_key();
  if (!fill_os_random(hs_cfg.ephemeral_x25519_private) ||
      !fill_os_random(hs_cfg.random_nonce)) {
    clear_active_tcp_and_close();
    set_error(LanClientError::IoError, "rng_failed");
    return LanClientError::IoError;
  }
  hs_cfg.device_name = req.device_name;
  hs_cfg.platform = req.client_platform;

  if (mode == deskmate::lan::LanHandshakeMode::FirstPairPin) {
    hs_cfg.pin = req.pin;
    hs_cfg.pbkdf2_iterations = req.pbkdf2_iterations;
  } else if (mode == deskmate::lan::LanHandshakeMode::FirstPairQr) {
    hs_cfg.qr_token = qr_token;
  } else {
    hs_cfg.trust_verifier =
        [this, expected_fp](
            std::span<const std::uint8_t, deskmate::lan::kEd25519PublicKeySize>
                peer_pub) {
          if (!identity_store_.is_trusted(peer_pub)) {
            return false;
          }
          if (!expected_fp.empty() &&
              deskmate::lan::compute_device_fingerprint(peer_pub) !=
                  expected_fp) {
            return false;
          }
          return true;
        };
  }
  deskmate::lan::secure_zero(qr_token.data(), qr_token.size());

  deskmate::lan::LanHandshake hs(*tcp, std::move(hs_cfg));
  hs.start();

  const int clamped_hs_timeout_ms =
      std::clamp<int>(req.handshake_timeout_ms, 500, 30000);
  const auto deadline = std::chrono::steady_clock::now() +
                        std::chrono::milliseconds(clamped_hs_timeout_ms);

  while (hs.state() != deskmate::lan::LanHandshakeState::Completed &&
         hs.state() != deskmate::lan::LanHandshakeState::Failed) {
    if (is_cancelled()) {
      tcp->cancel();
      clear_active_tcp_and_close();
      set_error(LanClientError::Cancelled, "cancelled");
      return LanClientError::Cancelled;
    }
    hs.pump();
    if (hs.state() == deskmate::lan::LanHandshakeState::Completed ||
        hs.state() == deskmate::lan::LanHandshakeState::Failed) {
      break;
    }
    if (std::chrono::steady_clock::now() >= deadline) {
      clear_active_tcp_and_close();
      set_error(LanClientError::HandshakeTimeout, "handshake_timeout");
      return LanClientError::HandshakeTimeout;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }

  if (hs.state() != deskmate::lan::LanHandshakeState::Completed ||
      !hs.session_keys().has_value()) {
    const auto hs_err = hs.error();
    clear_active_tcp_and_close();
    if (is_cancelled()) {
      set_error(LanClientError::Cancelled, "cancelled");
      return LanClientError::Cancelled;
    }
    if (hs_err == deskmate::lan::LanHandshakeError::UntrustedPeer ||
        (mode == deskmate::lan::LanHandshakeMode::TrustedReconnect &&
         (hs_err == deskmate::lan::LanHandshakeError::AuthenticationFailed ||
          hs_err == deskmate::lan::LanHandshakeError::IoError))) {
      set_error(LanClientError::PairingRequired, "pairing_required");
      return LanClientError::PairingRequired;
    }
    if (hs_err == deskmate::lan::LanHandshakeError::PinLockedOut) {
      set_error(LanClientError::PinLockedOut, "pin_locked_out");
      return LanClientError::PinLockedOut;
    }
    set_error(LanClientError::HandshakeFailed, "handshake_failed");
    return LanClientError::HandshakeFailed;
  }

  const auto& keys = *hs.session_keys();
  if (!expected_fp.empty() && keys.peer.fingerprint != expected_fp) {
    clear_active_tcp_and_close();
    set_error(LanClientError::FingerprintMismatch, "fingerprint_mismatch");
    return LanClientError::FingerprintMismatch;
  }

  (void)identity_store_.trust_device(keys.peer);

  tcp_io_ = std::move(tcp);
  // Client TX = k_tcp_c2h, Client RX = k_tcp_h2c.
  encrypted_io_ = std::make_unique<deskmate::lan::EncryptedByteIo>(
      *tcp_io_, keys.k_tcp_c2h, keys.k_tcp_h2c, keys.session_nonce);

  const std::string_view udp_bind_ip =
      (req.allow_loopback && target_ip == "127.0.0.1")
          ? std::string_view("127.0.0.1")
          : std::string_view{};
  (void)udp_.bind(0, /*allow_broadcast=*/false, udp_bind_ip,
                  /*enlarge_buffers=*/true);
  {
    std::lock_guard<std::mutex> lock(io_interrupt_mutex_);
    active_tcp_fd_ = tcp_io_->native_handle();
    active_udp_fd_ = udp_.native_handle();
  }

  udp_key_ = keys.k_udp_video;
  session_nonce_ = keys.session_nonce;
  peer_ = keys.peer;
  host_ip_ = target_ip;
  tcp_port_ = target_port;
  host_udp_port_ = 0;
  fec_mode_ = req.fec_mode;
  max_shard_payload_ = std::clamp<std::uint16_t>(
      connect_params.max_shard_payload,
      deskmate::protocol::kLanMinShardPayload,
      deskmate::protocol::kLanMaxShardPayload);
  allow_loopback_ = req.allow_loopback;
  is_usb_ip_ = is_peer_on_usb_network(host_ip_, enumerate_local_lan_ipv4());

  connected_ = true;
  udp_active_ = false;
  fallback_tcp_ = !udp_.is_open();
  received_any_udp_ = false;
  reset_udp_renegotiation_state();
  last_tcp_video_seq_.reset();
  bind_retry_count_ = 0;
  video_stream_id_ = 0;
  key_epoch_ = 0;
  last_bind_sent_us_ = 0;
  last_feedback_us_ = 0;
  win_rx_bytes_ = 0;
  tcp_rx_baseline_ = 0;
  tcp_tx_baseline_ = 0;

  {
    std::lock_guard<std::mutex> lock(stats_mutex_);
    stats_ = LanClientStats{};
    stats_.connected = true;
    stats_.is_usb_ip = is_usb_ip_;
    stats_.udp_active = false;
    stats_.fallback_tcp = fallback_tcp_;
    stats_.transport_label = "LAN TCP";
    stats_.host_ip = host_ip_;
    stats_.tcp_port = tcp_port_;
    stats_.local_udp_port = udp_.local_port();
    stats_.host_name = peer_.device_name;
    stats_.host_fingerprint = peer_.fingerprint;
    stats_.last_error = LanClientError::None;
  }

  return LanClientError::None;
}

void LanClientSession::disconnect() noexcept {
  stop_udp_rx_thread();
  {
    std::lock_guard<std::mutex> lock(io_interrupt_mutex_);
    active_tcp_fd_ = kInvalidNativeSocket;
    active_udp_fd_ = kInvalidNativeSocket;
  }
  connected_ = false;
  is_usb_ip_ = false;
  {
    std::lock_guard<std::mutex> mlock(media_mutex_);
    udp_active_ = false;
    fallback_tcp_ = false;
    received_any_udp_ = false;
    reset_udp_renegotiation_state();
    last_tcp_video_seq_.reset();
    bind_retry_count_ = 0;
    video_stream_id_ = 0;
    key_epoch_ = 0;
    last_bind_sent_us_ = 0;
    reassembler_.reset();
    audio_receiver_.reset();
    async_ready_frames_.clear();
    control_draining_async_ = false;
    udp_direct_in_flight_ = 0;
    host_udp_port_ = 0;
  }
  {
    std::lock_guard<std::mutex> alock(audio_mutex_);
    received_udp_audio_.clear();
    udp_audio_callback_ = {};
  }
  udp_audio_active_.store(false, std::memory_order_release);
  async_idr_needed_.store(false, std::memory_order_release);
  session_recovery_gated_.store(false, std::memory_order_release);
  udp_.close();
  if (encrypted_io_) {
    encrypted_io_->cancel();
    encrypted_io_.reset();
  }
  if (tcp_io_) {
    tcp_io_->cancel();
    tcp_io_->close();
    tcp_io_.reset();
  }
  deskmate::lan::secure_zero(udp_key_.data(), udp_key_.size());
  session_nonce_ = 0;
  reset_video_config_tracking();
  {
    std::lock_guard<std::mutex> lock(stats_mutex_);
    stats_.connected = false;
    stats_.is_usb_ip = false;
    stats_.udp_active = false;
    stats_.udp_audio_active = false;
    stats_.udp_fallback_recoverable = false;
    sync_video_config_stats_locked();
  }
}

bool LanClientSession::is_connected() const noexcept {
  return connected_ && encrypted_io_ != nullptr && tcp_io_ != nullptr &&
         tcp_io_->is_open() && !encrypted_io_->failed();
}

NativeSocketHandle LanClientSession::tcp_native_handle() const noexcept {
  std::lock_guard<std::mutex> lock(io_interrupt_mutex_);
  return active_tcp_fd_;
}

NativeSocketHandle LanClientSession::udp_native_handle() const noexcept {
  std::lock_guard<std::mutex> lock(io_interrupt_mutex_);
  return active_udp_fd_;
}

bool LanClientSession::prepare_trusted_reconnect(LanConnectRequest& req) const {
  if (!is_connected() || peer_.fingerprint.empty() ||
      !identity_store_.is_trusted(peer_.ed25519_public)) {
    return false;
  }
  req.host_ip = host_ip_;
  req.tcp_port = tcp_port_;
  req.expected_fingerprint = peer_.fingerprint;
  req.pin.clear();
  req.qr_uri.clear();
  return true;
}

deskmate::protocol::ByteIo* LanClientSession::byte_io() noexcept {
  return encrypted_io_.get();
}

std::uint32_t LanClientSession::session_nonce() const noexcept {
  return session_nonce_;
}

deskmate::lan::LanPeerIdentity LanClientSession::peer_identity() const {
  return peer_;
}

std::uint64_t LanClientSession::tcp_rx_bytes() const noexcept {
  return tcp_io_ ? tcp_io_->rx_bytes() : 0;
}

std::uint64_t LanClientSession::tcp_tx_bytes() const noexcept {
  return tcp_io_ ? tcp_io_->tx_bytes() : 0;
}

deskmate::protocol::IoStatus LanClientSession::flush_tx() {
  if (!encrypted_io_) {
    return deskmate::protocol::IoStatus::Closed;
  }
  return encrypted_io_->flush_tx();
}

bool LanClientSession::send_video_config(
    deskmate::protocol::DeviceSession& session, std::uint32_t video_stream_id,
    std::uint8_t key_epoch) {
  if (!is_connected()) {
    return false;
  }
  deskmate::protocol::LanVideoConfigMessage msg;
  msg.version = deskmate::protocol::kLanVideoConfigEncodingVersion;
  msg.flags = udp_.is_open()
                  ? static_cast<std::uint8_t>(
                        deskmate::protocol::kLanVideoConfigFlagMultiBlockUdp |
                        deskmate::protocol::kLanVideoConfigFlagUdpAudio)
                  : deskmate::protocol::kLanVideoConfigFlagFallbackTcp;
  msg.udp_port = udp_.is_open() ? udp_.local_port() : 0;
  msg.max_shard_payload = max_shard_payload_;
  msg.fec_mode = fec_mode_;
  msg.key_epoch = key_epoch;
  msg.video_stream_id = video_stream_id;
  return session.send_lan_video_config(msg) ==
         deskmate::protocol::SessionCommandStatus::Ok;
}

void LanClientSession::reset_video_config_tracking() noexcept {
  desired_config_stream_id_ = 0;
  desired_config_key_epoch_ = 0;
  acked_config_stream_id_ = 0;
  acked_config_key_epoch_ = 0;
  config_in_flight_ = false;
  config_ack_received_ = false;
  config_retries_sent_ = 0;
  last_config_sent_us_ = 0;
}

void LanClientSession::sync_video_config_stats_locked() noexcept {
  stats_.desired_video_stream_id = desired_config_stream_id_;
  stats_.acked_video_stream_id = acked_config_stream_id_;
  stats_.video_config_retries = config_retries_sent_;
  stats_.video_config_acked = config_ack_received_;
}

bool LanClientSession::ensure_video_config(
    deskmate::protocol::DeviceSession& session, std::uint32_t video_stream_id,
    std::uint8_t key_epoch, std::uint64_t now_us) {
  if (!is_connected() ||
      session.state() != deskmate::protocol::SessionState::Streaming ||
      video_stream_id == 0) {
    return false;
  }
  if (desired_config_stream_id_ != video_stream_id ||
      desired_config_key_epoch_ != key_epoch) {
    desired_config_stream_id_ = video_stream_id;
    desired_config_key_epoch_ = key_epoch;
    acked_config_stream_id_ = 0;
    acked_config_key_epoch_ = 0;
    config_in_flight_ = false;
    config_ack_received_ = false;
    config_retries_sent_ = 0;
    last_config_sent_us_ = 0;
    std::lock_guard<std::mutex> lock(stats_mutex_);
    sync_video_config_stats_locked();
  }
  if (config_ack_received_ && acked_config_stream_id_ == video_stream_id &&
      acked_config_key_epoch_ == key_epoch) {
    return false;
  }
  if (!config_in_flight_) {
    const bool sent = send_video_config(session, video_stream_id, key_epoch);
    if (sent) {
      config_in_flight_ = true;
      last_config_sent_us_ = now_us;
      std::lock_guard<std::mutex> lock(stats_mutex_);
      sync_video_config_stats_locked();
    }
    return sent;
  }
  if (config_retries_sent_ >= kLanVideoConfigMaxRetries) {
    return false;
  }
  const std::uint64_t delay_us = lan_video_config_retry_delay_us(
      static_cast<std::uint8_t>(config_retries_sent_ + 1U));
  if (now_us < last_config_sent_us_ + delay_us) {
    return false;
  }
  const bool sent = send_video_config(session, video_stream_id, key_epoch);
  if (sent) {
    last_config_sent_us_ = now_us;
    ++config_retries_sent_;
    std::lock_guard<std::mutex> lock(stats_mutex_);
    sync_video_config_stats_locked();
  }
  return sent;
}

void LanClientSession::send_udp_bind_burst() {
  if (!udp_.is_open() || host_udp_port_ == 0) {
    return;
  }
  if (deskmate::lan::validate_lan_address(host_ip_, allow_loopback_) !=
      deskmate::lan::LanPolicyError::Ok) {
    return;
  }
  const auto pkt = build_udp_bind_packet(udp_key_, session_nonce_);
  for (int i = 0; i < 3; ++i) {
    (void)udp_.send_to(pkt, host_ip_, host_udp_port_, allow_loopback_);
  }
}

void LanClientSession::reset_stream_stats_locked() noexcept {
  tcp_rx_baseline_ = tcp_rx_bytes();
  tcp_tx_baseline_ = tcp_tx_bytes();
  stats_.udp_bytes_received = 0;
  stats_.udp_data_bytes_received = 0;
  stats_.udp_fec_bytes_received = 0;
  stats_.udp_datagrams_received = 0;
  stats_.udp_datagrams_accepted = 0;
  stats_.tcp_video_frames = 0;
  stats_.tcp_fallback_frames = 0;
  stats_.tcp_total_bytes_received = 0;
  stats_.tcp_total_bytes_sent = 0;
  stats_.udp_frames_completed = 0;
  stats_.fec_recovered_frames = 0;
  stats_.unrecoverable_frames = 0;
  stats_.udp_audio_received = 0;
  stats_.udp_audio_recovered = 0;
  stats_.rx_bitrate_kbps = 0;
  stats_.rtt_us = 0;
  stats_.jitter_us = 0;
  stats_.loss_ppm = 0;
}

void LanClientSession::reset_udp_renegotiation_state() noexcept {
  recoverable_udp_fallback_ = false;
  renegotiate_in_flight_ = false;
  renegotiate_seen_tcp_frame_ = false;
  udp_renegotiate_attempts_ = 0;
  udp_renegotiate_successes_ = 0;
  pending_self_fallback_acks_ = 0;
  renegotiate_earliest_us_ = 0;
}

void LanClientSession::sync_renegotiation_stats_locked() noexcept {
  stats_.udp_renegotiate_attempts = udp_renegotiate_attempts_;
  stats_.udp_renegotiate_successes = udp_renegotiate_successes_;
  stats_.udp_fallback_recoverable = recoverable_udp_fallback_;
}

void LanClientSession::dispatch_udp_audio_frames(
    std::vector<deskmate::protocol::ReceivedAudioFrame> frames,
    std::uint64_t audio_received, std::uint64_t audio_recovered) {
  {
    std::lock_guard<std::mutex> slock(stats_mutex_);
    stats_.udp_audio_received = audio_received;
    stats_.udp_audio_recovered = audio_recovered;
  }
  if (frames.empty()) {
    return;
  }
  std::function<void(const deskmate::protocol::ReceivedAudioFrame&)> cb;
  {
    std::lock_guard<std::mutex> alock(audio_mutex_);
    cb = udp_audio_callback_;
    for (auto& frame : frames) {
      if (received_udp_audio_.size() >=
          deskmate::protocol::kMaxQueuedAudioFrames) {
        received_udp_audio_.pop_front();
      }
      received_udp_audio_.push_back(frame);
    }
  }
  if (cb) {
    for (const auto& frame : frames) {
      cb(frame);
    }
  }
}

void LanClientSession::set_udp_audio_callback(
    std::function<void(const deskmate::protocol::ReceivedAudioFrame&)> cb) {
  std::lock_guard<std::mutex> alock(audio_mutex_);
  udp_audio_callback_ = std::move(cb);
}

std::vector<deskmate::protocol::ReceivedAudioFrame>
LanClientSession::take_udp_audio_frames() {
  std::vector<deskmate::protocol::ReceivedAudioFrame> out;
  std::lock_guard<std::mutex> alock(audio_mutex_);
  out.reserve(received_udp_audio_.size());
  while (!received_udp_audio_.empty()) {
    out.push_back(std::move(received_udp_audio_.front()));
    received_udp_audio_.pop_front();
  }
  return out;
}

bool LanClientSession::udp_audio_active() const noexcept {
  return connected_ && udp_audio_active_.load(std::memory_order_acquire) &&
         udp_.is_open();
}

void LanClientSession::start_udp_rx_thread(
    std::function<void(deskmate::lan::LanReassembledFrame)> on_frame,
    std::function<void()> on_wake) {
  stop_udp_rx_thread();
  if (!connected_ || !udp_.is_open()) {
    return;
  }
  {
    std::lock_guard<std::mutex> mlock(media_mutex_);
    udp_on_frame_ = std::move(on_frame);
    udp_on_wake_ = std::move(on_wake);
    async_ready_frames_.clear();
    control_draining_async_ = false;
    udp_direct_in_flight_ = 0;
  }
  async_idr_needed_.store(false, std::memory_order_release);
  session_recovery_gated_.store(false, std::memory_order_release);
  udp_rx_stop_.store(false, std::memory_order_release);
  udp_rx_running_.store(true, std::memory_order_release);
  udp_rx_thread_ = std::thread([this]() { udp_rx_loop(); });
}

void LanClientSession::stop_udp_rx_thread() noexcept {
  udp_rx_stop_.store(true, std::memory_order_release);
  if (udp_rx_thread_.joinable()) {
    udp_rx_thread_.join();
  }
  udp_rx_running_.store(false, std::memory_order_release);
  std::lock_guard<std::mutex> mlock(media_mutex_);
  udp_on_frame_ = {};
  udp_on_wake_ = {};
  control_draining_async_ = false;
  udp_direct_in_flight_ = 0;
}

void LanClientSession::udp_rx_loop() {
#if defined(__OHOS__) || defined(__linux__)
  // Best-effort priority boost so UDP drain stays ahead of control/UI work.
  (void)::setpriority(PRIO_PROCESS, 0, -8);
#endif
  std::array<std::uint8_t, 2048> dgram_buf{};
  std::vector<deskmate::lan::LanReassembledFrame> batch_frames;
  batch_frames.reserve(8);
  std::uint64_t last_housekeep_us = 0;

  auto current_steady_us = []() noexcept -> std::uint64_t {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count());
  };

  auto dispatch_batch = [&](bool batch_requests_idr) {
    if (batch_frames.empty() && !batch_requests_idr) {
      return;
    }
    bool deliver_now = false;
    bool need_wake = false;
    std::function<void(deskmate::lan::LanReassembledFrame)> on_frame_cb;
    std::function<void()> on_wake_cb;
    {
      std::lock_guard<std::mutex> mlock(media_mutex_);
      if (batch_requests_idr) {
        async_idr_needed_.store(true, std::memory_order_release);
        session_recovery_gated_.store(true, std::memory_order_release);
        need_wake = true;
      }
      if (!batch_frames.empty()) {
        const bool can_direct =
            static_cast<bool>(udp_on_frame_) && !batch_requests_idr &&
            !session_recovery_gated_.load(std::memory_order_acquire) &&
            !async_idr_needed_.load(std::memory_order_acquire) &&
            async_ready_frames_.empty() && !control_draining_async_;
        if (can_direct) {
          ++udp_direct_in_flight_;
          on_frame_cb = udp_on_frame_;
          deliver_now = true;
        } else {
          for (auto& f : batch_frames) {
            async_ready_frames_.push_back(std::move(f));
          }
          batch_frames.clear();
          need_wake = true;
        }
      }
      if (need_wake) {
        on_wake_cb = udp_on_wake_;
      }
    }

    if (deliver_now) {
      for (auto& f : batch_frames) {
        on_frame_cb(std::move(f));
      }
      batch_frames.clear();
      std::lock_guard<std::mutex> mlock(media_mutex_);
      if (udp_direct_in_flight_ > 0) {
        --udp_direct_in_flight_;
      }
      if (udp_direct_in_flight_ == 0 && !async_ready_frames_.empty()) {
        need_wake = true;
        on_wake_cb = udp_on_wake_;
      }
    }

    if (need_wake && on_wake_cb) {
      on_wake_cb();
    }
  };

  while (!udp_rx_stop_.load(std::memory_order_acquire)) {
    const NativeSocketHandle udp_fd = udp_.native_handle();
    if (udp_fd == kInvalidNativeSocket) {
      break;
    }

    bool readable = false;
#if !defined(_WIN32)
    pollfd pfd{};
    pfd.fd = udp_fd;
    pfd.events = POLLIN;
    const int ready = ::poll(&pfd, 1, 5);
    if (udp_rx_stop_.load(std::memory_order_acquire)) {
      break;
    }
    if (ready < 0) {
      if (errno == EINTR) {
        continue;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
      continue;
    }
    if (ready > 0 && (pfd.revents & (POLLNVAL | POLLHUP)) != 0) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
      continue;
    }
    readable = (ready > 0 && (pfd.revents & POLLIN) != 0);
#else
    readable = true;
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
    if (udp_rx_stop_.load(std::memory_order_acquire)) {
      break;
    }
#endif

    const std::uint64_t now_us = current_steady_us();
    bool batch_requests_idr = false;
    batch_frames.clear();

    if (readable) {
      for (int i = 0; i < 256; ++i) {
        if (udp_rx_stop_.load(std::memory_order_acquire)) {
          break;
        }
        std::string peer_ip;
        std::uint16_t peer_port = 0;
        const auto res =
            udp_.recv_from(dgram_buf, peer_ip, peer_port, allow_loopback_);
        if (res.status != deskmate::protocol::IoStatus::Ok || res.bytes == 0) {
          break;
        }
        if (peer_ip != host_ip_) {
          continue;
        }

        const std::uint64_t pkt_us = current_steady_us();
        const std::span<const std::uint8_t> dgram(dgram_buf.data(), res.bytes);
        if (deskmate::lan::is_lan_udp_audio_datagram(dgram)) {
          std::vector<deskmate::protocol::ReceivedAudioFrame> audio_frames;
          std::uint64_t audio_received = 0;
          std::uint64_t audio_recovered = 0;
          bool audio_enabled = false;
          {
            std::lock_guard<std::mutex> mlock(media_mutex_);
            if (udp_active_ && audio_receiver_) {
              audio_enabled = true;
              audio_frames =
                  audio_receiver_->feed_datagram(dgram, pkt_us * 1000ULL);
              const auto& as = audio_receiver_->stats();
              audio_received = as.emitted_frames;
              audio_recovered = as.recovered_frames;
            }
          }
          if (audio_enabled) {
            dispatch_udp_audio_frames(std::move(audio_frames), audio_received,
                                      audio_recovered);
          }
          continue;
        }
        bool active = false;
        bool renegotiation_succeeded = false;
        std::uint64_t accepted_dgrams = 0;
        std::uint64_t accepted_bytes = 0;
        std::uint64_t accepted_data_bytes = 0;
        std::uint64_t accepted_fec_bytes = 0;
        std::uint64_t completed_frames = 0;
        std::uint64_t fec_recovered_frames = 0;
        std::uint64_t unrecoverable_frames = 0;
        bool have_frame_stats = false;
        {
          std::lock_guard<std::mutex> mlock(media_mutex_);
          if (!udp_active_ || !reassembler_) {
            continue;
          }
          active = true;
          const std::uint64_t prev_accepted =
              reassembler_->stats().accepted_datagrams;
          auto r = reassembler_->feed_datagram(dgram, pkt_us);
          const auto& rs = reassembler_->stats();
          if (rs.accepted_datagrams > prev_accepted) {
            received_any_udp_ = true;
            if (renegotiate_in_flight_) {
              renegotiate_in_flight_ = false;
              ++udp_renegotiate_successes_;
              renegotiation_succeeded = true;
            }
            win_rx_bytes_ += res.bytes;
          }
          accepted_dgrams = rs.accepted_datagrams;
          accepted_bytes = rs.accepted_bytes;
          accepted_data_bytes = rs.accepted_data_bytes;
          accepted_fec_bytes = rs.accepted_fec_bytes;
          if (r.should_request_idr) {
            batch_requests_idr = true;
          }
          if (r.status == deskmate::lan::LanReassembleStatus::Completed &&
              r.frame.has_value()) {
            batch_frames.push_back(std::move(*r.frame));
            for (auto& extra : r.extra_frames) {
              batch_frames.push_back(std::move(extra));
            }
            completed_frames = rs.completed_frames;
            fec_recovered_frames = rs.fec_recovered_frames;
            unrecoverable_frames = rs.unrecoverable_frames;
            have_frame_stats = true;
          }
        }
        if (active) {
          std::lock_guard<std::mutex> slock(stats_mutex_);
          ++stats_.udp_datagrams_received;
          stats_.udp_datagrams_accepted = accepted_dgrams;
          stats_.udp_bytes_received = accepted_bytes;
          stats_.udp_data_bytes_received = accepted_data_bytes;
          stats_.udp_fec_bytes_received = accepted_fec_bytes;
          if (have_frame_stats) {
            stats_.udp_frames_completed = completed_frames;
            stats_.fec_recovered_frames = fec_recovered_frames;
            stats_.unrecoverable_frames = unrecoverable_frames;
          }
          if (renegotiation_succeeded) {
            sync_renegotiation_stats_locked();
          }
        }
        if (batch_requests_idr) {
          // Dispatch immediately so control thread gates session before any
          // subsequent completed frames advance.
          dispatch_batch(true);
          batch_requests_idr = false;
        }
      }
    }

    if (now_us >= last_housekeep_us + 2'000ULL || !batch_frames.empty()) {
      last_housekeep_us = now_us;
      const std::uint64_t interval_us =
          target_frame_interval_us_.load(std::memory_order_acquire);
      std::uint64_t completed_frames = 0;
      std::uint64_t fec_recovered_frames = 0;
      std::uint64_t unrecoverable_frames = 0;
      bool have_frame_stats = false;
      std::vector<deskmate::protocol::ReceivedAudioFrame> timed_out_audio;
      std::uint64_t audio_received = 0;
      std::uint64_t audio_recovered = 0;
      bool have_audio_timeout = false;
      {
        std::lock_guard<std::mutex> mlock(media_mutex_);
        if (udp_active_ && reassembler_) {
          if (reassembler_->expire_stale_frames(now_us, interval_us)) {
            batch_requests_idr = true;
          }
          bool held_request_idr = false;
          auto ready_held =
              reassembler_->drain_ready_held_frames(now_us, held_request_idr);
          if (held_request_idr) {
            batch_requests_idr = true;
          }
          for (auto& hf : ready_held) {
            batch_frames.push_back(std::move(hf));
          }
          if (!ready_held.empty() || batch_requests_idr) {
            const auto& rs = reassembler_->stats();
            completed_frames = rs.completed_frames;
            fec_recovered_frames = rs.fec_recovered_frames;
            unrecoverable_frames = rs.unrecoverable_frames;
            have_frame_stats = true;
          }
        }
        if (udp_active_ && audio_receiver_) {
          timed_out_audio = audio_receiver_->poll_timeout(now_us * 1000ULL);
          if (!timed_out_audio.empty()) {
            const auto& as = audio_receiver_->stats();
            audio_received = as.emitted_frames;
            audio_recovered = as.recovered_frames;
            have_audio_timeout = true;
          }
        }
      }
      if (have_frame_stats) {
        std::lock_guard<std::mutex> slock(stats_mutex_);
        stats_.udp_frames_completed = completed_frames;
        stats_.fec_recovered_frames = fec_recovered_frames;
        stats_.unrecoverable_frames = unrecoverable_frames;
      }
      if (have_audio_timeout) {
        dispatch_udp_audio_frames(std::move(timed_out_audio), audio_received,
                                  audio_recovered);
      }
    }

    dispatch_batch(batch_requests_idr);
  }
}

void LanClientSession::handle_video_config_ack(
    const deskmate::protocol::LanVideoConfigMessage& ack,
    std::uint64_t now_us) {
  if ((ack.flags & deskmate::protocol::kLanVideoConfigFlagAck) == 0) {
    return;
  }

  // When ensure_video_config() is tracking a desired (stream_id, key_epoch),
  // strictly drop late ACKs from older streams so they can neither falsely
  // mark the new stream acknowledged nor clobber active UDP transport state.
  if (desired_config_stream_id_ != 0) {
    if (ack.video_stream_id != desired_config_stream_id_ ||
        ack.key_epoch != desired_config_key_epoch_) {
      return;
    }
    config_ack_received_ = true;
    config_in_flight_ = false;
    acked_config_stream_id_ = ack.video_stream_id;
    acked_config_key_epoch_ = ack.key_epoch;
  }

  bool force_tcp = false;
  bool enable_udp_audio = false;
  bool should_reset_stats = false;
  bool is_self_fallback_echo = false;
  std::uint16_t bound_host_udp_port = 0;
  {
    std::lock_guard<std::mutex> mlock(media_mutex_);
    const bool stream_started = video_stream_id_ == 0;
    const bool stream_changed =
        !stream_started && (video_stream_id_ != ack.video_stream_id ||
                            key_epoch_ != ack.key_epoch);
    if (stream_started || stream_changed) {
      reset_udp_renegotiation_state();
      last_tcp_video_seq_.reset();
    }
    if (ack.video_stream_id != 0) {
      video_stream_id_ = ack.video_stream_id;
    }
    key_epoch_ = ack.key_epoch;
    force_tcp =
        (ack.flags & deskmate::protocol::kLanVideoConfigFlagFallbackTcp) != 0 ||
        ack.udp_port == 0 || !udp_.is_open() ||
        deskmate::lan::validate_lan_address(host_ip_, allow_loopback_) !=
            deskmate::lan::LanPolicyError::Ok;
    should_reset_stats = stream_changed || force_tcp != fallback_tcp_;

    if (force_tcp) {
      if (!udp_.is_open()) {
        std::lock_guard<std::mutex> lock(io_interrupt_mutex_);
        active_udp_fd_ = kInvalidNativeSocket;
      }
      const bool ack_has_fallback_flag =
          (ack.flags & deskmate::protocol::kLanVideoConfigFlagFallbackTcp) != 0;
      const bool host_forced_tcp =
          !udp_.is_open() || ack.udp_port == 0 ||
          deskmate::lan::validate_lan_address(host_ip_, allow_loopback_) !=
              deskmate::lan::LanPolicyError::Ok;
      is_self_fallback_echo =
          !stream_changed && !host_forced_tcp && ack_has_fallback_flag &&
          pending_self_fallback_acks_ > 0;
      if (is_self_fallback_echo) {
        --pending_self_fallback_acks_;
      } else {
        pending_self_fallback_acks_ = 0;
        recoverable_udp_fallback_ = false;
        renegotiate_in_flight_ = false;
        renegotiate_seen_tcp_frame_ = false;
        renegotiate_earliest_us_ = 0;
      }
      udp_active_ = false;
      fallback_tcp_ = true;
      host_udp_port_ = 0;
      reassembler_.reset();
      audio_receiver_.reset();
      async_ready_frames_.clear();
    } else {
      host_udp_port_ = ack.udp_port;
      bound_host_udp_port = host_udp_port_;
      reassembler_ = std::make_unique<deskmate::lan::LanVideoReassembler>(
          udp_key_, session_nonce_, ack.video_stream_id, ack.key_epoch);
      reassembler_->set_reorder_grace_us(
          deskmate::lan::kDefaultLanReorderGraceUs);
      enable_udp_audio =
          (ack.flags & deskmate::protocol::kLanVideoConfigFlagUdpAudio) != 0;
      if (enable_udp_audio) {
        audio_receiver_ = std::make_unique<deskmate::lan::LanUdpAudioReceiver>(
            udp_key_, session_nonce_, ack.key_epoch);
      } else {
        audio_receiver_.reset();
      }
      legacy_udp_keyframe_for_request_.reset();
      recoverable_udp_fallback_ = false;
      renegotiate_seen_tcp_frame_ = false;
      renegotiate_earliest_us_ = 0;
      udp_active_ = true;
      fallback_tcp_ = false;
      received_any_udp_ = false;
      bind_retry_count_ = 0;
      last_bind_sent_us_ = now_us;
      last_feedback_us_ = now_us;
      win_rx_bytes_ = 0;
      async_ready_frames_.clear();
    }
  }

  udp_audio_active_.store(!force_tcp && enable_udp_audio,
                          std::memory_order_release);
  if (force_tcp || !enable_udp_audio) {
    std::lock_guard<std::mutex> alock(audio_mutex_);
    received_udp_audio_.clear();
  }

  if (force_tcp) {
    async_idr_needed_.store(false, std::memory_order_release);
    std::lock_guard<std::mutex> lock(stats_mutex_);
    if (should_reset_stats) {
      reset_stream_stats_locked();
    }
    stats_.udp_active = false;
    stats_.udp_audio_active = false;
    stats_.fallback_tcp = true;
    stats_.transport_label =
        is_self_fallback_echo ? "LAN TCP (Fallback)" : "LAN TCP";
    stats_.host_udp_port = 0;
    sync_video_config_stats_locked();
    sync_renegotiation_stats_locked();
    return;
  }

  send_udp_bind_burst();

  std::lock_guard<std::mutex> lock(stats_mutex_);
  if (should_reset_stats) {
    reset_stream_stats_locked();
  }
  stats_.udp_active = true;
  stats_.udp_audio_active = enable_udp_audio;
  stats_.fallback_tcp = false;
  stats_.transport_label = "LAN UDP+FEC";
  stats_.host_udp_port = bound_host_udp_port;
  sync_video_config_stats_locked();
  sync_renegotiation_stats_locked();
}

LanMediaPumpOutput LanClientSession::pump_media(
    deskmate::protocol::DeviceSession& session, std::uint64_t now_us,
    std::uint64_t target_frame_interval_us, std::uint32_t rtt_us) {
  LanMediaPumpOutput out;
  if (!is_connected()) {
    return out;
  }

  target_frame_interval_us_.store(target_frame_interval_us,
                                  std::memory_order_release);

  const auto cfg_msgs = session.take_lan_video_config_messages();
  for (const auto& msg : cfg_msgs) {
    handle_video_config_ack(msg, now_us);
  }

  const auto refresh_tcp_totals = [&]() {
    const auto rx = tcp_rx_bytes();
    const auto tx = tcp_tx_bytes();
    std::lock_guard<std::mutex> lock(stats_mutex_);
    stats_.tcp_total_bytes_received =
        rx >= tcp_rx_baseline_ ? rx - tcp_rx_baseline_ : 0;
    stats_.tcp_total_bytes_sent =
        tx >= tcp_tx_baseline_ ? tx - tcp_tx_baseline_ : 0;
  };

  const bool rx_thread_active =
      udp_rx_running_.load(std::memory_order_acquire);

  bool udp_active_snapshot = false;
  bool fallback_tcp_snapshot = false;
  bool try_renegotiate = false;
  std::uint32_t reneg_stream_id = 0;
  std::uint8_t reneg_key_epoch = 0;
  {
    std::lock_guard<std::mutex> mlock(media_mutex_);
    udp_active_snapshot = udp_active_ && reassembler_ != nullptr && udp_.is_open();
    fallback_tcp_snapshot = fallback_tcp_;
    if (!udp_active_snapshot && fallback_tcp_ && recoverable_udp_fallback_ &&
        udp_.is_open() && !renegotiate_in_flight_ &&
        udp_renegotiate_attempts_ < kLanUdpRenegotiateMaxAttempts &&
        video_stream_id_ != 0) {
      if (const auto& tcp = session.last_good_frame();
          tcp && tcp->header.video_stream_id == video_stream_id_ &&
          tcp->header.seq != last_tcp_video_seq_) {
        last_tcp_video_seq_ = tcp->header.seq;
        renegotiate_seen_tcp_frame_ = true;
      }
      if (renegotiate_seen_tcp_frame_ && now_us >= renegotiate_earliest_us_) {
        try_renegotiate = true;
        reneg_stream_id = video_stream_id_;
        reneg_key_epoch = key_epoch_;
      }
    }
  }

  if (!udp_active_snapshot) {
    // Drain any stray UDP datagrams arriving while UDP is inactive (e.g. during
    // TCP fallback or before LanVideoConfig ACK) so multi-fd poll() on udp_fd
    // never spins continuously (only when dedicated RX thread is not running).
    if (!rx_thread_active && udp_.is_open()) {
      std::array<std::uint8_t, 2048> discard_buf{};
      for (int i = 0; i < 64; ++i) {
        std::string peer_ip;
        std::uint16_t peer_port = 0;
        const auto res =
            udp_.recv_from(discard_buf, peer_ip, peer_port, allow_loopback_);
        if (res.status != deskmate::protocol::IoStatus::Ok || res.bytes == 0) {
          break;
        }
      }
    }
    if (try_renegotiate &&
        send_video_config(session, reneg_stream_id, reneg_key_epoch)) {
      {
        std::lock_guard<std::mutex> mlock(media_mutex_);
        ++udp_renegotiate_attempts_;
        renegotiate_in_flight_ = true;
        renegotiate_seen_tcp_frame_ = false;
      }
      std::lock_guard<std::mutex> lock(stats_mutex_);
      sync_renegotiation_stats_locked();
    }
    (void)fallback_tcp_snapshot;
    refresh_tcp_totals();
    return out;
  }

  if (const auto& tcp = session.last_good_frame()) {
    std::lock_guard<std::mutex> mlock(media_mutex_);
    if (reassembler_ && tcp->header.video_stream_id == video_stream_id_ &&
        tcp->header.seq != last_tcp_video_seq_) {
      last_tcp_video_seq_ = tcp->header.seq;
      reassembler_->note_tcp_frame();
    }
  }

  const auto emit_udp_frame = [&](deskmate::lan::LanReassembledFrame&& frame,
                                  std::vector<deskmate::lan::LanReassembledFrame>& dest) {
    if (session.recovery_gated()) {
      if (frame.is_keyframe && frame.is_recovery_idr) {
        (void)session.acknowledge_external_recovery_idr();
        legacy_udp_keyframe_for_request_.reset();
      } else if (frame.is_keyframe) {
        // Older hosts send IDRs over UDP without kLanVideoShardFlagRecoveryIdr.
        // An authenticated keyframe can restart decoding, but only the
        // matching TCP recovery can acknowledge the session request.
        legacy_udp_keyframe_for_request_ = session.recovery_id();
      } else if (legacy_udp_keyframe_for_request_ != session.recovery_id()) {
        return;
      }
    }
    dest.push_back(std::move(frame));
  };

  if (rx_thread_active) {
    // Dedicated RX thread owns udp_.recv_from(), feed_datagram(),
    // expire_stale_frames(), and drain_ready_held_frames(). Here we handle
    // async IDR requests first (so session gates BEFORE forwarding the frame
    // that triggered it), then drain queued recovery frames in strict FIFO.
    if (session.recovery_gated()) {
      session_recovery_gated_.store(true, std::memory_order_release);
    }
    if (async_idr_needed_.exchange(false, std::memory_order_acq_rel)) {
      out.should_request_idr = true;
      (void)session.request_idr();
    }
    for (int pass = 0; pass < 2; ++pass) {
      std::deque<deskmate::lan::LanReassembledFrame> drained;
      std::function<void(deskmate::lan::LanReassembledFrame)> on_frame_cb;
      {
        std::lock_guard<std::mutex> mlock(media_mutex_);
        if (udp_direct_in_flight_ == 0 && !async_ready_frames_.empty()) {
          drained.swap(async_ready_frames_);
          control_draining_async_ = true;
          on_frame_cb = udp_on_frame_;
        } else if (udp_direct_in_flight_ == 0) {
          control_draining_async_ = false;
          session_recovery_gated_.store(session.recovery_gated(),
                                        std::memory_order_release);
        }
      }
      if (drained.empty()) {
        break;
      }
      std::vector<deskmate::lan::LanReassembledFrame> surviving;
      surviving.reserve(drained.size());
      for (auto& f : drained) {
        emit_udp_frame(std::move(f), surviving);
      }
      if (on_frame_cb) {
        for (auto& f : surviving) {
          on_frame_cb(std::move(f));
        }
      } else {
        for (auto& f : surviving) {
          out.udp_frames.push_back(std::move(f));
        }
      }
      std::lock_guard<std::mutex> mlock(media_mutex_);
      control_draining_async_ = false;
      if (async_ready_frames_.empty()) {
        session_recovery_gated_.store(session.recovery_gated(),
                                      std::memory_order_release);
        break;
      }
    }
  } else {
    // Synchronous fallback path (no dedicated RX thread started).
    // Drain pending UDP datagrams before evaluating bind-retry timeouts so
    // packets already waiting in the socket buffer never cause a false fallback.
    std::array<std::uint8_t, 2048> dgram_buf{};
    for (int i = 0; i < 1024; ++i) {
      std::string peer_ip;
      std::uint16_t peer_port = 0;
      const auto res =
          udp_.recv_from(dgram_buf, peer_ip, peer_port, allow_loopback_);
      if (res.status != deskmate::protocol::IoStatus::Ok || res.bytes == 0) {
        break;
      }
      if (peer_ip != host_ip_) {
        continue;
      }
      const std::span<const std::uint8_t> dgram(dgram_buf.data(), res.bytes);
      if (deskmate::lan::is_lan_udp_audio_datagram(dgram)) {
        std::vector<deskmate::protocol::ReceivedAudioFrame> audio_frames;
        std::uint64_t audio_received = 0;
        std::uint64_t audio_recovered = 0;
        bool audio_enabled = false;
        {
          std::lock_guard<std::mutex> mlock(media_mutex_);
          if (udp_active_ && audio_receiver_) {
            audio_enabled = true;
            audio_frames =
                audio_receiver_->feed_datagram(dgram, now_us * 1000ULL);
            const auto& as = audio_receiver_->stats();
            audio_received = as.emitted_frames;
            audio_recovered = as.recovered_frames;
          }
        }
        if (audio_enabled) {
          dispatch_udp_audio_frames(std::move(audio_frames), audio_received,
                                    audio_recovered);
        }
        continue;
      }
      const std::uint64_t prev_accepted =
          reassembler_->stats().accepted_datagrams;
      auto r = reassembler_->feed_datagram(dgram, now_us);
      bool renegotiation_succeeded = false;
      if (reassembler_->stats().accepted_datagrams > prev_accepted) {
        received_any_udp_ = true;
        if (renegotiate_in_flight_) {
          renegotiate_in_flight_ = false;
          ++udp_renegotiate_successes_;
          renegotiation_succeeded = true;
        }
        win_rx_bytes_ += res.bytes;
      }
      {
        std::lock_guard<std::mutex> lock(stats_mutex_);
        ++stats_.udp_datagrams_received;
        const auto& rs = reassembler_->stats();
        stats_.udp_datagrams_accepted = rs.accepted_datagrams;
        stats_.udp_bytes_received = rs.accepted_bytes;
        stats_.udp_data_bytes_received = rs.accepted_data_bytes;
        stats_.udp_fec_bytes_received = rs.accepted_fec_bytes;
        if (renegotiation_succeeded) {
          sync_renegotiation_stats_locked();
        }
      }
      if (r.should_request_idr) {
        out.should_request_idr = true;
        // A newer complete frame can itself evict its missing reference.
        // Gate before forwarding it, even within this same receive batch.
        (void)session.request_idr();
      }
      if (r.status == deskmate::lan::LanReassembleStatus::Completed &&
          r.frame.has_value()) {
        emit_udp_frame(std::move(*r.frame), out.udp_frames);
        for (auto& extra : r.extra_frames) {
          emit_udp_frame(std::move(extra), out.udp_frames);
        }
      }
    }
  }

  // Bind-retry / auto-fallback check (safe under media_mutex_).
  bool do_bind_retry = false;
  bool do_fallback_tcp = false;
  deskmate::protocol::LanVideoConfigMessage fb_msg{};
  {
    std::lock_guard<std::mutex> mlock(media_mutex_);
    if (!received_any_udp_ &&
        now_us >= last_bind_sent_us_ + kLanUdpBindRetryDelayUs) {
      if (bind_retry_count_ < kLanUdpBindMaxRetries) {
        ++bind_retry_count_;
        last_bind_sent_us_ = now_us;
        do_bind_retry = true;
      } else {
        udp_active_ = false;
        fallback_tcp_ = true;
        host_udp_port_ = 0;
        reassembler_.reset();
        audio_receiver_.reset();
        async_ready_frames_.clear();
        renegotiate_in_flight_ = false;
        renegotiate_seen_tcp_frame_ = false;
        recoverable_udp_fallback_ =
            udp_.is_open() &&
            udp_renegotiate_attempts_ < kLanUdpRenegotiateMaxAttempts;
        if (recoverable_udp_fallback_) {
          const std::uint64_t backoff_us =
              kLanUdpRenegotiateBaseDelayUs
              << std::min<std::uint8_t>(udp_renegotiate_attempts_, 3U);
          renegotiate_earliest_us_ = now_us + backoff_us;
        } else {
          renegotiate_earliest_us_ = 0;
        }
        ++pending_self_fallback_acks_;
        fb_msg.version = deskmate::protocol::kLanVideoConfigEncodingVersion;
        fb_msg.flags = deskmate::protocol::kLanVideoConfigFlagFallbackTcp;
        fb_msg.udp_port = 0;
        fb_msg.max_shard_payload = max_shard_payload_;
        fb_msg.fec_mode = fec_mode_;
        fb_msg.key_epoch = key_epoch_;
        fb_msg.video_stream_id = video_stream_id_;
        do_fallback_tcp = true;
      }
    }
  }
  if (do_bind_retry) {
    send_udp_bind_burst();
  } else if (do_fallback_tcp) {
    udp_audio_active_.store(false, std::memory_order_release);
    {
      std::lock_guard<std::mutex> alock(audio_mutex_);
      received_udp_audio_.clear();
    }
    async_idr_needed_.store(false, std::memory_order_release);
    {
      std::lock_guard<std::mutex> lock(stats_mutex_);
      reset_stream_stats_locked();
      stats_.udp_active = false;
      stats_.udp_audio_active = false;
      stats_.fallback_tcp = true;
      stats_.transport_label = "LAN TCP (Fallback)";
      stats_.host_udp_port = 0;
      sync_renegotiation_stats_locked();
    }
    (void)session.send_lan_video_config(fb_msg);
    refresh_tcp_totals();
    return out;
  }

  if (!rx_thread_active) {
    if (reassembler_->expire_stale_frames(now_us, target_frame_interval_us)) {
      out.should_request_idr = true;
      (void)session.request_idr();
    }
    {
      bool held_request_idr = false;
      auto ready_held =
          reassembler_->drain_ready_held_frames(now_us, held_request_idr);
      if (held_request_idr) {
        out.should_request_idr = true;
        (void)session.request_idr();
      }
      for (auto& hf : ready_held) {
        emit_udp_frame(std::move(hf), out.udp_frames);
      }
    }
    {
      std::vector<deskmate::protocol::ReceivedAudioFrame> timed_out_audio;
      std::uint64_t audio_received = 0;
      std::uint64_t audio_recovered = 0;
      {
        std::lock_guard<std::mutex> mlock(media_mutex_);
        if (audio_receiver_) {
          timed_out_audio = audio_receiver_->poll_timeout(now_us * 1000ULL);
          if (!timed_out_audio.empty()) {
            const auto& as = audio_receiver_->stats();
            audio_received = as.emitted_frames;
            audio_recovered = as.recovered_frames;
          }
        }
      }
      if (!timed_out_audio.empty()) {
        dispatch_udp_audio_frames(std::move(timed_out_audio), audio_received,
                                  audio_recovered);
      }
    }
  }

  bool send_feedback = false;
  bool sampled = false;
  deskmate::protocol::LanTransportFeedbackMessage fb{};
  std::uint64_t completed_frames = 0;
  std::uint64_t fec_recovered_frames = 0;
  std::uint64_t unrecoverable_frames = 0;
  std::uint32_t rx_bitrate_kbps = 0;
  {
    std::lock_guard<std::mutex> mlock(media_mutex_);
    if (!reassembler_) {
      refresh_tcp_totals();
      return out;
    }
    if (last_feedback_us_ == 0) {
      last_feedback_us_ = now_us;
    } else if (now_us >= last_feedback_us_ + kLanFeedbackIntervalUs) {
      const std::uint64_t elapsed_us = now_us - last_feedback_us_;
      const std::uint64_t elapsed_ms =
          std::max<std::uint64_t>(1ULL, elapsed_us / 1000ULL);
      rx_bitrate_kbps = static_cast<std::uint32_t>(std::min<std::uint64_t>(
          1'000'000ULL, (win_rx_bytes_ * 8ULL) / elapsed_ms));
      // UDP bytes alone (duplicates, in-flight frames) do not make a loss
      // sample. Do not present an empty window as a healthy link to the host.
      sampled = reassembler_->has_window_samples();
      fb = reassembler_->take_window_feedback(rtt_us, rx_bitrate_kbps);
      const auto& rs = reassembler_->stats();
      completed_frames = rs.completed_frames;
      fec_recovered_frames = rs.fec_recovered_frames;
      unrecoverable_frames = rs.unrecoverable_frames;
      win_rx_bytes_ = 0;
      last_feedback_us_ = now_us;
      send_feedback = true;
    } else if (!out.udp_frames.empty()) {
      const auto& rs = reassembler_->stats();
      completed_frames = rs.completed_frames;
      fec_recovered_frames = rs.fec_recovered_frames;
      unrecoverable_frames = rs.unrecoverable_frames;
    }
  }

  if (send_feedback) {
    if (sampled && session.send_lan_transport_feedback(fb) ==
                       deskmate::protocol::SessionCommandStatus::Ok) {
      out.feedback_sent = true;
    }
    std::lock_guard<std::mutex> lock(stats_mutex_);
    stats_.rtt_us = fb.rtt_us;
    stats_.jitter_us = fb.jitter_us;
    stats_.loss_ppm = fb.loss_ppm;
    stats_.udp_frames_completed = completed_frames;
    stats_.fec_recovered_frames = fec_recovered_frames;
    stats_.unrecoverable_frames = unrecoverable_frames;
    stats_.rx_bitrate_kbps = rx_bitrate_kbps;
  } else if (!out.udp_frames.empty()) {
    std::lock_guard<std::mutex> lock(stats_mutex_);
    stats_.udp_frames_completed = completed_frames;
    stats_.fec_recovered_frames = fec_recovered_frames;
    stats_.unrecoverable_frames = unrecoverable_frames;
  }

  refresh_tcp_totals();

  return out;
}

void LanClientSession::note_tcp_fallback_frame() noexcept {
  std::lock_guard<std::mutex> lock(stats_mutex_);
  ++stats_.tcp_video_frames;
  ++stats_.tcp_fallback_frames;
}

LanClientStats LanClientSession::stats() const {
  std::lock_guard<std::mutex> lock(stats_mutex_);
  return stats_;
}

}  // namespace deskmate::platform
