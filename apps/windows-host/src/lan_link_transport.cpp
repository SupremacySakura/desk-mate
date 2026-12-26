#include "deskmate/windows/lan_link_transport.hpp"

#include <utility>

namespace deskmate::windows {

LanLinkTransport::LanLinkTransport(
    std::unique_ptr<deskmate::platform::TcpByteIo> tcp_io,
    std::unique_ptr<deskmate::lan::EncryptedByteIo> encrypted_io,
    std::unique_ptr<deskmate::platform::LanUdpVideoSender> udp_video,
    std::string peer_ip, std::string peer_fingerprint, bool is_usb_ip)
    : tcp_io_(std::move(tcp_io)),
      encrypted_io_(std::move(encrypted_io)),
      udp_video_(std::move(udp_video)),
      peer_ip_(std::move(peer_ip)),
      peer_fingerprint_(std::move(peer_fingerprint)),
      is_usb_ip_(is_usb_ip),
      alive_(tcp_io_ != nullptr && tcp_io_->is_open() &&
             encrypted_io_ != nullptr),
      pending_encrypted_tx_(encrypted_io_ != nullptr &&
                            encrypted_io_->has_pending_tx()) {}

LanLinkTransport::~LanLinkTransport() { cancel(); }

deskmate::protocol::IoResult LanLinkTransport::read(
    std::span<std::uint8_t> destination) {
  if (!alive_.load(std::memory_order_acquire) || encrypted_io_ == nullptr) {
    return {deskmate::protocol::IoStatus::Closed, 0};
  }
  const auto res = encrypted_io_->read(destination);
  if (res.status == deskmate::protocol::IoStatus::Closed ||
      res.status == deskmate::protocol::IoStatus::Error) {
    alive_.store(false, std::memory_order_release);
    pending_encrypted_tx_.store(false, std::memory_order_release);
    write_blocked_.store(false, std::memory_order_release);
    if (res.status == deskmate::protocol::IoStatus::Error) {
      std::lock_guard lock(error_mutex_);
      last_error_ = "LAN encrypted TCP read error";
    }
  } else {
    pending_encrypted_tx_.store(encrypted_io_->has_pending_tx(),
                                std::memory_order_release);
  }
  return res;
}

deskmate::protocol::IoResult LanLinkTransport::write(
    std::span<const std::uint8_t> source) {
  if (!alive_.load(std::memory_order_acquire) || encrypted_io_ == nullptr) {
    pending_encrypted_tx_.store(false, std::memory_order_release);
    return {deskmate::protocol::IoStatus::Closed, 0};
  }
  const auto res = encrypted_io_->write(source);
  if (res.status == deskmate::protocol::IoStatus::Closed ||
      res.status == deskmate::protocol::IoStatus::Error) {
    alive_.store(false, std::memory_order_release);
    pending_encrypted_tx_.store(false, std::memory_order_release);
    write_blocked_.store(false, std::memory_order_release);
    if (res.status == deskmate::protocol::IoStatus::Error) {
      std::lock_guard lock(error_mutex_);
      last_error_ = "LAN encrypted TCP write error";
    }
  } else {
    const bool pending = encrypted_io_->has_pending_tx();
    pending_encrypted_tx_.store(pending, std::memory_order_release);
    if (res.status == deskmate::protocol::IoStatus::WouldBlock || pending) {
      write_blocked_.store(true, std::memory_order_release);
    }
  }
  return res;
}

deskmate::protocol::IoResult LanLinkTransport::write_with_completion(
    std::span<const std::uint8_t> source,
    std::function<void(deskmate::protocol::WriteCompletion)> on_complete) {
  if (!alive_.load(std::memory_order_acquire) || encrypted_io_ == nullptr) {
    pending_encrypted_tx_.store(false, std::memory_order_release);
    if (on_complete) {
      on_complete(deskmate::protocol::WriteCompletion{
          deskmate::protocol::IoStatus::Closed, source.size(), 0});
    }
    return {deskmate::protocol::IoStatus::Closed, 0};
  }
  auto wrapped =
      [this, callback = std::move(on_complete)](
          deskmate::protocol::WriteCompletion completion) mutable {
        if (completion.status != deskmate::protocol::IoStatus::Ok ||
            completion.completed_bytes != completion.requested_bytes) {
          alive_.store(false, std::memory_order_release);
          pending_encrypted_tx_.store(false, std::memory_order_release);
          write_blocked_.store(false, std::memory_order_release);
          if (completion.status == deskmate::protocol::IoStatus::Error) {
            std::lock_guard lock(error_mutex_);
            last_error_ = "LAN encrypted TCP write error";
          }
        }
        if (callback) {
          callback(completion);
        }
      };
  const auto res =
      encrypted_io_->write_with_completion(source, std::move(wrapped));
  if (res.status == deskmate::protocol::IoStatus::Closed ||
      res.status == deskmate::protocol::IoStatus::Error) {
    alive_.store(false, std::memory_order_release);
    pending_encrypted_tx_.store(false, std::memory_order_release);
    write_blocked_.store(false, std::memory_order_release);
    if (res.status == deskmate::protocol::IoStatus::Error) {
      std::lock_guard lock(error_mutex_);
      last_error_ = "LAN encrypted TCP write error";
    }
  } else {
    const bool pending = encrypted_io_->has_pending_tx();
    pending_encrypted_tx_.store(pending, std::memory_order_release);
    if (res.status == deskmate::protocol::IoStatus::WouldBlock || pending) {
      write_blocked_.store(true, std::memory_order_release);
    }
  }
  return res;
}

void LanLinkTransport::cancel() {
  alive_.store(false, std::memory_order_release);
  pending_encrypted_tx_.store(false, std::memory_order_release);
  write_blocked_.store(false, std::memory_order_release);
  if (udp_video_ != nullptr) {
    udp_video_->stop();
  }
  if (encrypted_io_ != nullptr) {
    encrypted_io_->cancel();
  }
  if (tcp_io_ != nullptr) {
    tcp_io_->cancel();
  }
}

bool LanLinkTransport::alive() const {
  return alive_.load(std::memory_order_acquire) && tcp_io_ != nullptr &&
         tcp_io_->is_open() && encrypted_io_ != nullptr &&
         !encrypted_io_->failed();
}

std::uint64_t LanLinkTransport::rx_bytes() const {
  return tcp_io_ != nullptr ? tcp_io_->rx_bytes() : 0;
}

std::uint64_t LanLinkTransport::tx_bytes() const {
  return tcp_io_ != nullptr ? tcp_io_->tx_bytes() : 0;
}

std::string LanLinkTransport::last_error() const {
  std::lock_guard lock(error_mutex_);
  return last_error_;
}

std::string LanLinkTransport::usb_speed_label() const {
  if (udp_video_ != nullptr) {
    const auto m = udp_video_->metrics();
    if (m.udp_bound && !m.fallback_tcp) {
      return is_usb_ip_ ? "USB 共享网络 (UDP+FEC)" : "LAN UDP+FEC";
    }
  }
  return is_usb_ip_ ? "USB 共享网络 (TCP)" : "LAN TCP";
}

bool LanLinkTransport::consume_write_blocked() noexcept {
  return write_blocked_.exchange(false, std::memory_order_acq_rel);
}

bool LanLinkTransport::has_pending_encrypted_tx() const noexcept {
  return alive_.load(std::memory_order_acquire) &&
         pending_encrypted_tx_.load(std::memory_order_acquire);
}

deskmate::protocol::IoStatus LanLinkTransport::flush_pending_encrypted_tx() {
  if (!alive_.load(std::memory_order_acquire) || encrypted_io_ == nullptr) {
    pending_encrypted_tx_.store(false, std::memory_order_release);
    write_blocked_.store(false, std::memory_order_release);
    return deskmate::protocol::IoStatus::Closed;
  }
  const auto status = encrypted_io_->flush_pending_tx();
  if (status == deskmate::protocol::IoStatus::Closed ||
      status == deskmate::protocol::IoStatus::Error) {
    alive_.store(false, std::memory_order_release);
    pending_encrypted_tx_.store(false, std::memory_order_release);
    write_blocked_.store(false, std::memory_order_release);
    if (status == deskmate::protocol::IoStatus::Error) {
      std::lock_guard lock(error_mutex_);
      last_error_ = "LAN encrypted TCP write error";
    }
    return status;
  }
  const bool pending = encrypted_io_->has_pending_tx();
  pending_encrypted_tx_.store(pending, std::memory_order_release);
  if (status == deskmate::protocol::IoStatus::WouldBlock || pending) {
    write_blocked_.store(true, std::memory_order_release);
  }
  return status;
}

deskmate::platform::LanLinkMetrics LanLinkTransport::lan_metrics() const {
  if (udp_video_ != nullptr) {
    return udp_video_->metrics();
  }
  return {};
}

}  // namespace deskmate::windows
