#pragma once

#include "deskmate/byte_io.hpp"
#include "deskmate/lan_policy.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace deskmate::platform {

#if defined(_WIN32)
using NativeSocketHandle = std::uintptr_t;
inline constexpr NativeSocketHandle kInvalidNativeSocket =
    static_cast<NativeSocketHandle>(~std::uintptr_t{0});
#else
using NativeSocketHandle = int;
inline constexpr NativeSocketHandle kInvalidNativeSocket = -1;
#endif

// Reference-counted WinSock2 initializer (Windows WSAStartup(2.2); no-op on POSIX).
class WinSockScope {
 public:
  WinSockScope() noexcept;
  ~WinSockScope() noexcept;

  WinSockScope(const WinSockScope&) = delete;
  WinSockScope& operator=(const WinSockScope&) = delete;
  WinSockScope(WinSockScope&& other) noexcept;
  WinSockScope& operator=(WinSockScope&& other) noexcept;

  [[nodiscard]] bool ok() const noexcept { return ok_; }

 private:
  bool ok_{false};
};

// Ensures WinSock2 is initialized (idempotent, thread-safe).
[[nodiscard]] bool ensure_winsock_initialized() noexcept;

// Fills `out` with cryptographically secure OS randomness:
// - macOS: arc4random_buf
// - Windows: BCryptGenRandom
// - Linux: getrandom / /dev/urandom
[[nodiscard]] bool fill_os_random(std::span<std::uint8_t> out) noexcept;

struct LocalLanInterface {
  std::string name;
  std::string ipv4;
  int priority{0};  // Higher is better: RFC1918 (300..320) > USB tether (250) > CGNAT (200) > LinkLocal (100).
  bool is_usb_tether{false};
  std::string ipv4_mask{};  // Optional dotted-quad netmask (empty => /24 fallback).

  friend bool operator==(const LocalLanInterface&,
                         const LocalLanInterface&) = default;
};

struct LocalLanInterfaces {
  std::string preferred_ipv4;
  std::vector<LocalLanInterface> candidates;
};

// Enumerates UP, non-loopback local IPv4 interfaces validated via
// `deskmate::lan::validate_lan_address(ip, false)` and sorted by priority:
// RFC1918 (192.168/16, 10/8, 172.16-31/12) > USB tether (250) > CGNAT (100.64/10) > Link-Local (169.254/16).
// Active USB CDC-NCM / RNDIS / ECM / USB-Ethernet interfaces are always included
// so LAN discovery probes automatically cover IP-over-USB subnets.
[[nodiscard]] LocalLanInterfaces enumerate_local_lan_ipv4();

// Computes priority tier for an IPv4 address string (0 if not private LAN).
[[nodiscard]] int lan_ipv4_priority(std::string_view ipv4) noexcept;

// Returns true if `if_name` / `ipv4` represents a USB CDC-NCM / RNDIS / ECM /
// USB-Ethernet or USB tethering network interface.
[[nodiscard]] bool is_usb_network_interface(std::string_view if_name,
                                            std::string_view ipv4) noexcept;

// Returns true if `peer_ip` shares a subnet (using `ipv4_mask` when present,
// or /24 fallback when empty) with any `is_usb_tether` candidate in
// `local_ifaces`. Loopback is NOT treated as USB network here so unit tests on
// 127.0.0.1 are never misclassified; use `is_local_usb_tunnel_peer()` when
// checking explicit HDC/ADB port forwards.
[[nodiscard]] bool is_peer_on_usb_network(
    std::string_view peer_ip, const LocalLanInterfaces& local_ifaces) noexcept;

// Parses Linux `/proc/net/arp` text and returns deduplicated active (ATF_COM
// 0x2, non-zero MAC) private IPv4 peers on USB tethering interfaces/subnets.
[[nodiscard]] std::vector<std::string> parse_proc_net_arp_usb_peers(
    std::string_view arp_text, const LocalLanInterfaces& local_ifaces);

// Reads `/proc/net/arp` on Linux/HarmonyOS/Android and returns active USB
// tethering peer IPv4 addresses (returns empty vector on error or other OSes).
[[nodiscard]] std::vector<std::string> enumerate_active_usb_arp_peers(
    const LocalLanInterfaces& local_ifaces);

// Returns true if `peer_ip` is the IPv4 loopback address used for explicit
// local HDC/ADB port-forward tunnels (127.0.0.1).
[[nodiscard]] bool is_local_usb_tunnel_peer(std::string_view peer_ip) noexcept;

// Maps a platform socket errno / WSA error code from TCP connect into a
// normalized short diagnostic token (e.g. connect_refused, connect_unreachable,
// connect_permission_denied, connect_error_<n>, tcp_connect_failed).
[[nodiscard]] std::string format_tcp_connect_error(int os_error) noexcept;

// Non-blocking TCP ByteIo adapter with TCP_NODELAY, SO_KEEPALIVE, and SIGPIPE suppression.
class TcpByteIo final : public deskmate::protocol::ByteIo {
 public:
  TcpByteIo() noexcept = default;
  explicit TcpByteIo(NativeSocketHandle fd, std::string peer_ip = {},
                     std::uint16_t peer_port = 0) noexcept;
  ~TcpByteIo() noexcept override;

  TcpByteIo(const TcpByteIo&) = delete;
  TcpByteIo& operator=(const TcpByteIo&) = delete;
  TcpByteIo(TcpByteIo&& other) noexcept;
  TcpByteIo& operator=(TcpByteIo&& other) noexcept;

