#pragma once

#include "deskmate/lan_transport.hpp"
#include "deskmate/platform/lan_host_service.hpp"
#include "deskmate/windows/aoa_links.hpp"

#include <atomic>
#include <cctype>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>

namespace deskmate::windows {

inline constexpr std::uint32_t kUsbIpMaxBitrateKbps = 120'000U;

// Optional mixin implemented by transports that buffer encrypted outbound
// records below HostSendScheduler (e.g. LanLinkTransport).
class EncryptedTxTransport {
 public:
  virtual ~EncryptedTxTransport() = default;
  [[nodiscard]] virtual bool has_pending_encrypted_tx() const noexcept = 0;
  [[nodiscard]] virtual deskmate::protocol::IoStatus
  flush_pending_encrypted_tx() = 0;
};

// LinkTransport implementation backed by an authenticated LAN session
// (TcpByteIo + EncryptedByteIo for encrypted TCP control + LanUdpVideoSender
// for UDP/RS-FEC video with seamless TCP fallback).
class LanLinkTransport final : public LinkTransport,
                               public EncryptedTxTransport {
 public:
  LanLinkTransport(
      std::unique_ptr<deskmate::platform::TcpByteIo> tcp_io,
      std::unique_ptr<deskmate::lan::EncryptedByteIo> encrypted_io,
      std::unique_ptr<deskmate::platform::LanUdpVideoSender> udp_video,
      std::string peer_ip, std::string peer_fingerprint,
      bool is_usb_ip = false);
  ~LanLinkTransport() override;

  [[nodiscard]] deskmate::protocol::IoResult read(
      std::span<std::uint8_t> destination) override;
  [[nodiscard]] deskmate::protocol::IoResult write(
      std::span<const std::uint8_t> source) override;
  [[nodiscard]] deskmate::protocol::IoResult write_with_completion(
      std::span<const std::uint8_t> source,
      std::function<void(deskmate::protocol::WriteCompletion)> on_complete)
      override;
  void cancel() override;

  [[nodiscard]] bool alive() const override;
  [[nodiscard]] std::uint64_t rx_bytes() const override;
  [[nodiscard]] std::uint64_t tx_bytes() const override;
  [[nodiscard]] std::string last_error() const override;
  [[nodiscard]] std::string usb_speed_label() const override;
  [[nodiscard]] bool consume_write_blocked() noexcept override;
  [[nodiscard]] bool has_pending_encrypted_tx() const noexcept override;
  [[nodiscard]] deskmate::protocol::IoStatus flush_pending_encrypted_tx()
      override;

  [[nodiscard]] bool is_lan_transport() const override { return true; }
  [[nodiscard]] bool is_usb_ip_transport() const override { return is_usb_ip_; }
  [[nodiscard]] deskmate::platform::LanUdpVideoSender* lan_udp_sender()
      override {
    return udp_video_.get();
  }
  [[nodiscard]] const deskmate::platform::LanUdpVideoSender* lan_udp_sender()
      const override {
    return udp_video_.get();
  }
  [[nodiscard]] deskmate::platform::LanLinkMetrics lan_metrics()
      const override;
  void set_lan_silenced(bool silenced) override {
    silenced_.store(silenced, std::memory_order_release);
  }
  [[nodiscard]] bool is_lan_silenced() const override {
    return silenced_.load(std::memory_order_acquire);
  }
  [[nodiscard]] const std::string& peer_ip() const noexcept { return peer_ip_; }
  [[nodiscard]] const std::string& peer_fingerprint() const noexcept {
    return peer_fingerprint_;
  }

 private:
  void apply_write_result_status(deskmate::protocol::IoStatus status);
  std::unique_ptr<deskmate::platform::TcpByteIo> tcp_io_;
  std::unique_ptr<deskmate::lan::EncryptedByteIo> encrypted_io_;
  std::unique_ptr<deskmate::platform::LanUdpVideoSender> udp_video_;
  std::string peer_ip_;
  std::string peer_fingerprint_;
  bool is_usb_ip_{false};
  std::atomic<bool> alive_{true};
  std::atomic<bool> silenced_{false};
  std::atomic<bool> pending_encrypted_tx_{false};
  std::atomic<bool> write_blocked_{false};
  mutable std::mutex error_mutex_;
  std::string last_error_;
};

[[nodiscard]] inline std::string normalize_arbiter_device_key(
    std::string_view raw) {
  std::string out;
  out.reserve(raw.size());
  for (unsigned char ch : raw) {
    if (std::isalnum(ch) != 0) {
      out.push_back(static_cast<char>(std::tolower(ch)));
    }
  }
  return out;
}

[[nodiscard]] inline std::string resolve_usb_arbiter_key(
    const deskmate::platform::AoaIdentity& identity,
    std::string_view display_name = {}) {
  if (!display_name.empty()) {
    const std::string norm = normalize_arbiter_device_key(display_name);
    if (!norm.empty()) {
      return norm;
    }
  }
  const std::string aoa_name = deskmate::platform::aoa_display_name(identity);
  if (!aoa_name.empty()) {
    const std::string norm = normalize_arbiter_device_key(aoa_name);
    if (!norm.empty()) {
      return norm;
    }
  }
  if (!identity.serial.empty()) {
    return "serial:" + normalize_arbiter_device_key(identity.serial);
  }
  return deskmate::platform::aoa_device_id(identity);
}

[[nodiscard]] inline std::string resolve_lan_arbiter_key(
    const deskmate::lan::LanPeerIdentity& peer,
    std::string_view peer_ip = {}) {
  if (!peer.device_name.empty()) {
    const std::string norm = normalize_arbiter_device_key(peer.device_name);
    if (!norm.empty()) {
      return norm;
    }
  }
  if (!peer.fingerprint.empty()) {
    return "lan:" + peer.fingerprint;
  }
  return "lan:" + std::string(peer_ip);
}

}  // namespace deskmate::windows
