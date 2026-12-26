#include "deskmate/clock.hpp"
#include "deskmate/lan_crypto.hpp"
#include "deskmate/lan_policy.hpp"
#include "deskmate/lan_transport.hpp"
#include "deskmate/lan_video.hpp"
#include "deskmate/platform/lan_client_service.hpp"
#include "deskmate/platform/lan_host_service.hpp"
#include "deskmate/platform/lan_socket.hpp"
#include "deskmate/session.hpp"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#endif

#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

namespace {

int g_failures = 0;

void check(bool cond, const char* expr, int line) {
  if (!cond) {
    std::cerr << "FAIL line " << line << ": " << expr << "\n";
    ++g_failures;
  }
}

#define CHECK(expr) check((expr), #expr, __LINE__)

std::string make_temp_store_path(const char* tag) {
  std::array<std::uint8_t, 8> rnd{};
  (void)deskmate::platform::fill_os_random(rnd);
  const auto dir = std::filesystem::temp_directory_path();
  return (dir / (std::string("deskmate_lan_e2e_") + tag + "_" +
                 deskmate::lan::hex_encode(rnd) + ".json"))
      .string();
}

std::vector<deskmate::platform::AcceptedLanPeer> wait_for_accepted_peers(
    deskmate::platform::LanHostServer& server, std::size_t expected_count,
    int timeout_ms = 1500) {
  std::vector<deskmate::platform::AcceptedLanPeer> collected;
  for (int elapsed = 0; elapsed < timeout_ms; elapsed += 5) {
    auto batch = server.take_accepted_peers();
    for (auto& p : batch) {
      collected.push_back(std::move(p));
    }
    if (collected.size() >= expected_count) {
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return collected;
}

struct TestDeviceBoundary final : deskmate::protocol::DeviceBoundary {
  deskmate::protocol::BoundaryResult prepare_stream(
      const deskmate::protocol::StreamProfile&, std::uint32_t) override {
    return deskmate::protocol::BoundaryResult::Ok;
  }
  deskmate::protocol::BoundaryResult commit_stream(
      const deskmate::protocol::StreamProfile&, std::uint32_t,
      std::uint32_t) override {
    return deskmate::protocol::BoundaryResult::Ok;
  }
};

void test_client_rejects_public_and_domain_addresses() {
  const std::string client_store_path = make_temp_store_path("policy_client");
  deskmate::platform::LanIdentityStore client_store;
  CHECK(client_store.load_or_create(client_store_path));

  deskmate::platform::LanClientSession client(client_store);

  const char* blocked_ips[] = {
      "8.8.8.8",
      "1.1.1.1",
      "::ffff:8.8.8.8",
      "example.com",
      "google.com",
      "127.0.0.1",
  };
  for (const char* ip : blocked_ips) {
    deskmate::platform::LanConnectRequest req;
    req.host_ip = ip;
    req.tcp_port = 19820;
    req.pin = "123456";
    req.allow_loopback = false;
    const auto err = client.connect(req);
    CHECK(err == deskmate::platform::LanClientError::PublicAddressForbidden ||
          err == deskmate::platform::LanClientError::InvalidAddress);
    CHECK(!client.is_connected());
  }

  // Public IP inside a QR URI must also be rejected.
  {
    deskmate::platform::LanConnectRequest req;
    req.qr_uri =
        "deskmate://pair?v=2&ip=8.8.8.8&port=19820&fp=0123456789abcdef&"
        "tok=00112233445566778899aabbccddeeff&name=PublicHost";
    req.allow_loopback = false;
    const auto err = client.connect(req);
    CHECK(err == deskmate::platform::LanClientError::PublicAddressForbidden);
  }

  // Discovery response from public IP must be rejected.
  const std::string fake_resp =
      "DM_DISCOVER_RESP_V2 "
      "{\"v\":2,\"id\":\"0123456789abcdef\",\"os\":\"mac\","
      "\"name\":\"Evil\",\"fp\":\"0123456789abcdef\",\"port\":19820}";
  CHECK(!deskmate::platform::LanDiscoveryClient::parse_discovery_response(
             fake_resp, "8.8.8.8", false)
             .has_value());
  CHECK(!deskmate::platform::LanDiscoveryClient::parse_discovery_response(
             fake_resp, "1.1.1.1", true)
             .has_value());

  std::error_code ec;
  std::filesystem::remove(client_store_path, ec);
}

void test_subnet_broadcast_and_usb_ip_discovery_helpers() {
  using deskmate::platform::compute_subnet_broadcast_ipv4;
  using deskmate::platform::DiscoveredLanHost;
  using deskmate::platform::is_peer_on_usb_network;
  using deskmate::platform::LanClientStats;
  using deskmate::platform::LocalLanInterface;
  using deskmate::platform::LocalLanInterfaces;

  // Empty mask falls back to /24.
  CHECK(compute_subnet_broadcast_ipv4("192.168.42.129") == "192.168.42.255");
  CHECK(compute_subnet_broadcast_ipv4("10.0.1.7", "") == "10.0.1.255");
  // Explicit subnet masks.
  CHECK(compute_subnet_broadcast_ipv4("192.168.42.129", "255.255.255.0") ==
        "192.168.42.255");
  CHECK(compute_subnet_broadcast_ipv4("172.20.10.2", "255.255.255.240") ==
        "172.20.10.15");
  CHECK(compute_subnet_broadcast_ipv4("192.168.200.5", "255.255.254.0") ==
        "192.168.201.255");
  CHECK(compute_subnet_broadcast_ipv4("10.12.34.56", "255.255.0.0") ==
        "10.12.255.255");
  // /32 host route and invalid inputs return empty.
  CHECK(compute_subnet_broadcast_ipv4("192.168.42.129", "255.255.255.255")
            .empty());
  CHECK(compute_subnet_broadcast_ipv4("not-an-ip", "255.255.255.0").empty());
  CHECK(compute_subnet_broadcast_ipv4("192.168.42.999", "").empty());
  // Zero/invalid mask falls back to /24.
  CHECK(compute_subnet_broadcast_ipv4("192.168.42.10", "0.0.0.0") ==
        "192.168.42.255");
  CHECK(compute_subnet_broadcast_ipv4("192.168.42.10", "badmask") ==
        "192.168.42.255");

  // Default-initialized flags remain false for compatibility.
  DiscoveredLanHost default_host;
  CHECK(!default_host.is_usb_ip);
  LanClientStats default_stats;
  CHECK(!default_stats.is_usb_ip);

  // Verify USB-IP peer tagging matches USB tether subnets only.
  LocalLanInterfaces ifaces;
  ifaces.candidates.push_back(
      LocalLanInterface{"en0", "192.168.1.50", 320, false, "255.255.255.0"});
  ifaces.candidates.push_back(
      LocalLanInterface{"ncm0", "192.168.42.129", 250, true, "255.255.255.0"});
  ifaces.candidates.push_back(
      LocalLanInterface{"rndis0", "172.20.10.2", 250, true, "255.255.255.240"});
  CHECK(is_peer_on_usb_network("192.168.42.2", ifaces));
  CHECK(is_peer_on_usb_network("172.20.10.14", ifaces));
  CHECK(!is_peer_on_usb_network("172.20.10.16", ifaces));
  CHECK(!is_peer_on_usb_network("192.168.1.10", ifaces));
  CHECK(!is_peer_on_usb_network("127.0.0.1", ifaces));

  // Verify LanDiscoveryClient::discover tags loopback replies as non-USB-IP
  // and exposes LanClientSession::is_usb_ip().
  const std::string store_path = make_temp_store_path("usb_ip_helper");
  deskmate::platform::LanIdentityStore store;
  CHECK(store.load_or_create(store_path));
  deskmate::platform::LanClientSession session(store);
  CHECK(!session.is_usb_ip());
  CHECK(!session.stats().is_usb_ip);
  std::error_code ec;
  std::filesystem::remove(store_path, ec);
}

void test_discovery_client_finds_responder() {
  deskmate::platform::LanDiscoveryResponder responder;
  CHECK(responder.start(0, "Studio-MacBook", "aabbccdd00112233", "mac", 19820,
                        /*allow_loopback=*/true, "127.0.0.1"));
  const std::uint16_t disc_port = responder.local_port();
  CHECK(disc_port != 0);

  std::atomic<bool> stop_responder{false};
  std::thread responder_thread([&]() {
    while (!stop_responder.load(std::memory_order_acquire)) {
      (void)responder.pump();
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
  });

  deskmate::platform::LanDiscoveryClient disc_client;
  const std::vector<deskmate::platform::LocalLanInterface> extra_ifaces = {
      {"rndis0", "192.168.42.129", 0, false, "255.255.255.0"},
      {"wlan0", "8.8.8.8", 0, false, "255.255.255.0"},
  };
  const auto hosts =
      disc_client.discover(/*timeout_ms=*/250, disc_port,
                           /*allow_loopback=*/true, "127.0.0.1", extra_ifaces);

  stop_responder.store(true, std::memory_order_release);
  responder_thread.join();

  CHECK(hosts.size() == 1);
  if (hosts.size() == 1) {
    CHECK(hosts[0].ip == "127.0.0.1");
    CHECK(hosts[0].tcp_port == 19820);
    CHECK(hosts[0].host_name == "Studio-MacBook");
    CHECK(hosts[0].os_tag == "mac");
    CHECK(hosts[0].fingerprint == "aabbccdd00112233");
    CHECK(hosts[0].last_seen_ms > 0);
    CHECK(!hosts[0].is_usb_ip);
  }
}

void test_discovery_usb_ips_and_dedup_no_downgrade() {
  using deskmate::platform::DiscoveredLanHost;
  using deskmate::platform::LanDiscoveryClient;

  // 1) Parse usbIps array (filters invalid/public IPs) and mark source_ip match.
  const std::string resp =
      "DM_DISCOVER_RESP_V2 "
      "{\"v\":2,\"id\":\"aabbccdd00112233\",\"os\":\"mac\","
      "\"name\":\"Studio-MacBook\",\"fp\":\"aabbccdd00112233\",\"port\":19820,"
      "\"usbIps\":[\"192.168.42.1\",\"8.8.8.8\",\"172.20.10.2\",\"192.168.42.1\"]}";
  const auto from_usb =
      LanDiscoveryClient::parse_discovery_response(resp, "192.168.42.1", false);
  CHECK(from_usb.has_value());
  if (from_usb.has_value()) {
    CHECK(from_usb->is_usb_ip);
    CHECK(from_usb->advertised_usb_ips.size() == 2);
    CHECK(from_usb->advertised_usb_ips[0] == "192.168.42.1");
    CHECK(from_usb->advertised_usb_ips[1] == "172.20.10.2");
  }
  const auto from_wifi =
      LanDiscoveryClient::parse_discovery_response(resp, "192.168.1.50", false);
  CHECK(from_wifi.has_value());
  if (from_wifi.has_value()) {
    CHECK(!from_wifi->is_usb_ip);
    CHECK(from_wifi->advertised_usb_ips.size() == 2);
  }

  // Malformed non-array usbIps fails parsing.
  const std::string bad_resp =
      "DM_DISCOVER_RESP_V2 "
      "{\"v\":2,\"fp\":\"aabbccdd00112233\",\"port\":19820,\"usbIps\":\"bad\"}";
  CHECK(!LanDiscoveryClient::parse_discovery_response(bad_resp, "192.168.1.50",
                                                      false)
             .has_value());

  // 2) Dedup never downgrades USB-IP -> Wi-Fi for the same fingerprint.
  std::vector<DiscoveredLanHost> merged;
  DiscoveredLanHost usb_entry;
  usb_entry.ip = "192.168.42.1";
  usb_entry.tcp_port = 19820;
  usb_entry.host_name = "Studio-MacBook";
  usb_entry.fingerprint = "aabbccdd00112233";
  usb_entry.last_seen_ms = 1000;
  usb_entry.is_usb_ip = true;

  DiscoveredLanHost wifi_entry;
  wifi_entry.ip = "192.168.1.50";
  wifi_entry.tcp_port = 19820;
  wifi_entry.host_name = "Studio-MacBook";
  wifi_entry.fingerprint = "aabbccdd00112233";
  wifi_entry.last_seen_ms = 1500;
  wifi_entry.is_usb_ip = false;

  LanDiscoveryClient::merge_discovered_host(merged, usb_entry);
  LanDiscoveryClient::merge_discovered_host(merged, wifi_entry);
  CHECK(merged.size() == 1);
  CHECK(merged[0].is_usb_ip);
  CHECK(merged[0].ip == "192.168.42.1");
  CHECK(merged[0].last_seen_ms == 1500);

  // 3) Dedup upgrades Wi-Fi -> USB-IP when USB-IP arrives later.
  merged.clear();
  wifi_entry.last_seen_ms = 2000;
  usb_entry.last_seen_ms = 2100;
  LanDiscoveryClient::merge_discovered_host(merged, wifi_entry);
  CHECK(merged.size() == 1);
  CHECK(!merged[0].is_usb_ip);
  LanDiscoveryClient::merge_discovered_host(merged, usb_entry);
  CHECK(merged.size() == 1);
  CHECK(merged[0].is_usb_ip);
  CHECK(merged[0].ip == "192.168.42.1");
  CHECK(merged[0].last_seen_ms == 2100);

  // 4) Same-tier reply updates in place (e.g., new IP on same Wi-Fi fingerprint).
  DiscoveredLanHost wifi_entry_new = wifi_entry;
  wifi_entry_new.ip = "192.168.1.88";
  wifi_entry_new.last_seen_ms = 3000;
  merged.clear();
  LanDiscoveryClient::merge_discovered_host(merged, wifi_entry);
  LanDiscoveryClient::merge_discovered_host(merged, wifi_entry_new);
  CHECK(merged.size() == 1);
  CHECK(!merged[0].is_usb_ip);
  CHECK(merged[0].ip == "192.168.1.88");
  CHECK(merged[0].last_seen_ms == 3000);
}

void test_pin_pair_trust_reconnect_qr_replay_and_mitm_fp_check() {
  const std::string host_store_path = make_temp_store_path("host_auth");
  const std::string client_store_path = make_temp_store_path("client_auth");
  deskmate::protocol::SteadyClock clock;

  deskmate::platform::LanIdentityStore host_store;
  deskmate::platform::LanIdentityStore client_store;
  CHECK(host_store.load_or_create(host_store_path));
  CHECK(client_store.load_or_create(client_store_path));

  deskmate::platform::LanPairingSessionManager pairing(clock);
  CHECK(pairing.refresh_pairing());

  deskmate::platform::LanHostServer server(host_store, pairing, clock);
  deskmate::platform::LanHostServerConfig srv_cfg;
  srv_cfg.tcp_port = 0;
  srv_cfg.udp_video_port = 0;
  srv_cfg.host_name = "DeskMate-Host";
  srv_cfg.host_platform = deskmate::protocol::ClientPlatform::MacOS;
  srv_cfg.allow_loopback = true;
  srv_cfg.bind_ip = "127.0.0.1";
  srv_cfg.pbkdf2_iterations = 1000;
  CHECK(server.start(srv_cfg));
  const std::uint16_t tcp_port = server.local_tcp_port();
  CHECK(tcp_port != 0);

  std::atomic<bool> stop_server{false};
  std::thread server_thread([&]() {
    while (!stop_server.load(std::memory_order_acquire)) {
      server.pump();
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
  });

  // 1) Untrusted reconnect before pairing returns PairingRequired.
  {
    deskmate::platform::LanClientSession client(client_store);
    deskmate::platform::LanConnectRequest req;
    req.host_ip = "127.0.0.1";
    req.tcp_port = tcp_port;
    req.allow_loopback = true;
    req.device_name = "MatePad";
    req.client_platform = deskmate::protocol::ClientPlatform::HarmonyOS;
    CHECK(client.connect(req) ==
          deskmate::platform::LanClientError::PairingRequired);
  }

  // 2) FirstPairPin succeeds and persists trust on both host and client.
  deskmate::platform::LanConnectRequest reconnect;
  {
    deskmate::platform::LanClientSession client(client_store);
    deskmate::platform::LanConnectRequest req;
    req.host_ip = "127.0.0.1";
    req.tcp_port = tcp_port;
    req.pin = pairing.current_pin();
    req.allow_loopback = true;
    req.pbkdf2_iterations = 1000;
    req.device_name = "MatePad";
    req.client_platform = deskmate::protocol::ClientPlatform::HarmonyOS;
    CHECK(client.connect(req) == deskmate::platform::LanClientError::None);
    CHECK(client.is_connected());
    CHECK(client.peer_identity().fingerprint == host_store.host_fingerprint());
    reconnect = req;
    CHECK(client.prepare_trusted_reconnect(reconnect));
    CHECK(reconnect.pin.empty());
    CHECK(reconnect.expected_fingerprint == host_store.host_fingerprint());

    // Wait briefly for server_thread to finish processing ClientFinish and
    // persist the client's public key before closing the socket.
    for (int wait_ms = 0;
         wait_ms < 500 && !host_store.is_trusted(client_store.host_public_key());
         wait_ms += 5) {
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    client.disconnect();
    CHECK(!client.prepare_trusted_reconnect(reconnect));
  }
  CHECK(client_store.is_trusted(host_store.host_public_key()));
  CHECK(host_store.is_trusted(client_store.host_public_key()));

  // Drain accepted peer from step 2 before stopping the server thread.
  {
    const auto step2_peers = wait_for_accepted_peers(server, 1);
    stop_server.store(true, std::memory_order_release);
    server_thread.join();
    CHECK(step2_peers.size() == 1);
  }

  stop_server.store(false, std::memory_order_release);
  server_thread = std::thread([&]() {
    while (!stop_server.load(std::memory_order_acquire)) {
      server.pump();
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
  });

  // 3) 1-RTT TrustedReconnect succeeds without PIN or QR after reloading store.
  {
    deskmate::platform::LanIdentityStore reloaded_client_store;
    CHECK(reloaded_client_store.load_or_create(client_store_path));
    deskmate::platform::LanClientSession client(reloaded_client_store);
    CHECK(client.connect(reconnect) == deskmate::platform::LanClientError::None);
    CHECK(client.is_connected());
    const auto peers = wait_for_accepted_peers(server, 1);
    client.disconnect();
    stop_server.store(true, std::memory_order_release);
    server_thread.join();
    CHECK(peers.size() == 1);
    if (peers.size() == 1) {
      CHECK(peers[0].handshake_mode ==
            deskmate::lan::LanHandshakeMode::TrustedReconnect);
    }
  }

  // 4) QR pairing succeeds once, rejects replay, and rejects MITM fp mismatch.
  CHECK(pairing.refresh_pairing());
  const std::string qr_uri = pairing.build_pairing_qr_uri(
      "127.0.0.1", tcp_port, "DeskMate-Host", host_store.host_fingerprint(),
      true);
  CHECK(!qr_uri.empty());

  // Tamper fp in URI (simulate MITM host whose Ed25519 key does not match QR fp).
  deskmate::lan::LanPairingEndpoint spoof_ep;
  CHECK(deskmate::lan::parse_pairing_uri(qr_uri, spoof_ep, true) ==
        deskmate::lan::LanPolicyError::Ok);
  spoof_ep.fingerprint_hex =
      (spoof_ep.fingerprint_hex == "0000000000000000") ? "ffffffffffffffff"
                                                       : "0000000000000000";
  const std::string mitm_qr_uri =
      deskmate::lan::encode_pairing_uri(spoof_ep, true);

  stop_server.store(false, std::memory_order_release);
  server_thread = std::thread([&]() {
    while (!stop_server.load(std::memory_order_acquire)) {
      server.pump();
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
  });

  // First test valid QR pairing with a fresh Android client store.
  const std::string qr_client_store_path = make_temp_store_path("qr_client");
  deskmate::platform::LanIdentityStore qr_client_store;
  CHECK(qr_client_store.load_or_create(qr_client_store_path));
  {
    deskmate::platform::LanClientSession client(qr_client_store);
    deskmate::platform::LanConnectRequest req;
    req.qr_uri = qr_uri;
    req.allow_loopback = true;
    req.device_name = "PixelTablet";
    req.client_platform = deskmate::protocol::ClientPlatform::Android;
    req.fec_mode = deskmate::protocol::LanFecMode::High;
    CHECK(client.connect(req) == deskmate::platform::LanClientError::None);
    CHECK(client.is_connected());
    CHECK(client.prepare_trusted_reconnect(req));
    CHECK(req.qr_uri.empty() && req.pin.empty());
    CHECK(req.host_ip == "127.0.0.1" && req.tcp_port == tcp_port);
    CHECK(req.expected_fingerprint == host_store.host_fingerprint());
    CHECK(req.fec_mode == deskmate::protocol::LanFecMode::High);
    client.disconnect();
    CHECK(client.connect(req) == deskmate::platform::LanClientError::None);
    client.disconnect();
  }

  // Replaying the same QR URI must fail!
  {
    deskmate::platform::LanClientSession client(qr_client_store);
    deskmate::platform::LanConnectRequest req;
    req.qr_uri = qr_uri;
    req.allow_loopback = true;
    req.device_name = "PixelTablet";
    req.client_platform = deskmate::protocol::ClientPlatform::Android;
    CHECK(client.connect(req) != deskmate::platform::LanClientError::None);
    CHECK(!client.is_connected());
  }

  // Refresh pairing and test MITM fingerprint mismatch rejection.
  CHECK(pairing.refresh_pairing());
  const std::string fresh_qr = pairing.build_pairing_qr_uri(
      "127.0.0.1", tcp_port, "DeskMate-Host", host_store.host_fingerprint(),
      true);
  deskmate::lan::LanPairingEndpoint fresh_ep;
  CHECK(deskmate::lan::parse_pairing_uri(fresh_qr, fresh_ep, true) ==
        deskmate::lan::LanPolicyError::Ok);
  fresh_ep.fingerprint_hex =
      (fresh_ep.fingerprint_hex == "1111111111111111") ? "2222222222222222"
                                                       : "1111111111111111";
  const std::string bad_fp_qr =
      deskmate::lan::encode_pairing_uri(fresh_ep, true);
  {
    deskmate::platform::LanClientSession client(qr_client_store);
    deskmate::platform::LanConnectRequest req;
    req.qr_uri = bad_fp_qr;
    req.allow_loopback = true;
    req.device_name = "PixelTablet";
    req.client_platform = deskmate::protocol::ClientPlatform::Android;
    CHECK(client.connect(req) ==
          deskmate::platform::LanClientError::FingerprintMismatch);
    CHECK(!client.is_connected());
  }

  stop_server.store(true, std::memory_order_release);
  server_thread.join();

  (void)mitm_qr_uri;
  std::error_code ec;
  std::filesystem::remove(host_store_path, ec);
  std::filesystem::remove(client_store_path, ec);
  std::filesystem::remove(qr_client_store_path, ec);
}

void test_full_e2e_session_udp_fec_tcp_fallback_and_abr() {
  const std::string host_store_path = make_temp_store_path("e2e_host");
  const std::string client_store_path = make_temp_store_path("e2e_client");
  deskmate::protocol::SteadyClock clock;

  deskmate::platform::LanIdentityStore host_store;
  deskmate::platform::LanIdentityStore client_store;
  CHECK(host_store.load_or_create(host_store_path));
  CHECK(client_store.load_or_create(client_store_path));

  deskmate::platform::LanPairingSessionManager pairing(clock);
  CHECK(pairing.refresh_pairing());

  deskmate::platform::LanHostServer server(host_store, pairing, clock);
  deskmate::platform::LanHostServerConfig srv_cfg;
  srv_cfg.tcp_port = 0;
  srv_cfg.udp_video_port = 0;
  srv_cfg.host_name = "DeskMate-E2E";
  srv_cfg.host_platform = deskmate::protocol::ClientPlatform::MacOS;
  srv_cfg.allow_loopback = true;
  srv_cfg.bind_ip = "127.0.0.1";
  srv_cfg.pbkdf2_iterations = 1000;
  srv_cfg.initial_bitrate_kbps = 24000;
  srv_cfg.max_bitrate_kbps = 60000;
  srv_cfg.min_bitrate_kbps = 6000;
  CHECK(server.start(srv_cfg));

  std::atomic<bool> stop_server{false};
  std::thread server_thread([&]() {
    while (!stop_server.load(std::memory_order_acquire)) {
      server.pump();
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
  });

  deskmate::platform::LanClientSession lan_client(client_store);
  deskmate::platform::LanConnectRequest req;
  req.host_ip = "127.0.0.1";
  req.tcp_port = server.local_tcp_port();
  req.pin = pairing.current_pin();
  req.allow_loopback = true;
  req.pbkdf2_iterations = 1000;
  req.device_name = "HarmonyTablet";
  req.client_platform = deskmate::protocol::ClientPlatform::HarmonyOS;
  req.fec_mode = deskmate::protocol::LanFecMode::High;
  CHECK(lan_client.connect(req) == deskmate::platform::LanClientError::None);

  auto peers = wait_for_accepted_peers(server, 1);
  stop_server.store(true, std::memory_order_release);
  server_thread.join();
  CHECK(peers.size() == 1);
  if (peers.size() != 1 || !lan_client.is_connected()) {
    std::error_code ec;
    std::filesystem::remove(host_store_path, ec);
    std::filesystem::remove(client_store_path, ec);
    return;
  }
  auto& host_peer = peers[0];

  deskmate::protocol::CapabilitySet caps;
  caps.encoders = {deskmate::protocol::VideoEncoder::H264};
  caps.pixel_formats = {deskmate::protocol::PixelFormat::Nv12};
  caps.resolutions = {{1920, 1080, 60}};

  deskmate::protocol::HostSessionConfig host_cfg;
  host_cfg.capabilities = caps;
  host_cfg.video_stream_id = 1;
  host_cfg.host_capabilities.host_os = deskmate::protocol::HostOs::MacOS;
  host_cfg.host_capabilities.input_capabilities =
      deskmate::protocol::kInputCapLanUdpFec;

  deskmate::protocol::DeviceSessionConfig dev_cfg;
  dev_cfg.session_nonce = lan_client.session_nonce();
  dev_cfg.capabilities = caps;
  dev_cfg.client_platform = deskmate::protocol::ClientPlatform::HarmonyOS;

  TestDeviceBoundary boundary;
  deskmate::protocol::SurfaceOwner surface;
  (void)surface.attach();

  deskmate::protocol::HostSession host_session(*host_peer.encrypted_io, clock,
                                               host_cfg);
  deskmate::protocol::DeviceSession dev_session(*lan_client.byte_io(), clock,
                                                dev_cfg, &boundary, &surface);
  (void)dev_session.attach_surface();
  host_session.start();
  dev_session.start();

  bool streaming = false;
  bool sent_initial_idr = false;
  for (int i = 0; i < 300; ++i) {
    host_session.pump();
    (void)host_peer.encrypted_io->flush_tx();
    dev_session.pump();
    (void)lan_client.flush_tx();
    if (!sent_initial_idr &&
        host_session.state() == deskmate::protocol::SessionState::Streaming) {
      std::vector<std::uint8_t> idr = {0x00, 0x00, 0x00, 0x01, 0x65, 0x11, 0x22};
      CHECK(host_session.send_video_frame(idr, 1000, true) ==
            deskmate::protocol::VideoSendStatus::Sent);
      sent_initial_idr = true;
    }
    if (host_session.state() == deskmate::protocol::SessionState::Streaming &&
        dev_session.state() == deskmate::protocol::SessionState::Streaming) {
      streaming = true;
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  CHECK(streaming);

  // Negotiate 0x1B LanVideoConfig and DMBD bind via LanClientSession.
  CHECK(lan_client.send_video_config(dev_session, 1, 0));

  bool udp_bound = false;
  std::uint64_t sim_now_us = 100'000ULL;
  for (int i = 0; i < 150; ++i) {
    sim_now_us += 2'000ULL;
    host_session.pump();
    (void)host_peer.encrypted_io->flush_tx();
    dev_session.pump();
    (void)lan_client.flush_tx();

    for (const auto& msg : host_session.take_lan_video_config_messages()) {
      const auto ack =
          host_peer.udp_video->handle_video_config(msg, clock.now_ns());
      CHECK(host_session.send_lan_video_config(ack) ==
            deskmate::protocol::SessionCommandStatus::Ok);
    }

    (void)lan_client.pump_media(dev_session, sim_now_us, 16'667ULL, 2'000U);
    (void)host_peer.udp_video->pump_bind_packets(clock.now_ns());
    if (host_peer.udp_video->is_udp_bound() && lan_client.stats().udp_active) {
      udp_bound = true;
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  CHECK(udp_bound);
  CHECK(lan_client.stats().transport_label == "LAN UDP+FEC");

  // Send 10 frames over UDP/RS-FEC and verify all 10 arrive via LanClientSession::pump_media!
  std::size_t udp_received_count = 0;
  for (int f = 0; f < 10; ++f) {
    std::vector<std::uint8_t> frame(4096);
    frame[0] = 0x00;
    frame[1] = 0x00;
    frame[2] = 0x00;
    frame[3] = 0x01;
    frame[4] = (f == 0) ? 0x65 : 0x41;
    for (std::size_t b = 5; b < frame.size(); ++b) {
      frame[b] = static_cast<std::uint8_t>((b + static_cast<std::size_t>(f) * 17u) & 0xFFu);
    }
    CHECK(host_peer.udp_video->try_send_session_frame(
              host_session, frame, static_cast<std::uint64_t>(20000 + f * 8333),
              f == 0, clock.now_ns()) ==
          deskmate::platform::LanVideoSendOutcome::UdpSent);

    for (int p = 0; p < 50; ++p) {
      sim_now_us += 1'000ULL;
      const auto out =
          lan_client.pump_media(dev_session, sim_now_us, 8'333ULL, 1'500U);
      for (const auto& rf : out.udp_frames) {
        CHECK(rf.payload == frame);
        ++udp_received_count;
      }
      if (udp_received_count == static_cast<std::size_t>(f + 1)) {
        break;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  }
  CHECK(udp_received_count == 10);
  {
    const auto udp_client_stats = lan_client.stats();
    const auto udp_host_metrics = host_peer.udp_video->metrics();
    CHECK(udp_client_stats.udp_bytes_received > 0U);
    CHECK(udp_client_stats.udp_bytes_received ==
          udp_client_stats.udp_data_bytes_received +
              udp_client_stats.udp_fec_bytes_received);
    CHECK(udp_client_stats.udp_datagrams_accepted > 0U);
    CHECK(udp_client_stats.udp_datagrams_received >=
          udp_client_stats.udp_datagrams_accepted);
    CHECK(udp_client_stats.udp_bytes_received <=
          udp_host_metrics.udp_bytes_sent);
    CHECK(udp_client_stats.tcp_video_frames <= 1U);
    CHECK(udp_client_stats.tcp_total_bytes_received > 0U);
  }

  // A small requested IDR fits UDP, but the session needs its recovery ID.
  // Exercise the same routing as both hosts and verify the gate reopens.
  (void)dev_session.take_video_frames();
  auto pump_sessions = [&]() {
    dev_session.pump();
    (void)lan_client.flush_tx();
    host_session.pump();
    (void)host_peer.encrypted_io->flush_tx();
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  };
  CHECK(dev_session.request_idr() == deskmate::protocol::SessionCommandStatus::Ok);
  const auto recovery_id = dev_session.recovery_id();
  CHECK(recovery_id.has_value());
  using Outcome = deskmate::platform::LanVideoSendOutcome;
  const std::vector<std::uint8_t> delta{0, 0, 0, 1, 0x41, 0x55};
  auto route = [&](const auto& frame, std::uint64_t pts_us, bool keyframe) {
    return host_peer.udp_video->try_send_session_frame(
        host_session, frame, pts_us, keyframe, clock.now_ns());
  };
  // This delta is already in flight when the request reaches the host.
  CHECK(route(delta, 105'000, false) == Outcome::UdpSent);
  for (int i = 0; i < 5; ++i) {
    const auto media = lan_client.pump_media(dev_session, sim_now_us, 6'944, 1'500);
    CHECK(media.udp_frames.empty());
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  for (int i = 0; i < 100 && !host_session.pending_idr_request(); ++i) {
    pump_sessions();
  }
  CHECK(host_session.pending_idr_request().has_value());
  const std::vector<std::uint8_t> small_idr{0, 0, 0, 1, 0x65, 0x33, 0x44};
  CHECK(route(delta, 110'000, false) == Outcome::FallbackToTcp);
  const auto delta_status = host_session.send_video_frame(delta, 110'000, false);
  host_peer.udp_video->record_tcp_fallback_sent(
      delta_status == deskmate::protocol::VideoSendStatus::Sent);
  CHECK(delta_status == deskmate::protocol::VideoSendStatus::IdrRequired);
  CHECK(host_peer.udp_video->metrics().tcp_fallback_frames == 0U);
  CHECK(route(small_idr, 120'000, true) == Outcome::FallbackToTcp);
  const bool idr_sent =
      host_session.send_video_frame(small_idr, 120'000, true) ==
      deskmate::protocol::VideoSendStatus::Sent;
  host_peer.udp_video->record_tcp_fallback_sent(idr_sent);
  CHECK(idr_sent);
  CHECK(host_peer.udp_video->metrics().tcp_fallback_frames == 1U);
  for (int i = 0; i < 100 && dev_session.recovery_gated(); ++i) {
    pump_sessions();
    const auto media = lan_client.pump_media(dev_session, sim_now_us, 6'944, 1'500);
    CHECK(media.udp_frames.empty());
  }
  CHECK(!host_session.pending_idr_request());
  CHECK(!dev_session.recovery_gated());
  const auto recovered = dev_session.take_video_frames();
  CHECK(recovered.size() == 1);
  if (!recovered.empty()) {
    CHECK(recovered.front().payload == small_idr);
    CHECK(recovered.front().recovery_id == recovery_id);
  }
  CHECK(route(delta, 130'000, false) == Outcome::UdpSent);
  bool resumed = false;
  for (int i = 0; i < 50 && !resumed; ++i) {
    const auto media = lan_client.pump_media(dev_session, sim_now_us, 6'944, 1'500);
    resumed = media.udp_frames.size() == 1 && media.udp_frames.front().payload == delta;
    if (!resumed) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  }
  CHECK(resumed);

  // With Multi-Block UDP v2 negotiated by LanClientSession, a 280 KiB frame
  // fits cleanly in pure UDP without TCP fallback.
  std::vector<std::uint8_t> v2_large_frame(280 * 1024, 0x3Cu);
  v2_large_frame[0] = 0x00;
  v2_large_frame[1] = 0x00;
  v2_large_frame[2] = 0x00;
  v2_large_frame[3] = 0x01;
  v2_large_frame[4] = 0x65;
  CHECK(host_peer.udp_video->send_video_frame(v2_large_frame, 190'000ULL, true,
                                              false, clock.now_ns()) ==
        deskmate::platform::LanVideoSendOutcome::UdpSent);
  bool got_v2_large_udp = false;
  for (int i = 0; i < 100 && !got_v2_large_udp; ++i) {
    sim_now_us += 1'000ULL;
    const auto out =
        lan_client.pump_media(dev_session, sim_now_us, 8'333ULL, 1'500U);
    for (const auto& rf : out.udp_frames) {
      if (rf.payload == v2_large_frame) {
        got_v2_large_udp = true;
        break;
      }
    }
    if (!got_v2_large_udp) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  }
  CHECK(got_v2_large_udp);

  // Switch host sender to legacy v1 mode (no kLanVideoConfigFlagMultiBlockUdp)
  // to verify >276 KiB frame still falls back to encrypted TCP as before.
  {
    deskmate::protocol::LanVideoConfigMessage v1_req;
    v1_req.version = deskmate::protocol::kLanVideoConfigEncodingVersion;
    v1_req.flags = 0;
    v1_req.udp_port = lan_client.stats().local_udp_port;
    v1_req.max_shard_payload =
        static_cast<std::uint16_t>(deskmate::lan::kDefaultLanShardPayload);
    v1_req.fec_mode = deskmate::protocol::LanFecMode::High;
    v1_req.key_epoch = 0;
    v1_req.video_stream_id = 1;
    const auto v1_ack =
        host_peer.udp_video->handle_video_config(v1_req, clock.now_ns());
    CHECK((v1_ack.flags &
           deskmate::protocol::kLanVideoConfigFlagMultiBlockUdp) == 0);
  }

  // Send a >276KB frame -> legacy v1 host falls back to encrypted TCP, client receives it via DeviceSession.
  std::vector<std::uint8_t> huge_frame(280 * 1024, 0x3Cu);
  huge_frame[0] = 0x00;
  huge_frame[1] = 0x00;
  huge_frame[2] = 0x00;
  huge_frame[3] = 0x01;
  huge_frame[4] = 0x65;
  CHECK(host_peer.udp_video->send_video_frame(huge_frame, 200'000ULL, true,
                                              false, clock.now_ns()) ==
        deskmate::platform::LanVideoSendOutcome::FallbackToTcp);
  CHECK(host_session.send_video_frame(huge_frame, 200'000ULL, true) ==
        deskmate::protocol::VideoSendStatus::Sent);
  host_peer.udp_video->record_tcp_fallback_sent(true);

  bool got_huge_tcp = false;
  for (int i = 0; i < 200; ++i) {
    host_session.pump();
    (void)host_peer.encrypted_io->flush_tx();
    dev_session.pump();
    (void)lan_client.flush_tx();
    for (const auto& tf : dev_session.take_video_frames()) {
      if (tf.payload.size() == huge_frame.size()) {
        got_huge_tcp = true;
        lan_client.note_tcp_fallback_frame();
      }
    }
    if (got_huge_tcp) {
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  CHECK(got_huge_tcp);
  {
    const auto mixed_stats = lan_client.stats();
    CHECK(mixed_stats.tcp_fallback_frames >= 1U);
    CHECK(mixed_stats.tcp_video_frames >= 1U);
    CHECK(mixed_stats.tcp_total_bytes_received > 0U);
    CHECK(mixed_stats.udp_bytes_received > 0U);
    CHECK(mixed_stats.udp_bytes_received ==
          mixed_stats.udp_data_bytes_received +
              mixed_stats.udp_fec_bytes_received);
  }

  // Advance sim_now_us by 260ms so LanClientSession sends 0x1C LanTransportFeedback to Host.
  sim_now_us += 260'000ULL;
  const auto fb_out =
      lan_client.pump_media(dev_session, sim_now_us, 8'333ULL, 3'200U);
  CHECK(fb_out.feedback_sent);

  bool host_got_feedback = false;
  for (int i = 0; i < 100; ++i) {
    dev_session.pump();
    (void)lan_client.flush_tx();
    host_session.pump();
    (void)host_peer.encrypted_io->flush_tx();
    const auto fbs = host_session.take_lan_transport_feedback_messages();
    if (!fbs.empty()) {
      (void)host_peer.udp_video->on_transport_feedback(fbs.back());
      host_got_feedback = true;
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  CHECK(host_got_feedback);
  CHECK(host_peer.udp_video->metrics().rtt_us == 3'200U);
  CHECK(host_peer.udp_video->metrics().loss_ppm == 0);
  CHECK(lan_client.stats().loss_ppm == 0);

  // A streaming TCP control channel alone is not a clean UDP sample.
  {
    const auto before_empty_fb = lan_client.stats();
    CHECK(before_empty_fb.udp_active);
    CHECK(!before_empty_fb.fallback_tcp);
    sim_now_us += 260'000ULL;
    CHECK(!lan_client.pump_media(dev_session, sim_now_us, 8'333ULL, 3'200U)
               .feedback_sent);
  }

  // Switching from UDP to pure TCP on the same stream must clear all
  // old-transport diagnostics without changing the negotiated behavior.
  {
    const auto before_switch = lan_client.stats();
    CHECK(before_switch.udp_active);
    CHECK(before_switch.udp_frames_completed > 0U);
    CHECK(before_switch.udp_bytes_received > 0U);
    CHECK(before_switch.tcp_total_bytes_received > 0U);
    deskmate::protocol::LanVideoConfigMessage ack;
    ack.flags = deskmate::protocol::kLanVideoConfigFlagAck |
                deskmate::protocol::kLanVideoConfigFlagFallbackTcp;
    ack.video_stream_id = 1;
    ack.key_epoch = 0;
    ack.fec_mode = deskmate::protocol::LanFecMode::High;
    lan_client.handle_video_config_ack(ack, sim_now_us + 1);
    const auto switched = lan_client.stats();
    CHECK(!switched.udp_active);
    CHECK(switched.fallback_tcp);
    CHECK(switched.transport_label == "LAN TCP");
    CHECK(switched.udp_frames_completed == 0U);
    CHECK(switched.fec_recovered_frames == 0U);
    CHECK(switched.unrecoverable_frames == 0U);
    CHECK(switched.rx_bitrate_kbps == 0U);
    CHECK(switched.rtt_us == 0U);
    CHECK(switched.jitter_us == 0U);
    CHECK(switched.loss_ppm == 0U);
    CHECK(switched.udp_bytes_received == 0U);
    CHECK(switched.udp_data_bytes_received == 0U);
    CHECK(switched.udp_fec_bytes_received == 0U);
    CHECK(switched.tcp_video_frames == 0U);
    CHECK(switched.tcp_fallback_frames == 0U);
    CHECK(switched.tcp_total_bytes_received == 0U);
  }

  // Re-enable UDP, populate the counters, then verify a stream switch also
  // clears them even when the new stream is pure TCP.
  {
    deskmate::protocol::LanVideoConfigMessage ack;
    ack.flags = deskmate::protocol::kLanVideoConfigFlagAck;
    ack.udp_port = host_peer.udp_video->local_port();
    ack.video_stream_id = 1;
    ack.key_epoch = 0;
    ack.fec_mode = deskmate::protocol::LanFecMode::High;
    lan_client.handle_video_config_ack(ack, sim_now_us + 1);
    CHECK(lan_client.stats().udp_active);

    std::vector<std::uint8_t> frame(4096, 0x42);
    frame[0] = 0x00;
    frame[1] = 0x00;
    frame[2] = 0x00;
    frame[3] = 0x01;
    frame[4] = 0x65;
    CHECK(host_peer.udp_video->try_send_session_frame(
              host_session, frame, 210'000ULL, true, clock.now_ns()) ==
          deskmate::platform::LanVideoSendOutcome::UdpSent);
    bool got_frame = false;
    for (int i = 0; i < 100 && !got_frame; ++i) {
      sim_now_us += 1'000ULL;
      const auto out =
          lan_client.pump_media(dev_session, sim_now_us, 8'333ULL, 1'500U);
      got_frame = !out.udp_frames.empty();
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(got_frame);
    const auto before_stream_switch = lan_client.stats();
    CHECK(before_stream_switch.udp_frames_completed > 0U);
    CHECK(before_stream_switch.udp_bytes_received > 0U);

    deskmate::protocol::LanVideoConfigMessage next_ack;
    next_ack.flags = deskmate::protocol::kLanVideoConfigFlagAck |
                     deskmate::protocol::kLanVideoConfigFlagFallbackTcp;
    next_ack.video_stream_id = 2;
    next_ack.key_epoch = 1;
    next_ack.fec_mode = deskmate::protocol::LanFecMode::High;
    lan_client.handle_video_config_ack(next_ack, sim_now_us + 1);
    const auto stream_switched = lan_client.stats();
    CHECK(!stream_switched.udp_active);
    CHECK(stream_switched.fallback_tcp);
    CHECK(stream_switched.udp_frames_completed == 0U);
    CHECK(stream_switched.udp_bytes_received == 0U);
    CHECK(stream_switched.tcp_total_bytes_received == 0U);
  }

  lan_client.disconnect();
  std::error_code ec;
  std::filesystem::remove(host_store_path, ec);
  std::filesystem::remove(client_store_path, ec);
}

void test_udp_bind_retries_exhausted_auto_fallback_tcp() {
  const std::string host_store_path = make_temp_store_path("fb_host");
  const std::string client_store_path = make_temp_store_path("fb_client");
  deskmate::protocol::SteadyClock clock;

  deskmate::platform::LanIdentityStore host_store;
  deskmate::platform::LanIdentityStore client_store;
  CHECK(host_store.load_or_create(host_store_path));
  CHECK(client_store.load_or_create(client_store_path));

  deskmate::platform::LanPairingSessionManager pairing(clock);
  CHECK(pairing.refresh_pairing());

  deskmate::platform::LanHostServer server(host_store, pairing, clock);
  deskmate::platform::LanHostServerConfig srv_cfg;
  srv_cfg.tcp_port = 0;
  srv_cfg.udp_video_port = 0;
  srv_cfg.host_name = "DeskMate-FallbackTest";
  srv_cfg.host_platform = deskmate::protocol::ClientPlatform::MacOS;
  srv_cfg.allow_loopback = true;
  srv_cfg.bind_ip = "127.0.0.1";
  srv_cfg.pbkdf2_iterations = 1000;
  CHECK(server.start(srv_cfg));

  std::atomic<bool> stop_server{false};
  std::thread server_thread([&]() {
    while (!stop_server.load(std::memory_order_acquire)) {
      server.pump();
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
  });

  deskmate::platform::LanClientSession lan_client(client_store);
  deskmate::platform::LanConnectRequest req;
  req.host_ip = "127.0.0.1";
  req.tcp_port = server.local_tcp_port();
  req.pin = pairing.current_pin();
  req.allow_loopback = true;
  req.pbkdf2_iterations = 1000;
  req.device_name = "AndroidPhone";
  req.client_platform = deskmate::protocol::ClientPlatform::Android;
  req.fec_mode = deskmate::protocol::LanFecMode::Auto;
  CHECK(lan_client.connect(req) == deskmate::platform::LanClientError::None);

  auto peers = wait_for_accepted_peers(server, 1);
  stop_server.store(true, std::memory_order_release);
  server_thread.join();
  CHECK(peers.size() == 1);
  if (peers.size() != 1 || !lan_client.is_connected()) {
    std::error_code ec;
    std::filesystem::remove(host_store_path, ec);
    std::filesystem::remove(client_store_path, ec);
    return;
  }
  auto& host_peer = peers[0];

  deskmate::protocol::CapabilitySet caps;
  caps.encoders = {deskmate::protocol::VideoEncoder::H264};
  caps.pixel_formats = {deskmate::protocol::PixelFormat::Nv12};
  caps.resolutions = {{1920, 1080, 60}};

  deskmate::protocol::HostSessionConfig host_cfg;
  host_cfg.capabilities = caps;
  host_cfg.video_stream_id = 7;
  host_cfg.host_capabilities.host_os = deskmate::protocol::HostOs::MacOS;
  host_cfg.host_capabilities.input_capabilities =
      deskmate::protocol::kInputCapLanUdpFec;

  deskmate::protocol::DeviceSessionConfig dev_cfg;
  dev_cfg.session_nonce = lan_client.session_nonce();
  dev_cfg.capabilities = caps;
  dev_cfg.client_platform = deskmate::protocol::ClientPlatform::Android;

  TestDeviceBoundary boundary;
  deskmate::protocol::SurfaceOwner surface;
  (void)surface.attach();

  deskmate::protocol::HostSession host_session(*host_peer.encrypted_io, clock,
                                               host_cfg);
  deskmate::protocol::DeviceSession dev_session(*lan_client.byte_io(), clock,
                                                dev_cfg, &boundary, &surface);
  (void)dev_session.attach_surface();
  host_session.start();
  dev_session.start();

  bool streaming = false;
  bool sent_initial_idr = false;
  for (int i = 0; i < 300; ++i) {
    host_session.pump();
    (void)host_peer.encrypted_io->flush_tx();
    dev_session.pump();
    (void)lan_client.flush_tx();
    if (!sent_initial_idr &&
        host_session.state() == deskmate::protocol::SessionState::Streaming) {
      std::vector<std::uint8_t> idr = {0x00, 0x00, 0x00, 0x01, 0x65, 0x11, 0x22};
      CHECK(host_session.send_video_frame(idr, 1000, true) ==
            deskmate::protocol::VideoSendStatus::Sent);
      sent_initial_idr = true;
    }
    if (host_session.state() == deskmate::protocol::SessionState::Streaming &&
        dev_session.state() == deskmate::protocol::SessionState::Streaming) {
      streaming = true;
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  CHECK(streaming);

  // Client sends 0x1B, host sends Ack with its UDP port, but host NEVER sends
  // any downlink UDP video packets (simulating unidirectional firewall drop).
  CHECK(lan_client.send_video_config(dev_session, 7, 1));

  std::uint64_t sim_now_us = 100'000ULL;
  bool ack_received = false;
  for (int i = 0; i < 150; ++i) {
    host_session.pump();
    (void)host_peer.encrypted_io->flush_tx();
    dev_session.pump();
    (void)lan_client.flush_tx();
    for (const auto& msg : host_session.take_lan_video_config_messages()) {
      const auto ack =
          host_peer.udp_video->handle_video_config(msg, clock.now_ns());
      CHECK(host_session.send_lan_video_config(ack) ==
            deskmate::protocol::SessionCommandStatus::Ok);
    }
    (void)lan_client.pump_media(dev_session, sim_now_us, 16'667ULL, 2'000U);
    if (lan_client.stats().udp_active) {
      ack_received = true;
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  CHECK(ack_received);
  CHECK(!lan_client.stats().fallback_tcp);

  // Advance 3 x 300ms retry windows: client should remain in udp_active while
  // sending the 3 bind retries.
  lan_client.note_tcp_fallback_frame();
  for (int retry = 1; retry <= 3; ++retry) {
    sim_now_us += deskmate::platform::kLanUdpBindRetryDelayUs;
    (void)lan_client.pump_media(dev_session, sim_now_us, 16'667ULL, 2'000U);
    CHECK(lan_client.stats().udp_active);
    CHECK(!lan_client.stats().fallback_tcp);
  }
  const auto before_fallback = lan_client.stats();
  std::cout << "[fallback-diag] before: udp_active="
            << before_fallback.udp_active
            << " fallback_tcp=" << before_fallback.fallback_tcp
            << " label='" << before_fallback.transport_label << "'"
            << " rtt_us=" << before_fallback.rtt_us
            << " tcp_video_frames=" << before_fallback.tcp_video_frames
            << " tcp_fallback_frames=" << before_fallback.tcp_fallback_frames
            << " tcp_rx=" << before_fallback.tcp_total_bytes_received
            << " tcp_tx=" << before_fallback.tcp_total_bytes_sent << "\n";
  CHECK(before_fallback.udp_active);
  CHECK(!before_fallback.fallback_tcp);
  CHECK(before_fallback.rtt_us == 2'000U);
  CHECK(before_fallback.tcp_video_frames == 1U);
  CHECK(before_fallback.tcp_fallback_frames == 1U);
  CHECK(before_fallback.tcp_total_bytes_received > 0U);
  CHECK(before_fallback.tcp_total_bytes_sent > 0U);

  // Advance one more 300ms window with still zero downlink UDP -> automatic
  // fallback to TCP and 0x1B with kLanVideoConfigFlagFallbackTcp sent to host.
  const std::uint64_t raw_rx_at_fallback = lan_client.tcp_rx_bytes();
  const std::uint64_t raw_tx_at_fallback = lan_client.tcp_tx_bytes();
  sim_now_us += deskmate::platform::kLanUdpBindRetryDelayUs;
  (void)lan_client.pump_media(dev_session, sim_now_us, 16'667ULL, 2'000U);
  const auto st = lan_client.stats();
  std::cout << "[fallback-diag] after_auto_fallback: udp_active="
            << st.udp_active << " fallback_tcp=" << st.fallback_tcp
            << " label='" << st.transport_label << "'"
            << " rtt_us=" << st.rtt_us
            << " jitter_us=" << st.jitter_us
            << " loss_ppm=" << st.loss_ppm
            << " rx_kbps=" << st.rx_bitrate_kbps
            << " tcp_video_frames=" << st.tcp_video_frames
            << " tcp_fallback_frames=" << st.tcp_fallback_frames
            << " tcp_rx=" << st.tcp_total_bytes_received
            << " tcp_tx=" << st.tcp_total_bytes_sent << "\n";
  CHECK(!st.udp_active);
  CHECK(st.fallback_tcp);
  CHECK(st.transport_label == "LAN TCP (Fallback)");
  CHECK(st.host_udp_port == 0U);
  CHECK(st.rtt_us == 0U);
  CHECK(st.jitter_us == 0U);
  CHECK(st.loss_ppm == 0U);
  CHECK(st.rx_bitrate_kbps == 0U);
  CHECK(st.udp_frames_completed == 0U);
  CHECK(st.fec_recovered_frames == 0U);
  CHECK(st.unrecoverable_frames == 0U);
  CHECK(st.udp_bytes_received == 0U);
  CHECK(st.udp_data_bytes_received == 0U);
  CHECK(st.udp_fec_bytes_received == 0U);
  CHECK(st.udp_datagrams_received == 0U);
  CHECK(st.udp_datagrams_accepted == 0U);
  CHECK(st.tcp_video_frames == 0U);
  CHECK(st.tcp_fallback_frames == 0U);
  CHECK(st.tcp_total_bytes_received == 0U);
  CHECK(st.tcp_total_bytes_sent == 0U);

  bool host_received_fallback_cfg = false;
  for (int i = 0; i < 150; ++i) {
    dev_session.pump();
    (void)lan_client.flush_tx();
    host_session.pump();
    (void)host_peer.encrypted_io->flush_tx();
    for (const auto& msg : host_session.take_lan_video_config_messages()) {
      if ((msg.flags & deskmate::protocol::kLanVideoConfigFlagFallbackTcp) !=
          0) {
        host_received_fallback_cfg = true;
      }
    }
    if (host_received_fallback_cfg) {
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  CHECK(host_received_fallback_cfg);

  // Deliver a new TCP video frame after auto-fallback, then verify that a
  // same-stream same-epoch fallback ACK preserves the new TCP frame and byte
  // counts (still measured only from the auto-fallback baseline).
  std::vector<std::uint8_t> post_fb_frame(2048, 0x5Au);
  post_fb_frame[0] = 0x00;
  post_fb_frame[1] = 0x00;
  post_fb_frame[2] = 0x00;
  post_fb_frame[3] = 0x01;
  post_fb_frame[4] = 0x65;
  CHECK(host_session.send_video_frame(post_fb_frame, 300'000ULL, true) ==
        deskmate::protocol::VideoSendStatus::Sent);
  bool got_post_fb_frame = false;
  for (int i = 0; i < 150; ++i) {
    host_session.pump();
    (void)host_peer.encrypted_io->flush_tx();
    dev_session.pump();
    (void)lan_client.flush_tx();
    for (const auto& tf : dev_session.take_video_frames()) {
      if (tf.payload.size() == post_fb_frame.size()) {
        got_post_fb_frame = true;
        lan_client.note_tcp_fallback_frame();
      }
    }
    if (got_post_fb_frame) {
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  CHECK(got_post_fb_frame);
  sim_now_us += 1'000ULL;
  (void)lan_client.pump_media(dev_session, sim_now_us, 16'667ULL, 2'000U);
  const auto before_same_ack = lan_client.stats();
  const std::uint64_t expected_rx_after_fb =
      lan_client.tcp_rx_bytes() - raw_rx_at_fallback;
  const std::uint64_t expected_tx_after_fb =
      lan_client.tcp_tx_bytes() - raw_tx_at_fallback;
  CHECK(before_same_ack.tcp_video_frames == 1U);
  CHECK(before_same_ack.tcp_fallback_frames == 1U);
  CHECK(before_same_ack.tcp_total_bytes_received == expected_rx_after_fb);
  CHECK(before_same_ack.tcp_total_bytes_received > 0U);
  CHECK(before_same_ack.tcp_total_bytes_received < lan_client.tcp_rx_bytes());
  CHECK(before_same_ack.tcp_total_bytes_sent == expected_tx_after_fb);
  CHECK(before_same_ack.tcp_total_bytes_sent > 0U);

  deskmate::protocol::LanVideoConfigMessage same_epoch_fb_ack;
  same_epoch_fb_ack.version = deskmate::protocol::kLanVideoConfigEncodingVersion;
  same_epoch_fb_ack.flags = deskmate::protocol::kLanVideoConfigFlagAck |
                            deskmate::protocol::kLanVideoConfigFlagFallbackTcp;
  same_epoch_fb_ack.udp_port = 0;
  same_epoch_fb_ack.fec_mode = deskmate::protocol::LanFecMode::Auto;
  same_epoch_fb_ack.key_epoch = 1;
  same_epoch_fb_ack.video_stream_id = 7;
  lan_client.handle_video_config_ack(same_epoch_fb_ack, sim_now_us + 1);
  const auto after_same_ack = lan_client.stats();
  std::cout << "[fallback-diag] after_same_ack: udp_active="
            << after_same_ack.udp_active
            << " fallback_tcp=" << after_same_ack.fallback_tcp
            << " label='" << after_same_ack.transport_label << "'"
            << " tcp_video_frames=" << after_same_ack.tcp_video_frames
            << " tcp_fallback_frames=" << after_same_ack.tcp_fallback_frames
            << " tcp_rx=" << after_same_ack.tcp_total_bytes_received
            << " tcp_tx=" << after_same_ack.tcp_total_bytes_sent
            << " raw_rx=" << lan_client.tcp_rx_bytes()
            << " raw_tx=" << lan_client.tcp_tx_bytes()
            << " raw_rx_at_fallback=" << raw_rx_at_fallback
            << " raw_tx_at_fallback=" << raw_tx_at_fallback << "\n";
  CHECK(!after_same_ack.udp_active);
  CHECK(after_same_ack.fallback_tcp);
  CHECK(after_same_ack.tcp_video_frames == 1U);
  CHECK(after_same_ack.tcp_fallback_frames == 1U);
  CHECK(after_same_ack.tcp_total_bytes_received == expected_rx_after_fb);
  CHECK(after_same_ack.tcp_total_bytes_received > 0U);
  CHECK(after_same_ack.tcp_total_bytes_received < lan_client.tcp_rx_bytes());
  CHECK(after_same_ack.tcp_total_bytes_sent == expected_tx_after_fb);
  CHECK(after_same_ack.tcp_total_bytes_sent > 0U);

  lan_client.disconnect();
  std::error_code ec;
  std::filesystem::remove(host_store_path, ec);
  std::filesystem::remove(client_store_path, ec);
}

void test_client_1200ms_fallback_vs_udp_received_diagnostics() {
  using namespace deskmate::platform;
  using namespace deskmate::protocol;

  // Scenario A (virtual sim_now_us + real 127.0.0.1 loopback):
  // ACK received, zero downlink UDP -> client stays UDP through 900ms,
  // auto-falls back at 1200ms, sends explicit FallbackTcp flag. Host already
  // timed out at 600ms so host records firstFb=host_bind_timeout and
  // clientFlagAfterFb=1.
  // Scenario B (control): ACK received + real downlink UDP delivered ->
  // client stays on LAN UDP+FEC past 1200ms and host stays udp_active.
  const std::string host_store_path = make_temp_store_path("host_fb_cmp");
  const std::string client_store_path = make_temp_store_path("client_fb_cmp");
  SteadyClock clock;
  LanIdentityStore host_store;
  LanIdentityStore client_store;
  CHECK(host_store.load_or_create(host_store_path));
  CHECK(client_store.load_or_create(client_store_path));
  LanPairingSessionManager pairing(clock);
  CHECK(pairing.refresh_pairing());

  LanHostServer server(host_store, pairing, clock);
  LanHostServerConfig srv_cfg;
  srv_cfg.tcp_port = 0;
  srv_cfg.udp_video_port = 0;
  srv_cfg.host_name = "DeskMate-FbCmp";
  srv_cfg.host_platform = ClientPlatform::Windows;
  srv_cfg.allow_loopback = true;
  srv_cfg.bind_ip = "127.0.0.1";
  srv_cfg.pbkdf2_iterations = 1000;
  CHECK(server.start(srv_cfg));

  std::atomic<bool> stop_server{false};
  std::thread server_thread([&]() {
    while (!stop_server.load(std::memory_order_acquire)) {
      server.pump();
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
  });

  LanClientSession lan_client(client_store);
  LanConnectRequest req;
  req.host_ip = "127.0.0.1";
  req.tcp_port = server.local_tcp_port();
  req.pin = pairing.current_pin();
  req.allow_loopback = true;
  req.pbkdf2_iterations = 1000;
  req.device_name = "MatePad-FbCmp";
  req.client_platform = ClientPlatform::HarmonyOS;
  CHECK(lan_client.connect(req) == LanClientError::None);

  auto peers = wait_for_accepted_peers(server, 1);
  stop_server.store(true, std::memory_order_release);
  server_thread.join();
  CHECK(peers.size() == 1);
  if (peers.size() != 1) {
    std::error_code ec;
    std::filesystem::remove(host_store_path, ec);
    std::filesystem::remove(client_store_path, ec);
    return;
  }

  auto& host_peer = peers[0];
  CapabilitySet caps;
  caps.encoders = {VideoEncoder::H264};
  caps.pixel_formats = {PixelFormat::Nv12};
  caps.resolutions = {{1920, 1080, 60}};
  HostSessionConfig host_cfg;
  host_cfg.capabilities = caps;
  host_cfg.video_stream_id = 11;
  host_cfg.host_capabilities.host_os = HostOs::Windows;
  host_cfg.host_capabilities.input_capabilities = kInputCapLanUdpFec;
  DeviceSessionConfig dev_cfg;
  dev_cfg.session_nonce = lan_client.session_nonce();
  dev_cfg.capabilities = caps;
  dev_cfg.client_platform = ClientPlatform::HarmonyOS;
  TestDeviceBoundary dev_boundary;
  SurfaceOwner surface;
  (void)surface.attach();
  HostSession host_session(*host_peer.encrypted_io, clock, host_cfg);
  DeviceSession dev_session(*lan_client.byte_io(), clock, dev_cfg,
                            &dev_boundary, &surface);
  (void)dev_session.attach_surface();
  host_session.start();
  dev_session.start();

  bool streaming = false;
  bool sent_idr = false;
  for (int i = 0; i < 300; ++i) {
    host_session.pump();
    (void)host_peer.encrypted_io->flush_tx();
    dev_session.pump();
    (void)lan_client.flush_tx();
    if (!sent_idr && host_session.state() == SessionState::Streaming) {
      std::vector<std::uint8_t> idr = {0x00, 0x00, 0x00, 0x01, 0x65, 0x01};
      CHECK(host_session.send_video_frame(idr, 1000, true) ==
            VideoSendStatus::Sent);
      sent_idr = true;
    }
    if (host_session.state() == SessionState::Streaming &&
        dev_session.state() == SessionState::Streaming) {
      streaming = true;
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  CHECK(streaming);

  // Scenario A: stream 11, ACK received, NO downlink UDP sent.
  constexpr std::uint64_t kT0Ns = 2'000'000'000ULL;
  std::uint64_t sim_now_us = 2'000'000ULL;
  CHECK(lan_client.send_video_config(dev_session, 11, 0));
  bool ack_received = false;
  bool dev_got_s11_ack = false;
  for (int i = 0; i < 150; ++i) {
    dev_session.pump();
    (void)lan_client.flush_tx();
    host_session.pump();
    (void)host_peer.encrypted_io->flush_tx();
    for (const auto& msg : host_session.take_lan_video_config_messages()) {
      const auto ack = host_peer.udp_video->handle_video_config(msg, kT0Ns);
      CHECK(host_session.send_lan_video_config(ack) == SessionCommandStatus::Ok);
      ack_received = true;
    }
    if (!dev_session.take_lan_video_config_messages().empty()) {
      dev_got_s11_ack = true;
    }
    if (ack_received && dev_got_s11_ack) {
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  CHECK(ack_received);
  CHECK(dev_got_s11_ack);

  LanVideoConfigMessage synthetic_ack{};
  synthetic_ack.version = kLanVideoConfigEncodingVersion;
  synthetic_ack.flags = kLanVideoConfigFlagAck;
  synthetic_ack.udp_port = host_peer.udp_video->local_port();
  synthetic_ack.max_shard_payload = 1200;
  synthetic_ack.fec_mode = LanFecMode::Auto;
  synthetic_ack.key_epoch = 0;
  synthetic_ack.video_stream_id = 11;
  lan_client.handle_video_config_ack(synthetic_ack, sim_now_us);

  // Advance 300ms, 600ms, 900ms: client must remain UDP; host times out at 600ms.
  for (int step = 1; step <= 3; ++step) {
    sim_now_us += kLanUdpBindRetryDelayUs;
    (void)lan_client.pump_media(dev_session, sim_now_us, 16'667ULL, 2'000U);
    CHECK(lan_client.stats().udp_active);
    CHECK(!lan_client.stats().fallback_tcp);
  }
  // Scenario A1 (real 127.0.0.1 bind packets arrive, NO downlink UDP sent):
  // Host verifies bind packets so it does NOT hit 600ms timeout; client stays
  // UDP through 900ms, auto-falls back at 1200ms and sends explicit FallbackTcp.
  // Host records firstFb=client_fallback_tcp_flag, hostTimeout=0, clientFlag=1.
  (void)host_peer.udp_video->pump_bind_packets(kT0Ns + kLanUdpBindTimeoutNs);
  CHECK(host_peer.udp_video->is_udp_bound());
  CHECK(host_peer.udp_video->metrics().host_bind_timeout_events == 0U);
  CHECK(host_peer.udp_video->metrics().first_fallback_reason ==
        LanUdpFallbackReason::None);

  // Advance to 1200ms (4th 300ms window): client auto-falls back and sends 0x1B FallbackTcp.
  sim_now_us += kLanUdpBindRetryDelayUs;
  (void)lan_client.pump_media(dev_session, sim_now_us, 16'667ULL, 2'000U);
  CHECK(!lan_client.stats().udp_active);
  CHECK(lan_client.stats().fallback_tcp);
  CHECK(lan_client.stats().transport_label == "LAN TCP (Fallback)");

  bool host_got_client_fb = false;
  for (int i = 0; i < 150; ++i) {
    dev_session.pump();
    (void)lan_client.flush_tx();
    host_session.pump();
    for (const auto& msg : host_session.take_lan_video_config_messages()) {
      if ((msg.flags & kLanVideoConfigFlagFallbackTcp) != 0) {
        (void)host_peer.udp_video->handle_video_config(msg,
                                                       kT0Ns + 1'200'000'000ULL);
        host_got_client_fb = true;
      }
    }
    if (host_got_client_fb) {
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  CHECK(host_got_client_fb);
  const auto m_fb_a1 = host_peer.udp_video->metrics();
  CHECK(m_fb_a1.udp_state == LanUdpState::FallbackClientFlag);
  CHECK(m_fb_a1.first_fallback_reason ==
        LanUdpFallbackReason::ClientFallbackTcpFlag);
  CHECK(m_fb_a1.latest_fallback_reason ==
        LanUdpFallbackReason::ClientFallbackTcpFlag);
  CHECK(m_fb_a1.host_bind_timeout_events == 0U);
  CHECK(m_fb_a1.client_fallback_flag_events == 1U);
  CHECK(m_fb_a1.client_fallback_flag_after_fallback_events == 0U);
  CHECK(m_fb_a1.bind_verified_events >= 1U);
  CHECK(!m_fb_a1.has_first_udp_sent_ns);
  std::cout << "[SIM-BOUNDARY: virtual sim_now_us + real 127.0.0.1 loopback] "
            << "bound-no-udp-1200ms: " << format_lan_udp_diagnostics(m_fb_a1)
            << "\n";

  // Scenario A2 (bind packets blocked/dropped on a fresh sender):
  // Host hits 600ms timeout first, then receives client's 1200ms FallbackTcp
  // notification -> host records firstFb=host_bind_timeout and clientFlagAfterFb=1.
  {
    std::array<std::uint8_t, deskmate::lan::kAeadKeySize> blocked_key{};
    blocked_key.fill(0x3CU);
    LanUdpVideoSender blocked_sender(blocked_key, 0x99887766U);
    CHECK(blocked_sender.start(0, true, "127.0.0.1"));
    LanVideoConfigMessage s13_cfg{};
    s13_cfg.version = kLanVideoConfigEncodingVersion;
    s13_cfg.udp_port = lan_client.stats().local_udp_port;
    s13_cfg.max_shard_payload = 1200;
    s13_cfg.fec_mode = LanFecMode::Auto;
    s13_cfg.key_epoch = 2;
    s13_cfg.video_stream_id = 13;
    const auto s13_ack = blocked_sender.handle_video_config(s13_cfg, kT0Ns);
    CHECK((s13_ack.flags & kLanVideoConfigFlagFallbackTcp) == 0);
    // Point client to a closed ephemeral loopback port so bind bursts never
    // reach blocked_sender's socket.
    std::uint16_t dead_port = 0;
    {
      UdpSocket tmp;
      CHECK(tmp.bind(0, false, "127.0.0.1"));
      dead_port = tmp.local_port();
    }
    auto drop_ack = s13_ack;
    drop_ack.udp_port = dead_port;
    std::uint64_t t_a2_us = 3'000'000ULL;
    lan_client.handle_video_config_ack(drop_ack, t_a2_us);
    for (int step = 1; step <= 3; ++step) {
      t_a2_us += kLanUdpBindRetryDelayUs;
      (void)lan_client.pump_media(dev_session, t_a2_us, 16'667ULL, 2'000U);
      CHECK(lan_client.stats().udp_active);
    }
    (void)blocked_sender.pump_bind_packets(kT0Ns + kLanUdpBindTimeoutNs);
    CHECK(blocked_sender.metrics().first_fallback_reason ==
          LanUdpFallbackReason::HostBindTimeout);
    t_a2_us += kLanUdpBindRetryDelayUs;
    (void)lan_client.pump_media(dev_session, t_a2_us, 16'667ULL, 2'000U);
    CHECK(lan_client.stats().fallback_tcp);
    bool got_a2_fb = false;
    for (int i = 0; i < 150; ++i) {
      dev_session.pump();
      (void)lan_client.flush_tx();
      host_session.pump();
      for (const auto& msg : host_session.take_lan_video_config_messages()) {
        if ((msg.flags & kLanVideoConfigFlagFallbackTcp) != 0 &&
            msg.video_stream_id == 13U) {
          (void)blocked_sender.handle_video_config(msg,
                                                   kT0Ns + 1'200'000'000ULL);
          got_a2_fb = true;
        }
      }
      if (got_a2_fb) {
        break;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    CHECK(got_a2_fb);
    const auto m_fb_a2 = blocked_sender.metrics();
    CHECK(m_fb_a2.udp_state == LanUdpState::FallbackHostBindTimeout);
    CHECK(m_fb_a2.first_fallback_reason ==
          LanUdpFallbackReason::HostBindTimeout);
    CHECK(m_fb_a2.latest_fallback_reason ==
          LanUdpFallbackReason::ClientFallbackTcpFlag);
    CHECK(m_fb_a2.host_bind_timeout_events == 1U);
    CHECK(m_fb_a2.host_bind_timeout_path ==
          LanUdpBindTimeoutPath::PumpBindPackets);
    CHECK(m_fb_a2.client_fallback_flag_events == 1U);
    CHECK(m_fb_a2.client_fallback_flag_after_fallback_events == 1U);
    std::cout << "[SIM-BOUNDARY: virtual sim_now_us + closed-loopback-port] "
              << "blocked-bind-timeout-600ms-then-client-1200ms: "
              << format_lan_udp_diagnostics(m_fb_a2) << "\n";
  }

  // Scenario B (control): new stream 12, ACK received AND downlink UDP frame delivered.
  constexpr std::uint64_t kT1Ns = 5'000'000'000ULL;
  sim_now_us = 5'000'000ULL;
  LanVideoConfigMessage s12_cfg{};
  s12_cfg.version = kLanVideoConfigEncodingVersion;
  s12_cfg.udp_port = lan_client.stats().local_udp_port;
  s12_cfg.max_shard_payload = 1200;
  s12_cfg.fec_mode = LanFecMode::Auto;
  s12_cfg.key_epoch = 1;
  s12_cfg.video_stream_id = 12;
  const auto s12_ack = host_peer.udp_video->handle_video_config(s12_cfg, kT1Ns);
  CHECK((s12_ack.flags & kLanVideoConfigFlagFallbackTcp) == 0);
  lan_client.handle_video_config_ack(s12_ack, sim_now_us);
  bool s12_bound = false;
  for (int i = 0; i < 60 && !s12_bound; ++i) {
    s12_bound = host_peer.udp_video->pump_bind_packets(kT1Ns + 10'000'000ULL);
    if (!s12_bound) {
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
  }
  CHECK(s12_bound);
  std::vector<std::uint8_t> udp_frame(2048U, 0x77U);
  udp_frame[0] = 0;
  udp_frame[1] = 0;
  udp_frame[2] = 0;
  udp_frame[3] = 1;
  udp_frame[4] = 0x65;
  CHECK(host_peer.udp_video->send_video_frame(udp_frame, 50'000ULL, true, false,
                                              kT1Ns + 20'000'000ULL) ==
        LanVideoSendOutcome::UdpSent);

  // Pump client media past 1500ms; receiving real UDP keeps client active on UDP+FEC.
  bool got_udp = false;
  for (int i = 0; i < 60 && !got_udp; ++i) {
    const auto out = lan_client.pump_media(dev_session, sim_now_us + 25'000ULL,
                                           16'667ULL, 2'000U);
    if (!out.udp_frames.empty()) {
      got_udp = true;
    } else {
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
  }
  CHECK(got_udp);
  for (int step = 1; step <= 5; ++step) {
    (void)lan_client.pump_media(
        dev_session, sim_now_us + static_cast<std::uint64_t>(step) * kLanUdpBindRetryDelayUs,
        16'667ULL, 2'000U);
    CHECK(lan_client.stats().udp_active);
    CHECK(!lan_client.stats().fallback_tcp);
  }
  CHECK(lan_client.stats().udp_active);
  CHECK(!lan_client.stats().fallback_tcp);
  const auto m_ok = host_peer.udp_video->metrics();
  CHECK(m_ok.udp_state == LanUdpState::UdpActive);
  CHECK(m_ok.has_first_udp_sent_ns);
  CHECK(m_ok.first_fallback_reason == LanUdpFallbackReason::None);
  CHECK(m_ok.host_bind_timeout_events == 0U);
  std::cout << "[SIM-BOUNDARY: virtual sim_now_us + real 127.0.0.1 loopback] "
            << "udp-received-1500ms: " << format_lan_udp_diagnostics(m_ok)
            << "\n";

  lan_client.disconnect();
  std::error_code ec;
  std::filesystem::remove(host_store_path, ec);
  std::filesystem::remove(client_store_path, ec);
}

void test_udp_drain_first_renegotiation_and_budget_reset() {
  using namespace deskmate::platform;
  using namespace deskmate::protocol;

  const std::string host_store_path = make_temp_store_path("host_reneg");
  const std::string client_store_path = make_temp_store_path("client_reneg");
  SteadyClock clock;
  LanIdentityStore host_store;
  LanIdentityStore client_store;
  CHECK(host_store.load_or_create(host_store_path));
  CHECK(client_store.load_or_create(client_store_path));
  LanPairingSessionManager pairing(clock);
  CHECK(pairing.refresh_pairing());

  LanHostServer server(host_store, pairing, clock);
  LanHostServerConfig srv_cfg;
  srv_cfg.tcp_port = 0;
  srv_cfg.udp_video_port = 0;
  srv_cfg.host_name = "DeskMate-Reneg";
  srv_cfg.host_platform = ClientPlatform::Windows;
  srv_cfg.allow_loopback = true;
  srv_cfg.bind_ip = "127.0.0.1";
  srv_cfg.pbkdf2_iterations = 1000;
  CHECK(server.start(srv_cfg));

  std::atomic<bool> stop_server{false};
  std::thread server_thread([&]() {
    while (!stop_server.load(std::memory_order_acquire)) {
      server.pump();
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
  });

  LanClientSession lan_client(client_store);
  LanConnectRequest req;
  req.host_ip = "127.0.0.1";
  req.tcp_port = server.local_tcp_port();
  req.pin = pairing.current_pin();
  req.allow_loopback = true;
  req.pbkdf2_iterations = 1000;
  req.device_name = "MatePad-Reneg";
  req.client_platform = ClientPlatform::HarmonyOS;
  CHECK(lan_client.connect(req) == LanClientError::None);

  auto peers = wait_for_accepted_peers(server, 1);
  stop_server.store(true, std::memory_order_release);
  server_thread.join();
  CHECK(peers.size() == 1);
  if (peers.size() != 1) {
    std::error_code ec;
    std::filesystem::remove(host_store_path, ec);
    std::filesystem::remove(client_store_path, ec);
    return;
  }

  auto& host_peer = peers[0];
  CapabilitySet caps;
  caps.encoders = {VideoEncoder::H264};
  caps.pixel_formats = {PixelFormat::Nv12};
  caps.resolutions = {{1920, 1080, 60}};
  HostSessionConfig host_cfg;
  host_cfg.capabilities = caps;
  host_cfg.video_stream_id = 20;
  host_cfg.host_capabilities.host_os = HostOs::Windows;
  host_cfg.host_capabilities.input_capabilities = kInputCapLanUdpFec;
  DeviceSessionConfig dev_cfg;
  dev_cfg.session_nonce = lan_client.session_nonce();
  dev_cfg.capabilities = caps;
  dev_cfg.client_platform = ClientPlatform::HarmonyOS;
  TestDeviceBoundary dev_boundary;
  SurfaceOwner surface;
  (void)surface.attach();
  HostSession host_session(*host_peer.encrypted_io, clock, host_cfg);
  DeviceSession dev_session(*lan_client.byte_io(), clock, dev_cfg,
                            &dev_boundary, &surface);
  (void)dev_session.attach_surface();
  host_session.start();
  dev_session.start();

  bool streaming = false;
  bool sent_init_idr = false;
  for (int i = 0; i < 300; ++i) {
    host_session.pump();
    (void)host_peer.encrypted_io->flush_tx();
    dev_session.pump();
    (void)lan_client.flush_tx();
    if (!sent_init_idr && host_session.state() == SessionState::Streaming) {
      std::vector<std::uint8_t> idr = {0x00, 0x00, 0x00, 0x01, 0x65, 0x01};
      CHECK(host_session.send_video_frame(idr, 1000, true) ==
            VideoSendStatus::Sent);
      sent_init_idr = true;
    }
    if (host_session.state() == SessionState::Streaming &&
        dev_session.state() == SessionState::Streaming) {
      streaming = true;
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  CHECK(streaming);
  // Drain the initial handshake IDR from dev_session's queue so subsequent
  // send_tcp_frame() calls only observe genuinely new TCP frames.
  (void)dev_session.take_video_frames();

  auto pump_tcp_pair = [&](int iters = 20) {
    std::vector<LanVideoConfigMessage> host_cfgs;
    for (int i = 0; i < iters; ++i) {
      dev_session.pump();
      (void)lan_client.flush_tx();
      host_session.pump();
      (void)host_peer.encrypted_io->flush_tx();
      for (const auto& msg : host_session.take_lan_video_config_messages()) {
        host_cfgs.push_back(msg);
      }
      if (!host_cfgs.empty() && i >= 2) {
        break;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return host_cfgs;
  };
  auto send_tcp_frame = [&](std::uint64_t ts_us, bool keyframe, std::uint8_t tag) {
    std::vector<std::uint8_t> frame = {
        0x00, 0x00, 0x00, 0x01, static_cast<std::uint8_t>(keyframe ? 0x65 : 0x41), tag};
    CHECK(host_session.send_video_frame(frame, ts_us, keyframe) ==
          VideoSendStatus::Sent);
    for (int i = 0; i < 60; ++i) {
      host_session.pump();
      (void)host_peer.encrypted_io->flush_tx();
      dev_session.pump();
      (void)dev_session.take_video_frames();
      if (const auto& last = dev_session.last_good_frame();
          last.has_value() && last->header.timestamp_us == ts_us) {
        return true;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return false;
  };
  auto make_annex_b = [](std::uint8_t fill) {
    std::vector<std::uint8_t> buf(1024U, fill);
    buf[0] = 0;
    buf[1] = 0;
    buf[2] = 0;
    buf[3] = 1;
    buf[4] = 0x65;
    return buf;
  };

  // --- Scenario 1: Startup encoder-restart silence > 1.2s -> recoverable fallback
  // -> host resumes TCP frames -> same-stream UDP renegotiation restores UDP+FEC.
  std::uint64_t host_ns = 2'000'000'000ULL;
  std::uint64_t sim_us = 2'000'000ULL;
  LanVideoConfigMessage s20_req{};
  s20_req.version = kLanVideoConfigEncodingVersion;
  s20_req.udp_port = lan_client.stats().local_udp_port;
  s20_req.max_shard_payload = 1200;
  s20_req.fec_mode = LanFecMode::Auto;
  s20_req.key_epoch = 0;
  s20_req.video_stream_id = 20;
  const auto s20_ack = host_peer.udp_video->handle_video_config(s20_req, host_ns);
  CHECK((s20_ack.flags & kLanVideoConfigFlagFallbackTcp) == 0);
  lan_client.handle_video_config_ack(s20_ack, sim_us);

  // Let host bind, then simulate > 1.2s encoder restart silence (no UDP sent).
  bool s20_bound = false;
  for (int i = 0; i < 60 && !s20_bound; ++i) {
    s20_bound = host_peer.udp_video->pump_bind_packets(host_ns + 10'000'000ULL);
    if (!s20_bound) {
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
  }
  CHECK(s20_bound);
  for (int step = 1; step <= 4; ++step) {
    sim_us += kLanUdpBindRetryDelayUs;
    (void)lan_client.pump_media(dev_session, sim_us, 16'667ULL, 2'000U);
  }
  const auto st_fb = lan_client.stats();
  CHECK(!st_fb.udp_active);
  CHECK(st_fb.fallback_tcp);
  CHECK(st_fb.udp_fallback_recoverable);
  CHECK(st_fb.transport_label == "LAN TCP (Fallback)");

  // Host receives client's startup FallbackTcp and echoes ACK with FallbackTcp + open udp_port.
  auto fb_msgs = pump_tcp_pair(60);
  CHECK(!fb_msgs.empty());
  bool saw_fb_flag = false;
  for (const auto& msg : fb_msgs) {
    if ((msg.flags & kLanVideoConfigFlagFallbackTcp) != 0) {
      saw_fb_flag = true;
      const auto fb_ack =
          host_peer.udp_video->handle_video_config(msg, host_ns + 1'200'000'000ULL);
      CHECK(host_session.send_lan_video_config(fb_ack) == SessionCommandStatus::Ok);
    }
  }
  CHECK(saw_fb_flag);
  (void)pump_tcp_pair(10);
  (void)lan_client.pump_media(dev_session, sim_us + 10'000ULL, 16'667ULL, 2'000U);
  // Self-fallback ACK echo MUST preserve recoverable status.
  CHECK(lan_client.stats().fallback_tcp);
  CHECK(lan_client.stats().udp_fallback_recoverable);
  CHECK(lan_client.stats().udp_renegotiate_attempts == 0U);

  // Host resumes sending TCP frame on stream 20 after restart空窗.
  CHECK(send_tcp_frame(50'000ULL, true, 0x10));
  // Before cooldown expires, client does not renegotiate yet.
  (void)lan_client.pump_media(dev_session, sim_us + 100'000ULL, 16'667ULL, 2'000U);
  CHECK(lan_client.stats().udp_renegotiate_attempts == 0U);
  // After cooldown expires, client sends same-stream non-fallback LanVideoConfig.
  sim_us += kLanUdpRenegotiateBaseDelayUs;
  (void)lan_client.pump_media(dev_session, sim_us, 16'667ULL, 2'000U);
  CHECK(lan_client.stats().udp_renegotiate_attempts == 1U);
  auto reneg_msgs = pump_tcp_pair(60);
  bool saw_reneg = false;
  for (const auto& msg : reneg_msgs) {
    if (msg.video_stream_id == 20U &&
        (msg.flags & kLanVideoConfigFlagFallbackTcp) == 0) {
      saw_reneg = true;
      const auto ack =
          host_peer.udp_video->handle_video_config(msg, host_ns + 1'800'000'000ULL);
      CHECK((ack.flags & kLanVideoConfigFlagFallbackTcp) == 0);
      CHECK(host_session.send_lan_video_config(ack) == SessionCommandStatus::Ok);
    }
  }
  CHECK(saw_reneg);
  for (int i = 0; i < 60; ++i) {
    host_session.pump();
    (void)host_peer.encrypted_io->flush_tx();
    dev_session.pump();
    (void)lan_client.pump_media(dev_session, sim_us + 10'000ULL, 16'667ULL, 2'000U);
    if (lan_client.stats().udp_active) {
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  CHECK(lan_client.stats().udp_active);
  CHECK(!lan_client.stats().fallback_tcp);
  bool bound_after_reneg = false;
  for (int i = 0; i < 60 && !bound_after_reneg; ++i) {
    bound_after_reneg =
        host_peer.udp_video->pump_bind_packets(host_ns + 1'850'000'000ULL);
    if (!bound_after_reneg) {
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
  }
  CHECK(bound_after_reneg);
  CHECK(host_peer.udp_video->send_video_frame(
            make_annex_b(0x55), 80'000ULL, true, false,
            host_ns + 1'860'000'000ULL) == LanVideoSendOutcome::UdpSent);
  bool recovered_udp = false;
  for (int i = 0; i < 60 && !recovered_udp; ++i) {
    const auto out =
        lan_client.pump_media(dev_session, sim_us + 30'000ULL, 16'667ULL, 2'000U);
    if (!out.udp_frames.empty()) {
      recovered_udp = true;
    } else {
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
  }
  CHECK(recovered_udp);
  CHECK(lan_client.stats().udp_active);
  CHECK(!lan_client.stats().fallback_tcp);
  CHECK(lan_client.stats().transport_label == "LAN UDP+FEC");
  CHECK(lan_client.stats().udp_renegotiate_attempts == 1U);
  CHECK(lan_client.stats().udp_renegotiate_successes == 1U);

  // --- Scenario 2: UDP packet already waiting in socket buffer right at the
  // bind-retry timeout boundary MUST be drained first without false fallback.
  host_ns = 6'000'000'000ULL;
  sim_us = 6'000'000ULL;
  LanVideoConfigMessage s21_req = s20_req;
  s21_req.video_stream_id = 21;
  s21_req.key_epoch = 0;
  const auto s21_ack = host_peer.udp_video->handle_video_config(s21_req, host_ns);
  lan_client.handle_video_config_ack(s21_ack, sim_us);
  bool s21_bound = false;
  for (int i = 0; i < 60 && !s21_bound; ++i) {
    s21_bound = host_peer.udp_video->pump_bind_packets(host_ns + 5'000'000ULL);
    if (!s21_bound) {
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
  }
  CHECK(s21_bound);
  // Advance through first 3 retry windows without any UDP packet arriving.
  for (int step = 1; step <= 3; ++step) {
    sim_us += kLanUdpBindRetryDelayUs;
    (void)lan_client.pump_media(dev_session, sim_us, 16'667ULL, 2'000U);
    CHECK(lan_client.stats().udp_active);
  }
  // Place UDP frame into client socket buffer BEFORE calling pump_media at the 4th window!
  CHECK(host_peer.udp_video->send_video_frame(
            make_annex_b(0x66), 120'000ULL, true, false,
            host_ns + 910'000'000ULL) == LanVideoSendOutcome::UdpSent);
  std::this_thread::sleep_for(std::chrono::milliseconds(10));
  sim_us += kLanUdpBindRetryDelayUs;
  const auto boundary_out =
      lan_client.pump_media(dev_session, sim_us, 16'667ULL, 2'000U);
  CHECK(!boundary_out.udp_frames.empty());
  CHECK(lan_client.stats().udp_active);
  CHECK(!lan_client.stats().fallback_tcp);
  CHECK(lan_client.stats().transport_label == "LAN UDP+FEC");

  // --- Scenario 3: Real UDP unreachable / dropped -> finite renegotiation budget
  // (kLanUdpRenegotiateMaxAttempts == 2), then stable TCP fallback with no oscillation.
  std::uint16_t dead_port = 0;
  {
    UdpSocket tmp;
    CHECK(tmp.bind(0, false, "127.0.0.1"));
    dead_port = tmp.local_port();
  }
  sim_us = 10'000'000ULL;
  LanVideoConfigMessage s22_ack{};
  s22_ack.version = kLanVideoConfigEncodingVersion;
  s22_ack.flags = kLanVideoConfigFlagAck;
  s22_ack.udp_port = dead_port;
  s22_ack.max_shard_payload = 1200;
  s22_ack.fec_mode = LanFecMode::Auto;
  s22_ack.key_epoch = 0;
  s22_ack.video_stream_id = 22;
  // Seed stream 22 on host_session so TCP frames share video_stream_id=22.
  CHECK(lan_client.send_video_config(dev_session, 22, 0));
  (void)pump_tcp_pair(30);
  lan_client.handle_video_config_ack(s22_ack, sim_us);

  // Use a separate HostSession stream_id matching 22? Notice host_session uses
  // video_stream_id=20; reconfigure its active stream via a synthetic TCP frame
  // helper directly using stream_id=20 with a dead UDP port instead so
  // session.last_good_frame()->header.video_stream_id matches cleanly!
  sim_us = 12'000'000ULL;
  LanVideoConfigMessage s20_dead_ack = s22_ack;
  s20_dead_ack.video_stream_id = 20;
  s20_dead_ack.key_epoch = 1;  // fresh epoch on stream 20 -> budget reset
  lan_client.handle_video_config_ack(s20_dead_ack, sim_us);
  CHECK(lan_client.stats().udp_renegotiate_attempts == 0U);
  for (int attempt = 1; attempt <= static_cast<int>(kLanUdpRenegotiateMaxAttempts); ++attempt) {
    // Exhaust bind retries -> recoverable fallback.
    for (int step = 1; step <= 4; ++step) {
      sim_us += kLanUdpBindRetryDelayUs;
      (void)lan_client.pump_media(dev_session, sim_us, 16'667ULL, 2'000U);
    }
    CHECK(lan_client.stats().fallback_tcp);
    CHECK(lan_client.stats().udp_fallback_recoverable);
    // Drain fallback config sent by client so TCP buffer stays clean.
    (void)pump_tcp_pair(20);
    // Host keeps sending TCP frames; after backoff client sends renegotiation.
    CHECK(send_tcp_frame(200'000ULL + static_cast<std::uint64_t>(attempt) * 16'000ULL,
                         true, static_cast<std::uint8_t>(0x20 + attempt)));
    sim_us += (kLanUdpRenegotiateBaseDelayUs << (attempt - 1));
    (void)lan_client.pump_media(dev_session, sim_us, 16'667ULL, 2'000U);
    CHECK(lan_client.stats().udp_renegotiate_attempts ==
          static_cast<std::uint32_t>(attempt));
    auto msgs = pump_tcp_pair(30);
    bool got_reneg = false;
    for (const auto& m : msgs) {
      if ((m.flags & kLanVideoConfigFlagFallbackTcp) == 0 &&
          m.video_stream_id == 20U && m.key_epoch == 1U) {
        got_reneg = true;
      }
    }
    CHECK(got_reneg);
    // Host ACKs with dead port -> UDP still unreachable.
    lan_client.handle_video_config_ack(s20_dead_ack, sim_us);
  }
  // Exhaust final attempt's bind retries -> permanently non-recoverable TCP fallback.
  for (int step = 1; step <= 4; ++step) {
    sim_us += kLanUdpBindRetryDelayUs;
    (void)lan_client.pump_media(dev_session, sim_us, 16'667ULL, 2'000U);
  }
  CHECK(lan_client.stats().fallback_tcp);
  CHECK(!lan_client.stats().udp_fallback_recoverable);
  CHECK(lan_client.stats().udp_renegotiate_attempts == kLanUdpRenegotiateMaxAttempts);
  CHECK(lan_client.stats().udp_renegotiate_successes == 0U);
  // Even with continuous new TCP frames and huge elapsed time, NO more renegotiations.
  CHECK(send_tcp_frame(400'000ULL, true, 0x33));
  sim_us += 10'000'000ULL;
  (void)lan_client.pump_media(dev_session, sim_us, 16'667ULL, 2'000U);
  CHECK(lan_client.stats().udp_renegotiate_attempts == kLanUdpRenegotiateMaxAttempts);
  CHECK(lan_client.stats().fallback_tcp);

  // --- Scenario 4: key_epoch / video_stream_id change resets renegotiation budget.
  LanVideoConfigMessage s20_ep2_ack = s20_dead_ack;
  s20_ep2_ack.key_epoch = 2;
  lan_client.handle_video_config_ack(s20_ep2_ack, sim_us);
  CHECK(lan_client.stats().udp_active);
  CHECK(lan_client.stats().udp_renegotiate_attempts == 0U);
  CHECK(lan_client.stats().udp_renegotiate_successes == 0U);
  for (int step = 1; step <= 4; ++step) {
    sim_us += kLanUdpBindRetryDelayUs;
    (void)lan_client.pump_media(dev_session, sim_us, 16'667ULL, 2'000U);
  }
  CHECK(lan_client.stats().fallback_tcp);
  CHECK(lan_client.stats().udp_fallback_recoverable);

  // --- Scenario 5: Host-forced TCP (FallbackTcp flag OR udp_port == 0) disables
  // automatic renegotiation completely.
  LanVideoConfigMessage host_forced_flag{};
  host_forced_flag.version = kLanVideoConfigEncodingVersion;
  host_forced_flag.flags = kLanVideoConfigFlagAck | kLanVideoConfigFlagFallbackTcp;
  host_forced_flag.udp_port = 40000;
  host_forced_flag.max_shard_payload = 1200;
  host_forced_flag.fec_mode = LanFecMode::Auto;
  host_forced_flag.key_epoch = 3;
  host_forced_flag.video_stream_id = 20;
  lan_client.handle_video_config_ack(host_forced_flag, sim_us);
  CHECK(lan_client.stats().fallback_tcp);
  CHECK(!lan_client.stats().udp_fallback_recoverable);
  CHECK(lan_client.stats().transport_label == "LAN TCP");
  CHECK(send_tcp_frame(500'000ULL, true, 0x44));
  sim_us += 10'000'000ULL;
  (void)lan_client.pump_media(dev_session, sim_us, 16'667ULL, 2'000U);
  CHECK(lan_client.stats().udp_renegotiate_attempts == 0U);

  LanVideoConfigMessage host_forced_zero_port = host_forced_flag;
  host_forced_zero_port.flags = kLanVideoConfigFlagAck;
  host_forced_zero_port.udp_port = 0;
  host_forced_zero_port.key_epoch = 4;
  lan_client.handle_video_config_ack(host_forced_zero_port, sim_us);
  CHECK(lan_client.stats().fallback_tcp);
  CHECK(!lan_client.stats().udp_fallback_recoverable);
  CHECK(lan_client.stats().transport_label == "LAN TCP");
  CHECK(send_tcp_frame(520'000ULL, true, 0x45));
  sim_us += 10'000'000ULL;
  (void)lan_client.pump_media(dev_session, sim_us, 16'667ULL, 2'000U);
  CHECK(lan_client.stats().udp_renegotiate_attempts == 0U);

  lan_client.disconnect();
  std::error_code ec;
  std::filesystem::remove(host_store_path, ec);
  std::filesystem::remove(client_store_path, ec);
}

void test_tailscale_adaptive_params_and_connect_errors() {
  using namespace deskmate::platform;
  using namespace deskmate::lan;

  // RFC 1918 & link-local keep default timeout (3000ms) and shard payload (1260B).
  const auto rfc1918 = resolve_lan_connect_params("192.168.1.10", 3000, kDefaultLanShardPayload);
  CHECK(rfc1918.connect_timeout_ms == 3000);
  CHECK(rfc1918.max_shard_payload == kDefaultLanShardPayload);
  const auto rfc1918_zero = resolve_lan_connect_params("10.0.0.5", 3000, 0);
  CHECK(rfc1918_zero.connect_timeout_ms == 3000);
  CHECK(rfc1918_zero.max_shard_payload == kDefaultLanShardPayload);
  const auto link_local = resolve_lan_connect_params("169.254.12.34", 3000, kDefaultLanShardPayload);
  CHECK(link_local.connect_timeout_ms == 3000);
  CHECK(link_local.max_shard_payload == kDefaultLanShardPayload);

  // Tailscale/CGNAT (100.64.0.0/10) lifts default/non-positive timeout to 6000ms and caps payload to 1120B.
  const auto ts_def = resolve_lan_connect_params("100.88.1.2", 3000, kDefaultLanShardPayload);
  CHECK(ts_def.connect_timeout_ms == kTailscaleConnectTimeoutMs);
  CHECK(ts_def.connect_timeout_ms == 6000);
  CHECK(ts_def.max_shard_payload == kTailscaleLanShardPayload);
  CHECK(ts_def.max_shard_payload == 1120);
  const auto ts_zero = resolve_lan_connect_params("100.88.1.2", 0, 0);
  CHECK(ts_zero.connect_timeout_ms == 6000);
  CHECK(ts_zero.max_shard_payload == 1120);

  // Explicit caller overrides (both shorter and longer) are respected for Tailscale too.
  const auto ts_short = resolve_lan_connect_params("100.88.1.2", 1500, 960);
  CHECK(ts_short.connect_timeout_ms == 1500);
  CHECK(ts_short.max_shard_payload == 960);
  const auto ts_override = resolve_lan_connect_params("100.88.1.2", 9000, 960);
  CHECK(ts_override.connect_timeout_ms == 9000);
  CHECK(ts_override.max_shard_payload == 960);

  // Boundary outside CGNAT keeps defaults.
  const auto non_ts = resolve_lan_connect_params("100.63.255.255", 3000, kDefaultLanShardPayload);
  CHECK(non_ts.connect_timeout_ms == 3000);
  CHECK(non_ts.max_shard_payload == kDefaultLanShardPayload);

  // Error code mapping coverage.
  CHECK(format_tcp_connect_error(0) == "tcp_connect_failed");
#if defined(_WIN32)
  CHECK(format_tcp_connect_error(WSAECONNREFUSED) == "connect_refused");
  CHECK(format_tcp_connect_error(WSAENETUNREACH) == "connect_unreachable");
  CHECK(format_tcp_connect_error(WSAEHOSTUNREACH) == "connect_unreachable");
  CHECK(format_tcp_connect_error(WSAEACCES) == "connect_permission_denied");
  CHECK(format_tcp_connect_error(WSAETIMEDOUT) == "connect_timeout");
#else
  CHECK(format_tcp_connect_error(ECONNREFUSED) == "connect_refused");
  CHECK(format_tcp_connect_error(ENETUNREACH) == "connect_unreachable");
  CHECK(format_tcp_connect_error(EHOSTUNREACH) == "connect_unreachable");
  CHECK(format_tcp_connect_error(EACCES) == "connect_permission_denied");
  CHECK(format_tcp_connect_error(EPERM) == "connect_permission_denied");
#endif
  CHECK(format_tcp_connect_error(999) == "connect_error_999");

  // Real loopback refused port produces connect_refused from both TcpByteIo and LanClientSession.
  // Windows loopback retries SYN for ~2s before raising WSAECONNREFUSED, so allow 3500ms there.
#if defined(_WIN32)
  constexpr int kClosedPortTimeoutMs = 3500;
#else
  constexpr int kClosedPortTimeoutMs = 1000;
#endif
  std::uint16_t closed_port = 0;
  {
    TcpListener probe;
    CHECK(probe.listen(0, "127.0.0.1"));
    closed_port = probe.local_port();
    probe.close();
  }
  CHECK(closed_port > 0);
  {
    TcpByteIo tcp;
    std::string detail;
    const bool ok = TcpByteIo::connect("127.0.0.1", closed_port, tcp, true,
                                       kClosedPortTimeoutMs, nullptr, nullptr, &detail);
    CHECK(!ok);
    CHECK(detail == "connect_refused");
  }
  {
    std::atomic<bool> cancel_now{true};
    TcpByteIo tcp;
    std::string detail;
    const bool ok = TcpByteIo::connect("127.0.0.1", closed_port, tcp, true,
                                       1000, &cancel_now, nullptr, &detail);
    CHECK(!ok);
    CHECK(detail == "cancelled");
  }
  {
    const std::string store_path = make_temp_store_path("connect_err_client");
    std::error_code ec;
    std::filesystem::remove(store_path, ec);
    LanIdentityStore client_store;
    CHECK(client_store.load_or_create(store_path));
    LanClientSession session(client_store);
    LanConnectRequest req;
    req.host_ip = "127.0.0.1";
    req.tcp_port = closed_port;
    req.pin = "123456";
    req.allow_loopback = true;
    req.connect_timeout_ms = kClosedPortTimeoutMs;
    CHECK(session.connect(req) == LanClientError::ConnectFailed);
    CHECK(session.stats().last_error_detail == "connect_refused");
    std::filesystem::remove(store_path, ec);
  }
}

void test_video_config_bounded_ack_retry_and_stale_ack_guard() {
  using namespace deskmate::platform;
  using namespace deskmate::protocol;

  const std::string host_store_path = make_temp_store_path("host_cfg_retry");
  const std::string client_store_path = make_temp_store_path("client_cfg_retry");
  SteadyClock clock;
  LanIdentityStore host_store;
  LanIdentityStore client_store;
  CHECK(host_store.load_or_create(host_store_path));
  CHECK(client_store.load_or_create(client_store_path));
  LanPairingSessionManager pairing(clock);
  CHECK(pairing.refresh_pairing());

  LanHostServer server(host_store, pairing, clock);
  LanHostServerConfig srv_cfg;
  srv_cfg.tcp_port = 0;
  srv_cfg.udp_video_port = 0;
  srv_cfg.host_name = "DeskMate-CfgRetry";
  srv_cfg.host_platform = ClientPlatform::Windows;
  srv_cfg.allow_loopback = true;
  srv_cfg.bind_ip = "127.0.0.1";
  srv_cfg.pbkdf2_iterations = 1000;
  CHECK(server.start(srv_cfg));

  std::atomic<bool> stop_server{false};
  std::thread server_thread([&]() {
    while (!stop_server.load(std::memory_order_acquire)) {
      server.pump();
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
  });

  LanClientSession lan_client(client_store);
  LanConnectRequest req;
  req.host_ip = "127.0.0.1";
  req.tcp_port = server.local_tcp_port();
  req.pin = pairing.current_pin();
  req.allow_loopback = true;
  req.pbkdf2_iterations = 1000;
  req.device_name = "MatePad-CfgRetry";
  req.client_platform = ClientPlatform::HarmonyOS;
  CHECK(lan_client.connect(req) == LanClientError::None);

  auto peers = wait_for_accepted_peers(server, 1);
  stop_server.store(true, std::memory_order_release);
  server_thread.join();
  CHECK(peers.size() == 1);
  if (peers.size() != 1) {
    std::error_code ec;
    std::filesystem::remove(host_store_path, ec);
    std::filesystem::remove(client_store_path, ec);
    return;
  }

  auto& host_peer = peers[0];
  CapabilitySet caps;
  caps.encoders = {VideoEncoder::H264};
  caps.pixel_formats = {PixelFormat::Nv12};
  caps.resolutions = {{1920, 1080, 60}};
  HostSessionConfig host_cfg;
  host_cfg.capabilities = caps;
  host_cfg.video_stream_id = 31;
  host_cfg.host_capabilities.host_os = HostOs::Windows;
  host_cfg.host_capabilities.input_capabilities = kInputCapLanUdpFec;
  DeviceSessionConfig dev_cfg;
  dev_cfg.session_nonce = lan_client.session_nonce();
  dev_cfg.capabilities = caps;
  dev_cfg.client_platform = ClientPlatform::HarmonyOS;
  TestDeviceBoundary dev_boundary;
  SurfaceOwner surface;
  (void)surface.attach();
  HostSession host_session(*host_peer.encrypted_io, clock, host_cfg);
  DeviceSession dev_session(*lan_client.byte_io(), clock, dev_cfg,
                            &dev_boundary, &surface);
  (void)dev_session.attach_surface();
  host_session.start();
  dev_session.start();

  bool streaming = false;
  bool sent_init_idr = false;
  for (int i = 0; i < 300; ++i) {
    host_session.pump();
    (void)host_peer.encrypted_io->flush_tx();
    dev_session.pump();
    (void)lan_client.flush_tx();
    if (!sent_init_idr && host_session.state() == SessionState::Streaming) {
      std::vector<std::uint8_t> idr = {0x00, 0x00, 0x00, 0x01, 0x65, 0x01};
      CHECK(host_session.send_video_frame(idr, 1000, true) ==
            VideoSendStatus::Sent);
      sent_init_idr = true;
    }
    if (host_session.state() == SessionState::Streaming &&
        dev_session.state() == SessionState::Streaming) {
      streaming = true;
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  CHECK(streaming);

  auto pump_to_host = [&]() {
    std::vector<LanVideoConfigMessage> out;
    for (int i = 0; i < 20; ++i) {
      dev_session.pump();
      (void)lan_client.flush_tx();
      host_session.pump();
      (void)host_peer.encrypted_io->flush_tx();
      for (const auto& m : host_session.take_lan_video_config_messages()) {
        out.push_back(m);
      }
      if (!out.empty() && i >= 2) {
        break;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return out;
  };
  auto pump_to_client = [&](std::uint64_t now_us) {
    for (int i = 0; i < 20; ++i) {
      host_session.pump();
      (void)host_peer.encrypted_io->flush_tx();
      dev_session.pump();
      (void)lan_client.pump_media(dev_session, now_us, 16'667ULL, 1'000U);
      if (lan_client.stats().video_config_acked) {
        break;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
  };

  // Scenario 1: First request dropped while host non-Streaming -> retry at
  // +250 ms succeeds and switches client to UDP+FEC.
  std::uint64_t sim_us = 10'000'000ULL;
  std::uint64_t host_ns = 10'000'000'000ULL;
  CHECK(lan_client.ensure_video_config(dev_session, 31, 0, sim_us));
  CHECK(!lan_client.stats().video_config_acked);
  CHECK(lan_client.stats().desired_video_stream_id == 31U);
  const auto dropped_req = pump_to_host();
  CHECK(dropped_req.size() == 1U && dropped_req[0].video_stream_id == 31U);
  // Intentionally drop dropped_req (do not send ACK).

  // Before 250 ms backoff expires, ensure_video_config must not resend.
  CHECK(!lan_client.ensure_video_config(dev_session, 31, 0, sim_us + 200'000ULL));
  // At +250 ms, retry #1 is sent.
  CHECK(lan_client.ensure_video_config(dev_session, 31, 0, sim_us + 250'000ULL));
  CHECK(lan_client.stats().video_config_retries == 1U);
  const auto retry_req = pump_to_host();
  CHECK(retry_req.size() == 1U && retry_req[0].video_stream_id == 31U);

  // Scenario 2: Host generates first ACK (which we drop), records traffic on
  // stream 31, and then handles retry #2 idempotently WITHOUT clearing metrics.
  const auto dropped_ack =
      host_peer.udp_video->handle_video_config(retry_req[0], host_ns);
  CHECK((dropped_ack.flags & kLanVideoConfigFlagAck) != 0);
  // Seed a fallback event on stream 31 to verify idempotent retry preserves metrics.
  std::vector<std::uint8_t> huge_frame(200'000U, 0x5AU);
  (void)host_peer.udp_video->send_video_frame(huge_frame, 10'000ULL, true, false,
                                              host_ns + 1'000'000ULL);
  const auto pre_retry_metrics = host_peer.udp_video->metrics();
  CHECK(pre_retry_metrics.config_received_events == 1U);

  // At +500 ms after retry #1, retry #2 is sent.
  CHECK(!lan_client.ensure_video_config(dev_session, 31, 0, sim_us + 700'000ULL));
  CHECK(lan_client.ensure_video_config(dev_session, 31, 0, sim_us + 750'000ULL));
  CHECK(lan_client.stats().video_config_retries == 2U);
  const auto retry2_req = pump_to_host();
  CHECK(retry2_req.size() == 1U && retry2_req[0].video_stream_id == 31U);
  const auto ack2 =
      host_peer.udp_video->handle_video_config(retry2_req[0], host_ns + 500'000'000ULL);
  const auto post_retry_metrics = host_peer.udp_video->metrics();
  CHECK(post_retry_metrics.config_received_events == 2U);
  CHECK(post_retry_metrics.fallback_attempts == pre_retry_metrics.fallback_attempts);
  CHECK(post_retry_metrics.fallback_no_bind_frames ==
        pre_retry_metrics.fallback_no_bind_frames);
  CHECK(host_session.send_lan_video_config(ack2) == SessionCommandStatus::Ok);
  pump_to_client(sim_us + 760'000ULL);
  CHECK(lan_client.stats().video_config_acked);
  CHECK(lan_client.stats().acked_video_stream_id == 31U);
  CHECK(lan_client.stats().udp_active);
  // Already acked -> no further sends.
  CHECK(!lan_client.ensure_video_config(dev_session, 31, 0, sim_us + 10'000'000ULL));

  // Scenario 3: Fast switch S31 -> S32; stale late S31 ACK must be ignored and
  // must NOT mark S32 acknowledged or overwrite UDP state.
  sim_us += 2'000'000ULL;
  CHECK(lan_client.ensure_video_config(dev_session, 32, 0, sim_us));
  CHECK(lan_client.stats().desired_video_stream_id == 32U);
  CHECK(!lan_client.stats().video_config_acked);
  CHECK(lan_client.stats().acked_video_stream_id == 0U);
  CHECK(lan_client.stats().video_config_retries == 0U);
  const auto s32_req = pump_to_host();
  CHECK(s32_req.size() == 1U && s32_req[0].video_stream_id == 32U);

  // Inject late ACK for S31 (or wrong epoch for S32).
  LanVideoConfigMessage stale_s31_ack = ack2;
  stale_s31_ack.video_stream_id = 31U;
  lan_client.handle_video_config_ack(stale_s31_ack, sim_us + 10'000ULL);
  CHECK(!lan_client.stats().video_config_acked);
  CHECK(lan_client.stats().acked_video_stream_id == 0U);
  LanVideoConfigMessage wrong_epoch_ack = ack2;
  wrong_epoch_ack.video_stream_id = 32U;
  wrong_epoch_ack.key_epoch = 1U;
  lan_client.handle_video_config_ack(wrong_epoch_ack, sim_us + 10'000ULL);
  CHECK(!lan_client.stats().video_config_acked);
  CHECK(lan_client.stats().acked_video_stream_id == 0U);

  // Matching S32 ACK succeeds cleanly.
  const auto s32_ack =
      host_peer.udp_video->handle_video_config(s32_req[0], host_ns + 2'000'000'000ULL);
  CHECK(host_session.send_lan_video_config(s32_ack) == SessionCommandStatus::Ok);
  pump_to_client(sim_us + 20'000ULL);
  CHECK(lan_client.stats().video_config_acked);
  CHECK(lan_client.stats().acked_video_stream_id == 32U);

  // Scenario 4: Retry cap strictly stops at kLanVideoConfigMaxRetries (6 retries,
  // backoff 250ms, 500ms, 1000ms, 1000ms, 1000ms, 1000ms).
  sim_us += 10'000'000ULL;
  CHECK(lan_client.ensure_video_config(dev_session, 33, 0, sim_us));
  CHECK(lan_client.stats().video_config_retries == 0U);
  const std::uint64_t expected_delays[6] = {
      250'000ULL, 500'000ULL, 1'000'000ULL,
      1'000'000ULL, 1'000'000ULL, 1'000'000ULL};
  std::uint64_t t = sim_us;
  for (std::uint8_t r = 1; r <= kLanVideoConfigMaxRetries; ++r) {
    CHECK(!lan_client.ensure_video_config(dev_session, 33, 0,
                                          t + expected_delays[r - 1] - 1ULL));
    t += expected_delays[r - 1];
    CHECK(lan_client.ensure_video_config(dev_session, 33, 0, t));
    CHECK(lan_client.stats().video_config_retries == r);
  }
  // Exhausted: never retries again even far in the future.
  CHECK(!lan_client.ensure_video_config(dev_session, 33, 0, t + 60'000'000ULL));
  CHECK(lan_client.stats().video_config_retries == kLanVideoConfigMaxRetries);

  lan_client.disconnect();
  std::error_code ec;
  std::filesystem::remove(host_store_path, ec);
  std::filesystem::remove(client_store_path, ec);
}

void test_prev_stream_lan_summary_and_session_gate_subreasons() {
  using namespace deskmate::platform;
  using namespace deskmate::protocol;

  std::array<std::uint8_t, deskmate::lan::kAeadKeySize> key{};
  key.fill(0x42U);
  LanUdpVideoSender sender(key, 0x12345678U);
  CHECK(sender.start(0, true, "127.0.0.1"));

  const std::uint64_t t0_ns = 1'000'000'000ULL;
  LanVideoConfigMessage s1_cfg{};
  s1_cfg.version = kLanVideoConfigEncodingVersion;
  s1_cfg.udp_port = 50000;
  s1_cfg.max_shard_payload = 1200;
  s1_cfg.fec_mode = LanFecMode::Auto;
  s1_cfg.key_epoch = 0;
  s1_cfg.video_stream_id = 101;
  (void)sender.handle_video_config(s1_cfg, t0_ns);

  // Record a config ACK send failure and confirm diagnostics expose it.
  sender.record_config_ack_send_failed();
  const auto diag_after_fail = format_lan_udp_diagnostics(sender.metrics());
  CHECK(diag_after_fail.find("cfgAckFail=1") != std::string::npos);

  // Trigger sessionGate with not_streaming using a fresh Idle HostSession.
  struct NullByteIo final : public ByteIo {
    IoResult read(std::span<std::uint8_t>) override {
      return {IoStatus::WouldBlock, 0};
    }
    IoResult write(std::span<const std::uint8_t> src) override {
      return {IoStatus::Ok, src.size()};
    }
  };
  NullByteIo null_io;
  SteadyClock clock;
  HostSessionConfig hcfg;
  hcfg.video_stream_id = 101;
  HostSession idle_session(null_io, clock, hcfg);
  std::vector<std::uint8_t> frame(1024U, 0x65U);
  CHECK(sender.try_send_session_frame(idle_session, frame, 1000, true,
                                      t0_ns + 5'000'000ULL) ==
        LanVideoSendOutcome::FallbackToTcp);
  sender.record_tcp_fallback_queued(true);

  const auto m1 = sender.metrics();
  CHECK(m1.fallback_session_gate_frames == 1U);
  CHECK(m1.fallback_session_not_streaming == 1U);
  CHECK(m1.fallback_session_pending_idr == 0U);
  CHECK(m1.fallback_session_pending_tcp_bytes == 0U);
  CHECK(m1.config_received_events == 1U);
  CHECK(m1.config_ack_send_failed_events == 1U);

  // Exercise pending_tcp_bytes and pending_idr sub-reasons on a real Streaming
  // HostSession backed by in-memory pipes where writes block.
  {
    struct BlockingPipe {
      std::mutex mu;
      std::vector<std::uint8_t> buf;
      std::size_t off{0};
      bool block_write{false};
      IoResult read(std::span<std::uint8_t> dst) {
        std::lock_guard lk(mu);
        if (off >= buf.size()) {
          return {IoStatus::WouldBlock, 0};
        }
        const std::size_t n = std::min(dst.size(), buf.size() - off);
        std::copy_n(buf.begin() + static_cast<std::ptrdiff_t>(off), n,
                    dst.begin());
        off += n;
        return {IoStatus::Ok, n};
      }
      IoResult write(std::span<const std::uint8_t> src) {
        std::lock_guard lk(mu);
        if (block_write) {
          return {IoStatus::WouldBlock, 0};
        }
        buf.insert(buf.end(), src.begin(), src.end());
        return {IoStatus::Ok, src.size()};
      }
    };
    struct PipeIo final : public ByteIo {
      std::shared_ptr<BlockingPipe> rx, tx;
      PipeIo(std::shared_ptr<BlockingPipe> r, std::shared_ptr<BlockingPipe> t)
          : rx(std::move(r)), tx(std::move(t)) {}
      IoResult read(std::span<std::uint8_t> d) override { return rx->read(d); }
      IoResult write(std::span<const std::uint8_t> s) override {
        return tx->write(s);
      }
    };
    auto h2d = std::make_shared<BlockingPipe>();
    auto d2h = std::make_shared<BlockingPipe>();
    PipeIo host_io(d2h, h2d);
    PipeIo dev_io(h2d, d2h);
    CapabilitySet caps;
    caps.encoders = {VideoEncoder::H264};
    caps.pixel_formats = {PixelFormat::Nv12};
    caps.resolutions = {{1920, 1080, 60}};
    HostSessionConfig live_hcfg;
    live_hcfg.capabilities = caps;
    live_hcfg.video_stream_id = 101;
    DeviceSessionConfig live_dcfg;
    live_dcfg.session_nonce = 0x12345678U;
    live_dcfg.capabilities = caps;
    live_dcfg.client_platform = ClientPlatform::HarmonyOS;
    TestDeviceBoundary b;
    SurfaceOwner s;
    (void)s.attach();
    HostSession live_host(host_io, clock, live_hcfg);
    DeviceSession live_dev(dev_io, clock, live_dcfg, &b, &s);
    (void)live_dev.attach_surface();
    live_host.start();
    live_dev.start();
    bool sent_idr = false;
    for (int i = 0; i < 64; ++i) {
      live_host.pump();
      live_dev.pump();
      if (!sent_idr && live_host.state() == SessionState::Streaming) {
        std::vector<std::uint8_t> idr = {0x00, 0x00, 0x00, 0x01, 0x65, 0x01};
        CHECK(live_host.send_video_frame(idr, 1000, true) ==
              VideoSendStatus::Sent);
        sent_idr = true;
      }
      if (live_host.state() == SessionState::Streaming &&
          live_dev.state() == SessionState::Streaming) {
        break;
      }
    }
    CHECK(live_host.state() == SessionState::Streaming);
    // Block host writes and queue a frame so pending_video_bytes() > 0.
    {
      std::lock_guard lk(h2d->mu);
      h2d->block_write = true;
    }
    std::vector<std::uint8_t> pframe(2048U, 0x41U);
    pframe[0] = 0;
    pframe[1] = 0;
    pframe[2] = 0;
    pframe[3] = 1;
    CHECK(live_host.send_video_frame(pframe, 2000, false) ==
          VideoSendStatus::Sent);
    CHECK(live_host.pending_video_bytes() > 0U);
    CHECK(sender.try_send_session_frame(live_host, frame, 3000, false,
                                        t0_ns + 6'000'000ULL) ==
          LanVideoSendOutcome::FallbackToTcp);
    // Request IDR from device so pending_idr_request() is set too.
    CHECK(live_dev.request_idr() == SessionCommandStatus::Ok);
    live_dev.pump();
    live_host.pump();
    CHECK(live_host.pending_idr_request().has_value());
    CHECK(sender.try_send_session_frame(live_host, frame, 4000, false,
                                        t0_ns + 7'000'000ULL) ==
          LanVideoSendOutcome::FallbackToTcp);
  }

  const auto m1_sub = sender.metrics();
  CHECK(m1_sub.fallback_session_gate_frames == 3U);
  CHECK(m1_sub.fallback_session_not_streaming == 1U);
  CHECK(m1_sub.fallback_session_pending_tcp_bytes == 1U);
  CHECK(m1_sub.fallback_session_pending_idr == 1U);

  // Switch stream 101 -> 102: prev_stream must retain stream 101's summary,
  // while stream 102 starts fresh with cfgRx=1 and relative firstCfgMs.
  const std::uint64_t t1_ns = t0_ns + 2'500'000'000ULL;
  LanVideoConfigMessage s2_cfg = s1_cfg;
  s2_cfg.video_stream_id = 102;
  (void)sender.handle_video_config(s2_cfg, t1_ns);

  const auto m2 = sender.metrics();
  CHECK(m2.diag_video_stream_id == 102U);
  CHECK(m2.config_received_events == 1U);
  CHECK(m2.fallback_session_gate_frames == 0U);
  CHECK(m2.fallback_session_not_streaming == 0U);
  CHECK(m2.fallback_session_pending_idr == 0U);
  CHECK(m2.fallback_session_pending_tcp_bytes == 0U);
  CHECK(m2.prev_stream.valid);
  CHECK(m2.prev_stream.stream_id == 101U);
  CHECK(m2.prev_stream.fallback_session_gate == 3U);
  CHECK(m2.prev_stream.fallback_session_pending_tcp_bytes == 1U);
  CHECK(m2.prev_stream.fallback_tcp_queued == 1U);
  CHECK(m2.prev_stream.cfg_rx == 1U);
  CHECK(m2.prev_stream.first_cfg_ms == 0);
  CHECK(m2.prev_stream.bind_ms == -1);
}

void test_multi_block_udp_v2_negotiation_and_legacy_v1_fallback() {
  const std::string host_store_path = make_temp_store_path("mbv2_host");
  const std::string client_store_path = make_temp_store_path("mbv2_client");
  deskmate::protocol::SteadyClock clock;

  deskmate::platform::LanIdentityStore host_store;
  deskmate::platform::LanIdentityStore client_store;
  CHECK(host_store.load_or_create(host_store_path));
  CHECK(client_store.load_or_create(client_store_path));

  deskmate::platform::LanPairingSessionManager pairing(clock);
  CHECK(pairing.refresh_pairing());

  deskmate::platform::LanHostServer server(host_store, pairing, clock);
  deskmate::platform::LanHostServerConfig srv_cfg;
  srv_cfg.tcp_port = 0;
  srv_cfg.udp_video_port = 0;
  srv_cfg.host_name = "DeskMate-MBv2";
  srv_cfg.host_platform = deskmate::protocol::ClientPlatform::MacOS;
  srv_cfg.allow_loopback = true;
  srv_cfg.bind_ip = "127.0.0.1";
  srv_cfg.pbkdf2_iterations = 1000;
  CHECK(server.start(srv_cfg));

  std::atomic<bool> stop_server{false};
  std::thread server_thread([&]() {
    while (!stop_server.load(std::memory_order_acquire)) {
      server.pump();
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
  });

  deskmate::platform::LanClientSession lan_client(client_store);
  deskmate::platform::LanConnectRequest req;
  req.host_ip = "127.0.0.1";
  req.tcp_port = server.local_tcp_port();
  req.pin = pairing.current_pin();
  req.allow_loopback = true;
  req.pbkdf2_iterations = 1000;
  req.device_name = "MBv2Tablet";
  req.client_platform = deskmate::protocol::ClientPlatform::Android;
  req.fec_mode = deskmate::protocol::LanFecMode::High;
  CHECK(lan_client.connect(req) == deskmate::platform::LanClientError::None);

  auto peers = wait_for_accepted_peers(server, 1);
  stop_server.store(true, std::memory_order_release);
  server_thread.join();
  CHECK(peers.size() == 1);
  if (peers.size() != 1 || !lan_client.is_connected()) {
    std::error_code ec;
    std::filesystem::remove(host_store_path, ec);
    std::filesystem::remove(client_store_path, ec);
    return;
  }
  auto& host_peer = peers[0];

  deskmate::protocol::CapabilitySet caps;
  caps.encoders = {deskmate::protocol::VideoEncoder::H264};
  caps.pixel_formats = {deskmate::protocol::PixelFormat::Nv12};
  caps.resolutions = {{1920, 1080, 60}};

  deskmate::protocol::HostSessionConfig host_cfg;
  host_cfg.capabilities = caps;
  host_cfg.video_stream_id = 7;
  host_cfg.host_capabilities.host_os = deskmate::protocol::HostOs::MacOS;
  host_cfg.host_capabilities.input_capabilities =
      deskmate::protocol::kInputCapLanUdpFec;

  deskmate::protocol::DeviceSessionConfig dev_cfg;
  dev_cfg.session_nonce = lan_client.session_nonce();
  dev_cfg.capabilities = caps;
  dev_cfg.client_platform = deskmate::protocol::ClientPlatform::Android;

  TestDeviceBoundary boundary;
  deskmate::protocol::SurfaceOwner surface;
  (void)surface.attach();

  deskmate::protocol::HostSession host_session(*host_peer.encrypted_io, clock,
                                               host_cfg);
  deskmate::protocol::DeviceSession dev_session(*lan_client.byte_io(), clock,
                                                dev_cfg, &boundary, &surface);
  (void)dev_session.attach_surface();
  host_session.start();
  dev_session.start();

  bool streaming = false;
  bool sent_initial_idr = false;
  for (int i = 0; i < 300; ++i) {
    host_session.pump();
    (void)host_peer.encrypted_io->flush_tx();
    dev_session.pump();
    (void)lan_client.flush_tx();
    if (!sent_initial_idr &&
        host_session.state() == deskmate::protocol::SessionState::Streaming) {
      std::vector<std::uint8_t> idr = {0x00, 0x00, 0x00, 0x01, 0x65, 0x10, 0x20};
      CHECK(host_session.send_video_frame(idr, 1000, true) ==
            deskmate::protocol::VideoSendStatus::Sent);
      sent_initial_idr = true;
    }
    if (host_session.state() == deskmate::protocol::SessionState::Streaming &&
        dev_session.state() == deskmate::protocol::SessionState::Streaming) {
      streaming = true;
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  CHECK(streaming);

  // 1) Verify LanClientSession negotiates kLanVideoConfigFlagMultiBlockUdp
  //    and the host echoes it in the ACK.
  CHECK(lan_client.send_video_config(dev_session, 7, 0));

  bool saw_v2_req = false;
  bool saw_v2_ack = false;
  bool udp_bound = false;
  std::uint64_t sim_now_us = 200'000ULL;
  for (int i = 0; i < 150; ++i) {
    sim_now_us += 2'000ULL;
    host_session.pump();
    (void)host_peer.encrypted_io->flush_tx();
    dev_session.pump();
    (void)lan_client.flush_tx();

    for (const auto& msg : host_session.take_lan_video_config_messages()) {
      saw_v2_req =
          (msg.flags & deskmate::protocol::kLanVideoConfigFlagMultiBlockUdp) != 0;
      const auto ack =
          host_peer.udp_video->handle_video_config(msg, clock.now_ns());
      saw_v2_ack =
          (ack.flags & deskmate::protocol::kLanVideoConfigFlagMultiBlockUdp) != 0;
      CHECK(host_session.send_lan_video_config(ack) ==
            deskmate::protocol::SessionCommandStatus::Ok);
    }

    (void)lan_client.pump_media(dev_session, sim_now_us, 16'667ULL, 2'000U);
    (void)host_peer.udp_video->pump_bind_packets(clock.now_ns());
    if (host_peer.udp_video->is_udp_bound() && lan_client.stats().udp_active) {
      udp_bound = true;
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  CHECK(saw_v2_req);
  CHECK(saw_v2_ack);
  CHECK(udp_bound);
  CHECK(lan_client.udp_native_handle() !=
        deskmate::platform::kInvalidNativeSocket);

  // 2) Send a 600 KiB IDR keyframe over pure UDP v2 (zero TCP fallback!)
  //    and assert bit-for-bit reassembly on LanClientSession::pump_media().
  std::vector<std::uint8_t> idr_600k(600U * 1024U);
  idr_600k[0] = 0x00;
  idr_600k[1] = 0x00;
  idr_600k[2] = 0x00;
  idr_600k[3] = 0x01;
  idr_600k[4] = 0x65;
  for (std::size_t i = 5; i < idr_600k.size(); ++i) {
    idr_600k[i] = static_cast<std::uint8_t>((i * 29U + 13U) & 0xFFU);
  }
  CHECK(host_peer.udp_video->try_send_session_frame(
            host_session, idr_600k, 50'000ULL, true, clock.now_ns()) ==
        deskmate::platform::LanVideoSendOutcome::UdpSent);

  const auto m_v2 = host_peer.udp_video->metrics();
  CHECK(m_v2.udp_frames_sent == 1U);
  CHECK(m_v2.fallback_frame_too_large_frames == 0U);
  CHECK(m_v2.fallback_attempts == 0U);
  CHECK(m_v2.udp_data_bytes_sent > idr_600k.size());
  CHECK(m_v2.udp_fec_bytes_sent > 0U);
  CHECK(m_v2.udp_bytes_sent ==
        m_v2.udp_data_bytes_sent + m_v2.udp_fec_bytes_sent);

  bool got_600k = false;
  for (int i = 0; i < 200 && !got_600k; ++i) {
    sim_now_us += 1'000ULL;
    const auto out =
        lan_client.pump_media(dev_session, sim_now_us, 16'667ULL, 1'500U);
    for (const auto& rf : out.udp_frames) {
      if (rf.payload.size() == idr_600k.size()) {
        CHECK(rf.is_keyframe);
        CHECK(rf.payload == idr_600k);
        got_600k = true;
        break;
      }
    }
    if (!got_600k) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  }
  CHECK(got_600k);

  // Verify client-side data/FEC byte split matches interleaved parity flags.
  const auto cs = lan_client.stats();
  CHECK(cs.udp_data_bytes_received > 0U);
  CHECK(cs.udp_fec_bytes_received > 0U);
  CHECK(cs.udp_bytes_received ==
        cs.udp_data_bytes_received + cs.udp_fec_bytes_received);

  // 3) Verify legacy v1 client (no kLanVideoConfigFlagMultiBlockUdp) still
  //    negotiates v1 and falls back >276 KiB frames to TCP.
  deskmate::protocol::LanVideoConfigMessage legacy_req;
  legacy_req.version = deskmate::protocol::kLanVideoConfigEncodingVersion;
  legacy_req.flags = 0;
  legacy_req.udp_port = cs.local_udp_port;
  legacy_req.max_shard_payload =
      static_cast<std::uint16_t>(deskmate::lan::kDefaultLanShardPayload);
  legacy_req.fec_mode = deskmate::protocol::LanFecMode::Auto;
  legacy_req.key_epoch = 0;
  legacy_req.video_stream_id = 7;
  const auto legacy_ack =
      host_peer.udp_video->handle_video_config(legacy_req, clock.now_ns());
  CHECK((legacy_ack.flags &
         deskmate::protocol::kLanVideoConfigFlagMultiBlockUdp) == 0);

  std::vector<std::uint8_t> over_v1(280U * 1024U, 0x77U);
  over_v1[0] = 0x00;
  over_v1[1] = 0x00;
  over_v1[2] = 0x00;
  over_v1[3] = 0x01;
  over_v1[4] = 0x65;
  CHECK(host_peer.udp_video->send_video_frame(over_v1, 70'000ULL, true, false,
                                              clock.now_ns()) ==
        deskmate::platform::LanVideoSendOutcome::FallbackToTcp);
  CHECK(host_peer.udp_video->metrics().fallback_frame_too_large_frames == 1U);

  // Disconnect clears native handles so poll() never sees a closed fd.
  lan_client.disconnect();
  CHECK(lan_client.udp_native_handle() ==
        deskmate::platform::kInvalidNativeSocket);
  CHECK(lan_client.tcp_native_handle() ==
        deskmate::platform::kInvalidNativeSocket);

  std::error_code ec;
  std::filesystem::remove(host_store_path, ec);
  std::filesystem::remove(client_store_path, ec);
}

void test_dedicated_udp_rx_thread_burst_order_recovery_and_shutdown() {
  const std::string host_store_path = make_temp_store_path("udprx_host");
  const std::string client_store_path = make_temp_store_path("udprx_client");
  deskmate::protocol::SteadyClock clock;

  deskmate::platform::LanIdentityStore host_store;
  deskmate::platform::LanIdentityStore client_store;
  CHECK(host_store.load_or_create(host_store_path));
  CHECK(client_store.load_or_create(client_store_path));

  deskmate::platform::LanPairingSessionManager pairing(clock);
  CHECK(pairing.refresh_pairing());

  deskmate::platform::LanHostServer server(host_store, pairing, clock);
  deskmate::platform::LanHostServerConfig srv_cfg;
  srv_cfg.tcp_port = 0;
  srv_cfg.udp_video_port = 0;
  srv_cfg.host_name = "DeskMate-UdpRx";
  srv_cfg.host_platform = deskmate::protocol::ClientPlatform::MacOS;
  srv_cfg.allow_loopback = true;
  srv_cfg.bind_ip = "127.0.0.1";
  srv_cfg.pbkdf2_iterations = 1000;
  CHECK(server.start(srv_cfg));

  std::atomic<bool> stop_server{false};
  std::thread server_thread([&]() {
    while (!stop_server.load(std::memory_order_acquire)) {
      server.pump();
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
  });

  deskmate::platform::LanClientSession lan_client(client_store);
  deskmate::platform::LanConnectRequest req;
  req.host_ip = "127.0.0.1";
  req.tcp_port = server.local_tcp_port();
  req.pin = pairing.current_pin();
  req.allow_loopback = true;
  req.pbkdf2_iterations = 1000;
  req.device_name = "UdpRxTablet";
  req.client_platform = deskmate::protocol::ClientPlatform::HarmonyOS;
  req.fec_mode = deskmate::protocol::LanFecMode::High;
  CHECK(lan_client.connect(req) == deskmate::platform::LanClientError::None);

  auto peers = wait_for_accepted_peers(server, 1);
  stop_server.store(true, std::memory_order_release);
  server_thread.join();
  CHECK(peers.size() == 1);
  if (peers.size() != 1 || !lan_client.is_connected()) {
    std::error_code ec;
    std::filesystem::remove(host_store_path, ec);
    std::filesystem::remove(client_store_path, ec);
    return;
  }
  auto& host_peer = peers[0];

  deskmate::protocol::CapabilitySet caps;
  caps.encoders = {deskmate::protocol::VideoEncoder::H264};
  caps.pixel_formats = {deskmate::protocol::PixelFormat::Nv12};
  caps.resolutions = {{1920, 1080, 60}};

  deskmate::protocol::HostSessionConfig host_cfg;
  host_cfg.capabilities = caps;
  host_cfg.video_stream_id = 9;
  host_cfg.host_capabilities.host_os = deskmate::protocol::HostOs::MacOS;
  host_cfg.host_capabilities.input_capabilities =
      deskmate::protocol::kInputCapLanUdpFec;

  deskmate::protocol::DeviceSessionConfig dev_cfg;
  dev_cfg.session_nonce = lan_client.session_nonce();
  dev_cfg.capabilities = caps;
  dev_cfg.client_platform = deskmate::protocol::ClientPlatform::HarmonyOS;

  TestDeviceBoundary boundary;
  deskmate::protocol::SurfaceOwner surface;
  (void)surface.attach();

  deskmate::protocol::HostSession host_session(*host_peer.encrypted_io, clock,
                                               host_cfg);
  deskmate::protocol::DeviceSession dev_session(*lan_client.byte_io(), clock,
                                                dev_cfg, &boundary, &surface);
  (void)dev_session.attach_surface();
  host_session.start();
  dev_session.start();

  std::mutex rx_mu;
  std::vector<std::uint64_t> rx_pts;
  std::vector<bool> rx_kf;
  std::vector<std::size_t> rx_sizes;
  std::atomic<std::uint64_t> wake_count{0};

  lan_client.start_udp_rx_thread(
      [&](deskmate::lan::LanReassembledFrame frame) {
        std::lock_guard<std::mutex> lock(rx_mu);
        rx_pts.push_back(frame.timestamp_us);
        rx_kf.push_back(frame.is_keyframe);
        rx_sizes.push_back(frame.payload.size());
      },
      [&]() { wake_count.fetch_add(1, std::memory_order_release); });
  CHECK(lan_client.udp_rx_thread_running());

  bool streaming = false;
  bool sent_initial_idr = false;
  for (int i = 0; i < 300; ++i) {
    host_session.pump();
    (void)host_peer.encrypted_io->flush_tx();
    dev_session.pump();
    (void)lan_client.flush_tx();
    if (!sent_initial_idr &&
        host_session.state() == deskmate::protocol::SessionState::Streaming) {
      std::vector<std::uint8_t> idr = {0x00, 0x00, 0x00, 0x01, 0x65, 0x10, 0x20};
      CHECK(host_session.send_video_frame(idr, 1000, true) ==
            deskmate::protocol::VideoSendStatus::Sent);
      sent_initial_idr = true;
    }
    if (host_session.state() == deskmate::protocol::SessionState::Streaming &&
        dev_session.state() == deskmate::protocol::SessionState::Streaming) {
      streaming = true;
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  CHECK(streaming);

  CHECK(lan_client.send_video_config(dev_session, 9, 0));
  bool udp_bound = false;
  for (int i = 0; i < 150; ++i) {
    host_session.pump();
    (void)host_peer.encrypted_io->flush_tx();
    dev_session.pump();
    (void)lan_client.flush_tx();
    for (const auto& msg : host_session.take_lan_video_config_messages()) {
      const auto ack =
          host_peer.udp_video->handle_video_config(msg, clock.now_ns());
      CHECK(host_session.send_lan_video_config(ack) ==
            deskmate::protocol::SessionCommandStatus::Ok);
    }
    (void)lan_client.pump_media(dev_session,
                                clock.now_ns() / 1000ULL, 8'333ULL, 1'500U);
    (void)host_peer.udp_video->pump_bind_packets(clock.now_ns());
    if (host_peer.udp_video->is_udp_bound() && lan_client.stats().udp_active) {
      udp_bound = true;
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  CHECK(udp_bound);

  // 1) Steady-state burst delivery: send 6 frames back-to-back WITHOUT calling
  //    pump_media(). The dedicated RX thread must invoke on_frame directly in
  //    strict sequence order.
  std::vector<std::uint8_t> burst_kf(24U * 1024U, 0xA5U);
  burst_kf[0] = 0x00;
  burst_kf[1] = 0x00;
  burst_kf[2] = 0x00;
  burst_kf[3] = 0x01;
  burst_kf[4] = 0x65;
  CHECK(host_peer.udp_video->try_send_session_frame(
            host_session, burst_kf, 10'000ULL, true, clock.now_ns()) ==
        deskmate::platform::LanVideoSendOutcome::UdpSent);

  for (int i = 1; i <= 5; ++i) {
    std::vector<std::uint8_t> pframe(8U * 1024U,
                                     static_cast<std::uint8_t>(0x30U + i));
    pframe[0] = 0x00;
    pframe[1] = 0x00;
    pframe[2] = 0x00;
    pframe[3] = 0x01;
    pframe[4] = 0x41;
    const std::uint64_t pts = 10'000ULL + static_cast<std::uint64_t>(i) * 8'333ULL;
    CHECK(host_peer.udp_video->try_send_session_frame(
              host_session, pframe, pts, false, clock.now_ns()) ==
          deskmate::platform::LanVideoSendOutcome::UdpSent);
  }

  for (int i = 0; i < 200; ++i) {
    {
      std::lock_guard<std::mutex> lock(rx_mu);
      if (rx_pts.size() >= 6U) {
        break;
      }
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  {
    std::lock_guard<std::mutex> lock(rx_mu);
    CHECK(rx_pts.size() == 6U);
    if (rx_pts.size() == 6U) {
      CHECK(rx_kf[0]);
      CHECK(rx_sizes[0] == burst_kf.size());
      CHECK(rx_pts[0] == 10'000ULL);
      for (int i = 1; i <= 5; ++i) {
        CHECK(!rx_kf[i]);
        CHECK(rx_sizes[i] == 8U * 1024U);
        CHECK(rx_pts[i] ==
              10'000ULL + static_cast<std::uint64_t>(i) * 8'333ULL);
      }
    }
  }

  // 2) Recovery gating handoff: when DeviceSession is recovery_gated(), the
  //    RX thread queues frames and wakes pump_media() so the control thread
  //    drops gated P-frames and acknowledges the recovery IDR cleanly before
  //    returning to zero-hop direct delivery.
  CHECK(dev_session.request_idr() ==
        deskmate::protocol::SessionCommandStatus::Ok);
  CHECK(dev_session.recovery_gated());
  (void)lan_client.pump_media(dev_session, clock.now_ns() / 1000ULL,
                              8'333ULL, 1'500U);
  const std::uint64_t wakes_before_gated =
      wake_count.load(std::memory_order_acquire);

  std::vector<std::uint8_t> gated_p(4U * 1024U, 0x22U);
  gated_p[0] = 0x00;
  gated_p[1] = 0x00;
  gated_p[2] = 0x00;
  gated_p[3] = 0x01;
  gated_p[4] = 0x41;
  CHECK(host_peer.udp_video->send_video_frame(
            gated_p, 80'000ULL, false, /*is_recovery_idr=*/false,
            clock.now_ns()) ==
        deskmate::platform::LanVideoSendOutcome::UdpSent);

  std::vector<std::uint8_t> rec_idr(16U * 1024U, 0x55U);
  rec_idr[0] = 0x00;
  rec_idr[1] = 0x00;
  rec_idr[2] = 0x00;
  rec_idr[3] = 0x01;
  rec_idr[4] = 0x65;
  CHECK(host_peer.udp_video->send_video_frame(
            rec_idr, 90'000ULL, true, /*is_recovery_idr=*/true,
            clock.now_ns()) ==
        deskmate::platform::LanVideoSendOutcome::UdpSent);

  bool recovery_acked = false;
  for (int i = 0; i < 200; ++i) {
    (void)lan_client.pump_media(dev_session, clock.now_ns() / 1000ULL,
                                8'333ULL, 1'500U);
    if (!dev_session.recovery_gated()) {
      recovery_acked = true;
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  CHECK(recovery_acked);
  CHECK(wake_count.load(std::memory_order_acquire) > wakes_before_gated);

  // Confirm gated P-frame (80'000) was dropped and recovery IDR (90'000) arrived.
  {
    std::lock_guard<std::mutex> lock(rx_mu);
    bool saw_gated_p = false;
    bool saw_rec_idr = false;
    for (std::size_t i = 0; i < rx_pts.size(); ++i) {
      if (rx_pts[i] == 80'000ULL) saw_gated_p = true;
      if (rx_pts[i] == 90'000ULL && rx_kf[i]) saw_rec_idr = true;
    }
    CHECK(!saw_gated_p);
    CHECK(saw_rec_idr);
  }

  // 3) Post-recovery frame flows straight back through the zero-hop RX thread
  //    without calling pump_media().
  std::vector<std::uint8_t> post_p(4U * 1024U, 0x66U);
  post_p[0] = 0x00;
  post_p[1] = 0x00;
  post_p[2] = 0x00;
  post_p[3] = 0x01;
  post_p[4] = 0x41;
  CHECK(host_peer.udp_video->send_video_frame(
            post_p, 100'000ULL, false, false, clock.now_ns()) ==
        deskmate::platform::LanVideoSendOutcome::UdpSent);

  bool got_post_p = false;
  for (int i = 0; i < 200 && !got_post_p; ++i) {
    {
      std::lock_guard<std::mutex> lock(rx_mu);
      for (std::uint64_t pts : rx_pts) {
        if (pts == 100'000ULL) {
          got_post_p = true;
          break;
        }
      }
    }
    if (!got_post_p) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  }
  CHECK(got_post_p);

  const auto st = lan_client.stats();
  CHECK(st.udp_frames_completed >= 8U);
  CHECK(st.udp_datagrams_accepted > 0U);
  CHECK(st.udp_bytes_received > 0U);

  lan_client.stop_udp_rx_thread();
  CHECK(!lan_client.udp_rx_thread_running());
  lan_client.disconnect();
  CHECK(!lan_client.udp_rx_thread_running());
  CHECK(lan_client.udp_native_handle() ==
        deskmate::platform::kInvalidNativeSocket);

  std::error_code ec;
  std::filesystem::remove(host_store_path, ec);
  std::filesystem::remove(client_store_path, ec);
}

void test_client_ignores_unauthenticated_garbage_udp_packets() {
  using namespace deskmate::platform;
  using namespace deskmate::protocol;

  const std::string host_store_path = make_temp_store_path("garbage_host");
  const std::string client_store_path = make_temp_store_path("garbage_client");
  LanIdentityStore host_store;
  LanIdentityStore client_store;
  CHECK(host_store.load_or_create(host_store_path));
  CHECK(client_store.load_or_create(client_store_path));

  ManualClock clock;
  LanPairingSessionManager pairing(clock);
  CHECK(pairing.refresh_pairing());
  LanHostServer server(host_store, pairing, clock);
  LanHostServerConfig srv_cfg;
  srv_cfg.tcp_port = 0;
  srv_cfg.udp_video_port = 0;
  srv_cfg.allow_loopback = true;
  srv_cfg.bind_ip = "127.0.0.1";
  srv_cfg.host_name = "GarbageHost";
  srv_cfg.pbkdf2_iterations = 1000;
  CHECK(server.start(srv_cfg));

  LanClientSession lan_client(client_store);
  LanConnectRequest req;
  req.host_ip = "127.0.0.1";
  req.tcp_port = server.local_tcp_port();
  req.pin = pairing.current_pin();
  req.allow_loopback = true;
  req.pbkdf2_iterations = 1000;
  req.device_name = "GarbageClient";

  std::atomic<bool> stop_pump{false};
  std::thread pump_thread([&]() {
    while (!stop_pump.load(std::memory_order_acquire)) {
      server.pump();
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  });
  const auto conn_err = lan_client.connect(req);
  stop_pump.store(true, std::memory_order_release);
  pump_thread.join();
  CHECK(conn_err == LanClientError::None);

  auto accepted = wait_for_accepted_peers(server, 1);
  CHECK(accepted.size() == 1U);
  auto host_peer = std::move(accepted[0]);

  HostSessionConfig host_cfg;
  host_cfg.protocol_revision = kProtocolRevision;
  host_cfg.initial_config_id = 1;
  host_cfg.video_stream_id = 1;
  host_cfg.capabilities.encoders = {VideoEncoder::H264};
  host_cfg.capabilities.pixel_formats = {PixelFormat::Nv12};
  host_cfg.capabilities.resolutions = {{1280, 720, 60}};
  HostSession host_session(*host_peer.encrypted_io, clock, host_cfg, nullptr);

  DeviceSessionConfig dev_cfg;
  dev_cfg.protocol_revision = kProtocolRevision;
  dev_cfg.session_nonce = lan_client.session_nonce();
  dev_cfg.capabilities = host_cfg.capabilities;
  TestDeviceBoundary boundary;
  SurfaceOwner surface;
  (void)surface.attach();
  DeviceSession dev_session(*lan_client.byte_io(), clock, dev_cfg, &boundary,
                            &surface);
  (void)dev_session.attach_surface();

  host_session.start();
  dev_session.start();
  bool streaming = false;
  bool sent_initial_idr = false;
  for (int i = 0; i < 150; ++i) {
    host_session.pump();
    (void)host_peer.encrypted_io->flush_tx();
    dev_session.pump();
    (void)lan_client.flush_tx();
    if (!sent_initial_idr &&
        host_session.state() == SessionState::Streaming) {
      std::vector<std::uint8_t> idr = {0x00, 0x00, 0x00, 0x01, 0x65, 0x11, 0x22};
      CHECK(host_session.send_video_frame(idr, 1000, true) ==
            VideoSendStatus::Sent);
      sent_initial_idr = true;
    }
    if (host_session.state() == SessionState::Streaming &&
        dev_session.state() == SessionState::Streaming) {
      streaming = true;
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  CHECK(streaming);

  // Negotiate UDP video config so client opens its UDP socket.
  CHECK(lan_client.send_video_config(dev_session, 1, 0));
  std::uint64_t sim_now_us = 100'000ULL;
  for (int i = 0; i < 150; ++i) {
    sim_now_us += 2'000ULL;
    host_session.pump();
    (void)host_peer.encrypted_io->flush_tx();
    dev_session.pump();
    (void)lan_client.flush_tx();
    for (const auto& msg : host_session.take_lan_video_config_messages()) {
      const auto ack =
          host_peer.udp_video->handle_video_config(msg, clock.now_ns());
      CHECK(host_session.send_lan_video_config(ack) ==
            SessionCommandStatus::Ok);
    }
    (void)lan_client.pump_media(dev_session, sim_now_us, 16'667ULL, 2'000U);
    if (lan_client.stats().udp_active) {
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  CHECK(lan_client.stats().udp_active);
  const std::uint16_t client_udp_port = lan_client.stats().local_udp_port;
  CHECK(client_udp_port != 0);

  // Send unauthenticated garbage UDP packets from host_ip (127.0.0.1).
  UdpSocket attacker;
  CHECK(attacker.bind(0, false, "127.0.0.1"));
  std::vector<std::uint8_t> garbage(512, 0xEEU);
  for (int i = 0; i < 8; ++i) {
    CHECK(attacker.send_to(garbage, "127.0.0.1", client_udp_port, true).status ==
          IoStatus::Ok);
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(5));

  // Pump past bind-retry & fallback timeout windows: because garbage packets
  // were NOT AEAD-authenticated, received_any_udp_ must stay false and
  // udp_bytes_received / rx_bitrate_kbps must stay 0, so client still falls back
  // to TCP after kLanUdpBindTimeoutNs / retry exhaustion!
  sim_now_us += kLanUdpBindRetryDelayUs;
  (void)lan_client.pump_media(dev_session, sim_now_us, 16'667ULL, 2'000U);
  CHECK(lan_client.stats().udp_datagrams_accepted == 0U);
  CHECK(lan_client.stats().udp_bytes_received == 0U);
  CHECK(lan_client.stats().rx_bitrate_kbps == 0U);

  for (int step = 0; step < 6 && !lan_client.stats().fallback_tcp; ++step) {
    sim_now_us += 500'000ULL;
    (void)lan_client.pump_media(dev_session, sim_now_us, 16'667ULL, 2'000U);
  }
  CHECK(lan_client.stats().fallback_tcp);
  CHECK(lan_client.stats().udp_datagrams_accepted == 0U);
  CHECK(lan_client.stats().udp_bytes_received == 0U);

  lan_client.disconnect();
  std::error_code ec;
  std::filesystem::remove(host_store_path, ec);
  std::filesystem::remove(client_store_path, ec);
}

void test_udp_audio_negotiation_delivery_and_legacy_fallback() {
  using namespace deskmate::protocol;
  using namespace deskmate::platform;
  using namespace deskmate::lan;

  const std::string host_store_path = make_temp_store_path("udp_audio_host");
  const std::string client_store_path = make_temp_store_path("udp_audio_client");
  SteadyClock clock;

  LanIdentityStore host_store;
  LanIdentityStore client_store;
  CHECK(host_store.load_or_create(host_store_path));
  CHECK(client_store.load_or_create(client_store_path));

  LanPairingSessionManager pairing(clock);
  CHECK(pairing.refresh_pairing());

  LanHostServer server(host_store, pairing, clock);
  LanHostServerConfig srv_cfg;
  srv_cfg.tcp_port = 0;
  srv_cfg.udp_video_port = 0;
  srv_cfg.host_name = "DeskMate-Audio-E2E";
  srv_cfg.host_platform = ClientPlatform::MacOS;
  srv_cfg.allow_loopback = true;
  srv_cfg.bind_ip = "127.0.0.1";
  srv_cfg.pbkdf2_iterations = 1000;
  CHECK(server.start(srv_cfg));

  std::atomic<bool> stop_server{false};
  std::thread server_thread([&]() {
    while (!stop_server.load(std::memory_order_acquire)) {
      server.pump();
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
  });

  LanClientSession lan_client(client_store);
  LanConnectRequest req;
  req.host_ip = "127.0.0.1";
  req.tcp_port = server.local_tcp_port();
  req.pin = pairing.current_pin();
  req.allow_loopback = true;
  req.pbkdf2_iterations = 1000;
  req.device_name = "AudioTablet";
  req.client_platform = ClientPlatform::Android;
  CHECK(lan_client.connect(req) == LanClientError::None);

  auto peers = wait_for_accepted_peers(server, 1);
  stop_server.store(true, std::memory_order_release);
  server_thread.join();
  CHECK(peers.size() == 1);
  if (peers.size() != 1 || !lan_client.is_connected()) {
    std::error_code ec;
    std::filesystem::remove(host_store_path, ec);
    std::filesystem::remove(client_store_path, ec);
    return;
  }
  auto& host_peer = peers[0];

  auto make_audio = [](std::uint8_t tag) {
    AudioFrame f;
    f.codec = AudioCodec::PcmS16Le;
    f.channels = 2;
    f.sample_rate_hz = 48000;
    f.data.resize(960);
    for (std::size_t i = 0; i < f.data.size(); ++i) {
      f.data[i] = static_cast<std::uint8_t>((tag * 31U + i) & 0xFFU);
    }
    return f;
  };

  // Before negotiation & bind, UDP audio must be inactive on both ends.
  CHECK(!host_peer.udp_video->udp_audio_active());
  CHECK(!lan_client.udp_audio_active());
  CHECK(!host_peer.udp_video->send_audio_frame(make_audio(0), 1000ULL,
                                               clock.now_ns()));

  CapabilitySet caps;
  caps.encoders = {VideoEncoder::H264};
  caps.pixel_formats = {PixelFormat::Nv12};
  caps.resolutions = {{1920, 1080, 60}};

  HostSessionConfig host_cfg;
  host_cfg.capabilities = caps;
  host_cfg.video_stream_id = 1;
  host_cfg.host_capabilities.host_os = HostOs::MacOS;
  host_cfg.host_capabilities.input_capabilities = kInputCapLanUdpFec;

  DeviceSessionConfig dev_cfg;
  dev_cfg.session_nonce = lan_client.session_nonce();
  dev_cfg.capabilities = caps;
  dev_cfg.client_platform = ClientPlatform::Android;

  TestDeviceBoundary boundary;
  SurfaceOwner surface;
  (void)surface.attach();

  HostSession host_session(*host_peer.encrypted_io, clock, host_cfg);
  DeviceSession dev_session(*lan_client.byte_io(), clock, dev_cfg, &boundary,
                            &surface);
  (void)dev_session.attach_surface();
  host_session.start();
  dev_session.start();

  bool streaming = false;
  bool sent_idr = false;
  for (int i = 0; i < 300; ++i) {
    host_session.pump();
    (void)host_peer.encrypted_io->flush_tx();
    dev_session.pump();
    (void)lan_client.flush_tx();
    if (!sent_idr && host_session.state() == SessionState::Streaming) {
      std::vector<std::uint8_t> idr = {0, 0, 0, 1, 0x65, 1, 2};
      CHECK(host_session.send_video_frame(idr, 1000ULL, true) ==
            VideoSendStatus::Sent);
      sent_idr = true;
    }
    if (host_session.state() == SessionState::Streaming &&
        dev_session.state() == SessionState::Streaming) {
      streaming = true;
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  CHECK(streaming);

  // 1) Negotiate LanVideoConfig with kLanVideoConfigFlagUdpAudio (0x08).
  CHECK(lan_client.send_video_config(dev_session, 1, 0));
  bool saw_client_audio_flag = false;
  bool saw_host_audio_flag = false;
  bool udp_bound = false;
  std::uint64_t sim_now_us = 100'000ULL;
  for (int i = 0; i < 150; ++i) {
    sim_now_us += 2'000ULL;
    host_session.pump();
    (void)host_peer.encrypted_io->flush_tx();
    dev_session.pump();
    (void)lan_client.flush_tx();
    for (const auto& msg : host_session.take_lan_video_config_messages()) {
      saw_client_audio_flag =
          (msg.flags & kLanVideoConfigFlagUdpAudio) != 0;
      const auto ack =
          host_peer.udp_video->handle_video_config(msg, clock.now_ns());
      saw_host_audio_flag = (ack.flags & kLanVideoConfigFlagUdpAudio) != 0;
      CHECK(host_session.send_lan_video_config(ack) ==
            SessionCommandStatus::Ok);
    }
    (void)lan_client.pump_media(dev_session, sim_now_us, 16'667ULL, 1'500U);
    (void)host_peer.udp_video->pump_bind_packets(clock.now_ns());
    if (host_peer.udp_video->is_udp_bound() && lan_client.stats().udp_active) {
      udp_bound = true;
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  CHECK(udp_bound);
  CHECK(saw_client_audio_flag);
  CHECK(saw_host_audio_flag);
  CHECK(host_peer.udp_video->udp_audio_active());
  CHECK(host_peer.udp_video->metrics().udp_audio_active);
  CHECK(lan_client.udp_audio_active());
  CHECK(lan_client.stats().udp_audio_active);

  // 2) Deliver 8 consecutive 5ms frames over dedicated UDP RX thread and
  //    verify BOTH callback delivery AND take_udp_audio_frames() queue!
  std::mutex cb_mu;
  std::vector<ReceivedAudioFrame> cb_frames;
  lan_client.set_udp_audio_callback([&](const ReceivedAudioFrame& rf) {
    std::lock_guard<std::mutex> lock(cb_mu);
    cb_frames.push_back(rf);
  });
  lan_client.start_udp_rx_thread();

  const std::uint64_t base_ns = clock.now_ns();
  for (int i = 0; i < 8; ++i) {
    const auto af = make_audio(static_cast<std::uint8_t>(i + 1));
    CHECK(host_peer.udp_video->send_audio_frame(
        af, static_cast<std::uint64_t>(10'000 + i * 5'000),
        base_ns + static_cast<std::uint64_t>(i) * 5'000'000ULL));
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }

  for (int wait = 0; wait < 100; ++wait) {
    std::lock_guard<std::mutex> lock(cb_mu);
    if (cb_frames.size() >= 8U) {
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }

  {
    std::lock_guard<std::mutex> lock(cb_mu);
    CHECK(cb_frames.size() == 8U);
    for (std::size_t i = 0; i < cb_frames.size(); ++i) {
      CHECK(cb_frames[i].header.seq == static_cast<std::uint32_t>(i + 1));
      CHECK(cb_frames[i].frame.data ==
            make_audio(static_cast<std::uint8_t>(i + 1)).data);
    }
  }
  const auto polled = lan_client.take_udp_audio_frames();
  CHECK(polled.size() == 8U);
  for (std::size_t i = 0; i < polled.size(); ++i) {
    CHECK(polled[i].header.seq == static_cast<std::uint32_t>(i + 1));
  }
  CHECK(host_peer.udp_video->metrics().udp_audio_sent == 8U);
  CHECK(lan_client.stats().udp_audio_received == 8U);
  CHECK(lan_client.stats().udp_audio_recovered == 0U);
  lan_client.stop_udp_rx_thread();

  // 3) Verify legacy peer negotiation (no kLanVideoConfigFlagUdpAudio):
  //    Host must not set 0x08 in ACK and udp_audio_active() must be false.
  LanVideoConfigMessage legacy_req;
  legacy_req.version = kLanVideoConfigEncodingVersion;
  legacy_req.flags = kLanVideoConfigFlagMultiBlockUdp;  // no 0x08
  legacy_req.udp_port = lan_client.stats().local_udp_port;
  legacy_req.max_shard_payload = kDefaultLanShardPayload;
  legacy_req.fec_mode = LanFecMode::Auto;
  legacy_req.key_epoch = 1;
  legacy_req.video_stream_id = 2;
  const auto legacy_ack =
      host_peer.udp_video->handle_video_config(legacy_req, clock.now_ns());
  CHECK((legacy_ack.flags & kLanVideoConfigFlagAck) != 0);
  CHECK((legacy_ack.flags & kLanVideoConfigFlagUdpAudio) == 0);
  CHECK(!host_peer.udp_video->udp_audio_active());
  CHECK(!host_peer.udp_video->metrics().udp_audio_active);
  CHECK(!host_peer.udp_video->send_audio_frame(make_audio(9), 50'000ULL,
                                               clock.now_ns()));

  lan_client.handle_video_config_ack(legacy_ack, sim_now_us + 10'000ULL);
  CHECK(!lan_client.udp_audio_active());
  CHECK(!lan_client.stats().udp_audio_active);

  // 5) Fallback TCP disables UDP audio on both sides even if previously active.
  LanVideoConfigMessage reenable_req = legacy_req;
  reenable_req.flags =
      kLanVideoConfigFlagMultiBlockUdp | kLanVideoConfigFlagUdpAudio;
  const auto reenable_ack =
      host_peer.udp_video->handle_video_config(reenable_req, clock.now_ns());
  CHECK((reenable_ack.flags & kLanVideoConfigFlagUdpAudio) != 0);
  CHECK(host_peer.udp_video->udp_audio_active());
  lan_client.handle_video_config_ack(reenable_ack, sim_now_us + 20'000ULL);
  CHECK(lan_client.udp_audio_active());

  LanVideoConfigMessage fb_req = reenable_req;
  fb_req.flags = kLanVideoConfigFlagFallbackTcp | kLanVideoConfigFlagUdpAudio;
  const auto fb_ack =
      host_peer.udp_video->handle_video_config(fb_req, clock.now_ns());
  CHECK((fb_ack.flags & kLanVideoConfigFlagFallbackTcp) != 0);
  CHECK((fb_ack.flags & kLanVideoConfigFlagUdpAudio) == 0);
  CHECK(!host_peer.udp_video->udp_audio_active());
  CHECK(!host_peer.udp_video->send_audio_frame(make_audio(10), 60'000ULL,
                                               clock.now_ns()));
  lan_client.handle_video_config_ack(fb_ack, sim_now_us + 30'000ULL);
  CHECK(!lan_client.udp_audio_active());
  CHECK(!lan_client.stats().udp_audio_active);

  lan_client.disconnect();
  std::error_code ec;
  std::filesystem::remove(host_store_path, ec);
  std::filesystem::remove(client_store_path, ec);
}

void test_udp_audio_single_loss_recovery_loopback() {
  using namespace deskmate::protocol;
  using namespace deskmate::platform;
  using namespace deskmate::lan;

  const std::string client_store_path =
      make_temp_store_path("udp_audio_loss_client");
  LanIdentityStore client_store;
  CHECK(client_store.load_or_create(client_store_path));

  // Hand-wire a loopback UDP sender + proxy loss injector to verify
  // LanClientSession recovers a single dropped primary packet via redundant.
  std::array<std::uint8_t, kAeadKeySize> udp_key{};
  udp_key.fill(0x5AU);
  const std::uint32_t session_nonce = 0x11223344U;
  UdpSocket rx_sock;
  CHECK(rx_sock.bind(0, false, "127.0.0.1"));
  UdpSocket host_sock;
  CHECK(host_sock.bind(0, false, "127.0.0.1"));

  LanUdpAudioReceiver rx(udp_key, session_nonce, 0);
  auto make_audio = [](std::uint8_t tag) {
    AudioFrame f;
    f.codec = AudioCodec::PcmS16Le;
    f.channels = 2;
    f.sample_rate_hz = 48000;
    f.data.assign(960, tag);
    return f;
  };

  const auto p1 = encrypt_lan_udp_audio_datagram(
      udp_key, session_nonce, 0, 1, false, 5000ULL, make_audio(0x11));
  const auto p3 = encrypt_lan_udp_audio_datagram(
      udp_key, session_nonce, 0, 3, false, 15000ULL, make_audio(0x33));
  const auto r2 = encrypt_lan_udp_audio_datagram(
      udp_key, session_nonce, 0, 2, true, 10000ULL, make_audio(0x22));
  CHECK(p1.has_value() && p3.has_value() && r2.has_value());

  // Drop primary 2; send primary 1, primary 3, redundant 2 over real UDP socket.
  CHECK(host_sock.send_to(*p1, "127.0.0.1", rx_sock.local_port(), true).status ==
        IoStatus::Ok);
  CHECK(host_sock.send_to(*p3, "127.0.0.1", rx_sock.local_port(), true).status ==
        IoStatus::Ok);
  CHECK(host_sock.send_to(*r2, "127.0.0.1", rx_sock.local_port(), true).status ==
        IoStatus::Ok);

  std::vector<std::uint32_t> seqs;
  std::array<std::uint8_t, 2048> buf{};
  std::uint64_t now_ns = 1'000'000ULL;
  for (int i = 0; i < 50 && seqs.size() < 3U; ++i) {
    std::string peer_ip;
    std::uint16_t peer_port = 0;
    const auto res = rx_sock.recv_from(buf, peer_ip, peer_port, true);
    if (res.status == IoStatus::Ok && res.bytes > 0) {
      now_ns += 1'000'000ULL;
      for (const auto& f : rx.feed_datagram(
               std::span<const std::uint8_t>(buf.data(), res.bytes), now_ns)) {
        seqs.push_back(f.header.seq);
      }
    } else {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  }
  CHECK((seqs == std::vector<std::uint32_t>{1, 2, 3}));
  CHECK(rx.stats().recovered_frames == 1U);

  std::error_code ec;
  std::filesystem::remove(client_store_path, ec);
}

}  // namespace

int main() {
  test_client_rejects_public_and_domain_addresses();
  test_subnet_broadcast_and_usb_ip_discovery_helpers();
  test_discovery_client_finds_responder();
  test_discovery_usb_ips_and_dedup_no_downgrade();
  test_pin_pair_trust_reconnect_qr_replay_and_mitm_fp_check();
  test_full_e2e_session_udp_fec_tcp_fallback_and_abr();
  test_multi_block_udp_v2_negotiation_and_legacy_v1_fallback();
  test_dedicated_udp_rx_thread_burst_order_recovery_and_shutdown();
  test_udp_bind_retries_exhausted_auto_fallback_tcp();
  test_client_1200ms_fallback_vs_udp_received_diagnostics();
  test_udp_drain_first_renegotiation_and_budget_reset();
  test_tailscale_adaptive_params_and_connect_errors();
  test_video_config_bounded_ack_retry_and_stale_ack_guard();
  test_prev_stream_lan_summary_and_session_gate_subreasons();
  test_client_ignores_unauthenticated_garbage_udp_packets();
  test_udp_audio_negotiation_delivery_and_legacy_fallback();
  test_udp_audio_single_loss_recovery_loopback();
  if (g_failures != 0) {
    std::cerr << g_failures << " LAN client/server E2E test(s) failed.\n";
    return 1;
  }
  std::cout << "all LAN client/server E2E loopback tests passed\n";
  return 0;
}
