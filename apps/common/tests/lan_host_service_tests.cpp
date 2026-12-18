#include "deskmate/clock.hpp"
#include "deskmate/lan_crypto.hpp"
#include "deskmate/lan_policy.hpp"
#include "deskmate/lan_transport.hpp"
#include "deskmate/lan_video.hpp"
#include "deskmate/platform/lan_host_service.hpp"
#include "deskmate/platform/lan_socket.hpp"
#include "deskmate/session.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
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
  CHECK(sender.on_transport_feedback(fb) == 11250);
  sender.set_stream_bitrate_limit_mbps(0);
  CHECK(sender.metrics().target_bitrate_kbps == 11250);
  sender.set_stream_bitrate_limit_mbps(5);
  CHECK(sender.metrics().target_bitrate_kbps == 5000);
  CHECK(sender.on_transport_feedback(fb) == 5000);
  CHECK(sender.on_transport_feedback(fb) == 5000);
  sender.set_stream_bitrate_limit_mbps(120);
  CHECK(sender.metrics().target_bitrate_kbps == 6000);
  fb.loss_ppm = 0;
  for (int n = 0; n < 240; ++n) {
    (void)sender.on_transport_feedback(fb);
  }
  CHECK(sender.metrics().target_bitrate_kbps == 30000);
}

}  // namespace

int main() {
  test_lan_stream_bitrate_limit();
  test_private_lan_policy_rejection();
  test_discovery_responder_loopback();
  test_pairing_lockout_trust_reconnect_and_qr_replay();
  test_end_to_end_encrypted_session_udp_fec_fallback_and_abr();
  test_pending_handshake_cap_and_concurrent_qr_token_single_use();
  if (g_failures != 0) {
    std::cerr << g_failures << " LAN host service test(s) failed.\n";
    return 1;
  }
  std::cout << "all LAN host service loopback tests passed\n";
  return 0;
}
