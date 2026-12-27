#include "deskmate/byte_io.hpp"
#include "deskmate/clock.hpp"
#include "deskmate/lan_crypto.hpp"
#include "deskmate/lan_fec.hpp"
#include "deskmate/lan_policy.hpp"
#include "deskmate/lan_transport.hpp"
#include "deskmate/lan_video.hpp"
#include "deskmate/platform/annex_b.hpp"
#include "deskmate/platform/aoa.hpp"
#include "deskmate/platform/clipboard_sync.hpp"
#include "deskmate/platform/connection_diagnostics.hpp"
#include "deskmate/platform/performance_diagnostics.hpp"
#include "deskmate/platform/session_profile.hpp"
#include "deskmate/platform/update_crypto.hpp"
#include "deskmate/platform/update_manifest.hpp"
#include "deskmate/platform/utf8_path.hpp"
#include "deskmate/protocol.hpp"
#include "deskmate/session.hpp"
#include "deskmate/wire_abi.h"
#include "deskmate_cabi.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <span>
#include <string>
#include <vector>

namespace {

struct Pipe {
  std::deque<std::uint8_t> h2d;
  std::deque<std::uint8_t> d2h;
};

class PipeByteIo final : public deskmate::protocol::ByteIo {
 public:
  PipeByteIo(std::deque<std::uint8_t>& rx, std::deque<std::uint8_t>& tx)
      : rx_(rx), tx_(tx) {}

  deskmate::protocol::IoResult read(
      std::span<std::uint8_t> destination) override {
    if (rx_.empty()) {
      return {deskmate::protocol::IoStatus::WouldBlock, 0};
    }
    const std::size_t n = std::min(destination.size(), rx_.size());
    for (std::size_t i = 0; i < n; ++i) {
      destination[i] = rx_.front();
      rx_.pop_front();
    }
    return {deskmate::protocol::IoStatus::Ok, n};
  }

  deskmate::protocol::IoResult write(
      std::span<const std::uint8_t> source) override {
    tx_.insert(tx_.end(), source.begin(), source.end());
    return {deskmate::protocol::IoStatus::Ok, source.size()};
  }

