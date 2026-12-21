#include "deskmate/platform/lan_client_service.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <set>
#include <thread>
#include <unordered_map>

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
  std::uint64_t val = 0;
  while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9') {
    val = val * 10u + static_cast<std::uint64_t>(s[pos] - '0');
    ++pos;
  }
  out = neg ? -static_cast<std::int64_t>(val) : static_cast<std::int64_t>(val);
  return true;
}

bool skip_json_value(std::string_view s, std::size_t& pos);

bool skip_json_object(std::string_view s, std::size_t& pos) {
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
    if (!skip_json_value(s, pos)) {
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

bool skip_json_array(std::string_view s, std::size_t& pos) {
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
    if (!skip_json_value(s, pos)) {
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

bool skip_json_value(std::string_view s, std::size_t& pos) {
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
    return skip_json_object(s, pos);
  }
  if (c == '[') {
    return skip_json_array(s, pos);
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

std::string derive_slash24_broadcast(std::string_view ipv4) {
  const std::size_t last_dot = ipv4.rfind('.');
  if (last_dot == std::string_view::npos) {
    return {};
  }
  std::string out(ipv4.substr(0, last_dot));
  out += ".255";
  return out;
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
  return host;
}

std::vector<DiscoveredLanHost> LanDiscoveryClient::discover(
    std::uint32_t timeout_ms, std::uint16_t discovery_udp_port,
    bool allow_loopback, std::string_view explicit_target_ip) const {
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

  const std::span<const std::uint8_t> req_bytes(
      reinterpret_cast<const std::uint8_t*>(kLanDiscoveryRequestPrefix.data()),
      kLanDiscoveryRequestPrefix.size());

  auto send_probes = [&]() {
    if (!explicit_target_ip.empty()) {
      (void)udp.send_to(req_bytes, explicit_target_ip, discovery_udp_port,
                        allow_loopback);
      return;
    }
    (void)udp.send_limited_broadcast(req_bytes, discovery_udp_port);

    const auto local_ifaces = enumerate_local_lan_ipv4();
    std::set<std::string> bcast_targets;
    for (const auto& iface : local_ifaces.candidates) {
      const std::string bcast = derive_slash24_broadcast(iface.ipv4);
      if (!bcast.empty() && bcast_targets.insert(bcast).second) {
        (void)udp.send_to(req_bytes, bcast, discovery_udp_port,
                          /*allow_loopback=*/false);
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
  const auto deadline = start_tp + std::chrono::milliseconds(clamped_timeout_ms);
  const auto second_probe_tp =
      start_tp + std::chrono::milliseconds(clamped_timeout_ms / 2U);
  bool sent_second_probe = (clamped_timeout_ms < 250U);

  std::unordered_map<std::string, std::size_t> dedup_index;
  std::array<std::uint8_t, 1024> buf{};

  while (true) {
    const auto now = std::chrono::steady_clock::now();
    if (!sent_second_probe && now >= second_probe_tp) {
      send_probes();
      sent_second_probe = true;
    }

    bool received_any = false;
    for (int i = 0; i < 32; ++i) {
      std::string peer_ip;
      std::uint16_t peer_port = 0;
      const auto res = udp.recv_from(buf, peer_ip, peer_port, allow_loopback);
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
      const std::string key =
          !parsed->fingerprint.empty()
              ? parsed->fingerprint
              : (parsed->ip + ":" + std::to_string(parsed->tcp_port));
      const auto it = dedup_index.find(key);
      if (it == dedup_index.end()) {
        dedup_index.emplace(key, results.size());
        results.push_back(std::move(*parsed));
      } else {
        results[it->second] = std::move(*parsed);
      }
    }

    if (std::chrono::steady_clock::now() >= deadline) {
      break;
    }
    if (!received_any) {
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
  }

  std::sort(results.begin(), results.end(),
            [](const DiscoveredLanHost& a, const DiscoveredLanHost& b) {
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
  {
    std::lock_guard<std::mutex> lock(io_interrupt_mutex_);
    active_tcp_fd_ = kInvalidNativeSocket;
    active_udp_fd_ = kInvalidNativeSocket;
  }
  connected_ = false;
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
  host_udp_port_ = 0;
  reset_video_config_tracking();
  {
    std::lock_guard<std::mutex> lock(stats_mutex_);
    stats_.connected = false;
    stats_.udp_active = false;
    stats_.udp_fallback_recoverable = false;
    sync_video_config_stats_locked();
  }
}

bool LanClientSession::is_connected() const noexcept {
  return connected_ && encrypted_io_ != nullptr && tcp_io_ != nullptr &&
         tcp_io_->is_open() && !encrypted_io_->failed();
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
                  ? 0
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
  const bool force_tcp =
      (ack.flags & deskmate::protocol::kLanVideoConfigFlagFallbackTcp) != 0 ||
      ack.udp_port == 0 || !udp_.is_open() ||
      deskmate::lan::validate_lan_address(host_ip_, allow_loopback_) !=
          deskmate::lan::LanPolicyError::Ok;
  const bool should_reset_stats = stream_changed || force_tcp != fallback_tcp_;

  if (force_tcp) {
    const bool ack_has_fallback_flag =
        (ack.flags & deskmate::protocol::kLanVideoConfigFlagFallbackTcp) != 0;
    const bool host_forced_tcp =
        !udp_.is_open() || ack.udp_port == 0 ||
        deskmate::lan::validate_lan_address(host_ip_, allow_loopback_) !=
            deskmate::lan::LanPolicyError::Ok;
    const bool is_self_fallback_echo =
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
    std::lock_guard<std::mutex> lock(stats_mutex_);
    if (should_reset_stats) {
      reset_stream_stats_locked();
    }
    stats_.udp_active = false;
    stats_.fallback_tcp = true;
    stats_.transport_label =
        is_self_fallback_echo ? "LAN TCP (Fallback)" : "LAN TCP";
    stats_.host_udp_port = 0;
    sync_video_config_stats_locked();
    sync_renegotiation_stats_locked();
    return;
  }

  host_udp_port_ = ack.udp_port;
  reassembler_ = std::make_unique<deskmate::lan::LanVideoReassembler>(
      udp_key_, session_nonce_, ack.video_stream_id, ack.key_epoch);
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

  send_udp_bind_burst();

  std::lock_guard<std::mutex> lock(stats_mutex_);
  if (should_reset_stats) {
    reset_stream_stats_locked();
  }
  stats_.udp_active = true;
  stats_.fallback_tcp = false;
  stats_.transport_label = "LAN UDP+FEC";
  stats_.host_udp_port = host_udp_port_;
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

  if (!udp_active_ || !reassembler_ || !udp_.is_open()) {
    if (fallback_tcp_ && recoverable_udp_fallback_ && udp_.is_open() &&
        !renegotiate_in_flight_ &&
        udp_renegotiate_attempts_ < kLanUdpRenegotiateMaxAttempts &&
        video_stream_id_ != 0) {
      if (const auto& tcp = session.last_good_frame();
          tcp && tcp->header.video_stream_id == video_stream_id_ &&
          tcp->header.seq != last_tcp_video_seq_) {
        last_tcp_video_seq_ = tcp->header.seq;
        renegotiate_seen_tcp_frame_ = true;
      }
      if (renegotiate_seen_tcp_frame_ && now_us >= renegotiate_earliest_us_) {
        if (send_video_config(session, video_stream_id_, key_epoch_)) {
          ++udp_renegotiate_attempts_;
          renegotiate_in_flight_ = true;
          renegotiate_seen_tcp_frame_ = false;
          std::lock_guard<std::mutex> lock(stats_mutex_);
          sync_renegotiation_stats_locked();
        }
      }
    }
    refresh_tcp_totals();
    return out;
  }

  if (const auto& tcp = session.last_good_frame();
      tcp && tcp->header.video_stream_id == video_stream_id_ &&
      tcp->header.seq != last_tcp_video_seq_) {
    last_tcp_video_seq_ = tcp->header.seq;
    reassembler_->note_tcp_frame();
  }

  // Drain pending UDP datagrams before evaluating bind-retry timeouts so
  // packets already waiting in the socket buffer never cause a false fallback.
  std::array<std::uint8_t, 2048> dgram_buf{};
  for (int i = 0; i < 128; ++i) {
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
    received_any_udp_ = true;
    bool renegotiation_succeeded = false;
    if (renegotiate_in_flight_) {
      renegotiate_in_flight_ = false;
      ++udp_renegotiate_successes_;
      renegotiation_succeeded = true;
    }
    win_rx_bytes_ += res.bytes;

    auto r = reassembler_->feed_datagram(
        std::span<const std::uint8_t>(dgram_buf.data(), res.bytes), now_us);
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
      if (session.recovery_gated()) {
        // Older hosts send IDRs over UDP without a matching recovery ID.
        // An authenticated keyframe can restart decoding, but only the
        // matching TCP recovery can acknowledge the session request.
        if (r.frame->is_keyframe) {
          legacy_udp_keyframe_for_request_ = session.recovery_id();
        } else if (legacy_udp_keyframe_for_request_ != session.recovery_id()) {
          continue;
        }
      }
      out.udp_frames.push_back(std::move(*r.frame));
    }
  }

  if (!received_any_udp_ &&
      now_us >= last_bind_sent_us_ + kLanUdpBindRetryDelayUs) {
    if (bind_retry_count_ < kLanUdpBindMaxRetries) {
      send_udp_bind_burst();
      ++bind_retry_count_;
      last_bind_sent_us_ = now_us;
    } else {
      udp_active_ = false;
      fallback_tcp_ = true;
      host_udp_port_ = 0;
      reassembler_.reset();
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
      {
        std::lock_guard<std::mutex> lock(stats_mutex_);
        reset_stream_stats_locked();
        stats_.udp_active = false;
        stats_.fallback_tcp = true;
        stats_.transport_label = "LAN TCP (Fallback)";
        stats_.host_udp_port = 0;
        sync_renegotiation_stats_locked();
      }
      deskmate::protocol::LanVideoConfigMessage fb_msg;
      fb_msg.version = deskmate::protocol::kLanVideoConfigEncodingVersion;
      fb_msg.flags = deskmate::protocol::kLanVideoConfigFlagFallbackTcp;
      fb_msg.udp_port = 0;
      fb_msg.max_shard_payload = max_shard_payload_;
      fb_msg.fec_mode = fec_mode_;
      fb_msg.key_epoch = key_epoch_;
      fb_msg.video_stream_id = video_stream_id_;
      (void)session.send_lan_video_config(fb_msg);
      refresh_tcp_totals();
      return out;
    }
  }

  if (reassembler_->expire_stale_frames(now_us, target_frame_interval_us)) {
    out.should_request_idr = true;
    (void)session.request_idr();
  }

  if (last_feedback_us_ == 0) {
    last_feedback_us_ = now_us;
  } else if (now_us >= last_feedback_us_ + kLanFeedbackIntervalUs) {
    const std::uint64_t elapsed_us = now_us - last_feedback_us_;
    const std::uint64_t elapsed_ms = std::max<std::uint64_t>(1ULL, elapsed_us / 1000ULL);
    const std::uint32_t rx_bitrate_kbps = static_cast<std::uint32_t>(
        std::min<std::uint64_t>(1'000'000ULL, (win_rx_bytes_ * 8ULL) / elapsed_ms));
    // UDP bytes alone (duplicates, in-flight frames) do not make a loss
    // sample. Do not present an empty window as a healthy link to the host.
    const bool sampled = reassembler_->has_window_samples();
    const auto fb = reassembler_->take_window_feedback(rtt_us, rx_bitrate_kbps);
    if (sampled && session.send_lan_transport_feedback(fb) ==
                       deskmate::protocol::SessionCommandStatus::Ok) {
      out.feedback_sent = true;
    }

    const auto& rs = reassembler_->stats();
    {
      std::lock_guard<std::mutex> lock(stats_mutex_);
      stats_.rtt_us = fb.rtt_us;
      stats_.jitter_us = fb.jitter_us;
      stats_.loss_ppm = fb.loss_ppm;
      stats_.udp_frames_completed = rs.completed_frames;
      stats_.fec_recovered_frames = rs.fec_recovered_frames;
      stats_.unrecoverable_frames = rs.unrecoverable_frames;
      stats_.rx_bitrate_kbps = rx_bitrate_kbps;
    }

    win_rx_bytes_ = 0;
    last_feedback_us_ = now_us;
  } else if (!out.udp_frames.empty()) {
    const auto& rs = reassembler_->stats();
    std::lock_guard<std::mutex> lock(stats_mutex_);
    stats_.udp_frames_completed = rs.completed_frames;
    stats_.fec_recovered_frames = rs.fec_recovered_frames;
    stats_.unrecoverable_frames = rs.unrecoverable_frames;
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