  // Connects to a validated LAN IPv4/IPv6 peer (polls in <=50ms slices up to
  // timeout_ms so cancel_flag/secondary_cancel_flag abort within <=50ms,
  // then switches socket to non-blocking mode).
  [[nodiscard]] static bool connect(
      std::string_view peer_ip,
      std::uint16_t peer_port,
      TcpByteIo& out,
      bool allow_loopback = false,
      int timeout_ms = 3000,
      const std::atomic<bool>* cancel_flag = nullptr,
      const std::atomic<bool>* secondary_cancel_flag = nullptr,
      std::string* out_error_detail = nullptr) noexcept;

  [[nodiscard]] deskmate::protocol::IoResult read(
      std::span<std::uint8_t> destination) override;
  [[nodiscard]] deskmate::protocol::IoResult write(
      std::span<const std::uint8_t> source) override;
  void cancel() override;

  // Non-destructive shutdown of the underlying socket to wake blocked I/O.
  void shutdown_for_interrupt() noexcept;
  void close() noexcept;
  [[nodiscard]] bool is_open() const noexcept;
  [[nodiscard]] NativeSocketHandle native_handle() const noexcept;
  [[nodiscard]] const std::string& peer_ip() const noexcept { return peer_ip_; }
  [[nodiscard]] std::uint16_t peer_port() const noexcept { return peer_port_; }
  [[nodiscard]] std::uint64_t rx_bytes() const noexcept {
    return rx_bytes_.load(std::memory_order_relaxed);
  }
  [[nodiscard]] std::uint64_t tx_bytes() const noexcept {
    return tx_bytes_.load(std::memory_order_relaxed);
  }

 private:
  void configure_socket() noexcept;

  mutable std::mutex fd_mutex_;
  NativeSocketHandle fd_{kInvalidNativeSocket};
  std::string peer_ip_;
  std::uint16_t peer_port_{0};
  std::atomic<bool> cancelled_{false};
  std::atomic<std::uint64_t> rx_bytes_{0};
  std::atomic<std::uint64_t> tx_bytes_{0};
};

// Non-blocking TCP listener enforcing `validate_lan_address` on every accepted peer.
class TcpListener {
 public:
  TcpListener() noexcept = default;
  ~TcpListener() noexcept;

  TcpListener(const TcpListener&) = delete;
  TcpListener& operator=(const TcpListener&) = delete;
  TcpListener(TcpListener&& other) noexcept;
  TcpListener& operator=(TcpListener&& other) noexcept;

  // Binds and listens on `port` (0 = OS-assigned ephemeral port).
  // `bind_ip` empty => INADDR_ANY (0.0.0.0); otherwise binds specific IPv4.
  [[nodiscard]] bool listen(std::uint16_t port,
                            std::string_view bind_ip = {},
                            int backlog = 16) noexcept;
  void close() noexcept;

  [[nodiscard]] bool is_open() const noexcept {
    return fd_ != kInvalidNativeSocket;
  }
  [[nodiscard]] std::uint16_t local_port() const noexcept {
    return local_port_;
  }

  // Non-blocking accept. Returns true if a valid LAN peer was accepted.
  // Connections from disallowed addresses are immediately closed and skipped.
  [[nodiscard]] bool accept(TcpByteIo& out, bool allow_loopback = false);

 private:
  mutable std::mutex fd_mutex_;
  NativeSocketHandle fd_{kInvalidNativeSocket};
  std::uint16_t local_port_{0};
};

// Non-blocking UDP socket with enlarged 2-4 MiB buffers and LAN address validation.
class UdpSocket {
 public:
  UdpSocket() noexcept = default;
  ~UdpSocket() noexcept;

  UdpSocket(const UdpSocket&) = delete;
  UdpSocket& operator=(const UdpSocket&) = delete;
  UdpSocket(UdpSocket&& other) noexcept;
  UdpSocket& operator=(UdpSocket&& other) noexcept;

  // Binds to `port` (0 = ephemeral). `bind_ip` empty => INADDR_ANY (0.0.0.0).
  [[nodiscard]] bool bind(std::uint16_t port,
                          bool allow_broadcast = false,
                          std::string_view bind_ip = {},
                          bool enlarge_buffers = true) noexcept;
  void close() noexcept;

  // Non-destructive shutdown of the underlying socket to wake blocked I/O.
  void shutdown_for_interrupt() noexcept;

  [[nodiscard]] bool is_open() const noexcept {
    return fd_ != kInvalidNativeSocket;
  }
  [[nodiscard]] NativeSocketHandle native_handle() const noexcept {
    return fd_;
  }
  [[nodiscard]] std::uint16_t local_port() const noexcept {
    return local_port_;
  }

  // Sends a datagram to a validated LAN IPv4 address.
  [[nodiscard]] deskmate::protocol::IoResult send_to(
      std::span<const std::uint8_t> data,
      std::string_view peer_ip,
      std::uint16_t peer_port,
      bool allow_loopback = false) noexcept;

  // Sends a limited broadcast datagram strictly to 255.255.255.255:<port>
  // (used exclusively for LAN discovery probes; requires allow_broadcast=true).
  [[nodiscard]] deskmate::protocol::IoResult send_limited_broadcast(
      std::span<const std::uint8_t> data,
      std::uint16_t port) noexcept;

  // Receives a datagram from a validated LAN IPv4 address.
  // Datagrams from non-LAN addresses are dropped and skipped.
  [[nodiscard]] deskmate::protocol::IoResult recv_from(
      std::span<std::uint8_t> out,
      std::string& peer_ip,
      std::uint16_t& peer_port,
      bool allow_loopback = false);

 private:
  mutable std::mutex fd_mutex_;
  NativeSocketHandle fd_{kInvalidNativeSocket};
  std::uint16_t local_port_{0};
};

// Thread-safe non-destructive shutdown on a raw socket handle (SHUT_RDWR / SD_BOTH).
void shutdown_native_socket_for_interrupt(NativeSocketHandle fd) noexcept;

}  // namespace deskmate::platform