 private:
  std::deque<std::uint8_t>& rx_;
  std::deque<std::uint8_t>& tx_;
};

class TestDeviceBoundary final : public deskmate::protocol::DeviceBoundary {
 public:
  deskmate::protocol::BoundaryResult prepare_stream(
      const deskmate::protocol::StreamProfile&, std::uint32_t) override {
    ++prepare_calls;
    return deskmate::protocol::BoundaryResult::Ok;
  }
  deskmate::protocol::BoundaryResult commit_stream(
      const deskmate::protocol::StreamProfile&, std::uint32_t,
      std::uint32_t) override {
    ++commit_calls;
    return deskmate::protocol::BoundaryResult::Ok;
  }
  int prepare_calls{0};
  int commit_calls{0};
};

class TestHostBoundary final : public deskmate::protocol::HostBoundary {
 public:
  void set_capture_encoding_intent(bool enabled) override {
    capture_intent = enabled;
  }
  void set_input_injection_intent(bool enabled) override {
    input_intent = enabled;
  }
  bool capture_intent{false};
  bool input_intent{false};
};

void pump_both(deskmate::protocol::HostSession& host,
               deskmate::protocol::DeviceSession& device,
               deskmate::protocol::ManualClock& clock, int rounds = 16) {
  for (int i = 0; i < rounds; ++i) {
    host.pump();
    device.pump();
    clock.advance_ns(1000000ULL);
  }
}

void test_legacy_cabi_and_wire() {
  assert(dm_cabi_protocol_version() == 1);
  assert(dm_wire_v1() != nullptr);

  deskmate::protocol::Header hdr{};
  hdr.type = static_cast<std::uint8_t>(deskmate::protocol::MessageType::Video);
  hdr.flags = deskmate::protocol::kFlagKeyFrame;
  hdr.session_nonce = 0x11223344U;
  hdr.video_stream_id = 7U;
  hdr.seq = 42U;
  hdr.payload_len = 128U;
  hdr.timestamp_us = 999999ULL;
  const auto enc = deskmate::protocol::encode_header(hdr);
  const auto dec = deskmate::protocol::decode_header(enc);
  assert(dec.has_value());
  assert(dec.value().session_nonce == 0x11223344U);
  assert(dec.value().video_stream_id == 7U);
  assert(dec.value().seq == 42U);
  assert(dec.value().timestamp_us == 999999ULL);

  // TouchBar codec roundtrip
  deskmate::protocol::TouchBarMediaStateMessage media{};
  media.playback_state = deskmate::protocol::TouchBarPlaybackState::Playing;
  media.track_id = 12;
  media.title = "DeskMate Song";
  media.artist = "Test Artist";
  const auto media_enc = deskmate::protocol::encode_touch_bar_media_state(media);
  assert(media_enc.has_value());
  const auto media_dec =
      deskmate::protocol::decode_touch_bar_media_state(media_enc.value());
  assert(media_dec.has_value());
  assert(media_dec.value() == media);

  // Clipboard split + reassemble
  const auto chunks =
      deskmate::protocol::split_clipboard_text("Hello DeskMate 桌伴!", 77);
  assert(chunks.has_value());
  deskmate::protocol::ClipboardReassembler reasm;
  for (const auto& c : chunks.value()) {
    const auto enc_c = deskmate::protocol::encode_clipboard_sync_chunk(c);
    assert(enc_c.has_value());
    const auto res = reasm.feed_encoded(enc_c.value());
    if (res.status == deskmate::protocol::ClipboardFeedStatus::Complete) {
      assert(res.text.has_value());
      assert(res.text->text == "Hello DeskMate 桌伴!");
      assert(res.text->transfer_id == 77);
    }
  }
}

void test_session_loopback() {
  Pipe pipe;
  PipeByteIo host_io(pipe.d2h, pipe.h2d);
  PipeByteIo device_io(pipe.h2d, pipe.d2h);
  deskmate::protocol::ManualClock clock(1000000000ULL);
  TestHostBoundary host_boundary;
  TestDeviceBoundary device_boundary;
  deskmate::protocol::SurfaceOwner surface;

  auto host_cfg = deskmate::platform::make_host_session_config(
      100U, 1U, 1920, 1080, 60, false, true);
  host_cfg.host_capabilities.host_os = deskmate::protocol::HostOs::MacOS;
  host_cfg.host_capabilities.input_capabilities =
      deskmate::protocol::kInputCapHidKeyboard |
      deskmate::protocol::kInputCapTrackpadSurface |
      deskmate::protocol::kInputCapStylusPen |
      deskmate::protocol::kInputCapClipboardSync |
      deskmate::protocol::kInputCapTouchBar |
      deskmate::protocol::kInputCapTextInput;

  auto dev_cfg = deskmate::platform::make_device_session_config(
      0x55667788U, 1920, 1080, 60, false,
      deskmate::protocol::ClientPlatform::HarmonyOS);

  deskmate::protocol::HostSession host(host_io, clock, host_cfg, &host_boundary);
  deskmate::protocol::DeviceSession device(device_io, clock, dev_cfg,
                                           &device_boundary, &surface);

  (void)device.attach_surface();
  host.start();
  device.start();
  pump_both(host, device, clock, 20);

  assert(host.state() == deskmate::protocol::SessionState::AwaitingFirstIdr ||
         host.state() == deskmate::protocol::SessionState::Streaming);
  assert(device.state() == deskmate::protocol::SessionState::AwaitingFirstIdr ||
         device.state() == deskmate::protocol::SessionState::Streaming);
  assert(device_boundary.prepare_calls >= 1);
  assert(device_boundary.commit_calls >= 1);

  // Send initial keyframe -> both transition to Streaming
  const std::vector<std::uint8_t> idr = {0x00, 0x00, 0x00, 0x01, 0x67,
                                         0x42, 0x00, 0x1E, 0x00, 0x00,
                                         0x00, 0x01, 0x65, 0xAA, 0xBB};
  assert(host.send_video_frame(idr, 123456ULL, true) ==
         deskmate::protocol::VideoSendStatus::Sent);
  pump_both(host, device, clock, 10);

  assert(host.state() == deskmate::protocol::SessionState::Streaming);
  assert(device.state() == deskmate::protocol::SessionState::Streaming);
  const auto frames = device.take_video_frames();
  assert(frames.size() == 1);
  assert(frames[0].payload == idr);

  // Input + Pen
  deskmate::protocol::InputEvent ev{};
  ev.kind = deskmate::protocol::InputKind::TouchDown;
  ev.pointer_id = 1;
  ev.x = 0.25f;
  ev.y = 0.75f;
  assert(device.send_input(ev) == deskmate::protocol::SessionCommandStatus::Ok);

  deskmate::protocol::PenInputEvent pen{};
  pen.phase = deskmate::protocol::PenPhase::Down;
  pen.flags = deskmate::protocol::kPenFlagInRange |
              deskmate::protocol::kPenFlagTipDown;
  pen.x = 0.5f;
  pen.y = 0.5f;
  pen.pressure = 0.8f;
  assert(device.send_pen_input(pen) ==
         deskmate::protocol::SessionCommandStatus::Ok);

  // Clipboard
  assert(host.send_clipboard_text("copy-from-host") ==
         deskmate::protocol::ClipboardSendStatus::Sent);

  // TouchBar
  const std::array<std::uint8_t, 4> tb_body = {1, 2, 3, 4};
  assert(host.send_touch_bar_message(
             deskmate::protocol::ControlOpcode::TouchBarSystemState, tb_body) ==
         deskmate::protocol::SessionCommandStatus::Ok);

  // Audio
  deskmate::protocol::AudioFrame af{};
  af.data = {10, 20, 30, 40, 50, 60, 70, 80};
  assert(host.send_audio_frame(af, 200000ULL) ==
         deskmate::protocol::AudioSendStatus::Sent);

  // Mode switch
  assert(device.request_work_mode(
             deskmate::protocol::WorkMode::KeyboardTrackpad) ==
         deskmate::protocol::SessionCommandStatus::Ok);

  pump_both(host, device, clock, 12);

  const auto inputs = host.take_input_events();
  assert(inputs.size() == 1);
  assert(inputs[0].kind == deskmate::protocol::InputKind::TouchDown);

  const auto pens = host.take_pen_input_events();
  assert(pens.size() == 1);
  assert(pens[0].phase == deskmate::protocol::PenPhase::Down);

  const auto clips = device.take_clipboard_texts();
  assert(clips.size() == 1);
  assert(clips[0].text == "copy-from-host");

  const auto tbs = device.take_touch_bar_messages();
  assert(tbs.size() == 1);
  assert(tbs[0].opcode == deskmate::protocol::ControlOpcode::TouchBarSystemState);

  const auto audio = device.take_audio_frames();
  assert(audio.size() == 1);
  assert(audio[0].frame.data == af.data);

  assert(host.work_mode() == deskmate::protocol::WorkMode::KeyboardTrackpad);
  assert(device.work_mode() == deskmate::protocol::WorkMode::KeyboardTrackpad);
}

void test_lan_roundtrip() {
  // Policy
  deskmate::lan::ValidatedLanAddress addr{};
  assert(deskmate::lan::validate_lan_address("192.168.1.10", false, &addr) ==
         deskmate::lan::LanPolicyError::Ok);
  assert(addr.family == deskmate::lan::LanAddressFamily::IPv4);
  assert(deskmate::lan::is_cgnat_lan_ipv4("100.64.0.1"));

  deskmate::lan::LanPairingEndpoint ep{};
  ep.ip = "192.168.1.10";
  ep.port = 19820;
  ep.fingerprint_hex = "0123456789abcdef";
  ep.token.fill(0xAB);
  ep.name = "MacBook";
  const auto uri = deskmate::lan::encode_pairing_uri(ep, false);
  assert(!uri.empty());
  deskmate::lan::LanPairingEndpoint parsed{};
  assert(deskmate::lan::parse_pairing_uri(uri, parsed, false) ==
         deskmate::lan::LanPolicyError::Ok);
  assert(parsed == ep);

  // Crypto: Ed25519 + X25519 + AEAD
  std::array<std::uint8_t, 32> seed{};
  seed.fill(0x33);
  std::array<std::uint8_t, 32> pub{};
  deskmate::lan::ed25519_derive_public_key(seed, pub);
  const std::string msg = "hello-lan";
  std::array<std::uint8_t, 64> sig{};
  deskmate::lan::ed25519_sign(
      seed, pub,
      std::span<const std::uint8_t>(
          reinterpret_cast<const std::uint8_t*>(msg.data()), msg.size()),
      sig);
  assert(deskmate::lan::ed25519_verify(
      pub,
      std::span<const std::uint8_t>(
          reinterpret_cast<const std::uint8_t*>(msg.data()), msg.size()),
      sig));

  // FEC roundtrip
  std::vector<std::uint8_t> d0 = {1, 2, 3, 4};
  std::vector<std::uint8_t> d1 = {5, 6, 7, 8};
  std::vector<std::uint8_t> p0(4, 0);
  std::array<std::span<const std::uint8_t>, 2> d_spans = {d0, d1};
  std::array<std::span<std::uint8_t>, 1> p_spans = {p0};
  assert(deskmate::lan::encode_parity(d_spans, p_spans, 4));
  d0.assign(4, 0);  // lose shard 0
  std::array<std::span<std::uint8_t>, 3> all = {d0, d1, p0};
  std::array<bool, 3> present = {false, true, true};
  deskmate::lan::FecDecodeStats fec_stats{};
  assert(deskmate::lan::decode_missing(all, present, 2, 1, 4, &fec_stats));
  assert(fec_stats.recovered_shards == 1);
  assert((d0 == std::vector<std::uint8_t>{1, 2, 3, 4}));

  // LAN handshake + EncryptedByteIo + Arbiter
  Pipe pipe;
  PipeByteIo host_io(pipe.d2h, pipe.h2d);
  PipeByteIo dev_io(pipe.h2d, pipe.d2h);
  deskmate::protocol::ManualClock clock(1000);
  deskmate::lan::PinAttemptGuard guard(clock);

  deskmate::lan::LanHandshakeConfig hcfg;
  hcfg.role = deskmate::lan::LanHandshakeRole::Host;
  hcfg.mode = deskmate::lan::LanHandshakeMode::FirstPairPin;
  hcfg.ed25519_seed.fill(0x11);
  deskmate::lan::ed25519_derive_public_key(hcfg.ed25519_seed, hcfg.ed25519_public);
  hcfg.ephemeral_x25519_private.fill(0x21);
  hcfg.random_nonce.fill(0x31);
  hcfg.device_name = "HostMac";
  hcfg.platform = deskmate::protocol::ClientPlatform::MacOS;
  hcfg.pin = "123456";
  hcfg.pbkdf2_iterations = 1000;
  hcfg.pin_guard = &guard;

  deskmate::lan::LanHandshakeConfig dcfg;
  dcfg.role = deskmate::lan::LanHandshakeRole::Device;
  dcfg.mode = deskmate::lan::LanHandshakeMode::FirstPairPin;
  dcfg.ed25519_seed.fill(0x12);
  deskmate::lan::ed25519_derive_public_key(dcfg.ed25519_seed, dcfg.ed25519_public);
  dcfg.ephemeral_x25519_private.fill(0x22);
  dcfg.random_nonce.fill(0x32);
  dcfg.device_name = "MatePad";
  dcfg.platform = deskmate::protocol::ClientPlatform::HarmonyOS;
  dcfg.pin = "123456";
  dcfg.pbkdf2_iterations = 1000;

  deskmate::lan::LanHandshake h_hs(host_io, hcfg);
  deskmate::lan::LanHandshake d_hs(dev_io, dcfg);
  h_hs.start();
  d_hs.start();
  for (int i = 0; i < 16; ++i) {
    h_hs.pump();
    d_hs.pump();
  }
  assert(h_hs.state() == deskmate::lan::LanHandshakeState::Completed);
  assert(d_hs.state() == deskmate::lan::LanHandshakeState::Completed);
  const auto hk = h_hs.session_keys();
  const auto dk = d_hs.session_keys();
  assert(hk.has_value() && dk.has_value());
  assert(hk->session_nonce == dk->session_nonce);

  // EncryptedByteIo
  Pipe enc_pipe;
  PipeByteIo inner_h(enc_pipe.d2h, enc_pipe.h2d);
  PipeByteIo inner_d(enc_pipe.h2d, enc_pipe.d2h);
  deskmate::lan::EncryptedByteIo enc_h(inner_h, hk->k_tcp_h2c, hk->k_tcp_c2h,
                                       hk->session_nonce);
  deskmate::lan::EncryptedByteIo enc_d(inner_d, dk->k_tcp_c2h, dk->k_tcp_h2c,
                                       dk->session_nonce);
  const std::string secret = "encrypted-hello";
  bool completed = false;
  const auto wr = enc_h.write_with_completion(
      std::span<const std::uint8_t>(
          reinterpret_cast<const std::uint8_t*>(secret.data()), secret.size()),
      [&completed](deskmate::protocol::WriteCompletion c) {
        completed = (c.status == deskmate::protocol::IoStatus::Ok &&
                     c.completed_bytes == c.requested_bytes);
      });
  assert(wr.status == deskmate::protocol::IoStatus::Ok);
  assert(completed);
  std::vector<std::uint8_t> rx_buf(secret.size(), 0);
  const auto rr = enc_d.read(rx_buf);
  assert(rr.status == deskmate::protocol::IoStatus::Ok);
  assert(rr.bytes == secret.size());
  assert(std::string(rx_buf.begin(), rx_buf.end()) == secret);

  // LAN Video fragment/reassemble
  deskmate::lan::LanVideoFragmenter frag(hk->k_udp_video, hk->session_nonce, 1, 0);
  deskmate::lan::LanVideoReassembler reasm(dk->k_udp_video, dk->session_nonce, 1, 0);
  const std::vector<std::uint8_t> annexb(2500, 0x5A);
  const auto fres = frag.fragment_and_encrypt(
      annexb, 1, 1000, true, false, 0, deskmate::lan::LanFecMode::Auto);
  assert(fres.status == deskmate::lan::LanFragmentStatus::Ok);
  bool got_frame = false;
  for (const auto& dg : fres.datagrams) {
    const auto rres = reasm.feed_datagram(dg, 1000);
    if (rres.status == deskmate::lan::LanReassembleStatus::Completed &&
        rres.frame.has_value()) {
      assert(rres.frame->payload == annexb);
      got_frame = true;
    }
  }
  assert(got_frame);

  // Arbiter
  deskmate::lan::DeviceTransportArbiter arb;
  assert(arb.on_lan_connected("dev1") == deskmate::lan::ArbiterAction::ActivateLan);
  assert(arb.on_usb_connected("dev1") == deskmate::lan::ArbiterAction::SwitchLanToUsb);
  assert(arb.is_lan_silenced("dev1"));
}

void test_platform_modules() {
  // Annex-B
  const std::vector<std::uint8_t> avcc = {0, 0, 0, 3, 0x67, 0x42, 0x00};
  const auto ab = deskmate::platform::to_annex_b(avcc, false);
  assert(deskmate::platform::looks_like_annex_b(ab));
  assert(deskmate::platform::split_annex_b(ab).size() == 1);

  // AOA
  assert(deskmate::platform::is_aoa_accessory(0x18D1, 0x2D01));
  assert(deskmate::platform::is_aoa_hid_protocol_supported(2));
  const auto serial =
      deskmate::platform::format_aoa_host_serial("macos", "machine-123");
  assert(serial.find("dm:v1:macos:") == 0);

  // ClipboardLoopGuard
  deskmate::platform::ClipboardLoopGuard guard(1500);
  guard.record_remote_write("hello", 1000);
  assert(guard.evaluate_local_change("hello", 1200).decision ==
         deskmate::platform::ClipboardOutgoingDecision::SuppressLoop);
  assert(guard.evaluate_local_change("hello", 3000).decision ==
         deskmate::platform::ClipboardOutgoingDecision::Send);

  // ConnectionDiagnostics
  deskmate::platform::ConnectionDiagnosticSignals sig{};
  sig.platform = deskmate::platform::DiagnosticHostPlatform::MacOS;
  sig.service_running = true;
  sig.has_enumerated_mobile_or_accessory = true;
  sig.in_awaiting_client_hello = true;
  sig.awaiting_client_hello_ms = 9000;
  const auto attr = deskmate::platform::classify_connection_fault(sig);
  assert(attr.kind == deskmate::platform::ConnectionFaultKind::DeviceAuthPending);

  // PerformanceDiagnostics
  deskmate::platform::CounterWindow cw(1000000000ULL);
  const auto s0 = cw.observe(10, 0);
  const auto s1 = cw.observe(40, 1000000000ULL);
  assert(s0.cumulative == 10);
  assert(s1.cumulative == 40);
  deskmate::platform::FrameIntervalWindow fiw(8);
  fiw.record_interval_ms(16.0, false);
  fiw.record_interval_ms(32.0, false);
  assert(fiw.active_p95_ms().has_value());
  assert(deskmate::platform::compute_loss_pct(1, 4).value() == 25.0);

  // UpdateCrypto + UpdateManifest
  const std::vector<std::uint8_t> data = {1, 2, 3};
  const auto h = deskmate::platform::sha256(data);
  const auto hex = deskmate::platform::hex_encode(h);
  assert(hex.size() == 64);
  std::vector<std::uint8_t> decoded;
  assert(deskmate::platform::hex_decode(hex, decoded));
  assert(decoded.size() == 32);

  deskmate::platform::SemVer sv{};
  assert(deskmate::platform::parse_semver("1.2.3", sv));
  assert(sv.major == 1 && sv.minor == 2 && sv.patch == 3);
  assert(deskmate::platform::is_newer_version("1.2.4", "1.2.3"));
  assert(!deskmate::platform::apply_mirror_prefix(
              "https://github.com/a/b", "https://mirror.example/")
              .empty());

  // utf8_path
  const auto p = deskmate::platform::utf8_to_fs_path("/tmp/桌伴/cfg.json");
  assert(deskmate::platform::fs_path_to_utf8(p) == "/tmp/桌伴/cfg.json");
  const auto p2 = deskmate::platform::append_fs_suffix(p, ".tmp");
  assert(deskmate::platform::fs_path_to_utf8(p2) == "/tmp/桌伴/cfg.json.tmp");
}

}  // namespace

int main() {
  test_legacy_cabi_and_wire();
  test_session_loopback();
  test_lan_roundtrip();
  test_platform_modules();
  std::puts("deskmate-cabi C++20 facade smoke test PASSED");
  return 0;
}
