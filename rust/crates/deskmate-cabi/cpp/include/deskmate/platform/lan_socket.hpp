#pragma once

#include "deskmate/byte_io.hpp"
#include "deskmate/detail/cabi_helpers.hpp"

#include <algorithm>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace deskmate::platform {

#if defined(_WIN32)
using NativeSocketHandle = std::uintptr_t;
#else
using NativeSocketHandle = int;
#endif

struct LocalLanInterface {
  std::string name;
  std::string ipv4;
  int priority{0};
  bool is_usb_tether{false};
  std::string ipv4_mask;

  friend bool operator==(const LocalLanInterface&, const LocalLanInterface&) = default;
};

struct LocalLanInterfaces {
  std::string preferred_ipv4;
  std::vector<LocalLanInterface> candidates;
};

inline void rank_local_lan_interfaces(LocalLanInterfaces& result) {
  std::ranges::sort(result.candidates, [](const auto& a, const auto& b) {
    if (a.priority != b.priority) {
      return a.priority > b.priority;
    }
    if (a.name != b.name) {
      return a.name < b.name;
    }
    return a.ipv4 < b.ipv4;
  });
  result.preferred_ipv4 = result.candidates.empty()
      ? std::string{} : result.candidates.front().ipv4;
}

[[nodiscard]] inline int lan_ipv4_priority(std::string_view ip) noexcept {
  return dm_lan_ipv4_priority(cabi_detail::to_slice(ip));
}

[[nodiscard]] inline bool is_usb_network_interface(std::string_view name,
                                                   std::string_view ip) noexcept {
  return dm_lan_is_usb_network_interface(cabi_detail::to_slice(name), cabi_detail::to_slice(ip));
}

[[nodiscard]] inline LocalLanInterfaces enumerate_local_lan_ipv4() {
  LocalLanInterfaces out;
  dm_lan_enumerate_local_ipv4(&out, [](void* ctx, const DmLocalLanInterface* entries,
                                     std::size_t size) {
    auto& result = *static_cast<LocalLanInterfaces*>(ctx);
    result.candidates.reserve(size);
    for (std::size_t i = 0; i < size; ++i) {
      const auto& entry = entries[i];
      result.candidates.push_back({
          cabi_detail::to_string(entry.name), cabi_detail::to_string(entry.ipv4),
          entry.priority, entry.is_usb_tether, cabi_detail::to_string(entry.ipv4_mask)});
    }
    if (!result.candidates.empty()) {
      result.preferred_ipv4 = result.candidates.front().ipv4;
    }
  });
  return out;
}

[[nodiscard]] inline bool is_peer_on_usb_network(
    std::string_view peer_ip, const LocalLanInterfaces& local_ifaces) {
  std::vector<DmLocalLanInterface> entries;
  entries.reserve(local_ifaces.candidates.size());
  for (const auto& iface : local_ifaces.candidates) {
    entries.push_back({cabi_detail::to_slice(iface.name), cabi_detail::to_slice(iface.ipv4),
                       cabi_detail::to_slice(iface.ipv4_mask), iface.priority,
                       iface.is_usb_tether, false, false});
  }
  return dm_lan_is_peer_on_usb_network(cabi_detail::to_slice(peer_ip),
                                       entries.data(), entries.size());
}

[[nodiscard]] inline bool fill_os_random(std::span<std::uint8_t> bytes) noexcept {
  return dm_lan_fill_os_random(bytes.data(), bytes.size());
}

namespace detail {
[[nodiscard]] inline protocol::IoResult socket_result(DmIoResult result) noexcept {
  return {static_cast<protocol::IoStatus>(result.status), result.bytes};
}
}  // namespace detail

class TcpByteIo final : public protocol::ByteIo {
 public:
  using Handle = std::unique_ptr<DmTcpByteIo, decltype(&dm_lan_tcp_free)>;

  TcpByteIo() noexcept = default;
  explicit TcpByteIo(Handle handle) noexcept : handle_(std::move(handle)) {}

  [[nodiscard]] static bool connect(
      std::string_view peer_ip, std::uint16_t peer_port, TcpByteIo& out,
      bool allow_loopback = false, int timeout_ms = 3000) noexcept {
    Handle handle(dm_lan_tcp_connect(cabi_detail::to_slice(peer_ip), peer_port,
                                     allow_loopback, timeout_ms, nullptr,
                                     nullptr, nullptr),
                  dm_lan_tcp_free);
    if (!handle) {
      return false;
    }
    out.handle_ = std::move(handle);
    return true;
  }

  [[nodiscard]] protocol::IoResult read(std::span<std::uint8_t> data) override {
    return detail::socket_result(dm_lan_tcp_read(handle_.get(), data.data(), data.size()));
  }
  [[nodiscard]] protocol::IoResult write(std::span<const std::uint8_t> data) override {
    return detail::socket_result(dm_lan_tcp_write(handle_.get(), cabi_detail::to_slice(data)));
  }
  void cancel() override { dm_lan_tcp_cancel(handle_.get()); }
  void shutdown_for_interrupt() noexcept { dm_lan_tcp_shutdown_for_interrupt(handle_.get()); }
  void close() noexcept { dm_lan_tcp_close(handle_.get()); }

  [[nodiscard]] bool is_open() const noexcept { return dm_lan_tcp_is_open(handle_.get()); }
  [[nodiscard]] NativeSocketHandle native_handle() const noexcept {
    return static_cast<NativeSocketHandle>(dm_lan_tcp_native_handle(handle_.get()));
  }
  [[nodiscard]] std::uint64_t rx_bytes() const noexcept {
    return dm_lan_tcp_rx_bytes(handle_.get());
  }
  [[nodiscard]] std::uint64_t tx_bytes() const noexcept {
    return dm_lan_tcp_tx_bytes(handle_.get());
  }

 private:
  Handle handle_{nullptr, dm_lan_tcp_free};
};

class UdpSocket {
 public:
  void close() noexcept { dm_lan_udp_socket_close(handle_.get()); }

  [[nodiscard]] bool bind(std::uint16_t port, bool allow_broadcast = false,
                          std::string_view bind_ip = {}, bool enlarge_buffers = true,
                          bool allow_loopback = false) noexcept {
    return dm_lan_udp_socket_bind(handle_.get(), port, allow_broadcast,
                                  cabi_detail::to_slice(bind_ip), enlarge_buffers,
                                  allow_loopback);
  }
  [[nodiscard]] protocol::IoResult send_to(
      std::span<const std::uint8_t> data, std::string_view peer_ip,
      std::uint16_t peer_port, bool allow_loopback = false) noexcept {
    return detail::socket_result(dm_lan_udp_socket_send_to(
        handle_.get(), cabi_detail::to_slice(data), cabi_detail::to_slice(peer_ip),
        peer_port, allow_loopback));
  }

 private:
  std::unique_ptr<DmUdpSocket, decltype(&dm_lan_udp_socket_free)> handle_{
      dm_lan_udp_socket_new(), dm_lan_udp_socket_free};
};

}  // namespace deskmate::platform
