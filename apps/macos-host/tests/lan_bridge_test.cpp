#include "../Sources/BridgeInternal.hpp"
#include "DMBridge.h"
#include "deskmate/lan_crypto.hpp"
#include "deskmate/lan_transport.hpp"
#include "deskmate/platform/lan_socket.hpp"
#include "deskmate/session.hpp"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {

struct TestDeviceBoundary final : deskmate::protocol::DeviceBoundary {
  deskmate::protocol::BoundaryResult prepare_stream(
      const deskmate::protocol::StreamProfile &, std::uint32_t) override {
    return deskmate::protocol::BoundaryResult::Ok;
  }
  deskmate::protocol::BoundaryResult commit_stream(
      const deskmate::protocol::StreamProfile &, std::uint32_t,
      std::uint32_t) override {
    return deskmate::protocol::BoundaryResult::Ok;
  }
};

struct IntentEvent {
  std::uint64_t link_id{0};
  std::int32_t capture{0};
  std::int32_t input{0};
};

struct IntentRecorder {
  std::mutex mutex;
  std::vector<IntentEvent> events;

  void record(std::uint64_t link_id, std::int32_t capture, std::int32_t input) {
    std::lock_guard lock(mutex);
    events.push_back(IntentEvent{link_id, capture, input});
  }
  void clear() {
    std::lock_guard lock(mutex);
    events.clear();
  }
  std::vector<IntentEvent> snapshot() {
    std::lock_guard lock(mutex);
    return events;
  }
};

void on_test_link_intent(uint64_t link_id, int32_t capture, int32_t input,
                         void *ctx) {
  if (ctx != nullptr) {
    static_cast<IntentRecorder *>(ctx)->record(link_id, capture, input);
  }
}

void check(bool cond, const char *expr, int line);
std::string take_cstr(char *ptr);

#define CHECK(expr) check((expr), #expr, __LINE__)

struct InputCallbackRecorder {
  std::atomic<int> count{0};
  std::atomic<uint64_t> last_link_id{0};
};

void on_test_link_input(uint64_t link_id, void *ctx) {
  if (ctx != nullptr) {
    auto *rec = static_cast<InputCallbackRecorder *>(ctx);
    rec->last_link_id.store(link_id);
    rec->count.fetch_add(1);
  }
}

std::shared_ptr<DeviceLink> make_test_usb_link(DMBridge *bridge,
                                               std::uint64_t link_id,
                                               const std::string &id,
                                               const std::string &name,
                                               const std::string &serial = "") {
  auto link = std::make_shared<DeviceLink>();
  link->bridge = bridge;
  link->link_id = link_id;
  link->is_lan_link = false;
  link->active_device_valid = true;
  link->active_device.id = id;
  link->active_device.name = name;
  link->active_device.serial = serial;
  return link;
}

std::shared_ptr<DeviceLink> make_test_lan_link(
    DMBridge *bridge, std::uint64_t link_id, const std::string &name,
    const std::string &fingerprint, deskmate::lan::LanPeerIdentity *peer_out) {
  auto link = std::make_shared<DeviceLink>();
  link->bridge = bridge;
  link->link_id = link_id;
  link->is_lan_link = true;
  link->lan_fingerprint = fingerprint;
  link->active_device_valid = true;
  link->active_device.id = "lan:" + fingerprint;
  link->active_device.name = name;
  link->active_device.serial = fingerprint;
  if (peer_out != nullptr) {
    peer_out->device_name = name;
    peer_out->fingerprint = fingerprint;
    peer_out->platform = deskmate::protocol::ClientPlatform::Android;
  }
  return link;
}

