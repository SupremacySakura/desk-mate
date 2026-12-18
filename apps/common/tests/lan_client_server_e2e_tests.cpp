#include "deskmate/clock.hpp"
#include "deskmate/lan_crypto.hpp"
#include "deskmate/lan_policy.hpp"
#include "deskmate/lan_transport.hpp"
#include "deskmate/lan_video.hpp"
#include "deskmate/platform/lan_client_service.hpp"
#include "deskmate/platform/lan_host_service.hpp"
#include "deskmate/platform/lan_socket.hpp"
#include "deskmate/session.hpp"

#include <array>
#include <atomic>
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
  const auto hosts =
      disc_client.discover(/*timeout_ms=*/250, disc_port,
                           /*allow_loopback=*/true, "127.0.0.1");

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
  }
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

  // Send a >240KB frame -> host falls back to encrypted TCP, client receives it via DeviceSession.
  std::vector<std::uint8_t> huge_frame(250 * 1024, 0x3Cu);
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
  sim_now_us += 260'000ULL;
  CHECK(!lan_client.pump_media(dev_session, sim_now_us, 8'333ULL, 3'200U)
             .feedback_sent);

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
  for (int retry = 1; retry <= 3; ++retry) {
    sim_now_us += deskmate::platform::kLanUdpBindRetryDelayUs;
    (void)lan_client.pump_media(dev_session, sim_now_us, 16'667ULL, 2'000U);
    CHECK(lan_client.stats().udp_active);
    CHECK(!lan_client.stats().fallback_tcp);
  }

  // Advance one more 300ms window with still zero downlink UDP -> automatic
  // fallback to TCP and 0x1B with kLanVideoConfigFlagFallbackTcp sent to host.
  sim_now_us += deskmate::platform::kLanUdpBindRetryDelayUs;
  (void)lan_client.pump_media(dev_session, sim_now_us, 16'667ULL, 2'000U);
  const auto st = lan_client.stats();
  CHECK(!st.udp_active);
  CHECK(st.fallback_tcp);
  CHECK(st.transport_label == "LAN TCP (Fallback)");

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

  lan_client.disconnect();
  std::error_code ec;
  std::filesystem::remove(host_store_path, ec);
  std::filesystem::remove(client_store_path, ec);
}

}  // namespace

int main() {
  test_client_rejects_public_and_domain_addresses();
  test_discovery_client_finds_responder();
  test_pin_pair_trust_reconnect_qr_replay_and_mitm_fp_check();
  test_full_e2e_session_udp_fec_tcp_fallback_and_abr();
  test_udp_bind_retries_exhausted_auto_fallback_tcp();
  if (g_failures != 0) {
    std::cerr << g_failures << " LAN client/server E2E test(s) failed.\n";
    return 1;
  }
  std::cout << "all LAN client/server E2E loopback tests passed\n";
  return 0;
}
