#include "DMBridge.h"
#include "deskmate/lan_crypto.hpp"
#include "deskmate/lan_transport.hpp"
#include "deskmate/platform/lan_socket.hpp"
#include "deskmate/session.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <unistd.h>

namespace {

int g_failures = 0;

void check(bool cond, const char *expr, int line) {
  if (!cond) {
    std::cerr << "FAIL line " << line << ": " << expr << "\n";
    ++g_failures;
  }
}

#define CHECK(expr) check((expr), #expr, __LINE__)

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

  // 4. Reconnect via TrustedReconnect (1-RTT) and verify LAN link in snapshot.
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

      bool found_lan_link = false;
      for (int i = 0; i < 60; ++i) {
        const std::string snap = take_cstr(dm_bridge_snapshot(bridge));
        if (snap.find("\"isLan\":true") != std::string::npos) {
          found_lan_link = true;
          break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
      }
      CHECK(found_lan_link);
    }
  }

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

  if (g_failures == 0) {
    std::cout << "lan_bridge_test: ALL PASSED\n";
  }
  return g_failures == 0 ? 0 : 1;
}