void test_media_recovery_and_diag_contracts() {
  DMBridgeConfig cfg{};
  cfg.width = 1920;
  cfg.height = 1080;
  cfg.refresh_hz = 60;
  DMBridge *b = dm_bridge_create(&cfg);
  CHECK(b != nullptr);
  if (b == nullptr) {
    return;
  }

  // 1. P1-3 debounce on request_bridge_keyframe.
  auto link = std::make_shared<DeviceLink>();
  link->bridge = b;
  link->link_id = 700;
  link->is_lan_link = true;
  {
    std::lock_guard lock(b->links_mutex);
    b->links.emplace(link->link_id, link);
  }
  CHECK(deskmate::macos_bridge::request_bridge_keyframe(
      link, 1'000'000'000ULL, 100'000'000ULL));
  const std::uint32_t first_id =
      dm_bridge_keyframe_request_id_for_link(b, link->link_id);
  CHECK(first_id != 0);
  CHECK(!deskmate::macos_bridge::request_bridge_keyframe(
      link, 1'050'000'000ULL, 100'000'000ULL));
  CHECK(deskmate::macos_bridge::request_bridge_keyframe(
      link, 1'120'000'000ULL, 100'000'000ULL));
  const std::uint32_t second_id =
      dm_bridge_keyframe_request_id_for_link(b, link->link_id);
  CHECK(second_id != 0 && second_id != first_id);
  // Immediate override (min_interval_ns == 0) bypasses debounce.
  CHECK(deskmate::macos_bridge::request_bridge_keyframe(
      link, 1'125'000'000ULL, 0));
  link->force_keyframe_pending.store(false);
  link->needs_keyframe.store(false);
  link->keyframe_request_id.store(0);
  link->last_force_keyframe_ns.store(0);

  // 2. P1-4 16-frame queue full drop returns -2 and triggers IDR recovery.
  const std::array<std::uint8_t, 5> p_frame = {0x00, 0x00, 0x00, 0x01, 0x41};
  for (int i = 0; i < 16; ++i) {
    CHECK(dm_bridge_submit_video_for_link(
              b, link->link_id, p_frame.data(), p_frame.size(),
              static_cast<std::uint64_t>(i * 1000), 0) == 0);
  }
  CHECK(dm_bridge_submit_video_for_link(
            b, link->link_id, p_frame.data(), p_frame.size(), 16000U, 0) == -2);
  CHECK(link->frames_dropped_backlog.load() == 1U);
  CHECK(link->backlog_drop_keyframe_requests.load() == 1U);
  CHECK(dm_bridge_needs_keyframe_for_link(b, link->link_id) == 1);

  // 3. P1-4 TCP WouldBlock backoff predicate.
  CHECK(deskmate::macos_bridge::should_backoff_lan_tcp_write(
      true, 100, 100, 50, 50, false));
  CHECK(!deskmate::macos_bridge::should_backoff_lan_tcp_write(
      true, 100, 120, 50, 50, false));
  CHECK(!deskmate::macos_bridge::should_backoff_lan_tcp_write(
      true, 100, 100, 50, 60, false));
  CHECK(!deskmate::macos_bridge::should_backoff_lan_tcp_write(
      true, 100, 100, 50, 50, true));
  CHECK(!deskmate::macos_bridge::should_backoff_lan_tcp_write(
      false, 100, 100, 50, 50, false));

  // 4. P2-3 Snapshot transport string distinguishes UDP+FEC / TCP Fallback / TCP
  //    and exposes total txBytes (TCP + UDP).
  link->lan_tcp_bytes_sent.store(1200);
  link->lan_udp_bytes_sent.store(8800);
  link->tx_bytes.store(1200 + 8800);
  link->lan_udp_bound.store(true);
  link->lan_fallback_tcp.store(false);
  link->lan_active_fallback_reason.store(static_cast<std::uint8_t>(
      deskmate::platform::LanUdpFallbackReason::None));
  std::string snap = take_cstr(dm_bridge_snapshot(b));
  CHECK(snap.find("\"transport\":\"LAN UDP+FEC\"") != std::string::npos);
  CHECK(snap.find("\"txBytes\":10000") != std::string::npos);
  CHECK(snap.find("\"lanTcpBytesSent\":1200") != std::string::npos);
  CHECK(snap.find("\"lanUdpBytesSent\":8800") != std::string::npos);
  CHECK(snap.find("\"lanActiveFallbackReason\":\"none\"") != std::string::npos);

  link->lan_fallback_tcp.store(true);
  link->lan_active_fallback_reason.store(static_cast<std::uint8_t>(
      deskmate::platform::LanUdpFallbackReason::ClientFallbackTcpFlag));
  snap = take_cstr(dm_bridge_snapshot(b));
  CHECK(snap.find("\"transport\":\"LAN TCP (Fallback)\"") != std::string::npos);
  CHECK(snap.find("\"lanActiveFallbackReason\":\"client_fallback_tcp_flag\"") !=
        std::string::npos);

  link->lan_udp_bound.store(false);
  link->lan_fallback_tcp.store(false);
  link->lan_active_fallback_reason.store(static_cast<std::uint8_t>(
      deskmate::platform::LanUdpFallbackReason::None));
  snap = take_cstr(dm_bridge_snapshot(b));
  CHECK(snap.find("\"transport\":\"LAN TCP\"") != std::string::npos);

  {
    std::lock_guard lock(b->links_mutex);
    b->links.erase(link->link_id);
  }
  dm_bridge_destroy(b);
}

void test_arbiter_edge_cases() {
  DMBridgeConfig cfg{};
  cfg.width = 1920;
  cfg.height = 1080;
  cfg.refresh_hz = 60;
  DMBridge *b = dm_bridge_create(&cfg);
  CHECK(b != nullptr);
  if (b == nullptr) {
    return;
  }

  // A. USB already online -> newly attached LAN link starts silenced atomically.
  {
    auto usb = make_test_usb_link(b, 1, "usb:alpha", "AlphaPad", "SER-ALPHA-1");
    deskmate::macos_bridge::register_and_attach_usb_link(b, usb);

    deskmate::lan::LanPeerIdentity peer{};
    auto lan = make_test_lan_link(b, 2, "AlphaPad", "fp_alpha_1", &peer);
    bool start_silenced = false;
    deskmate::macos_bridge::register_and_attach_lan_link(b, lan, peer,
                                                         &start_silenced);
    CHECK(start_silenced);
    CHECK(lan->lan_silenced.load(std::memory_order_acquire));
    CHECK(deskmate::macos_bridge::find_link(b, 2) == lan);

    deskmate::macos_bridge::notify_arbiter_usb_disconnected(b, usb);
    CHECK(!lan->lan_silenced.load(std::memory_order_acquire));
    CHECK(lan->needs_keyframe.load(std::memory_order_acquire));

    deskmate::macos_bridge::notify_arbiter_lan_disconnected(b, lan);
    std::lock_guard lock(b->links_mutex);
    b->links.erase(1);
    b->links.erase(2);
  }

  // B. Name normalization collision ("iPad-Pro" vs "iPad Pro", CJK prefix)
  //    and generic names must NOT falsely silence unrelated devices.
  {
    deskmate::lan::LanPeerIdentity peer_hyphen{};
    auto lan_hyphen =
        make_test_lan_link(b, 10, "iPad-Pro", "fp_ipad_hyphen", &peer_hyphen);
    bool silenced = true;
    deskmate::macos_bridge::register_and_attach_lan_link(b, lan_hyphen,
                                                         peer_hyphen, &silenced);
    CHECK(!silenced);

    auto usb_space =
        make_test_usb_link(b, 11, "usb:ipad-space", "iPad Pro", "SER-IPAD-SPC");
    deskmate::macos_bridge::register_and_attach_usb_link(b, usb_space);
    CHECK(!lan_hyphen->lan_silenced.load(std::memory_order_acquire));

    deskmate::lan::LanPeerIdentity peer_cjk{};
    auto lan_cjk =
        make_test_lan_link(b, 12, "我的平板 Pro", "fp_cjk_mine", &peer_cjk);
    deskmate::macos_bridge::register_and_attach_lan_link(b, lan_cjk, peer_cjk,
                                                         &silenced);
    CHECK(!silenced);

    auto usb_cjk =
        make_test_usb_link(b, 13, "usb:cjk-yours", "你的平板 Pro", "SER-CJK-2");
    deskmate::macos_bridge::register_and_attach_usb_link(b, usb_cjk);
    CHECK(!lan_cjk->lan_silenced.load(std::memory_order_acquire));

    deskmate::lan::LanPeerIdentity peer_generic{};
    auto lan_generic =
        make_test_lan_link(b, 14, "Tablet", "fp_generic_1", &peer_generic);
    deskmate::macos_bridge::register_and_attach_lan_link(b, lan_generic,
                                                         peer_generic, &silenced);
    CHECK(!silenced);

    auto usb_generic =
        make_test_usb_link(b, 15, "usb:gen-2", "Tablet", "SER-GEN-2");
    deskmate::macos_bridge::register_and_attach_usb_link(b, usb_generic);
    CHECK(!lan_generic->lan_silenced.load(std::memory_order_acquire));

    deskmate::macos_bridge::notify_arbiter_lan_disconnected(b, lan_hyphen);
    deskmate::macos_bridge::notify_arbiter_usb_disconnected(b, usb_space);
    deskmate::macos_bridge::notify_arbiter_lan_disconnected(b, lan_cjk);
    deskmate::macos_bridge::notify_arbiter_usb_disconnected(b, usb_cjk);
    deskmate::macos_bridge::notify_arbiter_lan_disconnected(b, lan_generic);
    deskmate::macos_bridge::notify_arbiter_usb_disconnected(b, usb_generic);
    std::lock_guard lock(b->links_mutex);
    for (uint64_t id : {10ULL, 11ULL, 12ULL, 13ULL, 14ULL, 15ULL}) {
      b->links.erase(id);
    }
  }

  // C. Two identical-name LAN devices with distinct fingerprints:
  //    neither should be falsely silenced when an unmatched USB peer arrives,
  //    and disconnecting one LAN peer must not clear the other.
  {
    deskmate::lan::LanPeerIdentity p1{}, p2{};
    auto lan1 = make_test_lan_link(b, 20, "MatePad Pro", "fp_mp_1", &p1);
    auto lan2 = make_test_lan_link(b, 21, "MatePad Pro", "fp_mp_2", &p2);
    bool s1 = true, s2 = true;
    deskmate::macos_bridge::register_and_attach_lan_link(b, lan1, p1, &s1);
    deskmate::macos_bridge::register_and_attach_lan_link(b, lan2, p2, &s2);
    CHECK(!s1 && !s2);

    auto usb_unknown =
        make_test_usb_link(b, 22, "usb:mp-unk", "MatePad Pro", "SER-MP-UNK");
    deskmate::macos_bridge::register_and_attach_usb_link(b, usb_unknown);
    CHECK(!lan1->lan_silenced.load(std::memory_order_acquire));
    CHECK(!lan2->lan_silenced.load(std::memory_order_acquire));

    deskmate::macos_bridge::notify_arbiter_lan_disconnected(b, lan1);
    {
      std::lock_guard lock(b->lan_mutex);
      CHECK(b->transport_arbiter.active_transport("lan:fp_mp_2") ==
            deskmate::lan::TransportKind::Lan);
    }

    deskmate::macos_bridge::notify_arbiter_lan_disconnected(b, lan2);
    deskmate::macos_bridge::notify_arbiter_usb_disconnected(b, usb_unknown);
    std::lock_guard lock(b->links_mutex);
    b->links.erase(20);
    b->links.erase(21);
    b->links.erase(22);
  }

  // D. Exact serial == fingerprint match silences LAN even with different names.
  {
    deskmate::lan::LanPeerIdentity peer{};
    auto lan = make_test_lan_link(b, 30, "LAN Alias", "fp_exact_99", &peer);
    bool silenced = true;
    deskmate::macos_bridge::register_and_attach_lan_link(b, lan, peer,
                                                         &silenced);
    CHECK(!silenced);

    auto usb =
        make_test_usb_link(b, 31, "usb:exact", "USB Alias", "fp_exact_99");
    deskmate::macos_bridge::register_and_attach_usb_link(b, usb);
    CHECK(lan->lan_silenced.load(std::memory_order_acquire));

    deskmate::macos_bridge::notify_arbiter_usb_disconnected(b, usb);
    CHECK(!lan->lan_silenced.load(std::memory_order_acquire));

    deskmate::macos_bridge::notify_arbiter_lan_disconnected(b, lan);
    std::lock_guard lock(b->links_mutex);
    b->links.erase(30);
    b->links.erase(31);
  }

  // E. Delayed stale LAN exit must not clobber new LAN registration;
  //    delayed stale USB exit must not unsilence LAN while new USB is active.
  {
    deskmate::lan::LanPeerIdentity p_old{}, p_new{};
    auto lan_old =
        make_test_lan_link(b, 40, "ReconnectTab", "fp_reconnect", &p_old);
    auto usb1 =
        make_test_usb_link(b, 41, "usb:rec-1", "ReconnectTab", "SER-REC");
    auto lan_new =
        make_test_lan_link(b, 42, "ReconnectTab", "fp_reconnect", &p_new);
    bool s_old = true, s_new = false;
    deskmate::macos_bridge::register_and_attach_lan_link(b, lan_old, p_old,
                                                         &s_old);
    CHECK(!s_old);
    deskmate::macos_bridge::register_and_attach_usb_link(b, usb1);
    CHECK(lan_old->lan_silenced.load(std::memory_order_acquire));
    deskmate::macos_bridge::register_and_attach_lan_link(b, lan_new, p_new,
                                                         &s_new);
    CHECK(s_new);

    // Delayed exit of lan_old (called twice) must NOT clear lan_new.
    deskmate::macos_bridge::notify_arbiter_lan_disconnected(b, lan_old);
    deskmate::macos_bridge::notify_arbiter_lan_disconnected(b, lan_old);
    {
      std::lock_guard lock(b->lan_mutex);
      CHECK(b->transport_arbiter.link_state("lan:fp_reconnect").has_value());
      CHECK(b->transport_arbiter.link_state("lan:fp_reconnect")->lan_connected);
    }

    // New USB attaches, old USB exits late -> lan_new MUST stay silenced.
    auto usb2 =
        make_test_usb_link(b, 43, "usb:rec-1", "ReconnectTab", "SER-REC");
    deskmate::macos_bridge::register_and_attach_usb_link(b, usb2);
    deskmate::macos_bridge::notify_arbiter_usb_disconnected(b, usb1);
    CHECK(lan_new->lan_silenced.load(std::memory_order_acquire));

    // Standby resume updates USB link_id from 43 -> 44.
    deskmate::macos_bridge::update_arbiter_usb_link_id(b, usb2, 43, 44);
    usb2->link_id = 44;
    // Stale disconnect with old id 43 is ignored.
    auto stale_usb_43 =
        make_test_usb_link(b, 43, "usb:rec-1", "ReconnectTab", "SER-REC");
    deskmate::macos_bridge::notify_arbiter_usb_disconnected(b, stale_usb_43);
    CHECK(lan_new->lan_silenced.load(std::memory_order_acquire));

    // Real disconnect with updated id 44 resumes lan_new.
    deskmate::macos_bridge::notify_arbiter_usb_disconnected(b, usb2);
    CHECK(!lan_new->lan_silenced.load(std::memory_order_acquire));

    deskmate::macos_bridge::notify_arbiter_lan_disconnected(b, lan_new);
    std::lock_guard lock(b->links_mutex);
    for (uint64_t id : {40ULL, 41ULL, 42ULL, 43ULL, 44ULL}) {
      b->links.erase(id);
    }
  }

  dm_bridge_destroy(b);
}

int g_failures = 0;

void check(bool cond, const char *expr, int line) {
  if (!cond) {
    std::cerr << "FAIL line " << line << ": " << expr << "\n";
    ++g_failures;
  }
}

std::string take_cstr(char *ptr) {
  if (ptr == nullptr) {
    return {};
  }
  std::string out(ptr);
  std::free(ptr);
  return out;
}

std::string extract_json_string(const std::string &json,
                                const std::string &key) {
  const std::string needle = "\"" + key + "\":\"";
  const auto pos = json.find(needle);
  if (pos == std::string::npos) {
    return {};
  }
  const auto start = pos + needle.size();
  const auto end = json.find('"', start);
  if (end == std::string::npos) {
    return {};
  }
  return json.substr(start, end - start);
}

int extract_json_int(const std::string &json, const std::string &key) {
  const std::string needle = "\"" + key + "\":";
  const auto pos = json.find(needle);
  if (pos == std::string::npos) {
    return -1;
  }
  const auto start = pos + needle.size();
  return std::atoi(json.c_str() + start);
}

bool drive_client_handshake(deskmate::lan::LanHandshake &hs,
                            int timeout_ms = 3000) {
  hs.start();
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
  while (std::chrono::steady_clock::now() < deadline) {
    hs.pump();
    if (hs.state() == deskmate::lan::LanHandshakeState::Completed) {
      return true;
    }
    if (hs.state() == deskmate::lan::LanHandshakeState::Failed) {
      return false;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  return false;
}

}  // namespace

int main() {
  const std::string trust_path =
      "/tmp/deskmate_macos_lan_bridge_test_" + std::to_string(::getpid()) +
      ".json";
  std::remove(trust_path.c_str());

  DMBridgeConfig cfg{};
  cfg.width = 1920;
  cfg.height = 1080;
  cfg.refresh_hz = 60;
  cfg.prefer_hevc = 1;
  cfg.auto_match_device_resolution = 1;

  DMBridge *bridge = dm_bridge_create(&cfg);
  CHECK(bridge != nullptr);
  if (bridge == nullptr) {
    return 1;
  }

  dm_bridge_set_host_name(bridge, "TestMacHost");
  dm_bridge_set_lan_test_config(bridge, trust_path.c_str(), 0, 0, 0, 1, 1000);
  CHECK(dm_bridge_set_lan_enabled(bridge, 1) == 0);
  CHECK(dm_bridge_get_lan_enabled(bridge) == 1);
  CHECK(dm_bridge_start(bridge) == 0);

  // 1. Verify LAN server started on ephemeral port with valid PIN & QR URI.
  std::string status = take_cstr(dm_bridge_lan_status_json(bridge));
  const int tcp_port = extract_json_int(status, "tcpPort");
  const std::string pin = extract_json_string(status, "pin");
  const std::string qr_uri = extract_json_string(status, "qrUri");
  CHECK(status.find("\"running\":true") != std::string::npos);
  CHECK(tcp_port > 0);
  CHECK(pin.size() == 6);
  CHECK(qr_uri.rfind("deskmate://pair?", 0) == 0);
  CHECK(extract_json_int(status, "trustedCount") == 0);

  // 2. Refresh pairing and verify PIN/QR updated cleanly.
  CHECK(dm_bridge_lan_refresh_pairing(bridge) == 0);
  status = take_cstr(dm_bridge_lan_status_json(bridge));
  const std::string active_pin = extract_json_string(status, "pin");
  CHECK(active_pin.size() == 6);

  // 3. First-pair via 6-digit PIN over loopback TCP.
  std::array<std::uint8_t, deskmate::lan::kEd25519SeedSize> client_seed{};
  CHECK(deskmate::platform::fill_os_random(client_seed));
  std::array<std::uint8_t, deskmate::lan::kEd25519PublicKeySize> client_pub{};
  deskmate::lan::ed25519_derive_public_key(client_seed, client_pub);

  std::array<std::uint8_t, deskmate::lan::kEd25519PublicKeySize> host_pub{};
  bool have_host_pub = false;

  {
    deskmate::platform::TcpByteIo io;
    CHECK(deskmate::platform::TcpByteIo::connect(
        "127.0.0.1", static_cast<std::uint16_t>(tcp_port), io, true, 3000));
    if (io.is_open()) {
      deskmate::lan::LanHandshakeConfig hs_cfg;
      hs_cfg.role = deskmate::lan::LanHandshakeRole::Device;
      hs_cfg.mode = deskmate::lan::LanHandshakeMode::FirstPairPin;
      hs_cfg.ed25519_seed = client_seed;
      hs_cfg.ed25519_public = client_pub;
      CHECK(deskmate::platform::fill_os_random(hs_cfg.ephemeral_x25519_private));
      CHECK(deskmate::platform::fill_os_random(hs_cfg.random_nonce));
      hs_cfg.device_name = "TestTablet";
      hs_cfg.platform = deskmate::protocol::ClientPlatform::Android;
      hs_cfg.pin = active_pin;
      hs_cfg.pbkdf2_iterations = 1000;
      deskmate::lan::LanHandshake hs(io, hs_cfg);
      CHECK(drive_client_handshake(hs));
      if (hs.session_keys().has_value()) {
        host_pub = hs.session_keys()->peer.ed25519_public;
        have_host_pub = true;
      }
    }
  }
  CHECK(have_host_pub);

  // Wait briefly for server worker to persist peer & attach link.
  bool became_trusted = false;
  for (int i = 0; i < 60; ++i) {
    status = take_cstr(dm_bridge_lan_status_json(bridge));
    if (extract_json_int(status, "trustedCount") == 1) {
      became_trusted = true;
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  CHECK(became_trusted);

  // Seed stale manual-disconnect state for this LAN peer to verify
  // attach_lan_peer() clears it on reconnect.
  const std::string client_fp =
      deskmate::lan::compute_device_fingerprint(client_pub);
  const std::string client_dev_id = "lan:" + client_fp;
  {
    std::lock_guard lock(bridge->device_policy_mutex);
    bridge->manually_disconnected_ids.insert(client_dev_id);
    bridge->manually_disconnected_names[client_dev_id] = "TestTablet";
  }
  {
    std::lock_guard snap_lock(bridge->snapshot_mutex);
    bridge->manually_disconnected_device_ids.push_back(client_dev_id);
    bridge->manually_disconnected_device_names.push_back("TestTablet");
  }

  IntentRecorder intent_recorder;
  dm_bridge_set_link_intent_callback(bridge, on_test_link_intent,
                                     &intent_recorder);

  // 4. Reconnect via TrustedReconnect (1-RTT), bring session to Streaming,
  //    verify stale manual-disconnect cleared, and verify USB plug/unplug
  //    silences and then restores LAN capture/input intent.
  {
    deskmate::platform::TcpByteIo io;
    CHECK(deskmate::platform::TcpByteIo::connect(
        "127.0.0.1", static_cast<std::uint16_t>(tcp_port), io, true, 3000));
    if (io.is_open()) {
      deskmate::lan::LanHandshakeConfig hs_cfg;
      hs_cfg.role = deskmate::lan::LanHandshakeRole::Device;
      hs_cfg.mode = deskmate::lan::LanHandshakeMode::TrustedReconnect;
      hs_cfg.ed25519_seed = client_seed;
      hs_cfg.ed25519_public = client_pub;
      CHECK(deskmate::platform::fill_os_random(hs_cfg.ephemeral_x25519_private));
      CHECK(deskmate::platform::fill_os_random(hs_cfg.random_nonce));
      hs_cfg.device_name = "TestTablet";
      hs_cfg.platform = deskmate::protocol::ClientPlatform::Android;
      hs_cfg.trust_verifier =
          [&](std::span<const std::uint8_t,
                        deskmate::lan::kEd25519PublicKeySize> pub) {
            return std::memcmp(pub.data(), host_pub.data(), host_pub.size()) ==
                   0;
          };
      deskmate::lan::LanHandshake hs(io, hs_cfg);
      CHECK(drive_client_handshake(hs));
      CHECK(hs.session_keys().has_value());

      bool found_lan_link = false;
      std::shared_ptr<DeviceLink> lan_link;
      for (int i = 0; i < 60; ++i) {
        const std::string snap = take_cstr(dm_bridge_snapshot(bridge));
        if (snap.find("\"isLan\":true") != std::string::npos) {
          found_lan_link = true;
          for (const auto &lk : deskmate::macos_bridge::snapshot_links(bridge)) {
            if (lk != nullptr && lk->is_lan_link &&
                lk->lan_fingerprint == client_fp) {
              lan_link = lk;
              break;
            }
          }
          if (lan_link != nullptr) {
            break;
          }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
      }
      CHECK(found_lan_link);
      CHECK(lan_link != nullptr);
      {
        const std::string snap = take_cstr(dm_bridge_snapshot(bridge));
        CHECK(snap.find("\"sessionGeneration\":") != std::string::npos);
        CHECK(snap.find("\"sendWindowFrames\":") != std::string::npos);
        CHECK(snap.find("\"lanUdpWindowBytes\":") != std::string::npos);
        CHECK(snap.find("\"lanTcpWindowBytes\":") != std::string::npos);
        CHECK(snap.find("\"lanFallbackNoBindFrames\":") != std::string::npos);
        CHECK(snap.find("\"idrRecoveryRequests\":") != std::string::npos);
        CHECK(snap.find("\"idrRecoveryLastSource\":") != std::string::npos);
        CHECK(snap.find("\"lastReconnectDurationMs\":") != std::string::npos);
        CHECK(snap.find("\"lastDisconnectValid\":") != std::string::npos);
        CHECK(snap.find("\"lastDisconnectReason\":") != std::string::npos);
        CHECK(snap.find("\"lastDisconnectGeneration\":") != std::string::npos);
        CHECK(snap.find("\"lastDisconnectLinkId\":") != std::string::npos);
        CHECK(snap.find("\"lastDisconnectAtUnixMs\":") != std::string::npos);
        CHECK(snap.find("\"lastReconnectAttempts\":") != std::string::npos);
        CHECK(lan_link->session_generation.load(std::memory_order_relaxed) >= 1);
      }
      {
        std::lock_guard lock(bridge->device_policy_mutex);
        CHECK(bridge->manually_disconnected_ids.count(client_dev_id) == 0);
      }

      if (hs.session_keys().has_value() && lan_link != nullptr) {
        const auto &keys = *hs.session_keys();
        deskmate::lan::EncryptedByteIo enc_io(
            io, keys.k_tcp_c2h, keys.k_tcp_h2c, keys.session_nonce);
        deskmate::protocol::SteadyClock dev_clock;
        deskmate::protocol::DeviceSessionConfig dev_cfg;
        dev_cfg.session_nonce = keys.session_nonce;
        dev_cfg.client_platform = deskmate::protocol::ClientPlatform::Android;
        dev_cfg.capabilities.encoders = {deskmate::protocol::VideoEncoder::H264};
        dev_cfg.capabilities.pixel_formats = {
            deskmate::protocol::PixelFormat::Nv12};
        dev_cfg.capabilities.resolutions = {{1920, 1080, 60}};
        TestDeviceBoundary dev_boundary;
        deskmate::protocol::SurfaceOwner surface;
        (void)surface.attach();
        deskmate::protocol::DeviceSession dev_session(
            enc_io, dev_clock, dev_cfg, &dev_boundary, &surface);
        (void)dev_session.attach_surface();
        dev_session.start();

        bool lan_streaming = false;
        for (int i = 0; i < 300; ++i) {
          dev_session.pump();
          (void)enc_io.flush_tx();
          if (lan_link->last_dispatched_capture_intent.load() == 1) {
            lan_streaming = true;
            break;
          }
          std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        CHECK(lan_streaming);
        {
          // Exercise live macOS BridgeSession LAN fallback accounting:
          // 1) P-frame before first IDR -> UDP falls back (no bind) and TCP
          //    rejects with IdrRequired (attempt=1, rejected=1, queued=0).
          const std::array<std::uint8_t, 8> p_frame = {
              0x00, 0x00, 0x00, 0x01, 0x41, 0x11, 0x22, 0x33};
          CHECK(dm_bridge_submit_video_for_link(
                    bridge, lan_link->link_id, p_frame.data(), p_frame.size(),
                    1000U, 0) == 0);
          for (int i = 0; i < 60 &&
                          lan_link->lan_fallback_attempts.load() < 1U;
               ++i) {
            dev_session.pump();
            (void)enc_io.flush_tx();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
          }
          CHECK(lan_link->lan_fallback_attempts.load() >= 1U);
          CHECK(lan_link->lan_fallback_tcp_rejected_frames.load() >= 1U);
          CHECK(lan_link->lan_fallback_tcp_queued_frames.load() == 0U);
          CHECK(lan_link->lan_udp_frames_sent.load() == 0U);
          // P1-3: IdrRequired rejection MUST immediately request a keyframe.
          CHECK(lan_link->idr_required_recovery_requests.load() >= 1U);
          CHECK(lan_link->force_keyframe_pending.load(std::memory_order_acquire));
          CHECK(dm_bridge_needs_keyframe_for_link(bridge, lan_link->link_id) == 1);
          CHECK(dm_bridge_keyframe_request_id_for_link(bridge, lan_link->link_id) != 0);

          // 2) IDR frame -> UDP falls back (no bind) and TCP enqueues + writes.
          const std::array<std::uint8_t, 8> idr_frame = {
              0x00, 0x00, 0x00, 0x01, 0x65, 0x44, 0x55, 0x66};
          CHECK(dm_bridge_submit_video_for_link(
                    bridge, lan_link->link_id, idr_frame.data(),
                    idr_frame.size(), 2000U, 1) == 0);
          for (int i = 0; i < 100 &&
                          lan_link->scheduler_video_frames_completed.load() < 1U;
               ++i) {
            dev_session.pump();
            (void)enc_io.flush_tx();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
          }
          CHECK(lan_link->lan_fallback_tcp_queued_frames.load() >= 1U);
          CHECK(lan_link->scheduler_video_frames_enqueued.load() >= 1U);
          CHECK(lan_link->scheduler_video_frames_completed.load() >= 1U);
          CHECK(lan_link->lan_udp_frames_sent.load() == 0U);
          CHECK(!lan_link->force_keyframe_pending.load(std::memory_order_acquire));

          DMLanLinkMetrics lm{};
          CHECK(dm_bridge_link_lan_metrics(bridge, lan_link->link_id, &lm) != 0);
          CHECK(lm.fallback_attempts >= 2U);
          CHECK(lm.fallback_tcp_queued_frames >= 1U);
          CHECK(lm.fallback_tcp_rejected_frames >= 1U);
          CHECK(lm.fallback_resolved_attempts == lm.fallback_attempts);

          const std::string snap = take_cstr(dm_bridge_snapshot(bridge));
          const std::uint64_t expected_tcp_frames =
              lan_link->scheduler_video_frames_completed.load();
          const std::uint64_t expected_tcp_bytes =
              lan_link->scheduler_video_bytes_completed.load();
          CHECK(expected_tcp_frames >= 1U);
          CHECK(expected_tcp_bytes > 0U);
          CHECK(snap.find("\"lanUdpBytesSent\":0") != std::string::npos);
          CHECK(snap.find("\"udpFramesCompleted\":0") != std::string::npos);
          CHECK(snap.find("\"udpFramesCompletedWindow\":0") !=
                std::string::npos);
          CHECK(snap.find("\"lanFallbackAttempts\":" +
                          std::to_string(lm.fallback_attempts)) !=
                std::string::npos);
          CHECK(snap.find("\"lanFallbackTcpQueuedFrames\":" +
                          std::to_string(lm.fallback_tcp_queued_frames)) !=
                std::string::npos);
          CHECK(snap.find("\"lanFallbackTcpRejectedFrames\":" +
                          std::to_string(lm.fallback_tcp_rejected_frames)) !=
                std::string::npos);
          CHECK(snap.find("\"lanFallbackResolvedAttempts\":" +
                          std::to_string(lm.fallback_resolved_attempts)) !=
                std::string::npos);
          CHECK(snap.find("\"tcpFramesWritten\":" +
                          std::to_string(expected_tcp_frames)) !=
                std::string::npos);
          CHECK(snap.find("\"tcpFramesWrittenWindow\":") != std::string::npos);
          CHECK(snap.find("\"tcpBytesWritten\":" +
                          std::to_string(expected_tcp_bytes)) !=
                std::string::npos);
          CHECK(snap.find("\"schedulerBytesCompleted\":" +
                          std::to_string(expected_tcp_bytes)) !=
                std::string::npos);
          CHECK(snap.find("\"usbFramesSubmitAccepted\":0") !=
                std::string::npos);
          CHECK(snap.find("\"usbBytesSubmitAccepted\":0") != std::string::npos);
          CHECK(snap.find("\"usbCompletionAvailable\":false") !=
                std::string::npos);
          CHECK(snap.find("\"schedulerFramesEnqueued\":") != std::string::npos);
          CHECK(snap.find("\"schedulerFramesFailed\":") != std::string::npos);
          CHECK(snap.find("\"schedulerFramesDropped\":") != std::string::npos);
          CHECK(snap.find("\"lanUdpDataBytesSent\":0") != std::string::npos);
          CHECK(snap.find("\"lanUdpFecBytesSent\":0") != std::string::npos);
          CHECK(snap.find("\"lanUdpDatagramsSent\":0") != std::string::npos);
          CHECK(snap.find("\"lanUdpFramesFailed\":0") != std::string::npos);
          CHECK(snap.find("\"lanUdpPartialBytesSent\":0") != std::string::npos);
          CHECK(snap.find("\"lanFallbackConfigFrames\":") != std::string::npos);
          CHECK(snap.find("\"lanFallbackTooLargeFrames\":") != std::string::npos);
          CHECK(snap.find("\"lanFallbackSessionGateFrames\":") !=
                std::string::npos);
          CHECK(snap.find("\"lanFallbackStreamMismatchFrames\":") !=
                std::string::npos);
          CHECK(snap.find("\"lanFallbackSendErrorFrames\":") !=
                std::string::npos);
          CHECK(snap.find("\"idrRecoveryFirstWriteSemantics\":\"record_written\"") !=
                std::string::npos);
          CHECK(snap.find("\"configFirstFrameRequests\":0") !=
                std::string::npos);
          CHECK(snap.find("\"lanTcpBytesSent\":") != std::string::npos);
          CHECK(snap.find("\"lanUdpOpen\":") != std::string::npos);
          CHECK(snap.find("\"lanUdpState\":") != std::string::npos);
          CHECK(snap.find("\"lanFirstFallbackReason\":") != std::string::npos);
          CHECK(snap.find("\"lanActiveFallbackReason\":") != std::string::npos);
          CHECK(snap.find("\"lanLatestFallbackReason\":") != std::string::npos);
          CHECK(snap.find("\"lanHasDiagOriginNs\":") != std::string::npos);
          CHECK(snap.find("\"lanDiagOriginNs\":") != std::string::npos);
          CHECK(snap.find("\"lanDiagVideoStreamId\":") != std::string::npos);
          CHECK(snap.find("\"lanDiagKeyEpoch\":") != std::string::npos);
          CHECK(snap.find("\"lanWriteBackpressureWaits\":") != std::string::npos);
          CHECK(snap.find("\"idrRequiredRecoveryRequests\":") !=
                std::string::npos);
          CHECK(snap.find("\"transportSwitchKeyframeRequests\":") !=
                std::string::npos);
          CHECK(snap.find("\"backlogDropKeyframeRequests\":") !=
                std::string::npos);

          // 3) Peer IDR request over live LAN session -> verify paired source,
          //    wait tracking, and non-mutating repeated dm_bridge_snapshot().
          for (int i = 0;
               i < 100 &&
               dev_session.state() != deskmate::protocol::SessionState::Streaming;
               ++i) {
            dev_session.pump();
            (void)enc_io.flush_tx();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
          }
          CHECK(dev_session.state() ==
                deskmate::protocol::SessionState::Streaming);
          CHECK(dev_session.request_idr() ==
                deskmate::protocol::SessionCommandStatus::Ok);
          for (int i = 0; i < 60; ++i) {
            dev_session.pump();
            (void)enc_io.flush_tx();
            {
              std::lock_guard lock(lan_link->idr_diag_mutex);
              if (lan_link->idr_recovery_stats.requests >= 1U) {
                break;
              }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
          }
          CHECK(dm_bridge_submit_video_for_link(
                    bridge, lan_link->link_id, idr_frame.data(),
                    idr_frame.size(), 3000U, 1) == 0);
          for (int i = 0; i < 100; ++i) {
            dev_session.pump();
            (void)enc_io.flush_tx();
            {
              std::lock_guard lock(lan_link->idr_diag_mutex);
              if (lan_link->idr_recovery_stats.completed >= 1U) {
                break;
              }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
          }
          const std::string snap_idr1 = take_cstr(dm_bridge_snapshot(bridge));
          const std::string snap_idr2 = take_cstr(dm_bridge_snapshot(bridge));
          CHECK(snap_idr1.find("\"idrRecoveryRequests\":1") !=
                std::string::npos);
          CHECK(snap_idr1.find("\"idrRecoveryPeerRequests\":1") !=
                std::string::npos);
          CHECK(snap_idr1.find("\"idrRecoveryCongestionRequests\":0") !=
                std::string::npos);
          CHECK(snap_idr1.find("\"idrRecoveryLocalModeRequests\":0") !=
                std::string::npos);
          CHECK(snap_idr1.find("\"idrRecoveryFirstWrites\":1") !=
                std::string::npos);
          CHECK(snap_idr1.find("\"idrRecoveryCompleted\":1") !=
                std::string::npos);
          CHECK(snap_idr1.find("\"idrRecoveryHasLastWait\":true") !=
                std::string::npos);
          CHECK(snap_idr1.find("\"idrRecoveryLastSource\":\"peer_request\"") !=
                std::string::npos);
          CHECK(snap_idr1.find("\"idrRecoveryLastWaitSource\":\"peer_request\"") !=
                std::string::npos);
          CHECK(snap_idr1.find("\"idrRecoveryLastCompletedSource\":\"peer_request\"") !=
                std::string::npos);
          CHECK(snap_idr1.find("\"idrRecoveryFirstWriteSemantics\":\"record_written\"") !=
                std::string::npos);
          // Repeated snapshot reads must not mutate recovery counts or wait.
          CHECK(extract_json_int(snap_idr2, "idrRecoveryRequests") ==
                extract_json_int(snap_idr1, "idrRecoveryRequests"));
          CHECK(extract_json_int(snap_idr2, "idrRecoveryCompleted") ==
                extract_json_int(snap_idr1, "idrRecoveryCompleted"));
          CHECK(extract_json_int(snap_idr2, "idrRecoveryLastWaitNs") ==
                extract_json_int(snap_idr1, "idrRecoveryLastWaitNs"));

          // 4) Live LanVideoConfig fallback TCP <-> re-negotiate UDP triggers forced IDR.
          std::uint32_t stream_id = 1U;
          {
            std::lock_guard slock(lan_link->session_mutex);
            if (lan_link->session != nullptr &&
                lan_link->session->active_video_stream().has_value()) {
              stream_id =
                  lan_link->session->active_video_stream()->video_stream_id;
            }
          }
          deskmate::protocol::LanVideoConfigMessage cfg_udp_init{};
          cfg_udp_init.version =
              deskmate::protocol::kLanVideoConfigEncodingVersion;
          cfg_udp_init.flags = 0;
          cfg_udp_init.udp_port = 19821;
          cfg_udp_init.max_shard_payload = 1200;
          cfg_udp_init.video_stream_id = stream_id;
          CHECK(dev_session.send_lan_video_config(cfg_udp_init) ==
                deskmate::protocol::SessionCommandStatus::Ok);
          for (int i = 0; i < 60 &&
                          lan_link->lan_diag_video_stream_id.load() != stream_id;
               ++i) {
            dev_session.pump();
            (void)enc_io.flush_tx();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
          }
          // Clear any initial keyframe pending before testing explicit transitions.
          lan_link->force_keyframe_pending.store(false);
          const auto before_switches =
              lan_link->transport_switch_keyframe_requests.load();

          // Switch to TCP fallback via client flag.
          deskmate::protocol::LanVideoConfigMessage cfg_tcp{};
          cfg_tcp.version = deskmate::protocol::kLanVideoConfigEncodingVersion;
          cfg_tcp.flags = deskmate::protocol::kLanVideoConfigFlagFallbackTcp;
          cfg_tcp.max_shard_payload = 1200;
          cfg_tcp.video_stream_id = stream_id;
          CHECK(dev_session.send_lan_video_config(cfg_tcp) ==
                deskmate::protocol::SessionCommandStatus::Ok);
          for (int i = 0; i < 80 &&
                          lan_link->transport_switch_keyframe_requests.load() <=
                              before_switches;
               ++i) {
            dev_session.pump();
            (void)enc_io.flush_tx();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
          }
          CHECK(lan_link->transport_switch_keyframe_requests.load() >=
                before_switches + 1U);
          CHECK(lan_link->force_keyframe_pending.load(std::memory_order_acquire));
          {
            const std::string fb_snap = take_cstr(dm_bridge_snapshot(bridge));
            CHECK(fb_snap.find("\"transport\":\"LAN TCP (Fallback)\"") !=
                  std::string::npos);
            CHECK(fb_snap.find(
                      "\"lanActiveFallbackReason\":\"client_fallback_tcp_flag\"") !=
                  std::string::npos);
          }

          // Re-negotiate back to UDP on same stream -> must trigger another forced IDR.
          lan_link->force_keyframe_pending.store(false);
          const auto before_udp_resume =
              lan_link->transport_switch_keyframe_requests.load();
          CHECK(dev_session.send_lan_video_config(cfg_udp_init) ==
                deskmate::protocol::SessionCommandStatus::Ok);
          for (int i = 0; i < 80 &&
                          lan_link->transport_switch_keyframe_requests.load() <=
                              before_udp_resume;
               ++i) {
            dev_session.pump();
            (void)enc_io.flush_tx();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
          }
          CHECK(lan_link->transport_switch_keyframe_requests.load() >=
                before_udp_resume + 1U);
          CHECK(lan_link->force_keyframe_pending.load(std::memory_order_acquire));
        }

        // P1-1: System wake recovery must NOT retire a live LAN link,
        // while still retiring an absent USB link.
        {
          auto absent_usb = make_test_usb_link(bridge, 99901, "usb:absent-wake",
                                               "AbsentUsb", "SER-ABSENT");
          absent_usb->active_bus = 250;
          absent_usb->active_address = 250;
          {
            std::lock_guard lock(bridge->links_mutex);
            bridge->links.emplace(absent_usb->link_id, absent_usb);
          }
          dm_bridge_handle_system_wake(bridge);
          for (int i = 0; i < 150 &&
                          !absent_usb->stop_requested.load();
               ++i) {
            dev_session.pump();
            (void)enc_io.flush_tx();
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
          }
          CHECK(absent_usb->stop_requested.load());
          CHECK(!lan_link->stop_requested.load());
          {
            std::lock_guard lock(bridge->links_mutex);
            bridge->links.erase(absent_usb->link_id);
          }
        }

        // Simulate same-device USB plug-in -> LAN must be silenced with intent (0, 0),
        // and reverse input/pen injection from the silenced LAN link must be suppressed.
        InputCallbackRecorder input_recorder;
        dm_bridge_set_link_input_callback(bridge, on_test_link_input,
                                          &input_recorder);
        intent_recorder.clear();
        auto usb_link = std::make_shared<DeviceLink>();
        usb_link->bridge = bridge;
        usb_link->link_id = 99902;
        usb_link->is_lan_link = false;
        usb_link->active_device_valid = true;
        usb_link->active_device.id = "usb:test-serial";
        usb_link->active_device.name = "TestTablet";
        deskmate::macos_bridge::notify_arbiter_usb_connected(bridge, usb_link);
        CHECK(lan_link->lan_silenced.load(std::memory_order_acquire));
        CHECK(lan_link->last_dispatched_capture_intent.load() == 0);
        CHECK(lan_link->last_dispatched_input_intent.load() == 0);
        {
          const auto evs = intent_recorder.snapshot();
          bool saw_silence = false;
          for (const auto &ev : evs) {
            if (ev.link_id == lan_link->link_id && ev.capture == 0 &&
                ev.input == 0) {
              saw_silence = true;
            }
          }
          CHECK(saw_silence);
        }
        {
          // Seed queued input + pen events and confirm C API drops them while silenced.
          {
            std::lock_guard lock(lan_link->input_mutex);
            deskmate::protocol::InputEvent ev{};
            ev.kind = deskmate::protocol::InputKind::TouchMove;
            ev.x = 0.5F;
            ev.y = 0.5F;
            lan_link->pending_inputs.push_back(ev);
            deskmate::protocol::PenInputEvent pen{};
            pen.phase = deskmate::protocol::PenPhase::Move;
            pen.x = 0.5F;
            pen.y = 0.5F;
            lan_link->pending_pen_inputs.push_back(pen);
          }
          DMInputEvent out_ev{};
          DMPenInputEvent out_pen{};
          CHECK(dm_bridge_take_input_for_link(bridge, lan_link->link_id,
                                              &out_ev, 1) == 0);
          CHECK(dm_bridge_take_pen_input_for_link(bridge, lan_link->link_id,
                                                  &out_pen, 1) == 0);

          // Live input packet sent by the silenced LAN peer must not fire callback.
          deskmate::protocol::InputEvent live_ev{};
          live_ev.kind = deskmate::protocol::InputKind::TouchMove;
          live_ev.x = 0.25F;
          live_ev.y = 0.25F;
          (void)dev_session.send_input(live_ev);
          for (int i = 0; i < 20; ++i) {
            dev_session.pump();
            (void)enc_io.flush_tx();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
          }
          CHECK(input_recorder.count.load() == 0);
          CHECK(dm_bridge_take_input_for_link(bridge, lan_link->link_id,
                                              &out_ev, 1) == 0);
        }
        dm_bridge_set_link_input_callback(bridge, nullptr, nullptr);

        // Simulate USB unplug -> LAN must resume and re-dispatch capture/input intent (1, 1).
        intent_recorder.clear();
        deskmate::macos_bridge::notify_arbiter_usb_disconnected(bridge,
                                                                usb_link);
        CHECK(!lan_link->lan_silenced.load(std::memory_order_acquire));
        CHECK(lan_link->needs_keyframe.load(std::memory_order_acquire));
        CHECK(lan_link->last_dispatched_capture_intent.load() == 1);
        CHECK(lan_link->last_dispatched_input_intent.load() == 1);
        {
          const auto evs = intent_recorder.snapshot();
          bool saw_resume = false;
          for (const auto &ev : evs) {
            if (ev.link_id == lan_link->link_id && ev.capture == 1 &&
                ev.input == 1) {
              saw_resume = true;
            }
          }
          CHECK(saw_resume);
        }
      }
    }
  }
  dm_bridge_set_link_intent_callback(bridge, nullptr, nullptr);

  // 5. Clear trusted devices and stop LAN service.
  CHECK(dm_bridge_lan_clear_trusted_devices(bridge) == 0);
  status = take_cstr(dm_bridge_lan_status_json(bridge));
  CHECK(extract_json_int(status, "trustedCount") == 0);

  CHECK(dm_bridge_set_lan_enabled(bridge, 0) == 0);
  status = take_cstr(dm_bridge_lan_status_json(bridge));
  CHECK(status.find("\"running\":false") != std::string::npos);

  dm_bridge_stop(bridge);
  dm_bridge_destroy(bridge);
  std::remove(trust_path.c_str());

  test_arbiter_edge_cases();
  test_media_recovery_and_diag_contracts();

  if (g_failures == 0) {
    std::cout << "lan_bridge_test: ALL PASSED\n";
  }
  return g_failures == 0 ? 0 : 1;
}
