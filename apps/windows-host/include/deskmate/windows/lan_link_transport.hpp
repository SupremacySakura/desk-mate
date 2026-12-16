#pragma once

#include "deskmate/lan_transport.hpp"
#include "deskmate/platform/lan_host_service.hpp"
#include "deskmate/windows/aoa_links.hpp"

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>

namespace deskmate::windows {

// LinkTransport implementation backed by an authenticated LAN session
// (TcpByteIo + EncryptedByteIo for encrypted TCP control + LanUdpVideoSender
// for UDP/RS-FEC video with seamless TCP fallback).
class LanLinkTransport final : public LinkTransport {
 public:
  LanLinkTransport(
      std::unique_ptr<deskmate::platform::TcpByteIo> tcp_io,
      std::unique_ptr<deskmate::lan::EncryptedByteIo> encrypted_io,
      std::unique_ptr<deskmate::platform::LanUdpVideoSender> udp_video,
      std::string peer_ip, std::string peer_fingerprint);
  ~LanLinkTransport() override;

  [[nodiscard]] deskmate::protocol::IoResult read(
      std::span<std::uint8_t> destination) override;
  [[nodiscard]] deskmate::protocol::IoResult write(
      std::span<const std::uint8_t> source) override;
  void cancel() override;

  [[nodiscard]] bool alive() const override;
  [[nodiscard]] std::uint64_t rx_bytes() const override;
  [[nodiscard]] std::uint64_t tx_bytes() const override;
  [[nodiscard]] std::string last_error() const override;
  [[nodiscard]] std::string usb_speed_label() const override;

  [[nodiscard]] bool is_lan_transport() const override { return true; }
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
  std::unique_ptr<deskmate::platform::TcpByteIo> tcp_io_;
  std::unique_ptr<deskmate::lan::EncryptedByteIo> encrypted_io_;
  std::unique_ptr<deskmate::platform::LanUdpVideoSender> udp_video_;
  std::string peer_ip_;
  std::string peer_fingerprint_;
  std::atomic<bool> alive_{true};
  std::atomic<bool> silenced_{false};
  mutable std::mutex error_mutex_;
  std::string last_error_;
};

}  // namespace deskmate::windows
