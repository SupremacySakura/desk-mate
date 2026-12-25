#include "deskmate/clock.hpp"
#include "deskmate/lan_crypto.hpp"
#include "deskmate/lan_policy.hpp"
#include "deskmate/lan_transport.hpp"
#include "deskmate/lan_video.hpp"
#include "deskmate/platform/lan_host_service.hpp"
#include "deskmate/platform/lan_socket.hpp"
#include "deskmate/platform/utf8_path.hpp"
#include "deskmate/session.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <string>
#include <thread>
#include <vector>

#if !defined(_WIN32)
#include <sys/stat.h>
#endif

namespace {

int g_failures = 0;

void check(bool cond, const char* expr, int line) {
  if (!cond) {
    std::cerr << "FAIL line " << line << ": " << expr << "\n";
    ++g_failures;
  }
}

#define CHECK(expr) check((expr), #expr, __LINE__)

std::string make_temp_trust_path(const char* tag) {
  std::array<std::uint8_t, 8> rnd{};
  (void)deskmate::platform::fill_os_random(rnd);
  const auto dir = std::filesystem::temp_directory_path();
  return (dir / (std::string("deskmate_lan_test_") + tag + "_" +
                 deskmate::lan::hex_encode(rnd) + ".json"))
      .string();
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

struct TestClientIdentity {
  std::array<std::uint8_t, deskmate::lan::kEd25519SeedSize> seed{};
  std::array<std::uint8_t, deskmate::lan::kEd25519PublicKeySize> pub{};
  std::string fingerprint;
};

TestClientIdentity make_client_identity(std::uint8_t fill_byte) {
  TestClientIdentity id;
  id.seed.fill(fill_byte);
  deskmate::lan::ed25519_derive_public_key(id.seed, id.pub);
  id.fingerprint = deskmate::lan::compute_device_fingerprint(id.pub);
  return id;
}

deskmate::lan::LanHandshakeConfig make_client_hs_config(
    const TestClientIdentity& id, deskmate::lan::LanHandshakeMode mode) {
  deskmate::lan::LanHandshakeConfig cfg;
  cfg.role = deskmate::lan::LanHandshakeRole::Device;
  cfg.mode = mode;
  cfg.ed25519_seed = id.seed;
  cfg.ed25519_public = id.pub;
  (void)deskmate::platform::fill_os_random(cfg.ephemeral_x25519_private);
  (void)deskmate::platform::fill_os_random(cfg.random_nonce);
  cfg.device_name = "TestTablet";
  cfg.platform = deskmate::protocol::ClientPlatform::HarmonyOS;
  cfg.pbkdf2_iterations = 1000;
  return cfg;
}

// Pumps client handshake + server in lockstep until terminal or timeout.
bool run_handshake_loop(deskmate::platform::LanHostServer& server,
                        deskmate::lan::LanHandshake& client_hs,
                        int max_iters = 400) {
  for (int i = 0; i < max_iters; ++i) {
    server.pump();
    client_hs.pump();
    if (client_hs.state() == deskmate::lan::LanHandshakeState::Completed ||
        client_hs.state() == deskmate::lan::LanHandshakeState::Failed) {
      // One more server pump so server finishes flushing/accepting.
      for (int j = 0; j < 20; ++j) {
        server.pump();
        if (server.pending_handshake_count() == 0) {
          break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
      }
      return client_hs.state() == deskmate::lan::LanHandshakeState::Completed;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  return false;
}

void test_private_lan_policy_rejection() {
  deskmate::platform::TcpByteIo tcp;
  CHECK(!deskmate::platform::TcpByteIo::connect("8.8.8.8", 19820, tcp, true,
                                                100));
  CHECK(!deskmate::platform::TcpByteIo::connect("1.1.1.1", 19820, tcp, false,
                                                100));
  CHECK(!deskmate::platform::TcpByteIo::connect("127.0.0.1", 19820, tcp, false,
                                                100));

  deskmate::platform::UdpSocket udp;
  CHECK(udp.bind(0, false, "127.0.0.1"));
  std::array<std::uint8_t, 4> payload{'t', 'e', 's', 't'};
  CHECK(udp.send_to(payload, "8.8.8.8", 19821, true).status ==
        deskmate::protocol::IoStatus::Error);
  CHECK(udp.send_to(payload, "127.0.0.1", 19821, false).status ==
        deskmate::protocol::IoStatus::Error);

  CHECK(deskmate::platform::lan_ipv4_priority("192.168.1.10") >
        deskmate::platform::lan_ipv4_priority("100.64.0.5"));
  CHECK(deskmate::platform::lan_ipv4_priority("100.64.0.5") >
        deskmate::platform::lan_ipv4_priority("169.254.1.2"));
  CHECK(deskmate::platform::lan_ipv4_priority("8.8.8.8") == 0);
  CHECK(deskmate::platform::lan_ipv4_priority("127.0.0.1") == 0);
}

void test_discovery_responder_loopback() {
  deskmate::platform::LanDiscoveryResponder responder;
  CHECK(responder.start(0, "MyMacHost", "0123456789abcdef", "mac", 19820,
                        /*allow_loopback=*/true, "127.0.0.1"));
  CHECK(responder.local_port() != 0);

  deskmate::platform::UdpSocket client;
  CHECK(client.bind(0, false, "127.0.0.1"));

  const std::string req = "DM_DISCOVER_REQ_V2";
  const auto send_res = client.send_to(
      std::span<const std::uint8_t>(
          reinterpret_cast<const std::uint8_t*>(req.data()), req.size()),
      "127.0.0.1", responder.local_port(), /*allow_loopback=*/true);
  CHECK(send_res.status == deskmate::protocol::IoStatus::Ok);

  std::string reply;
  std::array<std::uint8_t, 512> buf{};
  for (int i = 0; i < 50; ++i) {
    (void)responder.pump();
    std::string peer_ip;
    std::uint16_t peer_port = 0;
    const auto rr =
        client.recv_from(buf, peer_ip, peer_port, /*allow_loopback=*/true);
    if (rr.status == deskmate::protocol::IoStatus::Ok && rr.bytes > 0) {
      reply.assign(reinterpret_cast<const char*>(buf.data()), rr.bytes);
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }

  CHECK(reply.rfind("DM_DISCOVER_RESP_V2 ", 0) == 0);
  CHECK(reply.find("\"v\":2") != std::string::npos);
  CHECK(reply.find("\"os\":\"mac\"") != std::string::npos);
  CHECK(reply.find("\"name\":\"MyMacHost\"") != std::string::npos);
  CHECK(reply.find("\"fp\":\"0123456789abcdef\"") != std::string::npos);
  CHECK(reply.find("\"port\":19820") != std::string::npos);
  CHECK(reply.find("\"usbIps\"") == std::string::npos);

  // Verify set_usb_ips filters invalid/public/duplicate entries and emits JSON array.
  responder.set_usb_ips(
      {"192.168.42.1", "8.8.8.8", "192.168.42.1", "172.20.10.2"});
  CHECK(client.send_to(
            std::span<const std::uint8_t>(
                reinterpret_cast<const std::uint8_t*>(req.data()), req.size()),
            "127.0.0.1", responder.local_port(), /*allow_loopback=*/true)
            .status == deskmate::protocol::IoStatus::Ok);
  reply.clear();
  for (int i = 0; i < 50; ++i) {
    (void)responder.pump();
    std::string peer_ip;
    std::uint16_t peer_port = 0;
    const auto rr =
        client.recv_from(buf, peer_ip, peer_port, /*allow_loopback=*/true);
    if (rr.status == deskmate::protocol::IoStatus::Ok && rr.bytes > 0) {
      reply.assign(reinterpret_cast<const char*>(buf.data()), rr.bytes);
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  CHECK(reply.find("\"usbIps\":[\"192.168.42.1\",\"172.20.10.2\"]") !=
        std::string::npos);
}

void test_pairing_lockout_trust_reconnect_and_qr_replay() {
  const std::string trust_path = make_temp_trust_path("pair");
  deskmate::protocol::ManualClock clock(1'000'000'000ULL);

  deskmate::platform::LanIdentityStore store;
  CHECK(store.load_or_create(trust_path));
  CHECK(store.host_fingerprint().size() == 16);
  CHECK(store.trusted_count() == 0);

  deskmate::platform::LanPairingSessionManager pairing(clock);
  CHECK(pairing.refresh_pairing());
  CHECK(pairing.current_pin().size() == 6);
  CHECK(pairing.is_pin_valid());
  CHECK(pairing.is_qr_token_valid());

  deskmate::platform::LanHostServer server(store, pairing, clock);
  deskmate::platform::LanHostServerConfig cfg;
  cfg.tcp_port = 0;
  cfg.udp_video_port = 0;
  cfg.host_name = "DeskMate-Host";
  cfg.host_platform = deskmate::protocol::ClientPlatform::MacOS;
  cfg.allow_loopback = true;
  cfg.bind_ip = "127.0.0.1";
  cfg.pbkdf2_iterations = 1000;
  CHECK(server.start(cfg));
  const std::uint16_t tcp_port = server.local_tcp_port();
  CHECK(tcp_port != 0);

  const auto client_id = make_client_identity(0x42);

  // 1) 5 consecutive wrong PIN attempts trigger PinAttemptGuard lockout.
  const std::string wrong_pin =
      (pairing.current_pin() == "000000") ? "111111" : "000000";
  for (int attempt = 0; attempt < 5; ++attempt) {
    deskmate::platform::TcpByteIo client_tcp;
    CHECK(deskmate::platform::TcpByteIo::connect("127.0.0.1", tcp_port,
                                                 client_tcp, true));
    auto hs_cfg = make_client_hs_config(
        client_id, deskmate::lan::LanHandshakeMode::FirstPairPin);
    hs_cfg.pin = wrong_pin;
    deskmate::lan::LanHandshake hs(client_tcp, std::move(hs_cfg));
    hs.start();
    CHECK(!run_handshake_loop(server, hs));
    CHECK(server.take_accepted_peers().empty());
  }
  CHECK(pairing.is_pin_locked_out());
  CHECK(!pairing.is_pin_valid());
  CHECK(pairing.pin_cooldown_remaining_ns() > 0);

  // Advance clock past 30s cooldown and refresh PIN.
  clock.advance_ns(deskmate::lan::kPinCooldownNs + 1'000'000ULL);
  CHECK(pairing.refresh_pairing());
  CHECK(pairing.is_pin_valid());

  // 2) Correct PIN pairing succeeds and persists trust store.
  {
    deskmate::platform::TcpByteIo client_tcp;
    CHECK(deskmate::platform::TcpByteIo::connect("127.0.0.1", tcp_port,
                                                 client_tcp, true));
    auto hs_cfg = make_client_hs_config(
        client_id, deskmate::lan::LanHandshakeMode::FirstPairPin);
    hs_cfg.pin = pairing.current_pin();
    deskmate::lan::LanHandshake hs(client_tcp, std::move(hs_cfg));
    hs.start();
    CHECK(run_handshake_loop(server, hs));
    auto peers = server.take_accepted_peers();
    CHECK(peers.size() == 1);
    if (peers.size() == 1) {
      CHECK(peers[0].peer.fingerprint == client_id.fingerprint);
      CHECK(peers[0].peer.device_name == "TestTablet");
      CHECK(peers[0].session_nonce == hs.session_keys()->session_nonce);
    }
  }
  CHECK(store.is_trusted(client_id.pub));
  CHECK(store.trusted_count() == 1);

  // 3) Reload trust store from disk and verify identity + trusted device survive.
  deskmate::platform::LanIdentityStore reloaded;
  CHECK(reloaded.load_or_create(trust_path));
  CHECK(reloaded.host_fingerprint() == store.host_fingerprint());
  CHECK(reloaded.is_trusted(client_id.pub));
  CHECK(reloaded.trusted_count() == 1);

  // 4) 1-RTT TrustedReconnect succeeds without PIN or QR token.
  {
    deskmate::platform::TcpByteIo client_tcp;
    CHECK(deskmate::platform::TcpByteIo::connect("127.0.0.1", tcp_port,
                                                 client_tcp, true));
    auto hs_cfg = make_client_hs_config(
        client_id, deskmate::lan::LanHandshakeMode::TrustedReconnect);
    const auto host_pub = store.host_public_key();
    hs_cfg.trust_verifier =
        [host_pub](std::span<const std::uint8_t,
                             deskmate::lan::kEd25519PublicKeySize>
                       pub) {
          return deskmate::lan::constant_time_equal(pub, host_pub);
        };
    deskmate::lan::LanHandshake hs(client_tcp, std::move(hs_cfg));
    hs.start();
    CHECK(run_handshake_loop(server, hs));
    auto peers = server.take_accepted_peers();
    CHECK(peers.size() == 1);
    if (peers.size() == 1) {
      CHECK(peers[0].handshake_mode ==
            deskmate::lan::LanHandshakeMode::TrustedReconnect);
    }
  }

  // 5) One-time QR token pairing succeeds once and rejects replay.
  CHECK(pairing.refresh_pairing());
  const std::string qr_uri = pairing.build_pairing_qr_uri(
      "127.0.0.1", tcp_port, "DeskMate-Host", store.host_fingerprint(), true);
  CHECK(!qr_uri.empty());
  deskmate::lan::LanPairingEndpoint parsed_ep;
  CHECK(deskmate::lan::parse_pairing_uri(qr_uri, parsed_ep, true) ==
        deskmate::lan::LanPolicyError::Ok);

  const auto qr_client = make_client_identity(0x77);
  {
    deskmate::platform::TcpByteIo client_tcp;
    CHECK(deskmate::platform::TcpByteIo::connect("127.0.0.1", tcp_port,
                                                 client_tcp, true));
    auto hs_cfg = make_client_hs_config(
        qr_client, deskmate::lan::LanHandshakeMode::FirstPairQr);
    hs_cfg.qr_token = parsed_ep.token;
    deskmate::lan::LanHandshake hs(client_tcp, std::move(hs_cfg));
    hs.start();
    CHECK(run_handshake_loop(server, hs));
    auto peers = server.take_accepted_peers();
    CHECK(peers.size() == 1);
  }
  CHECK(!pairing.is_qr_token_valid());

  // Replay attempt with the same QR token must fail.
  {
    deskmate::platform::TcpByteIo client_tcp;
    CHECK(deskmate::platform::TcpByteIo::connect("127.0.0.1", tcp_port,
                                                 client_tcp, true));
    auto hs_cfg = make_client_hs_config(
        qr_client, deskmate::lan::LanHandshakeMode::FirstPairQr);
    hs_cfg.qr_token = parsed_ep.token;
    deskmate::lan::LanHandshake hs(client_tcp, std::move(hs_cfg));
    hs.start();
    CHECK(!run_handshake_loop(server, hs));
    CHECK(server.take_accepted_peers().empty());
  }

  std::error_code ec;
  std::filesystem::remove(trust_path, ec);
}

void test_end_to_end_encrypted_session_udp_fec_fallback_and_abr() {
  const std::string trust_path = make_temp_trust_path("e2e");
  deskmate::protocol::SteadyClock clock;

  deskmate::platform::LanIdentityStore store;
  CHECK(store.load_or_create(trust_path));
  deskmate::platform::LanPairingSessionManager pairing(clock);
  CHECK(pairing.refresh_pairing());

  deskmate::platform::LanHostServer server(store, pairing, clock);
  deskmate::platform::LanHostServerConfig cfg;
  cfg.tcp_port = 0;
  cfg.udp_video_port = 0;
  cfg.host_name = "DeskMate-E2E";
  cfg.host_platform = deskmate::protocol::ClientPlatform::Windows;
  cfg.allow_loopback = true;
  cfg.bind_ip = "127.0.0.1";
  cfg.pbkdf2_iterations = 1000;
  cfg.initial_bitrate_kbps = 24000;
  cfg.max_bitrate_kbps = 60000;
  cfg.min_bitrate_kbps = 6000;
  CHECK(server.start(cfg));

  const auto client_id = make_client_identity(0x99);
  deskmate::platform::TcpByteIo client_tcp;
  CHECK(deskmate::platform::TcpByteIo::connect(
      "127.0.0.1", server.local_tcp_port(), client_tcp, true));

  auto hs_cfg = make_client_hs_config(
      client_id, deskmate::lan::LanHandshakeMode::FirstPairPin);
  hs_cfg.pin = pairing.current_pin();
  deskmate::lan::LanHandshake client_hs(client_tcp, std::move(hs_cfg));
  client_hs.start();
  CHECK(run_handshake_loop(server, client_hs));

  auto peers = server.take_accepted_peers();
  CHECK(peers.size() == 1);
  if (peers.size() != 1 || !client_hs.session_keys().has_value()) {
    std::error_code ec;
    std::filesystem::remove(trust_path, ec);
    return;
  }

  auto& host_peer = peers[0];
  const auto client_keys = *client_hs.session_keys();
  deskmate::lan::EncryptedByteIo client_enc(
      client_tcp, client_keys.k_tcp_c2h, client_keys.k_tcp_h2c,
      client_keys.session_nonce);

  // Establish full HostSession <-> DeviceSession over EncryptedByteIo(TcpByteIo).
  deskmate::protocol::CapabilitySet caps;
  caps.encoders = {deskmate::protocol::VideoEncoder::H264};
  caps.pixel_formats = {deskmate::protocol::PixelFormat::Nv12};
  caps.resolutions = {{1920, 1080, 60}};

  deskmate::protocol::HostSessionConfig host_cfg;
  host_cfg.capabilities = caps;
  host_cfg.video_stream_id = 1;
  host_cfg.host_capabilities.host_os = deskmate::protocol::HostOs::Windows;
  host_cfg.host_capabilities.input_capabilities =
      deskmate::protocol::kInputCapLanUdpFec;

  deskmate::protocol::DeviceSessionConfig dev_cfg;
  dev_cfg.session_nonce = client_keys.session_nonce;
  dev_cfg.capabilities = caps;
  dev_cfg.client_platform = deskmate::protocol::ClientPlatform::HarmonyOS;

  TestDeviceBoundary dev_boundary;
  deskmate::protocol::SurfaceOwner surface;
  (void)surface.attach();

  deskmate::protocol::HostSession host_session(*host_peer.encrypted_io, clock,
                                               host_cfg);
  deskmate::protocol::DeviceSession dev_session(client_enc, clock, dev_cfg,
                                                &dev_boundary, &surface);
  (void)dev_session.attach_surface();
  host_session.start();
  dev_session.start();

  bool streaming = false;
  bool sent_initial_idr = false;
  for (int i = 0; i < 300; ++i) {
    host_session.pump();
    (void)host_peer.encrypted_io->flush_tx();
    dev_session.pump();
    (void)client_enc.flush_tx();
    if (!sent_initial_idr &&
        host_session.state() == deskmate::protocol::SessionState::Streaming) {
      std::vector<std::uint8_t> idr = {0x00, 0x00, 0x00, 0x01, 0x65, 0xAA, 0xBB};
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
  if (!streaming) {
    std::cerr << "host_state="
              << deskmate::protocol::session_state_name(host_session.state())
              << " dev_state="
              << deskmate::protocol::session_state_name(dev_session.state())
              << " host_fail=" << host_session.failure_detail()
              << " dev_fail=" << dev_session.failure_detail() << "\n";
  }
  CHECK(streaming);
  CHECK((dev_session.host_capabilities().input_capabilities &
         deskmate::protocol::kInputCapLanUdpFec) != 0);

  // Negotiate 0x1B LanVideoConfig over encrypted TCP.
  deskmate::platform::UdpSocket client_udp;
  CHECK(client_udp.bind(0, false, "127.0.0.1"));

  deskmate::protocol::LanVideoConfigMessage req_cfg;
  req_cfg.udp_port = client_udp.local_port();
  req_cfg.max_shard_payload = 1200;
  req_cfg.fec_mode = deskmate::protocol::LanFecMode::High;
  req_cfg.video_stream_id = 1;
  CHECK(dev_session.send_lan_video_config(req_cfg) ==
        deskmate::protocol::SessionCommandStatus::Ok);

  std::optional<deskmate::protocol::LanVideoConfigMessage> host_ack;
  for (int i = 0; i < 100; ++i) {
    host_session.pump();
    (void)host_peer.encrypted_io->flush_tx();
    dev_session.pump();
    (void)client_enc.flush_tx();
    auto msgs = host_session.take_lan_video_config_messages();
    if (!msgs.empty()) {
      auto ack = host_peer.udp_video->handle_video_config(msgs.back(),
                                                          clock.now_ns());
      CHECK(host_session.send_lan_video_config(ack) ==
            deskmate::protocol::SessionCommandStatus::Ok);
    }
    auto dev_msgs = dev_session.take_lan_video_config_messages();
    if (!dev_msgs.empty()) {
      host_ack = dev_msgs.back();
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  CHECK(host_ack.has_value());
  if (!host_ack.has_value()) {
    std::error_code ec;
    std::filesystem::remove(trust_path, ec);
    return;
  }
  CHECK((host_ack->flags & deskmate::protocol::kLanVideoConfigFlagAck) != 0);
  CHECK(host_ack->udp_port == host_peer.udp_video->local_port());

  // Send authenticated DMBD bind packet from client UDP socket.
  const auto bind_pkt = deskmate::platform::build_udp_bind_packet(
      client_keys.k_udp_video, client_keys.session_nonce);
  CHECK(client_udp.send_to(bind_pkt, "127.0.0.1", host_ack->udp_port, true)
            .status == deskmate::protocol::IoStatus::Ok);

  for (int i = 0; i < 50; ++i) {
    if (host_peer.udp_video->pump_bind_packets(clock.now_ns())) {
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  CHECK(host_peer.udp_video->is_udp_bound());

  // Send an 8KB keyframe over UDP/RS-FEC, drop shard 1, and verify FEC recovery!
  std::vector<std::uint8_t> frame_8k(8192);
  for (std::size_t i = 0; i < frame_8k.size(); ++i) {
    frame_8k[i] = static_cast<std::uint8_t>((i * 31u + 7u) & 0xFFu);
  }
  CHECK(host_peer.udp_video->send_video_frame(frame_8k, 20000, true, false,
                                              clock.now_ns()) ==
        deskmate::platform::LanVideoSendOutcome::UdpSent);

  deskmate::lan::LanVideoReassembler reassembler(
      client_keys.k_udp_video, client_keys.session_nonce, 1, 0);
  std::vector<std::vector<std::uint8_t>> received_dgrams;
  std::array<std::uint8_t, 2048> dgram_buf{};
  for (int i = 0; i < 100; ++i) {
    std::string sip;
    std::uint16_t sport = 0;
    const auto r = client_udp.recv_from(dgram_buf, sip, sport, true);
    if (r.status == deskmate::protocol::IoStatus::Ok && r.bytes > 0) {
      received_dgrams.emplace_back(dgram_buf.data(), dgram_buf.data() + r.bytes);
      continue;
    }
    if (!received_dgrams.empty()) {
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  CHECK(received_dgrams.size() >= 8);
  const auto udp_metrics = host_peer.udp_video->metrics();
  CHECK(udp_metrics.udp_frames_sent == 1U);
  CHECK(udp_metrics.udp_datagrams_sent == received_dgrams.size());
  CHECK(udp_metrics.udp_bytes_sent > 0U);
  CHECK(udp_metrics.udp_data_bytes_sent > 0U);
  CHECK(udp_metrics.udp_fec_bytes_sent > 0U);
  CHECK(udp_metrics.udp_bytes_sent ==
        udp_metrics.udp_data_bytes_sent + udp_metrics.udp_fec_bytes_sent);
  CHECK(udp_metrics.udp_data_bytes_sent ==
        [&] {
          std::uint64_t bytes = 0;
          const auto header = deskmate::lan::decode_shard_header(
              received_dgrams.front());
          CHECK(header.has_value());
          for (std::size_t i = 0;
               header.has_value() && i < header->data_shards &&
               i < received_dgrams.size();
               ++i) {
            bytes += received_dgrams[i].size();
          }
          return bytes;
        }());
  CHECK(udp_metrics.udp_partial_bytes_sent == 0U);
  CHECK(udp_metrics.udp_frames_failed == 0U);

  bool recovered_ok = false;
  std::uint64_t accepted_datagrams = 0;
  std::uint64_t accepted_bytes = 0;
  std::uint64_t accepted_data_bytes = 0;
  std::uint64_t accepted_fec_bytes = 0;
  for (std::size_t idx = 0; idx < received_dgrams.size(); ++idx) {
    if (idx == 1) {
      // Drop shard #1 intentionally to force RS-FEC reconstruction.
      continue;
    }
    const auto res = reassembler.feed_datagram(received_dgrams[idx], 20000 + idx);
    if (res.status == deskmate::lan::LanReassembleStatus::Completed &&
        res.frame.has_value()) {
      CHECK(res.frame->recovered_by_fec);
      CHECK(res.frame->payload == frame_8k);
      recovered_ok = true;
      break;
    }
    accepted_datagrams = reassembler.stats().accepted_datagrams;
    accepted_bytes = reassembler.stats().accepted_bytes;
    accepted_data_bytes = reassembler.stats().accepted_data_bytes;
    accepted_fec_bytes = reassembler.stats().accepted_fec_bytes;
  }
  CHECK(recovered_ok);
  CHECK(accepted_datagrams > 0U);
  CHECK(accepted_bytes == accepted_data_bytes + accepted_fec_bytes);
  CHECK(reassembler.stats().rejected_shards == 0U);
  CHECK(accepted_bytes <= udp_metrics.udp_bytes_sent);

  // Frame > 240KB must return FallbackToTcp and succeed over encrypted TCP!
  std::vector<std::uint8_t> huge_frame(250 * 1024, 0x5Au);
  huge_frame[0] = 0x00;
  huge_frame[1] = 0x00;
  huge_frame[2] = 0x00;
  huge_frame[3] = 0x01;
  huge_frame[4] = 0x65;
  CHECK(host_peer.udp_video->send_video_frame(huge_frame, 30000, true, false,
                                              clock.now_ns()) ==
        deskmate::platform::LanVideoSendOutcome::FallbackToTcp);
  auto mixed_metrics = host_peer.udp_video->metrics();
  CHECK(mixed_metrics.fallback_frame_too_large_frames == 1U);
  CHECK(mixed_metrics.fallback_attempts == 1U);
  CHECK(mixed_metrics.tcp_fallback_frames == 0U);
  CHECK(mixed_metrics.udp_bytes_sent == udp_metrics.udp_bytes_sent);
  CHECK(mixed_metrics.udp_frames_sent == udp_metrics.udp_frames_sent);
  const bool tcp_sent =
      host_session.send_video_frame(huge_frame, 30000, true) ==
      deskmate::protocol::VideoSendStatus::Sent;
  host_peer.udp_video->record_tcp_fallback_sent(tcp_sent);
  CHECK(tcp_sent);
  mixed_metrics = host_peer.udp_video->metrics();
  CHECK(mixed_metrics.tcp_fallback_frames == 1U);
  CHECK(mixed_metrics.fallback_resolved_attempts == 1U);

  bool received_tcp_fallback = false;
  for (int i = 0; i < 200; ++i) {
    host_session.pump();
    dev_session.pump();
    auto frames = dev_session.take_video_frames();
    for (const auto& f : frames) {
      if (f.payload.size() == huge_frame.size()) {
        received_tcp_fallback = true;
      }
    }
    if (received_tcp_fallback) {
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  CHECK(received_tcp_fallback);
  CHECK(host_peer.udp_video->metrics().fallback_session_gate_frames == 0U);

  // 0x1C LanTransportFeedback drives LanAbrController down on loss and up on clean windows.
  const std::uint32_t initial_br =
      host_peer.udp_video->metrics().target_bitrate_kbps;
  deskmate::protocol::LanTransportFeedbackMessage bad_fb;
  bad_fb.rtt_us = 25000;
  bad_fb.jitter_us = 4000;
  bad_fb.loss_ppm = 50000;  // 5% loss
  bad_fb.unrecoverable_frames = 2;
  bad_fb.rx_bitrate_kbps = 18000;
  for (int k = 0; k < 3; ++k) {
    CHECK(dev_session.send_lan_transport_feedback(bad_fb) ==
          deskmate::protocol::SessionCommandStatus::Ok);
    for (int i = 0; i < 60; ++i) {
      host_session.pump();
      dev_session.pump();
      auto fbs = host_session.take_lan_transport_feedback_messages();
      for (const auto& fb : fbs) {
        (void)host_peer.udp_video->on_transport_feedback(fb);
      }
      if (!fbs.empty()) {
        break;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
  }
  const std::uint32_t lowered_br =
      host_peer.udp_video->metrics().target_bitrate_kbps;
  CHECK(lowered_br < initial_br);

  deskmate::protocol::LanTransportFeedbackMessage good_fb;
  good_fb.rtt_us = 4000;
  good_fb.jitter_us = 500;
  good_fb.loss_ppm = 0;
  good_fb.unrecoverable_frames = 0;
  good_fb.rx_bitrate_kbps = lowered_br;
  for (int k = 0; k < 14; ++k) {
    CHECK(dev_session.send_lan_transport_feedback(good_fb) ==
          deskmate::protocol::SessionCommandStatus::Ok);
    for (int i = 0; i < 60; ++i) {
      host_session.pump();
      (void)host_peer.encrypted_io->flush_tx();
      dev_session.pump();
      (void)client_enc.flush_tx();
      auto fbs = host_session.take_lan_transport_feedback_messages();
      for (const auto& fb : fbs) {
        (void)host_peer.udp_video->on_transport_feedback(fb);
      }
      if (!fbs.empty()) {
        break;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
  }
  const std::uint32_t recovered_br =
      host_peer.udp_video->metrics().target_bitrate_kbps;
  CHECK(recovered_br > lowered_br);

  std::error_code ec;
  std::filesystem::remove(trust_path, ec);
}

void test_pending_handshake_cap_and_concurrent_qr_token_single_use() {
  const std::string trust_path = make_temp_trust_path("cap_qr");
  deskmate::protocol::ManualClock clock(2'000'000'000ULL);

  deskmate::platform::LanIdentityStore store;
  CHECK(store.load_or_create(trust_path));
  deskmate::platform::LanPairingSessionManager pairing(clock);
  CHECK(pairing.refresh_pairing());

  deskmate::platform::LanHostServer server(store, pairing, clock);
  deskmate::platform::LanHostServerConfig cfg;
  cfg.tcp_port = 0;
  cfg.udp_video_port = 0;
  cfg.host_name = "DeskMate-Cap";
  cfg.host_platform = deskmate::protocol::ClientPlatform::Windows;
  cfg.allow_loopback = true;
  cfg.bind_ip = "127.0.0.1";
  cfg.pbkdf2_iterations = 1000;
  CHECK(server.start(cfg));
  const std::uint16_t tcp_port = server.local_tcp_port();
  CHECK(tcp_port != 0);

  // 1) Fill pending handshakes up to kMaxPendingLanHandshakes with idle sockets
  // and verify additional inbound connections are rejected/closed immediately.
  std::vector<deskmate::platform::TcpByteIo> idle_clients(
      deskmate::platform::kMaxPendingLanHandshakes);
  for (auto& sock : idle_clients) {
    CHECK(deskmate::platform::TcpByteIo::connect("127.0.0.1", tcp_port, sock,
                                                 true));
    server.pump();
  }
  for (int i = 0; i < 60; ++i) {
    server.pump();
    if (server.pending_handshake_count() ==
        deskmate::platform::kMaxPendingLanHandshakes) {
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  CHECK(server.pending_handshake_count() ==
        deskmate::platform::kMaxPendingLanHandshakes);

  std::vector<deskmate::platform::TcpByteIo> excess_clients(4);
  for (auto& sock : excess_clients) {
    CHECK(deskmate::platform::TcpByteIo::connect("127.0.0.1", tcp_port, sock,
                                                 true));
    server.pump();
  }
  for (int i = 0; i < 40; ++i) {
    server.pump();
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  CHECK(server.pending_handshake_count() ==
        deskmate::platform::kMaxPendingLanHandshakes);

  // Excess sockets must have been closed by the server.
  bool excess_closed = false;
  std::array<std::uint8_t, 16> probe{};
  for (int i = 0; i < 40; ++i) {
    server.pump();
    const auto r = excess_clients[0].read(probe);
    if (r.status == deskmate::protocol::IoStatus::Closed ||
        r.status == deskmate::protocol::IoStatus::Error) {
      excess_closed = true;
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  CHECK(excess_closed);

  // Close all idle/excess sockets and drain server pending list.
  for (auto& sock : excess_clients) {
    sock.close();
  }
  for (auto& sock : idle_clients) {
    sock.close();
  }
  for (int i = 0; i < 80; ++i) {
    server.pump();
    if (server.pending_handshake_count() == 0) {
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  CHECK(server.pending_handshake_count() == 0);

  // 2) Concurrent one-time QR token handshakes: two clients race with the same
  // QR token; strictly one must succeed and the other must be rejected.
  CHECK(pairing.refresh_pairing());
  const std::string qr_uri = pairing.build_pairing_qr_uri(
      "127.0.0.1", tcp_port, "DeskMate-Cap", store.host_fingerprint(), true);
  deskmate::lan::LanPairingEndpoint parsed_ep;
  CHECK(deskmate::lan::parse_pairing_uri(qr_uri, parsed_ep, true) ==
        deskmate::lan::LanPolicyError::Ok);

  const auto client_a_id = make_client_identity(0xA1);
  const auto client_b_id = make_client_identity(0xB2);

  deskmate::platform::TcpByteIo tcp_a;
  deskmate::platform::TcpByteIo tcp_b;
  CHECK(deskmate::platform::TcpByteIo::connect("127.0.0.1", tcp_port, tcp_a,
                                               true));
  CHECK(deskmate::platform::TcpByteIo::connect("127.0.0.1", tcp_port, tcp_b,
                                               true));

  auto cfg_a = make_client_hs_config(
      client_a_id, deskmate::lan::LanHandshakeMode::FirstPairQr);
  cfg_a.qr_token = parsed_ep.token;
  cfg_a.device_name = "ConcurrentClientA";

  auto cfg_b = make_client_hs_config(
      client_b_id, deskmate::lan::LanHandshakeMode::FirstPairQr);
  cfg_b.qr_token = parsed_ep.token;
  cfg_b.device_name = "ConcurrentClientB";

  deskmate::lan::LanHandshake hs_a(tcp_a, std::move(cfg_a));
  deskmate::lan::LanHandshake hs_b(tcp_b, std::move(cfg_b));
  hs_a.start();
  hs_b.start();

  // Pump both clients and the server in lockstep so both ClientHello frames
  // race concurrently for the single QR token.
  for (int i = 0; i < 400; ++i) {
    hs_a.pump();
    hs_b.pump();
    server.pump();
    const bool a_done =
        hs_a.state() == deskmate::lan::LanHandshakeState::Completed ||
        hs_a.state() == deskmate::lan::LanHandshakeState::Failed;
    const bool b_done =
        hs_b.state() == deskmate::lan::LanHandshakeState::Completed ||
        hs_b.state() == deskmate::lan::LanHandshakeState::Failed;
    if (a_done && b_done && server.pending_handshake_count() == 0) {
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }

  const int completed_count =
      (hs_a.state() == deskmate::lan::LanHandshakeState::Completed ? 1 : 0) +
      (hs_b.state() == deskmate::lan::LanHandshakeState::Completed ? 1 : 0);
  const int failed_count =
      (hs_a.state() == deskmate::lan::LanHandshakeState::Failed ? 1 : 0) +
      (hs_b.state() == deskmate::lan::LanHandshakeState::Failed ? 1 : 0);
  CHECK(completed_count == 1);
  CHECK(failed_count == 1);
  const auto peers = server.take_accepted_peers();
  CHECK(peers.size() == 1);
  CHECK(!pairing.is_qr_token_valid());

  std::error_code ec;
  std::filesystem::remove(trust_path, ec);
}

void test_lan_stream_bitrate_limit() {
  deskmate::platform::LanUdpVideoSender sender({}, 1, 24000, 30000, 6000);
  deskmate::protocol::LanTransportFeedbackMessage fb;
  fb.rx_bitrate_kbps = 14000;
  sender.set_stream_bitrate_limit_mbps(15);
  CHECK(sender.metrics().target_bitrate_kbps == 15000);
  for (int n = 0; n < 12; ++n) {
    CHECK(sender.on_transport_feedback(fb) == 15000);
  }
  fb.loss_ppm = 50000;
  CHECK(sender.on_transport_feedback(fb) == 15000);
  CHECK(sender.on_transport_feedback(fb) == 12750);
  sender.set_stream_bitrate_limit_mbps(0);
  CHECK(sender.metrics().target_bitrate_kbps == 12750);
  sender.set_stream_bitrate_limit_mbps(5);
  CHECK(sender.metrics().target_bitrate_kbps == 5000);
  CHECK(sender.on_transport_feedback(fb) == 5000);
  CHECK(sender.on_transport_feedback(fb) == 5000);
  sender.set_stream_bitrate_limit_mbps(120);
  CHECK(sender.metrics().target_bitrate_kbps == 6000);
  fb.loss_ppm = 0;
  for (int n = 0; n < 100; ++n) {
    (void)sender.on_transport_feedback(fb);
  }
  CHECK(sender.metrics().target_bitrate_kbps == 30000);
}

void test_stream_change_resets_only_diagnostics() {
  std::array<std::uint8_t, deskmate::lan::kAeadKeySize> udp_key{};
  udp_key.fill(0x5A);
  deskmate::platform::LanUdpVideoSender sender(udp_key, 0x12345678U);
  CHECK(sender.start(0, true, "127.0.0.1"));

  deskmate::platform::UdpSocket client;
  CHECK(client.bind(0, false, "127.0.0.1"));
  const auto bind = deskmate::platform::build_udp_bind_packet(
      udp_key, 0x12345678U);
  CHECK(client.send_to(bind, "127.0.0.1", sender.local_port(), true).status ==
        deskmate::protocol::IoStatus::Ok);
  for (int i = 0; i < 50 && !sender.is_udp_bound(); ++i) {
    (void)sender.pump_bind_packets(1000);
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  CHECK(sender.is_udp_bound());

  deskmate::protocol::LanVideoConfigMessage config;
  config.udp_port = client.local_port();
  config.max_shard_payload = 1200;
  config.fec_mode = deskmate::protocol::LanFecMode::High;
  config.video_stream_id = 1;
  config.key_epoch = 0;
  (void)sender.handle_video_config(config, 1000);
  // Drain the config-negotiation bind before sending video so only video
  // datagrams remain on the client socket.
  {
    std::array<std::uint8_t, 256> drain{};
    std::string peer_ip;
    std::uint16_t peer_port = 0;
    (void)client.recv_from(drain, peer_ip, peer_port, true);
  }

  deskmate::protocol::LanTransportFeedbackMessage feedback;
  feedback.loss_ppm = 100000;
  feedback.rtt_us = 21000;
  feedback.jitter_us = 3000;
  feedback.rx_bitrate_kbps = 17000;
  feedback.fec_recovered_frames = 4;
  feedback.unrecoverable_frames = 2;
  (void)sender.on_transport_feedback(feedback);

  std::vector<std::uint8_t> frame(8192, 0x33);
  frame[0] = 0;
  frame[1] = 0;
  frame[2] = 0;
  frame[3] = 1;
  frame[4] = 0x65;
  CHECK(sender.send_video_frame(frame, 10000, true, false, 2000) ==
        deskmate::platform::LanVideoSendOutcome::UdpSent);
  const auto before = sender.metrics();
  {
    std::array<std::uint8_t, 2048> drain{};
    for (;;) {
      std::string peer_ip;
      std::uint16_t peer_port = 0;
      const auto res = client.recv_from(drain, peer_ip, peer_port, true);
      if (res.status != deskmate::protocol::IoStatus::Ok || res.bytes == 0) {
        break;
      }
    }
  }

  config.video_stream_id = 2;
  config.key_epoch = 1;
  (void)sender.handle_video_config(config, 3000);
  const auto after = sender.metrics();
  CHECK(after.udp_frames_sent == 0);
  CHECK(after.udp_bytes_sent == 0);
  CHECK(after.fec_recovered_frames == 0);
  CHECK(after.unrecoverable_frames == 0);
  CHECK(after.loss_ppm == 100000);
  CHECK(after.rtt_us == 21000);
  CHECK(after.jitter_us == 3000);
  CHECK(after.rx_bitrate_kbps == 17000);
  CHECK(after.target_bitrate_kbps == before.target_bitrate_kbps);
  CHECK(after.udp_bound);
  CHECK(!after.fallback_tcp);

  CHECK(sender.send_video_frame(frame, 11000, true, false, 4000) ==
        deskmate::platform::LanVideoSendOutcome::UdpSent);
  std::array<std::uint8_t, 2048> buffer{};
  std::optional<deskmate::lan::LanVideoShardHeader> first;
  for (int i = 0; i < 100 && !first.has_value(); ++i) {
    std::string peer_ip;
    std::uint16_t peer_port = 0;
    const auto res =
        client.recv_from(buffer, peer_ip, peer_port, true);
    if (res.status == deskmate::protocol::IoStatus::Ok && res.bytes > 0) {
      first = deskmate::lan::decode_shard_header(
          std::span<const std::uint8_t>(buffer.data(), res.bytes));
    }
  }
  CHECK(first.has_value());
  if (first.has_value()) {
    CHECK(first->video_stream_id == 2U);
    CHECK(first->key_epoch == 1U);
    CHECK(first->frame_seq == 2U);
  }
  // The same frame and loss feedback after the stream switch must select the
  // same FEC layout as the first frame.
  deskmate::lan::LanVideoFragmenter reference(
      udp_key, 0x12345678U, 2, 1, 1200);
  const auto expected = reference.fragment_and_encrypt(
      frame, 2, 11000, true, false, 100000,
      deskmate::protocol::LanFecMode::High);
  CHECK(expected.status == deskmate::lan::LanFragmentStatus::Ok);
  if (first.has_value()) {
    CHECK(first->data_shards == expected.data_shards);
    CHECK(first->parity_shards == expected.parity_shards);
  }
}

void test_send_stats_tcp_fallback_udp_partial_and_post_enqueue_outcomes() {
  using namespace deskmate::platform;
  using namespace deskmate::protocol;

  // 1. TCP fallback attempt / rejection / enqueue accounting without double-count.
  std::array<std::uint8_t, deskmate::lan::kAeadKeySize> udp_key{};
  udp_key.fill(0x5AU);
  LanUdpVideoSender sender(udp_key, 0x11112222U);
  CHECK(sender.start(0, true, "127.0.0.1"));

  // Without UDP peer bind, send_video_frame falls back to TCP (attempt #1 -> rejected).
  const std::vector<std::uint8_t> small_frame = {0x00, 0x00, 0x00, 0x01, 0x65,
                                                 0x11, 0x22, 0x33};
  CHECK(sender.send_video_frame(small_frame, 1000U, true, false, 100U) ==
        LanVideoSendOutcome::FallbackToTcp);
  auto m = sender.metrics();
  CHECK(m.udp_frames_sent == 0U);
  CHECK(m.fallback_attempts == 1U);
  CHECK(m.fallback_no_bind_frames == 1U);
  CHECK(m.fallback_resolved_attempts == 0U);
  CHECK(m.fallback_tcp_queued_frames == 0U);
  CHECK(m.fallback_tcp_rejected_frames == 0U);

  sender.record_tcp_fallback_queued(false);
  m = sender.metrics();
  CHECK(m.fallback_attempts == 1U);
  CHECK(m.fallback_tcp_queued_frames == 0U);
  CHECK(m.fallback_tcp_rejected_frames == 1U);
  CHECK(m.fallback_resolved_attempts == 1U);
  CHECK(m.fallback_tcp_sent_frames == 0U);
  CHECK(m.tcp_fallback_frames == 0U);
  CHECK(m.udp_frames_sent == 0U);

  // Attempt #2 -> enqueued into TCP scheduler.
  CHECK(sender.send_video_frame(small_frame, 2000U, true, false, 200U) ==
        LanVideoSendOutcome::FallbackToTcp);
  sender.record_tcp_fallback_queued(true);
  m = sender.metrics();
  CHECK(m.fallback_attempts == 2U);
  CHECK(m.fallback_tcp_queued_frames == 1U);
  CHECK(m.fallback_tcp_rejected_frames == 1U);
  CHECK(m.fallback_resolved_attempts == 2U);
  CHECK(m.fallback_tcp_sent_frames == 1U);
  CHECK(m.tcp_fallback_frames == 1U);
  CHECK(m.udp_frames_sent == 0U);

  // 2. Bind UDP peer and verify full-frame UDP send increments udp_frames_sent
  //    without incrementing fallback counters; then send oversized frame to
  //    verify fallback does not double-count UDP completed frames.
  UdpSocket client;
  CHECK(client.bind(0, false, "127.0.0.1"));
  const auto bind_pkt = build_udp_bind_packet(udp_key, 0x11112222U);
  CHECK(client.send_to(bind_pkt, "127.0.0.1", sender.local_port(), true).status ==
        IoStatus::Ok);
  for (int i = 0; i < 50 && !sender.is_udp_bound(); ++i) {
    (void)sender.pump_bind_packets(300U);
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  CHECK(sender.is_udp_bound());
  LanVideoConfigMessage cfg{};
  cfg.udp_port = client.local_port();
  cfg.max_shard_payload = 1200U;
  cfg.fec_mode = LanFecMode::High;
  cfg.video_stream_id = 7U;
  cfg.key_epoch = 0U;
  (void)sender.handle_video_config(cfg, 350U);

  CHECK(sender.send_video_frame(small_frame, 3000U, true, false, 400U) ==
        LanVideoSendOutcome::UdpSent);
  m = sender.metrics();
  CHECK(m.udp_frames_sent == 1U);
  CHECK(m.udp_bytes_sent > 0U);
  CHECK(m.udp_frames_failed == 0U);
  CHECK(m.fallback_attempts == 0U);  // reset on handle_video_config stream init

  // Oversized frame falls back without counting as a completed UDP frame.
  const std::vector<std::uint8_t> huge_frame(2U * 1024U * 1024U, 0xAB);
  CHECK(sender.send_video_frame(huge_frame, 4000U, true, false, 500U) ==
        LanVideoSendOutcome::FallbackToTcp);
  sender.record_tcp_fallback_queued(true);
  m = sender.metrics();
  CHECK(m.udp_frames_sent == 1U);
  CHECK(m.fallback_frame_too_large_frames == 1U);
  CHECK(m.fallback_attempts == 1U);
  CHECK(m.fallback_tcp_queued_frames == 1U);
  CHECK(m.fallback_resolved_attempts == 1U);

  // 3. Post-enqueue WouldBlock, partial write, and interrupt (Closed):
  //    VideoSendStatus::Sent only means Queued, never wire-completed.
  struct SharedPipe {
    std::vector<std::uint8_t> h2c;
    std::vector<std::uint8_t> c2h;
    bool block_host_writes{false};
    bool partial_then_close{false};
    std::size_t partial_limit{16U};
  };
  auto pipe = std::make_shared<SharedPipe>();

  class TestHostIo final : public ByteIo {
   public:
    explicit TestHostIo(std::shared_ptr<SharedPipe> p) : p_(std::move(p)) {}
    IoResult read(std::span<std::uint8_t> dst) override {
      if (p_->c2h.empty()) {
        return {IoStatus::WouldBlock, 0};
      }
      const std::size_t n = std::min(dst.size(), p_->c2h.size());
      std::memcpy(dst.data(), p_->c2h.data(), n);
      p_->c2h.erase(p_->c2h.begin(),
                    p_->c2h.begin() + static_cast<std::ptrdiff_t>(n));
      return {IoStatus::Ok, n};
    }
    IoResult write(std::span<const std::uint8_t> src) override {
      if (p_->partial_then_close) {
        const std::size_t n = std::min(src.size(), p_->partial_limit);
        if (n > 0) {
          p_->h2c.insert(p_->h2c.end(), src.begin(),
                         src.begin() + static_cast<std::ptrdiff_t>(n));
        }
        p_->partial_limit = 0;
        return {IoStatus::Closed, n};
      }
      if (p_->block_host_writes) {
        return {IoStatus::WouldBlock, 0};
      }
      p_->h2c.insert(p_->h2c.end(), src.begin(), src.end());
      return {IoStatus::Ok, src.size()};
    }

   private:
    std::shared_ptr<SharedPipe> p_;
  };

  class TestClientIo final : public ByteIo {
   public:
    explicit TestClientIo(std::shared_ptr<SharedPipe> p) : p_(std::move(p)) {}
    IoResult read(std::span<std::uint8_t> dst) override {
      if (p_->h2c.empty()) {
        return {IoStatus::WouldBlock, 0};
      }
      const std::size_t n = std::min(dst.size(), p_->h2c.size());
      std::memcpy(dst.data(), p_->h2c.data(), n);
      p_->h2c.erase(p_->h2c.begin(),
                    p_->h2c.begin() + static_cast<std::ptrdiff_t>(n));
      return {IoStatus::Ok, n};
    }
    IoResult write(std::span<const std::uint8_t> src) override {
      p_->c2h.insert(p_->c2h.end(), src.begin(), src.end());
      return {IoStatus::Ok, src.size()};
    }

   private:
    std::shared_ptr<SharedPipe> p_;
  };

  ManualClock clock;
  TestHostIo host_io(pipe);
  TestClientIo client_io(pipe);
  HostSessionConfig host_cfg{};
  host_cfg.video_stream_id = 42U;
  host_cfg.initial_config_id = 1U;
  host_cfg.capabilities.resolutions = {{1920, 1200, 60}};
  host_cfg.capabilities.encoders = {VideoEncoder::H264};
  host_cfg.capabilities.pixel_formats = {PixelFormat::Nv12};
  DeviceSessionConfig dev_cfg{};
  dev_cfg.session_nonce = 77U;
  dev_cfg.client_platform = ClientPlatform::Android;
  dev_cfg.capabilities.resolutions = {{1920, 1200, 60}};
  dev_cfg.capabilities.encoders = {VideoEncoder::H264};
  dev_cfg.capabilities.pixel_formats = {PixelFormat::Nv12};

  HostSession host(host_io, clock, host_cfg, nullptr);
  DeviceSession device(client_io, clock, dev_cfg, nullptr);
  host.start();
  device.start();
  for (int i = 0; i < 16 && host.state() != SessionState::Streaming; ++i) {
    host.pump();
    device.pump();
  }
  CHECK(host.state() == SessionState::Streaming);

  // Enqueue while blocked -> VideoSendStatus::Sent (Queued), but completed == 0.
  pipe->block_host_writes = true;
  CHECK(host.send_video_frame(small_frame, 5000U, true) ==
        VideoSendStatus::Sent);
  host.pump();
  auto out = host.output_stats();
  CHECK(out.video_frames_enqueued == 1U);
  CHECK(out.video_frames_completed == 0U);
  CHECK(out.video_frames_failed == 0U);

  // Partial write followed by interrupt (Closed) -> failed == 1, completed == 0,
  // partial bytes > 0.
  pipe->block_host_writes = false;
  pipe->partial_then_close = true;
  pipe->partial_limit = 12U;
  host.pump();
  out = host.output_stats();
  CHECK(out.video_frames_enqueued == 1U);
  CHECK(out.video_frames_completed == 0U);
  CHECK(out.video_frames_failed == 1U);
  CHECK(out.video_bytes_partial == 12U);
}

void test_udp_mid_fragmentation_failure_accounting_and_single_tcp_fallback() {
  using namespace deskmate::platform;
  using namespace deskmate::protocol;

  // Fragment a multi-shard IDR frame with both data and FEC shards.
  std::array<std::uint8_t, deskmate::lan::kAeadKeySize> udp_key{};
  udp_key.fill(0x7BU);
  deskmate::lan::LanVideoFragmenter fragmenter(
      udp_key, /*session_nonce=*/0x33445566U, /*video_stream_id=*/42U,
      /*key_epoch=*/0U, /*max_shard_payload=*/1200U);

  std::vector<std::uint8_t> idr_frame(5000U, 0x2AU);
  idr_frame[0] = 0x00;
  idr_frame[1] = 0x00;
  idr_frame[2] = 0x00;
  idr_frame[3] = 0x01;
  idr_frame[4] = 0x65;

  const auto frag = fragmenter.fragment_and_encrypt(
      idr_frame, /*frame_seq=*/1U, /*timestamp_us=*/10000U,
      /*is_keyframe=*/true, /*is_recovery_idr=*/false, /*loss_ppm=*/50000U,
      LanFecMode::High);
  CHECK(frag.status == deskmate::lan::LanFragmentStatus::Ok);
  CHECK(frag.data_shards >= 4U);
  CHECK(frag.datagrams.size() > frag.data_shards);

  // Set up an in-memory HostSession <-> DeviceSession pair to verify single TCP
  // fallback enqueue without double-counting.
  struct Pipe {
    std::vector<std::uint8_t> h2c;
    std::vector<std::uint8_t> c2h;
  };
  auto pipe = std::make_shared<Pipe>();
  class MemIo final : public ByteIo {
   public:
    MemIo(std::vector<std::uint8_t>* rx, std::vector<std::uint8_t>* tx)
        : rx_(rx), tx_(tx) {}
    IoResult read(std::span<std::uint8_t> dst) override {
      if (rx_->empty()) return {IoStatus::WouldBlock, 0};
      const std::size_t n = std::min(dst.size(), rx_->size());
      std::memcpy(dst.data(), rx_->data(), n);
      rx_->erase(rx_->begin(), rx_->begin() + static_cast<std::ptrdiff_t>(n));
      return {IoStatus::Ok, n};
    }
    IoResult write(std::span<const std::uint8_t> src) override {
      tx_->insert(tx_->end(), src.begin(), src.end());
      return {IoStatus::Ok, src.size()};
    }

   private:
    std::vector<std::uint8_t>* rx_;
    std::vector<std::uint8_t>* tx_;
  };

  ManualClock clock;
  MemIo host_io(&pipe->c2h, &pipe->h2c);
  MemIo client_io(&pipe->h2c, &pipe->c2h);
  HostSessionConfig host_cfg{};
  host_cfg.video_stream_id = 42U;
  host_cfg.initial_config_id = 1U;
  host_cfg.capabilities.resolutions = {{1920, 1200, 60}};
  host_cfg.capabilities.encoders = {VideoEncoder::H264};
  host_cfg.capabilities.pixel_formats = {PixelFormat::Nv12};
  DeviceSessionConfig dev_cfg{};
  dev_cfg.session_nonce = 88U;
  dev_cfg.client_platform = ClientPlatform::Android;
  dev_cfg.capabilities.resolutions = {{1920, 1200, 60}};
  dev_cfg.capabilities.encoders = {VideoEncoder::H264};
  dev_cfg.capabilities.pixel_formats = {PixelFormat::Nv12};

  HostSession host(host_io, clock, host_cfg, nullptr);
  DeviceSession device(client_io, clock, dev_cfg, nullptr);
  host.start();
  device.start();
  for (int i = 0; i < 16 && host.state() != SessionState::Streaming; ++i) {
    host.pump();
    device.pump();
  }
  CHECK(host.state() == SessionState::Streaming);

  LanLinkMetrics metrics{};
  metrics.udp_frames_sent = 3U;  // Pre-existing completed frames must stay unchanged.

  // Case A: Shard 0 succeeds, shard 1 fails with IoStatus::Error -> fallback once.
  {
    LanUdpFrameSendAccounting acc{};
    CHECK(record_lan_udp_shard_result(
        acc, 0U, frag.data_shards, frag.datagrams[0].size(),
        IoResult{IoStatus::Ok, frag.datagrams[0].size()}));
    CHECK(!record_lan_udp_shard_result(
        acc, 1U, frag.data_shards, frag.datagrams[1].size(),
        IoResult{IoStatus::Error, 0U}));
    const auto outcome =
        finalize_lan_udp_frame_send_accounting(metrics, acc, frag.data_shards);
    CHECK(outcome == LanVideoSendOutcome::FallbackToTcp);

    const std::uint64_t enq_before = host.output_stats().video_frames_enqueued;
    CHECK(host.send_video_frame(idr_frame, 10000U, true) ==
          VideoSendStatus::Sent);
    CHECK(host.output_stats().video_frames_enqueued == enq_before + 1U);

    CHECK(metrics.udp_bytes_sent == frag.datagrams[0].size());
    CHECK(metrics.udp_data_bytes_sent == frag.datagrams[0].size());
    CHECK(metrics.udp_fec_bytes_sent == 0U);
    CHECK(metrics.udp_partial_bytes_sent == 0U);
    CHECK(metrics.udp_datagrams_sent == 1U);
    CHECK(metrics.udp_frames_sent == 3U);
    CHECK(metrics.udp_frames_failed == 1U);
    CHECK(metrics.fallback_attempts == 1U);
    CHECK(metrics.fallback_send_error_frames == 1U);
  }

  // Case B: All data shards succeed, first FEC shard short-writes 37 bytes ->
  // data/FEC split and partial bytes stay exact, whole-frame completed unchanged,
  // failure & fallback each +1, TCP enqueued once without double count.
  {
    const std::uint64_t prev_bytes = metrics.udp_bytes_sent;
    const std::uint64_t prev_data = metrics.udp_data_bytes_sent;
    const std::uint64_t prev_datagrams = metrics.udp_datagrams_sent;
    std::uint64_t expected_data_bytes = 0;

    LanUdpFrameSendAccounting acc{};
    for (std::size_t i = 0; i < frag.data_shards; ++i) {
      CHECK(record_lan_udp_shard_result(
          acc, i, frag.data_shards, frag.datagrams[i].size(),
          IoResult{IoStatus::Ok, frag.datagrams[i].size()}));
      expected_data_bytes += frag.datagrams[i].size();
    }
    constexpr std::size_t kPartialFecBytes = 37U;
    CHECK(frag.datagrams[frag.data_shards].size() > kPartialFecBytes);
    CHECK(!record_lan_udp_shard_result(
        acc, frag.data_shards, frag.data_shards,
        frag.datagrams[frag.data_shards].size(),
        IoResult{IoStatus::Ok, kPartialFecBytes}));

    const auto outcome =
        finalize_lan_udp_frame_send_accounting(metrics, acc, frag.data_shards);
    CHECK(outcome == LanVideoSendOutcome::FallbackToTcp);

    const std::uint64_t enq_before = host.output_stats().video_frames_enqueued;
    CHECK(host.send_video_frame(idr_frame, 20000U, true) ==
          VideoSendStatus::Sent);
    CHECK(host.output_stats().video_frames_enqueued == enq_before + 1U);

    CHECK(metrics.udp_data_bytes_sent == prev_data + expected_data_bytes);
    CHECK(metrics.udp_fec_bytes_sent == kPartialFecBytes);
    CHECK(metrics.udp_partial_bytes_sent == kPartialFecBytes);
    CHECK(metrics.udp_bytes_sent ==
          prev_bytes + expected_data_bytes + kPartialFecBytes);
    CHECK(metrics.udp_bytes_sent ==
          metrics.udp_data_bytes_sent + metrics.udp_fec_bytes_sent);
    CHECK(metrics.udp_datagrams_sent == prev_datagrams + frag.data_shards);
    CHECK(metrics.udp_frames_sent == 3U);
    CHECK(metrics.udp_frames_failed == 2U);
    CHECK(metrics.fallback_attempts == 2U);
    CHECK(metrics.fallback_send_error_frames == 2U);
  }
}

struct VirtualPacingHarness {
  std::int64_t now_us{1'000'000};
  std::size_t now_calls{0};
  std::size_t wait_calls{0};
  std::int64_t cumulative_wait_us{0};
  std::vector<std::int64_t> wait_deadlines_us;
  std::vector<std::int64_t> wait_durations_us;
  std::vector<std::size_t> sent_indices;
  std::vector<std::int64_t> sent_times_us;
  std::vector<std::vector<std::uint8_t>> sent_payloads;
  // Event log: true = wait, false = send. Used to prove no wait occurs after
  // the last shard or after a failed shard.
  std::vector<bool> event_is_wait;

  deskmate::platform::LanPacingTimePoint now() noexcept {
    ++now_calls;
    return deskmate::platform::LanPacingTimePoint(
        std::chrono::microseconds(now_us));
  }

  void sleep_until(deskmate::platform::LanPacingTimePoint deadline,
                   std::int64_t oversleep_us) {
    const std::int64_t target_us =
        std::chrono::duration_cast<std::chrono::microseconds>(
            deadline.time_since_epoch())
            .count();
    CHECK(now_us < target_us);
    const std::int64_t actual_wake_us = target_us + oversleep_us;
    const std::int64_t waited = actual_wake_us - now_us;
    ++wait_calls;
    cumulative_wait_us += waited;
    wait_deadlines_us.push_back(target_us);
    wait_durations_us.push_back(waited);
    event_is_wait.push_back(true);
    now_us = actual_wake_us;
  }

  deskmate::protocol::IoResult send_ok(
      std::size_t idx, std::span<const std::uint8_t> dgram,
      std::int64_t send_cost_us = 0) {
    sent_indices.push_back(idx);
    sent_times_us.push_back(now_us);
    sent_payloads.emplace_back(dgram.begin(), dgram.end());
    event_is_wait.push_back(false);
    now_us += send_cost_us;
    return {deskmate::protocol::IoStatus::Ok, dgram.size()};
  }
};

std::vector<std::vector<std::uint8_t>> make_synthetic_shards(
    std::size_t count, std::size_t shard_bytes = 64U) {
  std::vector<std::vector<std::uint8_t>> out;
  out.reserve(count);
  for (std::size_t i = 0; i < count; ++i) {
    std::vector<std::uint8_t> d(shard_bytes,
                                static_cast<std::uint8_t>((i * 7u + 3u) & 0xFFu));
    d[0] = static_cast<std::uint8_t>(i & 0xFFu);
    d[1] = static_cast<std::uint8_t>((i >> 8u) & 0xFFu);
    out.push_back(std::move(d));
  }
  return out;
}

std::uint32_t fragmenter_pacing_interval(std::size_t total_shards) noexcept {
  if (total_shards > deskmate::lan::kLanPacingShardThreshold) {
    return static_cast<std::uint32_t>(
        deskmate::lan::kLanPacingMaxSpreadUs / (total_shards - 1U));
  }
  return 0U;
}

void test_udp_pacing_virtual_clock_shard_counts_and_fast_path() {
  using namespace deskmate::platform;

  const std::array<std::size_t, 6> shard_counts = {1U, 12U, 13U, 64U, 200U, 255U};
  for (const std::size_t total : shard_counts) {
    const auto shards = make_synthetic_shards(total, 1248U);
    const std::uint32_t pacing_us = fragmenter_pacing_interval(total);
    const LanUdpPacingPlan plan = compute_lan_udp_pacing_plan(total, pacing_us);

    VirtualPacingHarness h;
    const std::int64_t start_us = h.now_us;
    const auto acc = send_lan_udp_paced_shards(
        shards, total, pacing_us,
        [&](std::size_t idx, std::span<const std::uint8_t> dgram) {
          return h.send_ok(idx, dgram);
        },
        [&]() noexcept { return h.now(); },
        [&](LanPacingTimePoint deadline) { h.sleep_until(deadline, 0); });

    LanLinkMetrics metrics{};
    CHECK(finalize_lan_udp_frame_send_accounting(metrics, acc, total) ==
          LanVideoSendOutcome::UdpSent);
    CHECK(metrics.udp_frames_sent == 1U);
    CHECK(metrics.udp_frames_failed == 0U);
    CHECK(metrics.fallback_attempts == 0U);
    CHECK(metrics.udp_datagrams_sent == total);
    CHECK(metrics.udp_bytes_sent == total * 1248U);
    CHECK(h.sent_indices.size() == total);
    CHECK(h.sent_payloads == shards);
    for (std::size_t i = 0; i < total; ++i) {
      CHECK(h.sent_indices[i] == i);
    }
    CHECK(!h.event_is_wait.empty() && !h.event_is_wait.back());

    if (total <= deskmate::lan::kLanPacingShardThreshold) {
      CHECK(!plan.enabled);
      CHECK(plan.interval_us == 0U);
      CHECK(h.now_calls == 0U);
      CHECK(h.wait_calls == 0U);
      CHECK(h.cumulative_wait_us == 0);
      for (std::size_t i = 0; i < total; ++i) {
        CHECK(h.sent_times_us[i] == start_us);
      }
    } else {
      CHECK(plan.enabled);
      CHECK(plan.interval_us == std::min<std::uint32_t>(pacing_us, 250U));
      CHECK(h.wait_calls == total - 1U);
      CHECK(h.sent_times_us[0] == start_us);
      const std::int64_t expected_total =
          static_cast<std::int64_t>(total - 1U) * plan.interval_us;
      CHECK(expected_total <=
            static_cast<std::int64_t>(deskmate::lan::kLanPacingMaxSpreadUs));
      CHECK(h.cumulative_wait_us == expected_total);
      CHECK(h.now_us == start_us + expected_total);
      for (std::size_t i = 0; i < total; ++i) {
        const auto planned = compute_lan_udp_shard_deadline(
            LanPacingTimePoint(std::chrono::microseconds(start_us)), i, plan);
        const std::int64_t planned_us =
            std::chrono::duration_cast<std::chrono::microseconds>(
                planned.time_since_epoch())
                .count();
        CHECK(planned_us - start_us <=
              static_cast<std::int64_t>(deskmate::lan::kLanPacingMaxSpreadUs));
        CHECK(h.sent_times_us[i] == planned_us);
      }
    }
  }

  // Fast path also applies when pacing_interval_us == 0 even above threshold.
  {
    const auto shards = make_synthetic_shards(20U);
    VirtualPacingHarness h;
    const auto acc = send_lan_udp_paced_shards(
        shards, 20U, /*pacing_interval_us=*/0U,
        [&](std::size_t idx, std::span<const std::uint8_t> dgram) {
          return h.send_ok(idx, dgram);
        },
        [&]() noexcept { return h.now(); },
        [&](LanPacingTimePoint deadline) { h.sleep_until(deadline, 0); });
    CHECK(!acc.failed);
    CHECK(h.now_calls == 0U);
    CHECK(h.wait_calls == 0U);
    CHECK(h.sent_indices.size() == 20U);
  }

  // Interval cap (250us) and cumulative spread cap (kLanPacingMaxSpreadUs) when caller passes
  // an oversized pacing interval.
  {
    const auto shards = make_synthetic_shards(25U);
    const LanUdpPacingPlan plan = compute_lan_udp_pacing_plan(25U, 500U);
    CHECK(plan.enabled);
    CHECK(plan.interval_us == 250U);

    VirtualPacingHarness h;
    const std::int64_t start_us = h.now_us;
    const auto acc = send_lan_udp_paced_shards(
        shards, 25U, /*pacing_interval_us=*/500U,
        [&](std::size_t idx, std::span<const std::uint8_t> dgram) {
          return h.send_ok(idx, dgram);
        },
        [&]() noexcept { return h.now(); },
        [&](LanPacingTimePoint deadline) { h.sleep_until(deadline, 0); });
    CHECK(!acc.failed);
    const std::int64_t max_spread =
        static_cast<std::int64_t>(deskmate::lan::kLanPacingMaxSpreadUs);
    // Deadlines 1..3 are 250, 500, 750us; shards 4..24 are capped at 750us so
    // now == 750us already meets their deadline (zero extra waits).
    CHECK(h.wait_calls == 3U);
    CHECK(h.cumulative_wait_us == max_spread);
    CHECK(h.now_us == start_us + max_spread);
    CHECK(!h.event_is_wait.back());
  }
}

void test_udp_pacing_virtual_clock_oversleep_and_send_cost() {
  using namespace deskmate::platform;

  // Oversleep +100us and +1000us (1ms) per wake across 21, 64, 200, 255 shards.
  const std::array<std::size_t, 4> counts = {21U, 64U, 200U, 255U};
  const std::array<std::int64_t, 2> oversleeps = {100, 1000};

  for (const std::size_t total : counts) {
    const auto shards = make_synthetic_shards(total);
    const std::uint32_t pacing_us = fragmenter_pacing_interval(total);
    const LanUdpPacingPlan plan = compute_lan_udp_pacing_plan(total, pacing_us);

    for (const std::int64_t oversleep_us : oversleeps) {
      VirtualPacingHarness h;
      const std::int64_t start_us = h.now_us;
      const auto acc = send_lan_udp_paced_shards(
          shards, total, pacing_us,
          [&](std::size_t idx, std::span<const std::uint8_t> dgram) {
            return h.send_ok(idx, dgram);
          },
          [&]() noexcept { return h.now(); },
          [&](LanPacingTimePoint deadline) {
            h.sleep_until(deadline, oversleep_us);
          });

      CHECK(!acc.failed);
      CHECK(h.sent_indices.size() == total);
      CHECK(h.sent_payloads == shards);
      CHECK(!h.event_is_wait.back());

      // Simulate exact expected non-accumulating deadline trajectory and verify
      // every shard's send time, wait count, and cumulative wait match.
      std::int64_t sim_now = start_us;
      std::size_t expected_waits = 0;
      std::int64_t expected_cum_wait = 0;
      const std::int64_t max_deadline =
          start_us +
          static_cast<std::int64_t>(std::min<std::uint64_t>(
              static_cast<std::uint64_t>(total - 1U) * plan.interval_us,
              deskmate::lan::kLanPacingMaxSpreadUs));

      for (std::size_t i = 0; i < total; ++i) {
        CHECK(h.sent_indices[i] == i);
        if (i > 0U) {
          const std::int64_t dl =
              start_us +
              static_cast<std::int64_t>(std::min<std::uint64_t>(
                  static_cast<std::uint64_t>(i) * plan.interval_us,
                  deskmate::lan::kLanPacingMaxSpreadUs));
          if (sim_now < dl) {
            const std::int64_t wake = dl + oversleep_us;
            expected_cum_wait += (wake - sim_now);
            sim_now = wake;
            ++expected_waits;
          }
        }
        CHECK(h.sent_times_us[i] == sim_now);
      }
      CHECK(h.wait_calls == expected_waits);
      CHECK(h.cumulative_wait_us == expected_cum_wait);
      // Total frame time stays bounded by max_deadline + a single wake's
      // oversleep (never N * oversleep).
      CHECK(h.now_us <= max_deadline + oversleep_us);
    }
  }

  // Send cost < pacing interval (64 shards, interval 11us, send cost 5us):
  // Each wait only sleeps the remaining 6us so total frame time stays 63*11us +
  // last shard's 5us send cost (send cost does not accumulate onto waits).
  {
    const auto shards = make_synthetic_shards(64U);
    const std::uint32_t pacing_us = fragmenter_pacing_interval(64U);  // 11us
    VirtualPacingHarness h;
    const std::int64_t start_us = h.now_us;
    const auto acc = send_lan_udp_paced_shards(
        shards, 64U, pacing_us,
        [&](std::size_t idx, std::span<const std::uint8_t> dgram) {
          return h.send_ok(idx, dgram, /*send_cost_us=*/5);
        },
        [&]() noexcept { return h.now(); },
        [&](LanPacingTimePoint deadline) { h.sleep_until(deadline, 0); });
    CHECK(!acc.failed);
    CHECK(h.wait_calls == 63U);
    CHECK(h.cumulative_wait_us == 63 * (static_cast<std::int64_t>(pacing_us) - 5));
    CHECK(h.sent_times_us[0] == start_us);
    CHECK(h.sent_times_us[63] == start_us + 63 * static_cast<std::int64_t>(pacing_us));
    CHECK(h.now_us == start_us + 63 * static_cast<std::int64_t>(pacing_us) + 5);
    CHECK(!h.event_is_wait.back());
  }

  // Send cost > pacing interval (64 shards, interval 11us, send cost 60us):
  // Already behind every deadline -> zero waits appended.
  {
    const auto shards = make_synthetic_shards(64U);
    const std::uint32_t pacing_us = fragmenter_pacing_interval(64U);  // 11us
    VirtualPacingHarness h;
    const std::int64_t start_us = h.now_us;
    const auto acc = send_lan_udp_paced_shards(
        shards, 64U, pacing_us,
        [&](std::size_t idx, std::span<const std::uint8_t> dgram) {
          return h.send_ok(idx, dgram, /*send_cost_us=*/60);
        },
        [&]() noexcept { return h.now(); },
        [&](LanPacingTimePoint deadline) { h.sleep_until(deadline, 0); });
    CHECK(!acc.failed);
    CHECK(h.wait_calls == 0U);
    CHECK(h.cumulative_wait_us == 0);
    CHECK(h.sent_indices.size() == 64U);
    CHECK(h.now_us == start_us + 64 * 60);
  }
}

void test_udp_pacing_virtual_clock_stall_over_2500us_and_consecutive_frames() {
  using namespace deskmate::platform;

  const auto shards_64 = make_synthetic_shards(64U);
  const auto shards_12 = make_synthetic_shards(12U);
  const std::uint32_t pacing_64 = fragmenter_pacing_interval(64U);  // 11us

  VirtualPacingHarness h;
  const std::int64_t f1_start = h.now_us;

  // Frame 1: single scheduler stall of +3000us (> kLanPacingMaxSpreadUs) on wait #1 (shard 1).
  // All remaining shards 2..63 must be sent immediately with zero further waits.
  const auto acc1 = send_lan_udp_paced_shards(
      shards_64, 64U, pacing_64,
      [&](std::size_t idx, std::span<const std::uint8_t> dgram) {
        return h.send_ok(idx, dgram);
      },
      [&]() noexcept { return h.now(); },
      [&](LanPacingTimePoint deadline) {
        h.sleep_until(deadline, /*oversleep_us=*/3000);
      });
  CHECK(!acc1.failed);
  CHECK(h.wait_calls == 1U);
  CHECK(h.cumulative_wait_us == 3000 + static_cast<std::int64_t>(pacing_64));
  CHECK(h.sent_indices.size() == 64U);
  CHECK(h.sent_times_us[0] == f1_start);
  for (std::size_t i = 1; i < 64U; ++i) {
    CHECK(h.sent_times_us[i] ==
          f1_start + 3000 + static_cast<std::int64_t>(pacing_64));
  }
  CHECK(!h.event_is_wait.back());

  // Frame 2: starts immediately on the same clock right after Frame 1's stall.
  // Must take a fresh independent anchor and pace cleanly without inheriting
  // Frame 1's lateness.
  const std::int64_t f2_start = h.now_us;
  const std::size_t f1_waits = h.wait_calls;
  const std::int64_t f1_cum_wait = h.cumulative_wait_us;
  const std::size_t f1_sent_count = h.sent_indices.size();

  const auto acc2 = send_lan_udp_paced_shards(
      shards_64, 64U, pacing_64,
      [&](std::size_t idx, std::span<const std::uint8_t> dgram) {
        return h.send_ok(idx, dgram);
      },
      [&]() noexcept { return h.now(); },
      [&](LanPacingTimePoint deadline) { h.sleep_until(deadline, 0); });
  CHECK(!acc2.failed);
  CHECK(h.wait_calls - f1_waits == 63U);
  CHECK(h.cumulative_wait_us - f1_cum_wait ==
        63 * static_cast<std::int64_t>(pacing_64));
  CHECK(h.sent_indices.size() - f1_sent_count == 64U);
  CHECK(h.sent_times_us[f1_sent_count] == f2_start);
  CHECK(h.sent_times_us.back() ==
        f2_start + 63 * static_cast<std::int64_t>(pacing_64));
  CHECK(h.now_us == f2_start + 63 * static_cast<std::int64_t>(pacing_64));
  CHECK(!h.event_is_wait.back());

  // Frame 3: small frame (12 shards) uses fast path with zero clock/wait calls.
  const std::size_t f2_now_calls = h.now_calls;
  const std::size_t f2_waits = h.wait_calls;
  const auto acc3 = send_lan_udp_paced_shards(
      shards_12, 12U, fragmenter_pacing_interval(12U),
      [&](std::size_t idx, std::span<const std::uint8_t> dgram) {
        return h.send_ok(idx, dgram);
      },
      [&]() noexcept { return h.now(); },
      [&](LanPacingTimePoint deadline) { h.sleep_until(deadline, 0); });
  CHECK(!acc3.failed);
  CHECK(h.now_calls == f2_now_calls);
  CHECK(h.wait_calls == f2_waits);
}

void test_udp_pacing_virtual_clock_failure_and_short_write_with_fec() {
  using namespace deskmate::platform;
  using namespace deskmate::protocol;

  // Use real LanVideoFragmenter to produce a paced frame (>12 shards) with FEC.
  std::array<std::uint8_t, deskmate::lan::kAeadKeySize> udp_key{};
  udp_key.fill(0x91U);
  deskmate::lan::LanVideoFragmenter fragmenter(
      udp_key, /*session_nonce=*/0x55667788U, /*video_stream_id=*/9U,
      /*key_epoch=*/0U, /*max_shard_payload=*/1200U);

  std::vector<std::uint8_t> idr_frame(20000U, 0x44U);
  idr_frame[0] = 0x00;
  idr_frame[1] = 0x00;
  idr_frame[2] = 0x00;
  idr_frame[3] = 0x01;
  idr_frame[4] = 0x65;

  const auto frag = fragmenter.fragment_and_encrypt(
      idr_frame, /*frame_seq=*/1U, /*timestamp_us=*/10000U,
      /*is_keyframe=*/true, /*is_recovery_idr=*/false, /*loss_ppm=*/0U,
      LanFecMode::High);
  CHECK(frag.status == deskmate::lan::LanFragmentStatus::Ok);
  CHECK(frag.data_shards == 17U);
  CHECK(frag.parity_shards >= 4U);
  CHECK(frag.datagrams.size() > deskmate::lan::kLanPacingShardThreshold);
  CHECK(frag.pacing_interval_us > 0U);

  // Case A: WouldBlock on data shard #5 -> stops immediately, no wait after
  // shard #5, fallback & accounting exact.
  {
    VirtualPacingHarness h;
    const auto acc = send_lan_udp_paced_shards(
        frag.datagrams, frag.data_shards, frag.pacing_interval_us,
        [&](std::size_t idx, std::span<const std::uint8_t> dgram) -> IoResult {
          if (idx == 5U) {
            h.sent_indices.push_back(idx);
            h.sent_times_us.push_back(h.now_us);
            h.event_is_wait.push_back(false);
            return {IoStatus::WouldBlock, 0U};
          }
          return h.send_ok(idx, dgram);
        },
        [&]() noexcept { return h.now(); },
        [&](LanPacingTimePoint deadline) { h.sleep_until(deadline, 0); });

    LanLinkMetrics metrics{};
    metrics.udp_frames_sent = 4U;
    CHECK(finalize_lan_udp_frame_send_accounting(metrics, acc, frag.data_shards) ==
          LanVideoSendOutcome::FallbackToTcp);
    CHECK(h.sent_indices.size() == 6U);  // 0..4 ok, 5 WouldBlock
    CHECK(h.wait_calls == 5U);           // waits before shards 1..5 only
    CHECK(!h.event_is_wait.back());      // no wait after failure
    std::uint64_t expected_bytes = 0;
    for (std::size_t i = 0; i < 5U; ++i) {
      expected_bytes += frag.datagrams[i].size();
    }
    CHECK(metrics.udp_frames_sent == 4U);
    CHECK(metrics.udp_frames_failed == 1U);
    CHECK(metrics.fallback_attempts == 1U);
    CHECK(metrics.fallback_send_error_frames == 1U);
    CHECK(metrics.udp_datagrams_sent == 5U);
    CHECK(metrics.udp_bytes_sent == expected_bytes);
    CHECK(metrics.udp_data_bytes_sent == expected_bytes);
    CHECK(metrics.udp_fec_bytes_sent == 0U);
    CHECK(metrics.udp_partial_bytes_sent == 0U);
  }

  // Case B: Short write on first FEC shard (index == data_shards) -> stops
  // immediately, no wait after short write, exact data/FEC/partial accounting.
  {
    VirtualPacingHarness h;
    constexpr std::size_t kPartialFecBytes = 41U;
    const auto acc = send_lan_udp_paced_shards(
        frag.datagrams, frag.data_shards, frag.pacing_interval_us,
        [&](std::size_t idx, std::span<const std::uint8_t> dgram) -> IoResult {
          if (idx == frag.data_shards) {
            h.sent_indices.push_back(idx);
            h.sent_times_us.push_back(h.now_us);
            h.event_is_wait.push_back(false);
            return {IoStatus::Ok, kPartialFecBytes};
          }
          return h.send_ok(idx, dgram);
        },
        [&]() noexcept { return h.now(); },
        [&](LanPacingTimePoint deadline) { h.sleep_until(deadline, 0); });

    LanLinkMetrics metrics{};
    metrics.udp_frames_sent = 7U;
    CHECK(finalize_lan_udp_frame_send_accounting(metrics, acc, frag.data_shards) ==
          LanVideoSendOutcome::FallbackToTcp);
    CHECK(h.sent_indices.size() == frag.data_shards + 1U);
    CHECK(h.wait_calls == frag.data_shards);
    CHECK(!h.event_is_wait.back());

    std::uint64_t expected_data_bytes = 0;
    for (std::size_t i = 0; i < frag.data_shards; ++i) {
      expected_data_bytes += frag.datagrams[i].size();
    }
    CHECK(metrics.udp_frames_sent == 7U);
    CHECK(metrics.udp_frames_failed == 1U);
    CHECK(metrics.fallback_attempts == 1U);
    CHECK(metrics.fallback_send_error_frames == 1U);
    CHECK(metrics.udp_datagrams_sent == frag.data_shards);
    CHECK(metrics.udp_data_bytes_sent == expected_data_bytes);
    CHECK(metrics.udp_fec_bytes_sent == kPartialFecBytes);
    CHECK(metrics.udp_partial_bytes_sent == kPartialFecBytes);
    CHECK(metrics.udp_bytes_sent == expected_data_bytes + kPartialFecBytes);
  }

  // Case C: IoStatus::Error on second FEC shard -> data + first FEC shard
  // accounted, stops immediately with no further sends or waits.
  {
    VirtualPacingHarness h;
    const std::size_t fail_idx = frag.data_shards + 1U;
    const auto acc = send_lan_udp_paced_shards(
        frag.datagrams, frag.data_shards, frag.pacing_interval_us,
        [&](std::size_t idx, std::span<const std::uint8_t> dgram) -> IoResult {
          if (idx == fail_idx) {
            h.sent_indices.push_back(idx);
            h.sent_times_us.push_back(h.now_us);
            h.event_is_wait.push_back(false);
            return {IoStatus::Error, 0U};
          }
          return h.send_ok(idx, dgram);
        },
        [&]() noexcept { return h.now(); },
        [&](LanPacingTimePoint deadline) { h.sleep_until(deadline, 0); });

    LanLinkMetrics metrics{};
    CHECK(finalize_lan_udp_frame_send_accounting(metrics, acc, frag.data_shards) ==
          LanVideoSendOutcome::FallbackToTcp);
    CHECK(h.sent_indices.size() == fail_idx + 1U);
    CHECK(h.wait_calls == fail_idx);
    CHECK(!h.event_is_wait.back());

    std::uint64_t expected_data_bytes = 0;
    for (std::size_t i = 0; i < frag.data_shards; ++i) {
      expected_data_bytes += frag.datagrams[i].size();
    }
    const std::uint64_t expected_fec_bytes = frag.datagrams[frag.data_shards].size();
    CHECK(metrics.udp_frames_sent == 0U);
    CHECK(metrics.udp_frames_failed == 1U);
    CHECK(metrics.fallback_attempts == 1U);
    CHECK(metrics.fallback_send_error_frames == 1U);
    CHECK(metrics.udp_datagrams_sent == frag.data_shards + 1U);
    CHECK(metrics.udp_data_bytes_sent == expected_data_bytes);
    CHECK(metrics.udp_fec_bytes_sent == expected_fec_bytes);
    CHECK(metrics.udp_bytes_sent == expected_data_bytes + expected_fec_bytes);
    CHECK(metrics.udp_partial_bytes_sent == 0U);
  }
}

void test_lan_udp_fallback_diagnostics_lifecycle_and_conservation() {
  using namespace deskmate::platform;
  using namespace deskmate::protocol;

  std::array<std::uint8_t, deskmate::lan::kAeadKeySize> udp_key{};
  udp_key.fill(0x5AU);
  const std::string key_hex = deskmate::lan::hex_encode(udp_key);
  std::vector<std::uint8_t> small_frame(64U, 0x11U);
  small_frame[0] = 0x00;
  small_frame[1] = 0x00;
  small_frame[2] = 0x00;
  small_frame[3] = 0x01;
  small_frame[4] = 0x65;
  constexpr std::uint64_t t0 = 1'000'000'000ULL;

  // 1. Host 600ms timeout triggered by pump_bind_packets(), then send_video_frame(),
  //    then client explicit fallback flag notification, then late bind, then stream switch.
  {
    LanUdpVideoSender sender(udp_key, 0x11223344U);
    CHECK(sender.start(0, true, "127.0.0.1"));
    LanVideoConfigMessage cfg{};
    cfg.video_stream_id = 1;
    cfg.key_epoch = 0;
    cfg.udp_port = 40000;
    cfg.max_shard_payload = 1200;
    const auto ack = sender.handle_video_config(cfg, t0);
    CHECK((ack.flags & kLanVideoConfigFlagAck) != 0);
    CHECK((ack.flags & kLanVideoConfigFlagFallbackTcp) == 0);
    auto m = sender.metrics();
    CHECK(m.udp_open);
    CHECK(m.udp_state == LanUdpState::AwaitingBind);
    CHECK(m.config_received_events == 1U);
    CHECK(m.config_ack_events == 1U);
    CHECK(m.first_fallback_reason == LanUdpFallbackReason::None);

    // 599ms: strictly before timeout.
    (void)sender.pump_bind_packets(t0 + kLanUdpBindTimeoutNs - 1ULL);
    m = sender.metrics();
    CHECK(!m.fallback_tcp);
    CHECK(m.host_bind_timeout_events == 0U);
    CHECK(m.udp_state == LanUdpState::AwaitingBind);

    // 600ms: timeout fires via pump_bind_packets exactly once.
    (void)sender.pump_bind_packets(t0 + kLanUdpBindTimeoutNs);
    m = sender.metrics();
    CHECK(m.fallback_tcp);
    CHECK(m.udp_state == LanUdpState::FallbackHostBindTimeout);
    CHECK(m.first_fallback_reason == LanUdpFallbackReason::HostBindTimeout);
    CHECK(m.latest_fallback_reason == LanUdpFallbackReason::HostBindTimeout);
    CHECK(m.host_bind_timeout_events == 1U);
    CHECK(m.host_bind_timeout_path == LanUdpBindTimeoutPath::PumpBindPackets);
    CHECK(m.has_host_bind_timeout_ns);
    CHECK(m.host_bind_timeout_ns == t0 + kLanUdpBindTimeoutNs);

    // send_video_frame at 610ms must NOT double-count host timeout.
    CHECK(sender.send_video_frame(small_frame, 1000, true, false,
                                  t0 + kLanUdpBindTimeoutNs + 10'000'000ULL) ==
          LanVideoSendOutcome::FallbackToTcp);
    m = sender.metrics();
    CHECK(m.host_bind_timeout_events == 1U);
    CHECK(m.fallback_config_frames == 1U);
    CHECK(m.fallback_host_bind_timeout_frames == 1U);
    CHECK(m.fallback_client_flag_frames == 0U);
    CHECK(m.fallback_udp_open_failed_frames == 0U);

    // Subsequent client explicit FallbackTcp notification at 1200ms on same stream.
    LanVideoConfigMessage client_fb = cfg;
    client_fb.flags = kLanVideoConfigFlagFallbackTcp;
    (void)sender.handle_video_config(client_fb, t0 + 1'200'000'000ULL);
    m = sender.metrics();
    CHECK(m.client_fallback_flag_events == 1U);
    CHECK(m.client_fallback_flag_after_fallback_events == 1U);
    CHECK(m.first_fallback_reason == LanUdpFallbackReason::HostBindTimeout);
    CHECK(m.latest_fallback_reason == LanUdpFallbackReason::ClientFallbackTcpFlag);
    CHECK(m.first_fallback_ns == t0 + kLanUdpBindTimeoutNs);
    CHECK(m.latest_fallback_ns == t0 + 1'200'000'000ULL);
    CHECK(m.udp_state == LanUdpState::FallbackHostBindTimeout);

    // Late bind packet arrives at 1500ms after fallback.
    UdpSocket client;
    CHECK(client.bind(0, false, "127.0.0.1"));
    const auto bind_pkt = build_udp_bind_packet(udp_key, 0x11223344U);
    CHECK(client.send_to(bind_pkt, "127.0.0.1", sender.local_port(), true)
              .status == IoStatus::Ok);
    bool bound = false;
    for (int i = 0; i < 50 && !bound; ++i) {
      bound = sender.pump_bind_packets(t0 + 1'500'000'000ULL);
      if (!bound) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
      }
    }
    CHECK(bound);
    m = sender.metrics();
    CHECK(m.udp_bound);
    CHECK(m.fallback_tcp);  // Behavior unchanged.
    CHECK(m.bind_verified_events == 1U);
    CHECK(m.late_bind_events == 1U);
    CHECK(m.has_late_bind_ns);
    CHECK(m.late_bind_ns == t0 + 1'500'000'000ULL);
    CHECK(m.udp_state == LanUdpState::LateBindAfterFallback);

    const std::string diag_text = format_lan_udp_diagnostics(m);
    CHECK(diag_text.find("state=late_bind_after_fallback") != std::string::npos);
    CHECK(diag_text.find("firstFb=host_bind_timeout") != std::string::npos);
    CHECK(diag_text.find("latestFb=client_fallback_tcp_flag") != std::string::npos);
    CHECK(diag_text.find("timeoutPath=pump_bind_packets") != std::string::npos);
    CHECK(diag_text.find("clientFlag=1") != std::string::npos);
    CHECK(diag_text.find("clientFlagAfterFb=1") != std::string::npos);
    CHECK(diag_text.find("hostTimeout=1") != std::string::npos);
    CHECK(diag_text.find("lateBind=1") != std::string::npos);
    CHECK(diag_text.find(key_hex) == std::string::npos);  // No key leakage.

    // Stream change (1 -> 2) clears per-stream diagnostics cleanly.
    LanVideoConfigMessage stream2 = cfg;
    stream2.video_stream_id = 2;
    stream2.key_epoch = 1;
    stream2.flags = 0;
    (void)sender.handle_video_config(stream2, t0 + 2'000'000'000ULL);
    const auto m2 = sender.metrics();
    CHECK(m2.host_bind_timeout_events == 0U);
    CHECK(m2.client_fallback_flag_events == 0U);
    CHECK(m2.client_fallback_flag_after_fallback_events == 0U);
    CHECK(m2.late_bind_events == 0U);
    CHECK(m2.first_fallback_reason == LanUdpFallbackReason::None);
    CHECK(m2.fallback_config_frames == 0U);
    CHECK(m2.fallback_host_bind_timeout_frames == 0U);
    CHECK(m2.diag_video_stream_id == 2U);
    CHECK(m2.diag_key_epoch == 1U);
    CHECK(m2.udp_state == LanUdpState::UdpBound);
  }

  // 2. Host 600ms timeout triggered by send_video_frame() FIRST, then pump_bind_packets().
  {
    LanUdpVideoSender sender(udp_key, 0x22334455U);
    CHECK(sender.start(0, true, "127.0.0.1"));
    LanVideoConfigMessage cfg{};
    cfg.video_stream_id = 1;
    cfg.udp_port = 40001;
    (void)sender.handle_video_config(cfg, t0);
    CHECK(sender.send_video_frame(small_frame, 1000, true, false,
                                  t0 + kLanUdpBindTimeoutNs - 1ULL) ==
          LanVideoSendOutcome::FallbackToTcp);
    CHECK(sender.metrics().fallback_no_bind_frames == 1U);
    CHECK(sender.metrics().fallback_config_frames == 0U);
    CHECK(sender.metrics().host_bind_timeout_events == 0U);

    CHECK(sender.send_video_frame(small_frame, 2000, true, false,
                                  t0 + kLanUdpBindTimeoutNs) ==
          LanVideoSendOutcome::FallbackToTcp);
    (void)sender.pump_bind_packets(t0 + kLanUdpBindTimeoutNs + 50'000'000ULL);
    const auto m = sender.metrics();
    CHECK(m.host_bind_timeout_events == 1U);
    CHECK(m.host_bind_timeout_path == LanUdpBindTimeoutPath::SendVideoFrame);
    CHECK(m.fallback_no_bind_frames == 1U);
    CHECK(m.fallback_config_frames == 1U);
    CHECK(m.fallback_host_bind_timeout_frames == 1U);
    CHECK(m.fallback_attempts == 2U);
  }

  // 3. Client explicit FallbackTcp flag FIRST, repeated, then pump past 600ms.
  {
    LanUdpVideoSender sender(udp_key, 0x33445566U);
    CHECK(sender.start(0, true, "127.0.0.1"));
    LanVideoConfigMessage cfg{};
    cfg.video_stream_id = 1;
    cfg.udp_port = 40002;
    (void)sender.handle_video_config(cfg, t0);
    cfg.flags = kLanVideoConfigFlagFallbackTcp;
    (void)sender.handle_video_config(cfg, t0 + 100'000'000ULL);
    (void)sender.handle_video_config(cfg, t0 + 200'000'000ULL);
    (void)sender.pump_bind_packets(t0 + 700'000'000ULL);
    CHECK(sender.send_video_frame(small_frame, 1000, true, false,
                                  t0 + 800'000'000ULL) ==
          LanVideoSendOutcome::FallbackToTcp);
    const auto m = sender.metrics();
    CHECK(m.udp_state == LanUdpState::FallbackClientFlag);
    CHECK(m.first_fallback_reason == LanUdpFallbackReason::ClientFallbackTcpFlag);
    CHECK(m.client_fallback_flag_events == 2U);
    CHECK(m.client_fallback_flag_after_fallback_events == 1U);
    CHECK(m.host_bind_timeout_events == 0U);
    CHECK(m.first_fallback_ns == t0 + 100'000'000ULL);
    CHECK(m.latest_fallback_ns == t0 + 200'000'000ULL);
    CHECK(m.fallback_config_frames == 1U);
    CHECK(m.fallback_client_flag_frames == 1U);
    CHECK(m.fallback_host_bind_timeout_frames == 0U);
  }

  // 4. Local UDP open failure (invalid bind IP) vs pre-config and post-config sends.
  {
    LanUdpVideoSender sender(udp_key, 0x44556677U);
    CHECK(!sender.start(0, true, "256.256.256.256"));
    auto m = sender.metrics();
    CHECK(!m.udp_open);
    CHECK(m.udp_open_failed_events == 1U);
    CHECK(m.udp_state == LanUdpState::UdpOpenFailed);
    CHECK(m.first_fallback_reason == LanUdpFallbackReason::LocalUdpOpenFailed);

    // Pre-config frame keeps fallback_no_bind_frames legacy semantics.
    CHECK(sender.send_video_frame(small_frame, 1000, true, false, t0) ==
          LanVideoSendOutcome::FallbackToTcp);
    m = sender.metrics();
    CHECK(m.fallback_no_bind_frames == 1U);
    CHECK(m.fallback_config_frames == 0U);
    CHECK(m.fallback_udp_open_failed_frames == 1U);

    // Config without FallbackTcp still returns ACK with FallbackTcp flag.
    LanVideoConfigMessage cfg{};
    cfg.video_stream_id = 1;
    cfg.udp_port = 40003;
    const auto ack = sender.handle_video_config(cfg, t0 + 10'000'000ULL);
    CHECK((ack.flags & kLanVideoConfigFlagFallbackTcp) != 0);
    m = sender.metrics();
    CHECK(m.udp_state == LanUdpState::UdpOpenFailed);
    CHECK(m.first_fallback_reason == LanUdpFallbackReason::LocalUdpOpenFailed);
    CHECK(m.client_fallback_flag_events == 0U);
  }

  // 5. Normal bind + duplicate same-stream config + first UDP sent + reset_stream_metrics().
  {
    LanUdpVideoSender sender(udp_key, 0x55667788U);
    CHECK(sender.start(0, true, "127.0.0.1"));
    UdpSocket client;
    CHECK(client.bind(0, false, "127.0.0.1"));
    LanVideoConfigMessage cfg{};
    cfg.video_stream_id = 5;
    cfg.udp_port = client.local_port();
    (void)sender.handle_video_config(cfg, t0);
    (void)sender.handle_video_config(cfg, t0 + 10'000'000ULL);
    const auto bind_pkt = build_udp_bind_packet(udp_key, 0x55667788U);
    CHECK(client.send_to(bind_pkt, "127.0.0.1", sender.local_port(), true)
              .status == IoStatus::Ok);
    bool bound = false;
    for (int i = 0; i < 50 && !bound; ++i) {
      bound = sender.pump_bind_packets(t0 + 20'000'000ULL);
      if (!bound) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
      }
    }
    CHECK(bound);
    CHECK(sender.metrics().udp_state == LanUdpState::UdpBound);
    CHECK(sender.metrics().config_received_events == 2U);
    CHECK(sender.metrics().config_ack_events == 2U);
    CHECK(sender.metrics().bind_verified_events == 1U);
    CHECK(sender.metrics().late_bind_events == 0U);
    CHECK(sender.metrics().first_fallback_reason == LanUdpFallbackReason::None);
    CHECK(sender.send_video_frame(small_frame, 1000, true, false,
                                  t0 + 30'000'000ULL) ==
          LanVideoSendOutcome::UdpSent);
    auto m_active = sender.metrics();
    CHECK(m_active.udp_state == LanUdpState::UdpActive);
    CHECK(m_active.has_first_udp_sent_ns);
    CHECK(m_active.first_udp_sent_ns == t0 + 30'000'000ULL);
    CHECK(m_active.udp_frames_sent == 1U);
    const std::string active_text = format_lan_udp_diagnostics(m_active);
    CHECK(active_text.find("state=udp_active") != std::string::npos);
    CHECK(active_text.find("firstUdpMs=30.0") != std::string::npos);
    CHECK(active_text.find("cfgRx=2") != std::string::npos);
    CHECK(active_text.find("cfgAck=2") != std::string::npos);
    CHECK(active_text.find(key_hex) == std::string::npos);

    // Direct reset_stream_metrics() clears diagnostic counters and preserves ABR/link state.
    LanTransportFeedbackMessage fb{};
    fb.rtt_us = 12345;
    fb.jitter_us = 678;
    fb.loss_ppm = 1000;
    fb.rx_bitrate_kbps = 20000;
    (void)sender.on_transport_feedback(fb);
    const auto target_before = sender.metrics().target_bitrate_kbps;
    sender.reset_stream_metrics();
    const auto m_reset = sender.metrics();
    CHECK(m_reset.udp_frames_sent == 0U);
    CHECK(m_reset.config_received_events == 0U);
    CHECK(m_reset.config_ack_events == 0U);
    CHECK(m_reset.bind_verified_events == 0U);
    CHECK(!m_reset.has_first_udp_sent_ns);
    CHECK(m_reset.udp_bound);
    CHECK(!m_reset.fallback_tcp);
    CHECK(m_reset.rtt_us == 12345U);
    CHECK(m_reset.jitter_us == 678U);
    CHECK(m_reset.loss_ppm == 1000U);
    CHECK(m_reset.rx_bitrate_kbps == 20000U);
    CHECK(m_reset.target_bitrate_kbps == target_before);
  }

  // 6. Common non-zero connection origin alignment (+4500ms cfg, +5100ms host
  //    timeout, +5700ms client flag) and timestamp zero support.
  {
    LanUdpVideoSender sender(udp_key, 0x66778899U);
    CHECK(sender.start(0, true, "127.0.0.1"));
    constexpr std::uint64_t kConnOriginNs = 10'000'000'000ULL;
    LanVideoConfigMessage cfg{};
    cfg.video_stream_id = 7;
    cfg.key_epoch = 0;
    cfg.udp_port = 40007;
    (void)sender.handle_video_config(cfg, kConnOriginNs + 4'500'000'000ULL);
    (void)sender.pump_bind_packets(kConnOriginNs + 5'100'000'000ULL);
    LanVideoConfigMessage client_fb = cfg;
    client_fb.flags = kLanVideoConfigFlagFallbackTcp;
    (void)sender.handle_video_config(client_fb, kConnOriginNs + 5'700'000'000ULL);
    const auto m = sender.metrics();
    CHECK(m.has_first_config_received_ns);
    CHECK(m.first_config_received_ns == kConnOriginNs + 4'500'000'000ULL);
    CHECK(m.last_config_received_ns == kConnOriginNs + 5'700'000'000ULL);
    CHECK(m.has_first_config_ack_generated_ns);
    CHECK(m.first_config_ack_generated_ns == kConnOriginNs + 4'500'000'000ULL);
    CHECK(m.last_config_ack_ns == kConnOriginNs + 5'700'000'000ULL);
    CHECK(m.first_fallback_reason == LanUdpFallbackReason::HostBindTimeout);
    CHECK(m.active_fallback_reason == LanUdpFallbackReason::HostBindTimeout);
    CHECK(m.latest_fallback_reason ==
          LanUdpFallbackReason::ClientFallbackTcpFlag);
    const std::string aligned =
        format_lan_udp_diagnostics(m, true, kConnOriginNs);
    std::cout << "[R1-DIAG] aligned-origin: " << aligned << "\n";
    CHECK(aligned.find("firstCfgMs=4500.0") != std::string::npos);
    CHECK(aligned.find("cfgMs=5700.0") != std::string::npos);
    CHECK(aligned.find("firstAckGenMs=4500.0") != std::string::npos);
    CHECK(aligned.find("ackGenMs=5700.0") != std::string::npos);
    CHECK(aligned.find("firstFb=host_bind_timeout") != std::string::npos);
    CHECK(aligned.find("activeFb=host_bind_timeout") != std::string::npos);
    CHECK(aligned.find("latestFb=client_fallback_tcp_flag") !=
          std::string::npos);
    CHECK(aligned.find("firstFbMs=5100.0") != std::string::npos);
    CHECK(aligned.find("timeoutMs=5100.0") != std::string::npos);
    CHECK(aligned.find("latestFbMs=5700.0") != std::string::npos);
    CHECK(aligned.find(key_hex) == std::string::npos);

    // Stream change preserves connection origin (standalone default mode too).
    LanVideoConfigMessage s8 = cfg;
    s8.video_stream_id = 8;
    s8.key_epoch = 1;
    s8.flags = 0;
    (void)sender.handle_video_config(s8, kConnOriginNs + 6'200'000'000ULL);
    const auto m8 = sender.metrics();
    CHECK(m8.has_diag_origin_ns);
    CHECK(m8.diag_origin_ns == kConnOriginNs + 4'500'000'000ULL);
    const std::string s8_aligned =
        format_lan_udp_diagnostics(m8, true, kConnOriginNs);
    CHECK(s8_aligned.find("firstCfgMs=6200.0") != std::string::npos);
    CHECK(s8_aligned.find("firstAckGenMs=6200.0") != std::string::npos);

    // Timestamp zero validity bit support.
    LanUdpVideoSender zero_sender(udp_key, 0x77889900U);
    CHECK(zero_sender.start(0, true, "127.0.0.1"));
    (void)zero_sender.handle_video_config(cfg, 0ULL);
    const auto mz = zero_sender.metrics();
    CHECK(mz.has_diag_origin_ns && mz.diag_origin_ns == 0ULL);
    CHECK(mz.has_first_config_received_ns && mz.first_config_received_ns == 0ULL);
    CHECK(mz.has_first_config_ack_generated_ns &&
          mz.first_config_ack_generated_ns == 0ULL);
    const std::string ztext = format_lan_udp_diagnostics(mz);
    CHECK(ztext.find("firstCfgMs=0.0") != std::string::npos);
    CHECK(ztext.find("firstAckGenMs=0.0") != std::string::npos);
  }

  // 7. Same-stream client fallback -> re-negotiate UDP -> timeout (round 1) ->
  //    re-negotiate UDP -> timeout (round 2) without pump/send double-count;
  //    and host timeout -> reset_stream_metrics() -> continued fallback frames.
  {
    LanUdpVideoSender sender(udp_key, 0x8899AABB);
    CHECK(sender.start(0, true, "127.0.0.1"));
    constexpr std::uint64_t kOrigin = 20'000'000'000ULL;
    LanVideoConfigMessage cfg{};
    cfg.video_stream_id = 3;
    cfg.key_epoch = 0;
    cfg.udp_port = 40009;
    cfg.flags = kLanVideoConfigFlagFallbackTcp;
    (void)sender.handle_video_config(cfg, kOrigin + 100'000'000ULL);
    CHECK(sender.metrics().first_fallback_reason ==
          LanUdpFallbackReason::ClientFallbackTcpFlag);
    CHECK(sender.metrics().active_fallback_reason ==
          LanUdpFallbackReason::ClientFallbackTcpFlag);
    CHECK(sender.send_video_frame(small_frame, 1000, true, false,
                                  kOrigin + 110'000'000ULL) ==
          LanVideoSendOutcome::FallbackToTcp);
    CHECK(sender.metrics().fallback_client_flag_frames == 1U);
    CHECK(sender.metrics().fallback_host_bind_timeout_frames == 0U);

    // Same-stream re-negotiate UDP (clears active episode & timeout latch).
    cfg.flags = 0;
    (void)sender.handle_video_config(cfg, kOrigin + 200'000'000ULL);
    CHECK(!sender.is_fallback_tcp());
    CHECK(sender.metrics().active_fallback_reason ==
          LanUdpFallbackReason::None);
    CHECK(sender.metrics().udp_state == LanUdpState::AwaitingBind);
    CHECK(sender.metrics().first_fallback_reason ==
          LanUdpFallbackReason::ClientFallbackTcpFlag);

    // Timeout round 1 via pump_bind_packets, then send_video_frame must NOT double-count.
    (void)sender.pump_bind_packets(kOrigin + 800'000'000ULL);
    CHECK(sender.send_video_frame(small_frame, 2000, true, false,
                                  kOrigin + 810'000'000ULL) ==
          LanVideoSendOutcome::FallbackToTcp);
    auto m1 = sender.metrics();
    CHECK(m1.host_bind_timeout_events == 1U);
    CHECK(m1.first_fallback_reason ==
          LanUdpFallbackReason::ClientFallbackTcpFlag);
    CHECK(m1.active_fallback_reason == LanUdpFallbackReason::HostBindTimeout);
    CHECK(m1.latest_fallback_reason == LanUdpFallbackReason::HostBindTimeout);
    CHECK(m1.udp_state == LanUdpState::FallbackHostBindTimeout);
    CHECK(m1.fallback_config_frames == 2U);
    CHECK(m1.fallback_client_flag_frames == 1U);
    CHECK(m1.fallback_host_bind_timeout_frames == 1U);

    // Same-stream re-negotiate UDP again -> timeout round 2 via send_video_frame.
    cfg.flags = 0;
    (void)sender.handle_video_config(cfg, kOrigin + 1'000'000'000ULL);
    CHECK(sender.send_video_frame(small_frame, 3000, true, false,
                                  kOrigin + 1'600'000'000ULL) ==
          LanVideoSendOutcome::FallbackToTcp);
    (void)sender.pump_bind_packets(kOrigin + 1'610'000'000ULL);
    auto m2 = sender.metrics();
    CHECK(m2.host_bind_timeout_events == 2U);
    CHECK(m2.host_bind_timeout_path == LanUdpBindTimeoutPath::SendVideoFrame);
    CHECK(m2.active_fallback_reason == LanUdpFallbackReason::HostBindTimeout);
    CHECK(m2.udp_state == LanUdpState::FallbackHostBindTimeout);
    CHECK(m2.fallback_config_frames == 3U);
    CHECK(m2.fallback_client_flag_frames == 1U);
    CHECK(m2.fallback_host_bind_timeout_frames == 2U);
    std::cout << "[R1-DIAG] same-stream-reneg-timeout-x2: "
              << format_lan_udp_diagnostics(m2, true, kOrigin) << "\n";

    // reset_stream_metrics() while still fallback_tcp_ (HostBindTimeout):
    // must keep active_fallback_reason & state & frame breakdown accurate.
    sender.reset_stream_metrics();
    CHECK(sender.send_video_frame(small_frame, 4000, true, false,
                                  kOrigin + 1'700'000'000ULL) ==
          LanVideoSendOutcome::FallbackToTcp);
    (void)sender.pump_bind_packets(kOrigin + 1'710'000'000ULL);
    auto mr = sender.metrics();
    CHECK(mr.fallback_tcp);
    CHECK(mr.active_fallback_reason == LanUdpFallbackReason::HostBindTimeout);
    CHECK(mr.udp_state == LanUdpState::FallbackHostBindTimeout);
    CHECK(mr.host_bind_timeout_events == 0U);  // Reset cleared historical counter, latch prevented re-count.
    CHECK(mr.fallback_config_frames == 1U);
    CHECK(mr.fallback_host_bind_timeout_frames == 1U);
    CHECK(mr.fallback_client_flag_frames == 0U);
    std::cout << "[R1-DIAG] post-reset-still-fallback: "
              << format_lan_udp_diagnostics(mr, true, kOrigin) << "\n";
  }
}

void test_stream_change_first_client_fallback_flag_isolated() {
  using namespace deskmate::platform;
  using namespace deskmate::protocol;

  std::array<std::uint8_t, deskmate::lan::kAeadKeySize> udp_key{};
  udp_key.fill(0x4DU);
  constexpr std::uint64_t kOrigin = 30'000'000'000ULL;

  // Case A: Old stream hit host 600ms timeout -> switch video_stream_id with
  // first config carrying FallbackTcp flag -> second flag on new stream.
  {
    LanUdpVideoSender sender(udp_key, 0x13579BDFU);
    CHECK(sender.start(0, true, "127.0.0.1"));
    LanVideoConfigMessage s1{};
    s1.video_stream_id = 1;
    s1.key_epoch = 0;
    s1.udp_port = 40011;
    (void)sender.handle_video_config(s1, kOrigin);
    (void)sender.pump_bind_packets(kOrigin + kLanUdpBindTimeoutNs);
    CHECK(sender.is_fallback_tcp());
    CHECK(sender.metrics().active_fallback_reason ==
          LanUdpFallbackReason::HostBindTimeout);

    LanVideoConfigMessage s2{};
    s2.video_stream_id = 2;
    s2.key_epoch = 0;
    s2.flags = kLanVideoConfigFlagFallbackTcp;
    (void)sender.handle_video_config(s2, kOrigin + 700'000'000ULL);
    const auto m1 = sender.metrics();
    std::cout << "[R2-DIAG] switch-stream-id-first-flag: clientFlag="
              << m1.client_fallback_flag_events
              << " clientFlagAfterFb="
              << m1.client_fallback_flag_after_fallback_events
              << " firstFb=" << lan_udp_fallback_reason_name(m1.first_fallback_reason)
              << " activeFb=" << lan_udp_fallback_reason_name(m1.active_fallback_reason)
              << "\n";
    CHECK(m1.client_fallback_flag_events == 1U);
    CHECK(m1.client_fallback_flag_after_fallback_events == 0U);
    CHECK(m1.first_fallback_reason ==
          LanUdpFallbackReason::ClientFallbackTcpFlag);
    CHECK(m1.active_fallback_reason ==
          LanUdpFallbackReason::ClientFallbackTcpFlag);
    CHECK(m1.udp_state == LanUdpState::FallbackClientFlag);

    (void)sender.handle_video_config(s2, kOrigin + 800'000'000ULL);
    const auto m2 = sender.metrics();
    CHECK(m2.client_fallback_flag_events == 2U);
    CHECK(m2.client_fallback_flag_after_fallback_events == 1U);
    CHECK(m2.first_fallback_reason ==
          LanUdpFallbackReason::ClientFallbackTcpFlag);
    CHECK(m2.active_fallback_reason ==
          LanUdpFallbackReason::ClientFallbackTcpFlag);
  }

  // Case B: Old stream in client TCP fallback -> switch key_epoch only with
  // first config carrying FallbackTcp flag -> second flag on new epoch.
  {
    LanUdpVideoSender sender(udp_key, 0x2468ACE0U);
    CHECK(sender.start(0, true, "127.0.0.1"));
    LanVideoConfigMessage e0{};
    e0.video_stream_id = 5;
    e0.key_epoch = 0;
    e0.flags = kLanVideoConfigFlagFallbackTcp;
    (void)sender.handle_video_config(e0, kOrigin);
    CHECK(sender.is_fallback_tcp());
    CHECK(sender.metrics().active_fallback_reason ==
          LanUdpFallbackReason::ClientFallbackTcpFlag);

    LanVideoConfigMessage e1 = e0;
    e1.key_epoch = 1;
    (void)sender.handle_video_config(e1, kOrigin + 200'000'000ULL);
    const auto m1 = sender.metrics();
    std::cout << "[R2-DIAG] switch-key-epoch-first-flag: clientFlag="
              << m1.client_fallback_flag_events
              << " clientFlagAfterFb="
              << m1.client_fallback_flag_after_fallback_events
              << " firstFb=" << lan_udp_fallback_reason_name(m1.first_fallback_reason)
              << " activeFb=" << lan_udp_fallback_reason_name(m1.active_fallback_reason)
              << "\n";
    CHECK(m1.client_fallback_flag_events == 1U);
    CHECK(m1.client_fallback_flag_after_fallback_events == 0U);
    CHECK(m1.first_fallback_reason ==
          LanUdpFallbackReason::ClientFallbackTcpFlag);
    CHECK(m1.active_fallback_reason ==
          LanUdpFallbackReason::ClientFallbackTcpFlag);

    (void)sender.handle_video_config(e1, kOrigin + 300'000'000ULL);
    const auto m2 = sender.metrics();
    CHECK(m2.client_fallback_flag_events == 2U);
    CHECK(m2.client_fallback_flag_after_fallback_events == 1U);
  }

  // Case C: Same-stream host timeout followed by client flag still counts as follow-up.
  {
    LanUdpVideoSender sender(udp_key, 0x11112222U);
    CHECK(sender.start(0, true, "127.0.0.1"));
    LanVideoConfigMessage cfg{};
    cfg.video_stream_id = 9;
    cfg.key_epoch = 0;
    cfg.udp_port = 40012;
    (void)sender.handle_video_config(cfg, kOrigin);
    (void)sender.pump_bind_packets(kOrigin + kLanUdpBindTimeoutNs);
    cfg.flags = kLanVideoConfigFlagFallbackTcp;
    (void)sender.handle_video_config(cfg, kOrigin + 1'200'000'000ULL);
    const auto m = sender.metrics();
    std::cout << "[R2-DIAG] same-stream-timeout-then-flag: clientFlag="
              << m.client_fallback_flag_events
              << " clientFlagAfterFb="
              << m.client_fallback_flag_after_fallback_events
              << " firstFb=" << lan_udp_fallback_reason_name(m.first_fallback_reason)
              << " activeFb=" << lan_udp_fallback_reason_name(m.active_fallback_reason)
              << " latestFb=" << lan_udp_fallback_reason_name(m.latest_fallback_reason)
              << "\n";
    CHECK(m.client_fallback_flag_events == 1U);
    CHECK(m.client_fallback_flag_after_fallback_events == 1U);
    CHECK(m.first_fallback_reason == LanUdpFallbackReason::HostBindTimeout);
    CHECK(m.active_fallback_reason == LanUdpFallbackReason::HostBindTimeout);
    CHECK(m.latest_fallback_reason ==
          LanUdpFallbackReason::ClientFallbackTcpFlag);
  }
}

void test_usb_network_detection_and_v2_interleaved_parity_accounting() {
  using namespace deskmate::platform;

  // USB interface name prefixes (RFC1918 + link-local).
  CHECK(is_usb_network_interface("rndis0", "192.168.42.129"));
  CHECK(is_usb_network_interface("ncm0", "169.254.12.34"));
  CHECK(is_usb_network_interface("usb0", "10.0.0.2"));
  CHECK(is_usb_network_interface("ecm0", "169.254.99.1"));
  CHECK(is_usb_network_interface("usbrndis0", "192.168.42.5"));
  CHECK(is_usb_network_interface("tether0", "10.0.1.2"));
  CHECK(is_usb_network_interface("hisi0", "169.254.8.8"));
  CHECK(is_usb_network_interface("bridge100", "192.168.2.1"));
  CHECK(!is_usb_network_interface("bridge100", "169.254.1.1"));
  CHECK(is_usb_network_interface("feth0", "192.168.11.3"));
  CHECK(!is_usb_network_interface("feth0", "169.254.11.3"));

  // Known tether subnets on non-Wi-Fi interfaces vs Wi-Fi interfaces.
  CHECK(is_usb_network_interface("en7", "192.168.42.10"));
  CHECK(!is_usb_network_interface("wlan0", "192.168.42.10"));
  CHECK(is_usb_network_interface("en5", "172.20.10.2"));
  CHECK(!is_usb_network_interface("en5", "172.20.10.20"));
  CHECK(is_usb_network_interface("eth2", "192.168.137.1"));
  CHECK(!is_usb_network_interface("en0", "192.168.1.50"));

  // Public and loopback addresses are never USB network interfaces.
  CHECK(!is_usb_network_interface("usb0", "8.8.8.8"));
  CHECK(!is_usb_network_interface("usb0", "127.0.0.1"));

  // Priority tiering: standard RFC1918 > USB tether subnet > CGNAT > LinkLocal.
  CHECK(lan_ipv4_priority("192.168.1.10") >
        lan_ipv4_priority("192.168.42.10"));
  CHECK(lan_ipv4_priority("172.16.0.10") >
        lan_ipv4_priority("172.20.10.2"));
  CHECK(lan_ipv4_priority("192.168.42.10") >
        lan_ipv4_priority("100.64.0.5"));
  CHECK(lan_ipv4_priority("192.168.137.1") >
        lan_ipv4_priority("100.64.0.5"));
  CHECK(lan_ipv4_priority("100.64.0.5") >
        lan_ipv4_priority("169.254.1.2"));

  // Peer subnet matching + explicit loopback tunnel helper.
  LocalLanInterfaces ifaces;
  ifaces.candidates.push_back(
      LocalLanInterface{"en0", "192.168.1.10", 320, false});
  ifaces.candidates.push_back(
      LocalLanInterface{"ncm0", "169.254.12.1", 250, true});
  ifaces.candidates.push_back(
      LocalLanInterface{"rndis0", "192.168.42.1", 250, true});
  ifaces.candidates.push_back(
      LocalLanInterface{"en8", "192.168.200.10", 250, true});
  ifaces.candidates.push_back(
      LocalLanInterface{"en9", "172.20.10.2", 250, true, "255.255.255.240"});
  ifaces.candidates.push_back(
      LocalLanInterface{"en10", "169.254.10.2", 250, true, "255.255.0.0"});
  CHECK(is_peer_on_usb_network("169.254.12.88", ifaces));
  CHECK(is_peer_on_usb_network("192.168.42.129", ifaces));
  CHECK(is_peer_on_usb_network("192.168.200.1", ifaces));
  CHECK(!is_peer_on_usb_network("192.168.201.1", ifaces));
  CHECK(is_peer_on_usb_network("172.20.10.1", ifaces));
  CHECK(!is_peer_on_usb_network("172.20.10.20", ifaces));
  CHECK(is_peer_on_usb_network("169.254.99.5", ifaces));
  CHECK(!is_peer_on_usb_network("192.168.1.99", ifaces));
  CHECK(!is_peer_on_usb_network("192.168.43.1", ifaces));
  CHECK(!is_peer_on_usb_network("127.0.0.1", ifaces));
  CHECK(is_local_usb_tunnel_peer("127.0.0.1"));
  CHECK(!is_local_usb_tunnel_peer("192.168.1.99"));

  // Interleaved multi-block v2 parity header accounting.
  std::array<std::uint8_t, deskmate::lan::kAeadKeySize> udp_key{};
  udp_key.fill(0x5AU);
  deskmate::lan::LanVideoFragmenter frag(udp_key, 0x11223344U, 1, 0, 1200);
  frag.set_multi_block_enabled(true);
  std::vector<std::uint8_t> big(120U * 1024U, 0x33U);
  const auto res = frag.fragment_and_encrypt(
      big, 1, 1000, true, false, 0, deskmate::protocol::LanFecMode::High);
  CHECK(res.status == deskmate::lan::LanFragmentStatus::Ok);
  CHECK(res.block_count > 1U);

  std::uint64_t expected_data = 0;
  std::uint64_t expected_fec = 0;
  for (const auto& dg : res.datagrams) {
    const auto flag = lan_udp_datagram_is_parity(dg);
    CHECK(flag.has_value());
    if (flag.value_or(false)) {
      expected_fec += dg.size();
    } else {
      expected_data += dg.size();
    }
  }
  CHECK(expected_data > 0U && expected_fec > 0U);

  const auto acc = send_lan_udp_burst_paced_shards(
      res.datagrams, res.total_data_shards, 0, 8,
      [](std::size_t, std::span<const std::uint8_t> dg) {
        return deskmate::protocol::IoResult{deskmate::protocol::IoStatus::Ok,
                                            dg.size()};
      },
      []() noexcept { return std::chrono::steady_clock::now(); },
      [](LanPacingTimePoint) {});
  LanLinkMetrics metrics{};
  CHECK(finalize_lan_udp_frame_send_accounting(metrics, acc,
                                               res.total_data_shards) ==
        LanVideoSendOutcome::UdpSent);
  CHECK(metrics.udp_data_bytes_sent == expected_data);
  CHECK(metrics.udp_fec_bytes_sent == expected_fec);
  CHECK(metrics.udp_bytes_sent == expected_data + expected_fec);
}

void test_parse_proc_net_arp_usb_peers() {
  using namespace deskmate::platform;

  LocalLanInterfaces local_ifaces;
  local_ifaces.candidates.push_back(
      LocalLanInterface{"en0", "192.168.1.50", 320, false, "255.255.255.0"});
  local_ifaces.candidates.push_back(
      LocalLanInterface{"en8", "192.168.200.10", 250, true, "255.255.255.0"});

  const std::string arp_text =
      "IP address       HW type     Flags       HW address            Mask     Device\n"
      "192.168.42.10    0x1         0x2         aa:bb:cc:dd:ee:01     *        rndis0\n"
      "169.254.12.34    0x1         0x2         aa:bb:cc:dd:ee:02     *        ncm0\n"
      "10.0.0.2         0x1         0x6         aa:bb:cc:dd:ee:03     *        usb0\n"
      "192.168.200.1    0x1         0x2         aa:bb:cc:dd:ee:04     *        eth2\n"
      "192.168.42.10    0x1         0x2         aa:bb:cc:dd:ee:01     *        rndis0\n"
      "192.168.42.20    0x1         0x2         aa:bb:cc:dd:ee:05     *        wlan0\n"
      "192.168.42.30    0x1         0x0         aa:bb:cc:dd:ee:06     *        rndis0\n"
      "192.168.42.40    0x1         0x2         00:00:00:00:00:00     *        ncm0\n"
      "8.8.8.8          0x1         0x2         aa:bb:cc:dd:ee:07     *        usb0\n"
      "192.168.1.1      0x1         0x2         aa:bb:cc:dd:ee:08     *        eth0\n"
      "127.0.0.1        0x1         0x2         aa:bb:cc:dd:ee:09     *        usb0\n"
      "badline\n";

  const auto peers = parse_proc_net_arp_usb_peers(arp_text, local_ifaces);
  CHECK(peers.size() == 4);
  if (peers.size() == 4) {
    CHECK(peers[0] == "192.168.42.10");
    CHECK(peers[1] == "169.254.12.34");
    CHECK(peers[2] == "10.0.0.2");
    CHECK(peers[3] == "192.168.200.1");
  }
  CHECK(parse_proc_net_arp_usb_peers("", local_ifaces).empty());
}

void test_lan_identity_store_unicode_paths() {
  using namespace deskmate::platform;
  std::error_code ec;
  const std::filesystem::path base_dir =
      std::filesystem::temp_directory_path(ec) /
      utf8_to_fs_path("deskmate_中文用户_张三") /
      utf8_to_fs_path("配置目录");
  std::filesystem::remove_all(base_dir.parent_path(), ec);

  const std::string trust_path = fs_path_to_utf8(base_dir / "lan_trust.json");
  CHECK(!trust_path.empty());

  LanIdentityStore store;
  CHECK(store.load_or_create(trust_path));
  CHECK(store.is_loaded());
  CHECK(store.last_error().empty());
  CHECK(std::filesystem::exists(utf8_to_fs_path(trust_path), ec));

  deskmate::lan::LanPeerIdentity peer{};
  peer.device_name = "华为平板 Pro";
  peer.platform = deskmate::protocol::ClientPlatform::Android;
  peer.ed25519_public.fill(0x5AU);
  peer.fingerprint =
      deskmate::lan::compute_device_fingerprint(peer.ed25519_public);
  CHECK(store.trust_device(peer, 1798000000));
  CHECK(store.last_error().empty());

  LanIdentityStore reloaded;
  CHECK(reloaded.load_or_create(trust_path));
  CHECK(reloaded.host_fingerprint() == store.host_fingerprint());
  CHECK(reloaded.trusted_count() == 1);
  CHECK(reloaded.is_trusted(peer.ed25519_public));

  std::filesystem::remove_all(base_dir.parent_path(), ec);
}

void test_lan_identity_store_security_and_json_bounds() {
  using deskmate::platform::LanIdentityStore;

  std::error_code ec;
  const std::filesystem::path root =
      std::filesystem::temp_directory_path(ec) / "deskmate_lan_sec_test";
  std::filesystem::remove_all(root, ec);
  std::filesystem::create_directories(root, ec);

  const std::string trust_path = (root / "lan_trust.json").string();

  // 1. Created identity file has strict 0600 permissions on POSIX.
  {
    LanIdentityStore store;
    CHECK(store.load_or_create(trust_path));
    CHECK(store.is_loaded());
#if !defined(_WIN32)
    struct stat st{};
    CHECK(::stat(trust_path.c_str(), &st) == 0);
    CHECK((st.st_mode & 0777) == 0600);
#endif
  }

  // 2. load_or_create resets loaded_ when save_locked fails (path is a dir).
  {
    const std::string dir_as_file = (root / "not_a_file").string();
    std::filesystem::create_directories(dir_as_file, ec);
    LanIdentityStore bad_store;
    CHECK(!bad_store.load_or_create(dir_as_file));
    CHECK(!bad_store.is_loaded());
  }

  // 3. Concurrent saves to the same path across multiple instances do not
  //    corrupt the file or leave stale .tmp files behind.
  {
    std::vector<std::thread> threads;
    std::atomic<int> ok_count{0};
    for (int t = 0; t < 4; ++t) {
      threads.emplace_back([&, t]() {
        for (int i = 0; i < 8; ++i) {
          LanIdentityStore s;
          if (!s.load_or_create(trust_path)) {
            continue;
          }
          deskmate::lan::LanPeerIdentity peer{};
          peer.device_name = "dev-" + std::to_string(t) + "-" + std::to_string(i);
          peer.platform = deskmate::protocol::ClientPlatform::Android;
          peer.ed25519_public.fill(static_cast<std::uint8_t>(t * 16 + i + 1));
          peer.fingerprint =
              deskmate::lan::compute_device_fingerprint(peer.ed25519_public);
          if (s.trust_device(peer, 1798000000 + t * 100 + i)) {
            ok_count.fetch_add(1, std::memory_order_relaxed);
          }
        }
      });
    }
    for (auto& th : threads) {
      th.join();
    }
    CHECK(ok_count.load() == 32);
    LanIdentityStore check_store;
    CHECK(check_store.load_or_create(trust_path));
    CHECK(check_store.is_loaded());
    for (const auto& entry : std::filesystem::directory_iterator(root, ec)) {
      CHECK(entry.path().filename().string().find(".tmp.") == std::string::npos);
    }
  }

  // 4. INT64_MIN parses cleanly and int64 overflow is rejected/regenerated.
  {
    const std::string seed_hex(64, 'a');
    const std::string pub_hex(64, 'b');
    const std::string min_json =
        "{\"version\":2,\"host_ed25519_seed\":\"" + seed_hex +
        "\",\"trusted_devices\":[{\"ed25519_public\":\"" + pub_hex +
        "\",\"device_name\":\"d\",\"platform\":1,\"last_seen_epoch_s\":"
        "-9223372036854775808}]}";
    const std::string min_path = (root / "min_trust.json").string();
    {
      std::ofstream f(min_path, std::ios::binary | std::ios::trunc);
      f << min_json;
    }
    LanIdentityStore s;
    CHECK(s.load_or_create(min_path));
    CHECK(s.trusted_count() == 1);
    CHECK(s.trusted_devices()[0].last_seen_epoch_s ==
          std::numeric_limits<std::int64_t>::min());

    const std::string ovf_json =
        "{\"version\":2,\"host_ed25519_seed\":\"" + seed_hex +
        "\",\"trusted_devices\":[{\"ed25519_public\":\"" + pub_hex +
        "\",\"device_name\":\"d\",\"platform\":1,\"last_seen_epoch_s\":"
        "99999999999999999999999}]}";
    const std::string ovf_path = (root / "ovf_trust.json").string();
    {
      std::ofstream f(ovf_path, std::ios::binary | std::ios::trunc);
      f << ovf_json;
    }
    LanIdentityStore s_ovf;
    CHECK(s_ovf.load_or_create(ovf_path));
    // Overflow caused parse failure -> fresh identity created (0 trusted).
    CHECK(s_ovf.trusted_count() == 0);

    // 5. Deeply nested unknown field (> 32) is rejected/regenerated.
    std::string deep = "{\"version\":2,\"extra\":";
    for (int i = 0; i < 40; ++i) {
      deep += "{\"a\":";
    }
    deep += "1";
    for (int i = 0; i < 40; ++i) {
      deep += "}";
    }
    deep += ",\"host_ed25519_seed\":\"" + seed_hex + "\"}";
    const std::string deep_path = (root / "deep_trust.json").string();
    {
      std::ofstream f(deep_path, std::ios::binary | std::ios::trunc);
      f << deep;
    }
    LanIdentityStore s_deep;
    CHECK(s_deep.load_or_create(deep_path));
    std::array<std::uint8_t, 32> rejected_seed{};
    rejected_seed.fill(0xAAu);
    CHECK(s_deep.host_seed() != rejected_seed);
  }

  std::filesystem::remove_all(root, ec);
}

void test_dmbd_peer_ip_and_rebind_guard() {
  using namespace deskmate::platform;
  using namespace deskmate::protocol;
  std::array<std::uint8_t, 32> udp_key{};
  udp_key.fill(0x42U);
  constexpr std::uint32_t kNonce = 0xCAFEBABEU;
  LanUdpVideoSender sender(udp_key, kNonce);
  sender.set_expected_peer_ip("192.168.1.50");
  CHECK(sender.start(0, /*allow_loopback=*/true, "127.0.0.1"));

  UdpSocket client1;
  UdpSocket client2;
  CHECK(client1.bind(0, false, "127.0.0.1"));
  CHECK(client2.bind(0, false, "127.0.0.1"));
  const auto bind_pkt = build_udp_bind_packet(udp_key, kNonce);

  // DMBD from non-expected IP (127.0.0.1 != 192.168.1.50) must be rejected.
  CHECK(client1.send_to(bind_pkt, "127.0.0.1", sender.local_port(), true).status ==
        IoStatus::Ok);
  std::this_thread::sleep_for(std::chrono::milliseconds(5));
  CHECK(!sender.pump_bind_packets(1000));
  CHECK(!sender.is_udp_bound());

  // Allow expected IP = 127.0.0.1: client1 binds cleanly.
  sender.set_expected_peer_ip("127.0.0.1");
  CHECK(client1.send_to(bind_pkt, "127.0.0.1", sender.local_port(), true).status ==
        IoStatus::Ok);
  bool bound = false;
  for (int i = 0; i < 40 && !bound; ++i) {
    bound = sender.pump_bind_packets(2000);
    if (!bound) {
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
  }
  CHECK(bound);
  CHECK(sender.is_udp_bound());

  // Spoofed/duplicate DMBD from a different port must NOT rebind.
  CHECK(client2.send_to(bind_pkt, "127.0.0.1", sender.local_port(), true).status ==
        IoStatus::Ok);
  std::this_thread::sleep_for(std::chrono::milliseconds(5));
  CHECK(!sender.pump_bind_packets(3000));

  // Verify outbound UDP frame still targets client1, NOT client2.
  LanVideoConfigMessage cfg{};
  cfg.udp_port = client1.local_port();
  cfg.max_shard_payload = 1200U;
  cfg.fec_mode = LanFecMode::Off;
  cfg.video_stream_id = 1U;
  (void)sender.handle_video_config(cfg, 3500);
  const std::vector<std::uint8_t> frame = {0, 0, 0, 1, 0x65, 0xAA, 0xBB};
  CHECK(sender.send_video_frame(frame, 4000, true, false, 4000) ==
        LanVideoSendOutcome::UdpSent);

  std::array<std::uint8_t, 2048> rx_buf{};
  std::string from_ip;
  std::uint16_t from_port = 0;
  bool c1_got = false;
  for (int i = 0; i < 40 && !c1_got; ++i) {
    if (client1.recv_from(rx_buf, from_ip, from_port, true).status ==
        IoStatus::Ok) {
      c1_got = true;
    } else {
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
  }
  CHECK(c1_got);
  CHECK(client2.recv_from(rx_buf, from_ip, from_port, true).status ==
        IoStatus::WouldBlock);
}

void test_qr_token_generation_prevents_stale_release_or_consume() {
  using namespace deskmate::platform;
  deskmate::protocol::ManualClock clock;
  LanPairingSessionManager mgr(clock);
  CHECK(mgr.refresh_pairing());

  std::array<std::uint8_t, 16> tok1{};
  std::uint64_t gen1 = 0;
  CHECK(mgr.try_acquire_qr_token(tok1, gen1));

  // Refresh pairing to generation 2 while gen1 is still in flight.
  CHECK(mgr.refresh_pairing());
  std::array<std::uint8_t, 16> tok2{};
  std::uint64_t gen2 = 0;
  CHECK(mgr.try_acquire_qr_token(tok2, gen2));
  CHECK(gen2 > gen1);

  // Stale gen1 release/consume MUST NOT touch gen2's in-flight state or token.
  mgr.release_qr_token(gen1);
  std::array<std::uint8_t, 16> tok_should_fail{};
  std::uint64_t gen_fail = 0;
  CHECK(!mgr.try_acquire_qr_token(tok_should_fail, gen_fail));
  mgr.consume_qr_token(gen1);
  CHECK(mgr.is_qr_token_valid());

  // Gen2 release and consume work normally.
  mgr.release_qr_token(gen2);
  CHECK(mgr.is_qr_token_valid());
  CHECK(mgr.try_acquire_qr_token(tok_should_fail, gen_fail));
  CHECK(gen_fail == gen2);
  mgr.consume_qr_token(gen2);
  CHECK(!mgr.is_qr_token_valid());
}

void test_lan_host_server_pin_concurrency_and_refresh_cancel() {
  const std::string trust_path = make_temp_trust_path("pin_conc");
  deskmate::protocol::ManualClock clock(1'000'000'000ULL);

  deskmate::platform::LanIdentityStore store;
  CHECK(store.load_or_create(trust_path));
  deskmate::platform::LanPairingSessionManager pairing(clock);
  CHECK(pairing.refresh_pairing());

  deskmate::platform::LanHostServer server(store, pairing, clock);
  deskmate::platform::LanHostServerConfig cfg;
  cfg.tcp_port = 0;
  cfg.udp_video_port = 0;
  cfg.host_name = "DeskMate-PinGuard";
  cfg.host_platform = deskmate::protocol::ClientPlatform::MacOS;
  cfg.allow_loopback = true;
  cfg.bind_ip = "127.0.0.1";
  cfg.pbkdf2_iterations = 200;
  CHECK(server.start(cfg));
  const std::uint16_t tcp_port = server.local_tcp_port();

  const auto c1 = make_client_identity(0xA1);
  const auto c2 = make_client_identity(0xA2);
  const auto c3 = make_client_identity(0xA3);
  const auto c4 = make_client_identity(0xA4);

  auto capture_client_pair_hello = [&](const TestClientIdentity& id,
                                       const std::string& pin) {
    struct CaptureByteIo final : deskmate::protocol::ByteIo {
      std::vector<std::uint8_t> written;
      deskmate::protocol::IoResult read(std::span<std::uint8_t>) override {
        return {deskmate::protocol::IoStatus::WouldBlock, 0};
      }
      deskmate::protocol::IoResult write(
          std::span<const std::uint8_t> src) override {
        written.insert(written.end(), src.begin(), src.end());
        return {deskmate::protocol::IoStatus::Ok, src.size()};
      }
      void cancel() override {}
    } cap;
    auto hs_cfg =
        make_client_hs_config(id, deskmate::lan::LanHandshakeMode::FirstPairPin);
    hs_cfg.pin = pin;
    hs_cfg.pbkdf2_iterations = 200;
    deskmate::lan::LanHandshake hs(cap, std::move(hs_cfg));
    hs.start();
    hs.pump();
    CHECK(cap.written.size() == 69U);
    return cap.written;
  };
  auto send_all_and_wait_hello = [&](deskmate::platform::TcpByteIo& tcp,
                                     const std::vector<std::uint8_t>& hello) {
    std::size_t sent = 0;
    for (int i = 0; i < 40 && sent < hello.size(); ++i) {
      const auto wr = tcp.write(
          std::span<const std::uint8_t>(hello.data() + sent, hello.size() - sent));
      if (wr.status == deskmate::protocol::IoStatus::Ok) {
        sent += wr.bytes;
      } else {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
    }
    CHECK(sent == hello.size());
    std::vector<std::uint8_t> rx;
    std::array<std::uint8_t, 128> tmp{};
    for (int i = 0; i < 40 && rx.size() < 69U; ++i) {
      server.pump();
      const auto rd = tcp.read(tmp);
      if (rd.status == deskmate::protocol::IoStatus::Ok && rd.bytes > 0) {
        rx.insert(rx.end(), tmp.data(), tmp.data() + rd.bytes);
      } else {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
      }
    }
    return rx;
  };

  // 1) Client 1 sends PairHello(FirstPairPin) and holds the sole PIN slot.
  deskmate::platform::TcpByteIo tcp1;
  CHECK(deskmate::platform::TcpByteIo::connect("127.0.0.1", tcp_port, tcp1,
                                               true));
  const auto hello1 = capture_client_pair_hello(c1, pairing.current_pin());
  const auto rx1 = send_all_and_wait_hello(tcp1, hello1);
  CHECK(rx1.size() == 69U);  // Host sent ONLY PairHello, no PairProof
  CHECK(server.pending_handshake_count() == 1);

  // 2) Concurrent Client 2 attempting FirstPairPin MUST be rejected/closed!
  deskmate::platform::TcpByteIo tcp2;
  CHECK(deskmate::platform::TcpByteIo::connect("127.0.0.1", tcp_port, tcp2,
                                               true));
  auto hs2_cfg =
      make_client_hs_config(c2, deskmate::lan::LanHandshakeMode::FirstPairPin);
  hs2_cfg.pin = pairing.current_pin();
  hs2_cfg.pbkdf2_iterations = 200;
  deskmate::lan::LanHandshake hs2(tcp2, std::move(hs2_cfg));
  hs2.start();
  for (int i = 0; i < 40; ++i) {
    server.pump();
    hs2.pump();
    if (hs2.state() == deskmate::lan::LanHandshakeState::Failed) {
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  CHECK(hs2.state() == deskmate::lan::LanHandshakeState::Failed);
  CHECK(server.pending_handshake_count() == 1);
  CHECK(server.take_accepted_peers().empty());

  // 3) Disconnecting Client 1 after Host sent PairHello charges PinAttemptGuard.
  tcp1.close();
  for (int i = 0; i < 40 && server.pending_handshake_count() > 0; ++i) {
    server.pump();
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  CHECK(server.pending_handshake_count() == 0);
  CHECK(pairing.pin_guard().failed_attempts() == 1);

  // 4) Refreshing the PIN immediately aborts in-flight Client 3 WITHOUT
  //    charging the new PIN's guard, and allows Client 4 with the new PIN.
  deskmate::platform::TcpByteIo tcp3;
  CHECK(deskmate::platform::TcpByteIo::connect("127.0.0.1", tcp_port, tcp3,
                                               true));
  const auto hello3 = capture_client_pair_hello(c3, pairing.current_pin());
  const auto rx3 = send_all_and_wait_hello(tcp3, hello3);
  CHECK(rx3.size() == 69U);  // Guaranteed in-flight under old_gen
  CHECK(server.pending_handshake_count() == 1);

  const std::uint64_t old_gen = pairing.pairing_generation();
  CHECK(pairing.refresh_pairing());
  CHECK(pairing.pairing_generation() > old_gen);
  CHECK(pairing.pin_guard().failed_attempts() == 0);

  // Pump server so stale Client 3 is cancelled with zero penalty.
  for (int i = 0; i < 20 && server.pending_handshake_count() > 0; ++i) {
    server.pump();
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  CHECK(server.pending_handshake_count() == 0);
  CHECK(pairing.pin_guard().failed_attempts() == 0);

  // Client 4 completes pairing using the new PIN.
  deskmate::platform::TcpByteIo tcp4;
  CHECK(deskmate::platform::TcpByteIo::connect("127.0.0.1", tcp_port, tcp4,
                                               true));
  auto hs4_cfg =
      make_client_hs_config(c4, deskmate::lan::LanHandshakeMode::FirstPairPin);
  hs4_cfg.pin = pairing.current_pin();
  hs4_cfg.pbkdf2_iterations = 200;
  deskmate::lan::LanHandshake hs4(tcp4, std::move(hs4_cfg));
  hs4.start();
  CHECK(run_handshake_loop(server, hs4));
  auto peers = server.take_accepted_peers();
  CHECK(peers.size() == 1);
  if (peers.size() == 1) {
    CHECK(peers[0].peer.fingerprint == c4.fingerprint);
  }

  std::error_code ec;
  std::filesystem::remove(trust_path, ec);
}

void test_lan_host_server_reconnect_replay_without_confirm_rejected() {
  const std::string trust_path = make_temp_trust_path("replay_recon");
  deskmate::protocol::ManualClock clock(1'000'000'000ULL);

  deskmate::platform::LanIdentityStore store;
  CHECK(store.load_or_create(trust_path));
  deskmate::platform::LanPairingSessionManager pairing(clock);
  CHECK(pairing.refresh_pairing());

  deskmate::platform::LanHostServer server(store, pairing, clock);
  deskmate::platform::LanHostServerConfig cfg;
  cfg.tcp_port = 0;
  cfg.udp_video_port = 0;
  cfg.host_name = "DeskMate-ReplayGuard";
  cfg.host_platform = deskmate::protocol::ClientPlatform::MacOS;
  cfg.allow_loopback = true;
  cfg.bind_ip = "127.0.0.1";
  cfg.pbkdf2_iterations = 200;
  CHECK(server.start(cfg));
  const std::uint16_t tcp_port = server.local_tcp_port();

  // First pair a legitimate client so it is in the trust store.
  const auto client_id = make_client_identity(0xB1);
  {
    deskmate::platform::TcpByteIo tcp;
    CHECK(
        deskmate::platform::TcpByteIo::connect("127.0.0.1", tcp_port, tcp, true));
    auto hs_cfg = make_client_hs_config(
        client_id, deskmate::lan::LanHandshakeMode::FirstPairPin);
    hs_cfg.pin = pairing.current_pin();
    hs_cfg.pbkdf2_iterations = 200;
    deskmate::lan::LanHandshake hs(tcp, std::move(hs_cfg));
    hs.start();
    CHECK(run_handshake_loop(server, hs));
    CHECK(server.take_accepted_peers().size() == 1);
  }

  // Capture a genuine ReconnectHello frame using an in-memory ByteIo.
  struct CaptureByteIo final : deskmate::protocol::ByteIo {
    std::vector<std::uint8_t> written;
    deskmate::protocol::IoResult read(std::span<std::uint8_t>) override {
      return {deskmate::protocol::IoStatus::WouldBlock, 0};
    }
    deskmate::protocol::IoResult write(
        std::span<const std::uint8_t> src) override {
      written.insert(written.end(), src.begin(), src.end());
      return {deskmate::protocol::IoStatus::Ok, src.size()};
    }
    void cancel() override {}
  };
  CaptureByteIo cap;
  {
    auto recon_cfg = make_client_hs_config(
        client_id, deskmate::lan::LanHandshakeMode::TrustedReconnect);
    recon_cfg.trust_verifier =
        [](std::span<const std::uint8_t,
                     deskmate::lan::kEd25519PublicKeySize>) { return true; };
    deskmate::lan::LanHandshake hs(cap, std::move(recon_cfg));
    hs.start();
    hs.pump();
    CHECK(!cap.written.empty());
  }

  // Replay captured ReconnectHello without sending ReconnectConfirm (0x05).
  deskmate::platform::TcpByteIo replay_tcp;
  CHECK(deskmate::platform::TcpByteIo::connect("127.0.0.1", tcp_port,
                                               replay_tcp, true));
  std::size_t sent = 0;
  for (int i = 0; i < 40 && sent < cap.written.size(); ++i) {
    const auto wr = replay_tcp.write(std::span<const std::uint8_t>(
        cap.written.data() + sent, cap.written.size() - sent));
    if (wr.status == deskmate::protocol::IoStatus::Ok) {
      sent += wr.bytes;
    } else if (wr.status == deskmate::protocol::IoStatus::WouldBlock) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    } else {
      break;
    }
  }
  CHECK(sent == cap.written.size());

  // Pump server several times; Host MUST keep it pending (NOT accepted).
  for (int i = 0; i < 20; ++i) {
    server.pump();
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  CHECK(server.take_accepted_peers().empty());
  CHECK(server.pending_handshake_count() == 1);

  // Close replay socket; Host cleans up without ever accepting the peer.
  replay_tcp.close();
  for (int i = 0; i < 20 && server.pending_handshake_count() > 0; ++i) {
    server.pump();
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  CHECK(server.take_accepted_peers().empty());
  CHECK(server.pending_handshake_count() == 0);

  std::error_code ec;
  std::filesystem::remove(trust_path, ec);
}

}  // namespace

int main() {
  test_udp_pacing_virtual_clock_shard_counts_and_fast_path();
  test_udp_pacing_virtual_clock_oversleep_and_send_cost();
  test_udp_pacing_virtual_clock_stall_over_2500us_and_consecutive_frames();
  test_udp_pacing_virtual_clock_failure_and_short_write_with_fec();
  test_lan_stream_bitrate_limit();
  test_stream_change_resets_only_diagnostics();
  test_private_lan_policy_rejection();
  test_discovery_responder_loopback();
  test_pairing_lockout_trust_reconnect_and_qr_replay();
  test_end_to_end_encrypted_session_udp_fec_fallback_and_abr();
  test_pending_handshake_cap_and_concurrent_qr_token_single_use();
  test_send_stats_tcp_fallback_udp_partial_and_post_enqueue_outcomes();
  test_udp_mid_fragmentation_failure_accounting_and_single_tcp_fallback();
  test_lan_udp_fallback_diagnostics_lifecycle_and_conservation();
  test_stream_change_first_client_fallback_flag_isolated();
  test_usb_network_detection_and_v2_interleaved_parity_accounting();
  test_parse_proc_net_arp_usb_peers();
  test_lan_identity_store_unicode_paths();
  test_lan_identity_store_security_and_json_bounds();
  test_dmbd_peer_ip_and_rebind_guard();
  test_qr_token_generation_prevents_stale_release_or_consume();
  test_lan_host_server_pin_concurrency_and_refresh_cancel();
  test_lan_host_server_reconnect_replay_without_confirm_rejected();
  if (g_failures != 0) {
    std::cerr << g_failures << " LAN host service test(s) failed.\n";
    return 1;
  }
  std::cout << "all LAN host service loopback tests passed\n";
  return 0;
}
