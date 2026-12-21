#include "deskmate/platform/lan_socket.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <mutex>
#include <set>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <bcrypt.h>
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>
#if defined(__APPLE__) || defined(__ANDROID__)
#include <stdlib.h>
#elif defined(__linux__) && !defined(__ANDROID__)
#include <sys/random.h>
#endif
#endif

namespace deskmate::platform {
namespace {

#if defined(_WIN32)
using SocketLen = int;

void close_native_socket(NativeSocketHandle fd) noexcept {
  if (fd != kInvalidNativeSocket) {
    ::closesocket(static_cast<SOCKET>(fd));
  }
}

bool set_nonblocking(NativeSocketHandle fd, bool nonblocking) noexcept {
  u_long mode = nonblocking ? 1UL : 0UL;
  return ::ioctlsocket(static_cast<SOCKET>(fd), FIONBIO, &mode) == 0;
}

bool is_would_block_error() noexcept {
  const int err = ::WSAGetLastError();
  return err == WSAEWOULDBLOCK || err == WSAEINPROGRESS;
}

bool is_interrupted_error() noexcept {
  return ::WSAGetLastError() == WSAEINTR;
}

std::mutex g_winsock_mutex;
int g_winsock_refcount = 0;

bool winsock_add_ref() noexcept {
  std::lock_guard<std::mutex> lock(g_winsock_mutex);
  if (g_winsock_refcount == 0) {
    WSADATA wsa{};
    if (::WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
      return false;
    }
  }
  ++g_winsock_refcount;
  return true;
}

void winsock_release() noexcept {
  std::lock_guard<std::mutex> lock(g_winsock_mutex);
  if (g_winsock_refcount > 0) {
    --g_winsock_refcount;
    if (g_winsock_refcount == 0) {
      ::WSACleanup();
    }
  }
}

#else
using SocketLen = socklen_t;

void close_native_socket(NativeSocketHandle fd) noexcept {
  if (fd != kInvalidNativeSocket) {
    ::close(fd);
  }
}

bool set_nonblocking(NativeSocketHandle fd, bool nonblocking) noexcept {
  const int flags = ::fcntl(fd, F_GETFL, 0);
  if (flags < 0) {
    return false;
  }
  const int next = nonblocking ? (flags | O_NONBLOCK) : (flags & ~O_NONBLOCK);
  return ::fcntl(fd, F_SETFL, next) == 0;
}

bool is_would_block_error() noexcept {
  return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINPROGRESS;
}

bool is_interrupted_error() noexcept {
  return errno == EINTR;
}
#endif

bool parse_ipv4_octets(std::string_view ip,
                       std::array<std::uint8_t, 4>& out) noexcept {
  std::size_t pos = 0;
  for (std::size_t i = 0; i < 4; ++i) {
    if (pos >= ip.size()) {
      return false;
    }
    unsigned int val = 0;
    std::size_t digits = 0;
    while (pos < ip.size() && ip[pos] >= '0' && ip[pos] <= '9') {
      val = val * 10u + static_cast<unsigned int>(ip[pos] - '0');
      if (val > 255u) {
        return false;
      }
      ++digits;
      ++pos;
    }
    if (digits == 0) {
      return false;
    }
    out[i] = static_cast<std::uint8_t>(val);
    if (i < 3) {
      if (pos >= ip.size() || ip[pos] != '.') {
        return false;
      }
      ++pos;
    }
  }
  return pos == ip.size();
}

bool format_sockaddr_ipv4(const sockaddr_in& addr, std::string& ip_out,
                          std::uint16_t& port_out) {
  char buf[INET_ADDRSTRLEN]{};
  if (::inet_ntop(AF_INET, &addr.sin_addr, buf, sizeof(buf)) == nullptr) {
    return false;
  }
  ip_out.assign(buf);
  port_out = ntohs(addr.sin_port);
  return true;
}

bool build_sockaddr_ipv4(std::string_view ip, std::uint16_t port,
                         sockaddr_in& out) noexcept {
  std::memset(&out, 0, sizeof(out));
  out.sin_family = AF_INET;
  out.sin_port = htons(port);
  if (ip.empty()) {
    out.sin_addr.s_addr = htonl(INADDR_ANY);
    return true;
  }
  std::string ip_str(ip);
  return ::inet_pton(AF_INET, ip_str.c_str(), &out.sin_addr) == 1;
}

std::uint16_t query_local_port(NativeSocketHandle fd) noexcept {
  sockaddr_in addr{};
  SocketLen len = static_cast<SocketLen>(sizeof(addr));
  if (::getsockname(
#if defined(_WIN32)
          static_cast<SOCKET>(fd),
#else
          fd,
#endif
          reinterpret_cast<sockaddr*>(&addr), &len) != 0) {
    return 0;
  }
  return ntohs(addr.sin_port);
}

void try_set_socket_buffer(NativeSocketHandle fd, int optname,
                           int desired_bytes) noexcept {
#if defined(_WIN32)
  const auto s = static_cast<SOCKET>(fd);
  const char* optval = reinterpret_cast<const char*>(&desired_bytes);
#else
  const int s = fd;
  const void* optval = &desired_bytes;
#endif
  if (::setsockopt(s, SOL_SOCKET, optname, optval, sizeof(desired_bytes)) !=
      0) {
    const int fallback = desired_bytes / 2;
#if defined(_WIN32)
    const char* fbval = reinterpret_cast<const char*>(&fallback);
#else
    const void* fbval = &fallback;
#endif
    (void)::setsockopt(s, SOL_SOCKET, optname, fbval, sizeof(fallback));
  }
}

}  // namespace

// --- WinSockScope ---

WinSockScope::WinSockScope() noexcept {
#if defined(_WIN32)
  ok_ = winsock_add_ref();
#else
  ok_ = true;
#endif
}

WinSockScope::~WinSockScope() noexcept {
#if defined(_WIN32)
  if (ok_) {
    winsock_release();
  }
#endif
}

WinSockScope::WinSockScope(WinSockScope&& other) noexcept : ok_(other.ok_) {
  other.ok_ = false;
}

WinSockScope& WinSockScope::operator=(WinSockScope&& other) noexcept {
  if (this != &other) {
#if defined(_WIN32)
    if (ok_) {
      winsock_release();
    }
#endif
    ok_ = other.ok_;
    other.ok_ = false;
  }
  return *this;
}

bool ensure_winsock_initialized() noexcept {
#if defined(_WIN32)
  static WinSockScope g_process_winsock;
  return g_process_winsock.ok();
#else
  return true;
#endif
}

// --- fill_os_random ---

bool fill_os_random(std::span<std::uint8_t> out) noexcept {
  if (out.empty()) {
    return true;
  }
#if defined(__APPLE__) || defined(__ANDROID__)
  ::arc4random_buf(out.data(), out.size());
  return true;
#elif defined(_WIN32)
  const NTSTATUS st = ::BCryptGenRandom(
      nullptr, reinterpret_cast<PUCHAR>(out.data()),
      static_cast<ULONG>(out.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG);
  return st >= 0;
#elif defined(__linux__) && !defined(__ANDROID__)
  std::size_t filled = 0;
  while (filled < out.size()) {
    const ssize_t n =
        ::getrandom(out.data() + filled, out.size() - filled, 0);
    if (n > 0) {
      filled += static_cast<std::size_t>(n);
      continue;
    }
    if (n < 0 && errno == EINTR) {
      continue;
    }
    break;
  }
  if (filled == out.size()) {
    return true;
  }
  const int fd = ::open("/dev/urandom", O_RDONLY);
  if (fd < 0) {
    return false;
  }
  while (filled < out.size()) {
    const ssize_t n = ::read(fd, out.data() + filled, out.size() - filled);
    if (n > 0) {
      filled += static_cast<std::size_t>(n);
    } else if (n < 0 && errno == EINTR) {
      continue;
    } else {
      ::close(fd);
      return false;
    }
  }
  ::close(fd);
  return true;
#else
  const int fd = ::open("/dev/urandom", O_RDONLY);
  if (fd < 0) {
    return false;
  }
  std::size_t filled = 0;
  while (filled < out.size()) {
    const ssize_t n = ::read(fd, out.data() + filled, out.size() - filled);
    if (n > 0) {
      filled += static_cast<std::size_t>(n);
    } else if (n < 0 && errno == EINTR) {
      continue;
    } else {
      ::close(fd);
      return false;
    }
  }
  ::close(fd);
  return true;
#endif
}

// --- enumerate_local_lan_ipv4 ---

int lan_ipv4_priority(std::string_view ipv4) noexcept {
  if (deskmate::lan::validate_lan_address(ipv4, false) !=
      deskmate::lan::LanPolicyError::Ok) {
    return 0;
  }
  std::array<std::uint8_t, 4> o{};
  if (!parse_ipv4_octets(ipv4, o)) {
    return 0;
  }
  // RFC1918: 192.168.0.0/16, 10.0.0.0/8, 172.16.0.0/12
  if (o[0] == 192 && o[1] == 168) {
    return 320;
  }
  if (o[0] == 10) {
    return 310;
  }
  if (o[0] == 172 && o[1] >= 16 && o[1] <= 31) {
    return 300;
  }
  // CGNAT: 100.64.0.0/10
  if (o[0] == 100 && o[1] >= 64 && o[1] <= 127) {
    return 200;
  }
  // Link-local: 169.254.0.0/16
  if (o[0] == 169 && o[1] == 254) {
    return 100;
  }
  return 50;
}

LocalLanInterfaces enumerate_local_lan_ipv4() {
  LocalLanInterfaces result;
  std::set<std::string> seen_ips;

#if defined(_WIN32)
  if (!ensure_winsock_initialized()) {
    return result;
  }
  ULONG buf_len = 16384;
  std::vector<std::uint8_t> buffer(buf_len);
  ULONG ret = ::GetAdaptersAddresses(
      AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST |
                   GAA_FLAG_SKIP_DNS_SERVER,
      nullptr, reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buffer.data()),
      &buf_len);
  if (ret == ERROR_BUFFER_OVERFLOW) {
    buffer.resize(buf_len);
    ret = ::GetAdaptersAddresses(
        AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST |
                     GAA_FLAG_SKIP_DNS_SERVER,
        nullptr, reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buffer.data()),
        &buf_len);
  }
  if (ret == NO_ERROR) {
    for (auto* adapter =
             reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buffer.data());
         adapter != nullptr; adapter = adapter->Next) {
      if (adapter->OperStatus != IfOperStatusUp ||
          adapter->IfType == IF_TYPE_SOFTWARE_LOOPBACK) {
        continue;
      }
      std::string iface_name =
          adapter->AdapterName != nullptr ? adapter->AdapterName : "";
      for (auto* unicast = adapter->FirstUnicastAddress; unicast != nullptr;
           unicast = unicast->Next) {
        if (unicast->Address.lpSockaddr == nullptr ||
            unicast->Address.lpSockaddr->sa_family != AF_INET) {
          continue;
        }
        const auto* sin =
            reinterpret_cast<const sockaddr_in*>(unicast->Address.lpSockaddr);
        char ip_buf[INET_ADDRSTRLEN]{};
        if (::inet_ntop(AF_INET, &sin->sin_addr, ip_buf, sizeof(ip_buf)) ==
            nullptr) {
          continue;
        }
        std::string ip(ip_buf);
        const int prio = lan_ipv4_priority(ip);
        if (prio <= 0 || !seen_ips.insert(ip).second) {
          continue;
        }
        result.candidates.push_back(
            LocalLanInterface{iface_name, std::move(ip), prio});
      }
    }
  }
#else
  struct ifaddrs* ifaddr = nullptr;
  if (::getifaddrs(&ifaddr) == 0 && ifaddr != nullptr) {
    for (struct ifaddrs* ifa = ifaddr; ifa != nullptr; ifa = ifa->ifa_next) {
      if (ifa->ifa_addr == nullptr || ifa->ifa_addr->sa_family != AF_INET) {
        continue;
      }
      if ((ifa->ifa_flags & IFF_UP) == 0 ||
          (ifa->ifa_flags & IFF_LOOPBACK) != 0) {
        continue;
      }
      const auto* sin = reinterpret_cast<const sockaddr_in*>(ifa->ifa_addr);
      char ip_buf[INET_ADDRSTRLEN]{};
      if (::inet_ntop(AF_INET, &sin->sin_addr, ip_buf, sizeof(ip_buf)) ==
          nullptr) {
        continue;
      }
      std::string ip(ip_buf);
      const int prio = lan_ipv4_priority(ip);
      if (prio <= 0 || !seen_ips.insert(ip).second) {
        continue;
      }
      std::string iface_name = ifa->ifa_name != nullptr ? ifa->ifa_name : "";
      result.candidates.push_back(
          LocalLanInterface{std::move(iface_name), std::move(ip), prio});
    }
    ::freeifaddrs(ifaddr);
  }
#endif

  std::sort(result.candidates.begin(), result.candidates.end(),
            [](const LocalLanInterface& a, const LocalLanInterface& b) {
              if (a.priority != b.priority) {
                return a.priority > b.priority;
              }
              if (a.name != b.name) {
                return a.name < b.name;
              }
              return a.ipv4 < b.ipv4;
            });

  if (!result.candidates.empty()) {
    result.preferred_ipv4 = result.candidates.front().ipv4;
  }
  return result;
}

// --- TcpByteIo ---

TcpByteIo::TcpByteIo(NativeSocketHandle fd, std::string peer_ip,
                     std::uint16_t peer_port) noexcept
    : fd_(fd), peer_ip_(std::move(peer_ip)), peer_port_(peer_port) {
  if (fd_ != kInvalidNativeSocket) {
    configure_socket();
  }
}

TcpByteIo::~TcpByteIo() noexcept { close(); }

TcpByteIo::TcpByteIo(TcpByteIo&& other) noexcept
    : fd_(other.fd_),
      peer_ip_(std::move(other.peer_ip_)),
      peer_port_(other.peer_port_),
      cancelled_(other.cancelled_.load(std::memory_order_relaxed)),
      rx_bytes_(other.rx_bytes_.load(std::memory_order_relaxed)),
      tx_bytes_(other.tx_bytes_.load(std::memory_order_relaxed)) {
  other.fd_ = kInvalidNativeSocket;
  other.peer_port_ = 0;
  other.cancelled_.store(false, std::memory_order_relaxed);
  other.rx_bytes_.store(0, std::memory_order_relaxed);
  other.tx_bytes_.store(0, std::memory_order_relaxed);
}

TcpByteIo& TcpByteIo::operator=(TcpByteIo&& other) noexcept {
  if (this != &other) {
    close();
    fd_ = other.fd_;
    peer_ip_ = std::move(other.peer_ip_);
    peer_port_ = other.peer_port_;
    cancelled_.store(other.cancelled_.load(std::memory_order_relaxed),
                     std::memory_order_relaxed);
    rx_bytes_.store(other.rx_bytes_.load(std::memory_order_relaxed),
                    std::memory_order_relaxed);
    tx_bytes_.store(other.tx_bytes_.load(std::memory_order_relaxed),
                    std::memory_order_relaxed);
    other.fd_ = kInvalidNativeSocket;
    other.peer_port_ = 0;
    other.cancelled_.store(false, std::memory_order_relaxed);
    other.rx_bytes_.store(0, std::memory_order_relaxed);
    other.tx_bytes_.store(0, std::memory_order_relaxed);
  }
  return *this;
}

void TcpByteIo::configure_socket() noexcept {
  if (fd_ == kInvalidNativeSocket) {
    return;
  }
  (void)set_nonblocking(fd_, true);
  int one = 1;
#if defined(_WIN32)
  const auto s = static_cast<SOCKET>(fd_);
  (void)::setsockopt(s, IPPROTO_TCP, TCP_NODELAY,
                     reinterpret_cast<const char*>(&one), sizeof(one));
  (void)::setsockopt(s, SOL_SOCKET, SO_KEEPALIVE,
                     reinterpret_cast<const char*>(&one), sizeof(one));
#else
  (void)::setsockopt(fd_, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
  (void)::setsockopt(fd_, SOL_SOCKET, SO_KEEPALIVE, &one, sizeof(one));
#if defined(SO_NOSIGPIPE)
  (void)::setsockopt(fd_, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
#endif
}

std::string format_tcp_connect_error(int os_error) noexcept {
  try {
    if (os_error == 0) {
      return "tcp_connect_failed";
    }
#if defined(_WIN32)
    switch (os_error) {
      case WSAECONNREFUSED:
        return "connect_refused";
      case WSAENETUNREACH:
      case WSAEHOSTUNREACH:
        return "connect_unreachable";
      case WSAEACCES:
        return "connect_permission_denied";
      case WSAETIMEDOUT:
        return "connect_timeout";
      default:
        break;
    }
#else
    switch (os_error) {
      case ECONNREFUSED:
        return "connect_refused";
      case ENETUNREACH:
      case EHOSTUNREACH:
        return "connect_unreachable";
      case EACCES:
      case EPERM:
        return "connect_permission_denied";
      case ETIMEDOUT:
        return "connect_timeout";
      default:
        break;
    }
#endif
    return "connect_error_" + std::to_string(os_error);
  } catch (...) {
    return "tcp_connect_failed";
  }
}

namespace {

void set_connect_error_detail(std::string* out, std::string_view detail) noexcept {
  if (out == nullptr) {
    return;
  }
  try {
    out->assign(detail.data(), detail.size());
  } catch (...) {
  }
}

void set_connect_error_code(std::string* out, int os_error) noexcept {
  if (out == nullptr) {
    return;
  }
  try {
    *out = format_tcp_connect_error(os_error);
  } catch (...) {
  }
}

int last_socket_error() noexcept {
#if defined(_WIN32)
  return ::WSAGetLastError();
#else
  return errno;
#endif
}

}  // namespace

bool TcpByteIo::connect(
    std::string_view peer_ip, std::uint16_t peer_port, TcpByteIo& out,
    bool allow_loopback, int timeout_ms,
    const std::atomic<bool>* cancel_flag,
    const std::atomic<bool>* secondary_cancel_flag,
    std::string* out_error_detail) noexcept {
  out.close();
  set_connect_error_detail(out_error_detail, "");
  const auto is_cancelled = [&]() noexcept {
    return (cancel_flag != nullptr &&
            cancel_flag->load(std::memory_order_acquire)) ||
           (secondary_cancel_flag != nullptr &&
            secondary_cancel_flag->load(std::memory_order_acquire));
  };
  if (is_cancelled()) {
    set_connect_error_detail(out_error_detail, "cancelled");
    return false;
  }
  if (peer_port == 0 ||
      deskmate::lan::validate_lan_address(peer_ip, allow_loopback) !=
          deskmate::lan::LanPolicyError::Ok) {
    set_connect_error_detail(out_error_detail, "tcp_connect_failed");
    return false;
  }
  if (!ensure_winsock_initialized()) {
    set_connect_error_detail(out_error_detail, "tcp_connect_failed");
    return false;
  }
  sockaddr_in addr{};
  if (!build_sockaddr_ipv4(peer_ip, peer_port, addr)) {
    set_connect_error_detail(out_error_detail, "tcp_connect_failed");
    return false;
  }

#if defined(_WIN32)
  const SOCKET s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (s == INVALID_SOCKET) {
    set_connect_error_code(out_error_detail, last_socket_error());
    return false;
  }
  const NativeSocketHandle fd = static_cast<NativeSocketHandle>(s);
#else
  const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) {
    set_connect_error_code(out_error_detail, last_socket_error());
    return false;
  }
#endif

  (void)set_nonblocking(fd, true);
  const int rc = ::connect(
#if defined(_WIN32)
      static_cast<SOCKET>(fd),
#else
      fd,
#endif
      reinterpret_cast<const sockaddr*>(&addr), sizeof(addr));

  if (rc != 0) {
    const int err = last_socket_error();
    if (!is_would_block_error()) {
      set_connect_error_code(out_error_detail, err);
      close_native_socket(fd);
      return false;
    }
    const int effective_timeout_ms = std::max(0, timeout_ms);
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(effective_timeout_ms);
    while (true) {
      if (is_cancelled()) {
        set_connect_error_detail(out_error_detail, "cancelled");
        close_native_socket(fd);
        return false;
      }
      const auto now = std::chrono::steady_clock::now();
      if (now >= deadline) {
        set_connect_error_detail(out_error_detail, "connect_timeout");
        close_native_socket(fd);
        return false;
      }
      const auto remaining_ms =
          std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now)
              .count();
      const int slice_ms = static_cast<int>(
          std::clamp<std::int64_t>(remaining_ms, 1, 50));
#if defined(_WIN32)
      WSAPOLLFD pfd{};
      pfd.fd = static_cast<SOCKET>(fd);
      pfd.events = POLLOUT;
      const int pr = ::WSAPoll(&pfd, 1, slice_ms);
      if (pr < 0) {
        if (is_interrupted_error()) {
          continue;
        }
        set_connect_error_code(out_error_detail, last_socket_error());
        close_native_socket(fd);
        return false;
      }
      if (pr == 0) {
        continue;
      }
      int so_error = 0;
      int len = sizeof(so_error);
      const int gso_rc =
          ::getsockopt(static_cast<SOCKET>(fd), SOL_SOCKET, SO_ERROR,
                       reinterpret_cast<char*>(&so_error), &len);
      if (gso_rc != 0) {
        set_connect_error_code(out_error_detail, last_socket_error());
        close_native_socket(fd);
        return false;
      }
      if (so_error != 0) {
        set_connect_error_code(out_error_detail, so_error);
        close_native_socket(fd);
        return false;
      }
      if ((pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) != 0) {
        set_connect_error_detail(out_error_detail, "tcp_connect_failed");
        close_native_socket(fd);
        return false;
      }
      break;
#else
      pollfd pfd{};
      pfd.fd = fd;
      pfd.events = POLLOUT;
      const int pr = ::poll(&pfd, 1, slice_ms);
      if (pr < 0) {
        if (is_interrupted_error()) {
          continue;
        }
        set_connect_error_code(out_error_detail, last_socket_error());
        close_native_socket(fd);
        return false;
      }
      if (pr == 0) {
        continue;
      }
      int so_error = 0;
      socklen_t len = sizeof(so_error);
      const int gso_rc = ::getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_error, &len);
      if (gso_rc != 0) {
        set_connect_error_code(out_error_detail, last_socket_error());
        close_native_socket(fd);
        return false;
      }
      if (so_error != 0) {
        set_connect_error_code(out_error_detail, so_error);
        close_native_socket(fd);
        return false;
      }
      if ((pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) != 0) {
        set_connect_error_detail(out_error_detail, "tcp_connect_failed");
        close_native_socket(fd);
        return false;
      }
      break;
#endif
    }
  }

  out = TcpByteIo(fd, std::string(peer_ip), peer_port);
  return true;
}

deskmate::protocol::IoResult TcpByteIo::read(
    std::span<std::uint8_t> destination) {
  if (cancelled_.load(std::memory_order_acquire) ||
      fd_ == kInvalidNativeSocket) {
    return {deskmate::protocol::IoStatus::Closed, 0};
  }
  if (destination.empty()) {
    return {deskmate::protocol::IoStatus::Ok, 0};
  }

  while (true) {
#if defined(_WIN32)
    const int to_read = static_cast<int>(
        std::min<std::size_t>(destination.size(), 1024U * 1024U));
    const int n = ::recv(static_cast<SOCKET>(fd_),
                         reinterpret_cast<char*>(destination.data()), to_read,
                         0);
#else
    const ssize_t n = ::recv(fd_, destination.data(), destination.size(), 0);
#endif
    if (n > 0) {
      rx_bytes_.fetch_add(static_cast<std::uint64_t>(n),
                          std::memory_order_relaxed);
      return {deskmate::protocol::IoStatus::Ok, static_cast<std::size_t>(n)};
    }
    if (n == 0) {
      return {deskmate::protocol::IoStatus::Closed, 0};
    }
    if (is_interrupted_error()) {
      continue;
    }
    if (is_would_block_error()) {
      return {deskmate::protocol::IoStatus::WouldBlock, 0};
    }
    if (cancelled_.load(std::memory_order_acquire)) {
      return {deskmate::protocol::IoStatus::Closed, 0};
    }
    return {deskmate::protocol::IoStatus::Error, 0};
  }
}

deskmate::protocol::IoResult TcpByteIo::write(
    std::span<const std::uint8_t> source) {
  if (cancelled_.load(std::memory_order_acquire) ||
      fd_ == kInvalidNativeSocket) {
    return {deskmate::protocol::IoStatus::Closed, 0};
  }
  if (source.empty()) {
    return {deskmate::protocol::IoStatus::Ok, 0};
  }

  while (true) {
#if defined(_WIN32)
    const int to_send = static_cast<int>(
        std::min<std::size_t>(source.size(), 1024U * 1024U));
    const int n = ::send(static_cast<SOCKET>(fd_),
                         reinterpret_cast<const char*>(source.data()), to_send,
                         0);
#elif defined(MSG_NOSIGNAL)
    const ssize_t n = ::send(fd_, source.data(), source.size(), MSG_NOSIGNAL);
#else
    const ssize_t n = ::send(fd_, source.data(), source.size(), 0);
#endif
    if (n > 0) {
      tx_bytes_.fetch_add(static_cast<std::uint64_t>(n),
                          std::memory_order_relaxed);
      return {deskmate::protocol::IoStatus::Ok, static_cast<std::size_t>(n)};
    }
    if (n == 0) {
      return {deskmate::protocol::IoStatus::Closed, 0};
    }
    if (is_interrupted_error()) {
      continue;
    }
    if (is_would_block_error()) {
      return {deskmate::protocol::IoStatus::WouldBlock, 0};
    }
    if (cancelled_.load(std::memory_order_acquire)) {
      return {deskmate::protocol::IoStatus::Closed, 0};
    }
    return {deskmate::protocol::IoStatus::Error, 0};
  }
}

void shutdown_native_socket_for_interrupt(NativeSocketHandle fd) noexcept {
  if (fd != kInvalidNativeSocket) {
#if defined(_WIN32)
    (void)::shutdown(static_cast<SOCKET>(fd), SD_BOTH);
#else
    (void)::shutdown(fd, SHUT_RDWR);
#endif
  }
}

void TcpByteIo::shutdown_for_interrupt() noexcept {
  cancelled_.store(true, std::memory_order_release);
  shutdown_native_socket_for_interrupt(fd_);
}

void TcpByteIo::cancel() {
  shutdown_for_interrupt();
}

void TcpByteIo::close() noexcept {
  cancelled_.store(true, std::memory_order_release);
  if (fd_ != kInvalidNativeSocket) {
    close_native_socket(fd_);
    fd_ = kInvalidNativeSocket;
  }
  peer_port_ = 0;
}

// --- TcpListener ---

TcpListener::~TcpListener() noexcept { close(); }

TcpListener::TcpListener(TcpListener&& other) noexcept
    : fd_(other.fd_), local_port_(other.local_port_) {
  other.fd_ = kInvalidNativeSocket;
  other.local_port_ = 0;
}

TcpListener& TcpListener::operator=(TcpListener&& other) noexcept {
  if (this != &other) {
    close();
    fd_ = other.fd_;
    local_port_ = other.local_port_;
    other.fd_ = kInvalidNativeSocket;
    other.local_port_ = 0;
  }
  return *this;
}

bool TcpListener::listen(std::uint16_t port, std::string_view bind_ip,
                         int backlog) noexcept {
  close();
  if (!ensure_winsock_initialized()) {
    return false;
  }
  sockaddr_in addr{};
  if (!build_sockaddr_ipv4(bind_ip, port, addr)) {
    return false;
  }

#if defined(_WIN32)
  const SOCKET s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (s == INVALID_SOCKET) {
    return false;
  }
  const NativeSocketHandle fd = static_cast<NativeSocketHandle>(s);
  int one = 1;
  (void)::setsockopt(s, SOL_SOCKET, SO_REUSEADDR,
                     reinterpret_cast<const char*>(&one), sizeof(one));
#else
  const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) {
    return false;
  }
  int one = 1;
  (void)::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
#endif

  if (::bind(
#if defined(_WIN32)
          static_cast<SOCKET>(fd),
#else
          fd,
#endif
          reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0) {
    close_native_socket(fd);
    return false;
  }

  if (::listen(
#if defined(_WIN32)
          static_cast<SOCKET>(fd),
#else
          fd,
#endif
          backlog) != 0) {
    close_native_socket(fd);
    return false;
  }

  if (!set_nonblocking(fd, true)) {
    close_native_socket(fd);
    return false;
  }

  fd_ = fd;
  local_port_ = query_local_port(fd);
  return local_port_ != 0;
}

void TcpListener::close() noexcept {
  if (fd_ != kInvalidNativeSocket) {
    close_native_socket(fd_);
    fd_ = kInvalidNativeSocket;
  }
  local_port_ = 0;
}

bool TcpListener::accept(TcpByteIo& out, bool allow_loopback) {
  out.close();
  if (fd_ == kInvalidNativeSocket) {
    return false;
  }

  while (true) {
    sockaddr_in peer{};
    SocketLen peer_len = static_cast<SocketLen>(sizeof(peer));
#if defined(_WIN32)
    const SOCKET client = ::accept(static_cast<SOCKET>(fd_),
                                   reinterpret_cast<sockaddr*>(&peer),
                                   &peer_len);
    if (client == INVALID_SOCKET) {
      if (is_interrupted_error()) {
        continue;
      }
      return false;
    }
    const NativeSocketHandle client_fd =
        static_cast<NativeSocketHandle>(client);
#else
    const int client_fd =
        ::accept(fd_, reinterpret_cast<sockaddr*>(&peer), &peer_len);
    if (client_fd < 0) {
      if (is_interrupted_error()) {
        continue;
      }
      return false;
    }
#endif

    std::string peer_ip;
    std::uint16_t peer_port = 0;
    if (!format_sockaddr_ipv4(peer, peer_ip, peer_port) ||
        deskmate::lan::validate_lan_address(peer_ip, allow_loopback) !=
            deskmate::lan::LanPolicyError::Ok) {
      close_native_socket(client_fd);
      continue;
    }

    out = TcpByteIo(client_fd, std::move(peer_ip), peer_port);
    return true;
  }
}

// --- UdpSocket ---

UdpSocket::~UdpSocket() noexcept { close(); }

UdpSocket::UdpSocket(UdpSocket&& other) noexcept
    : fd_(other.fd_), local_port_(other.local_port_) {
  other.fd_ = kInvalidNativeSocket;
  other.local_port_ = 0;
}

UdpSocket& UdpSocket::operator=(UdpSocket&& other) noexcept {
  if (this != &other) {
    close();
    fd_ = other.fd_;
    local_port_ = other.local_port_;
    other.fd_ = kInvalidNativeSocket;
    other.local_port_ = 0;
  }
  return *this;
}

bool UdpSocket::bind(std::uint16_t port, bool allow_broadcast,
                     std::string_view bind_ip,
                     bool enlarge_buffers) noexcept {
  close();
  if (!ensure_winsock_initialized()) {
    return false;
  }
  sockaddr_in addr{};
  if (!build_sockaddr_ipv4(bind_ip, port, addr)) {
    return false;
  }

#if defined(_WIN32)
  const SOCKET s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (s == INVALID_SOCKET) {
    return false;
  }
  const NativeSocketHandle fd = static_cast<NativeSocketHandle>(s);
  int one = 1;
  (void)::setsockopt(s, SOL_SOCKET, SO_REUSEADDR,
                     reinterpret_cast<const char*>(&one), sizeof(one));
  if (allow_broadcast) {
    (void)::setsockopt(s, SOL_SOCKET, SO_BROADCAST,
                       reinterpret_cast<const char*>(&one), sizeof(one));
  }
#else
  const int fd = ::socket(AF_INET, SOCK_DGRAM, 0);
  if (fd < 0) {
    return false;
  }
  int one = 1;
  (void)::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
  if (allow_broadcast) {
    (void)::setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &one, sizeof(one));
  }
#endif

  if (enlarge_buffers) {
    constexpr int kFourMiB = 4 * 1024 * 1024;
    try_set_socket_buffer(fd, SO_SNDBUF, kFourMiB);
    try_set_socket_buffer(fd, SO_RCVBUF, kFourMiB);
  }

  if (::bind(
#if defined(_WIN32)
          static_cast<SOCKET>(fd),
#else
          fd,
#endif
          reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0) {
    close_native_socket(fd);
    return false;
  }

  if (!set_nonblocking(fd, true)) {
    close_native_socket(fd);
    return false;
  }

  fd_ = fd;
  local_port_ = query_local_port(fd);
  return local_port_ != 0;
}

void UdpSocket::shutdown_for_interrupt() noexcept {
  shutdown_native_socket_for_interrupt(fd_);
}

void UdpSocket::close() noexcept {
  if (fd_ != kInvalidNativeSocket) {
    close_native_socket(fd_);
    fd_ = kInvalidNativeSocket;
  }
  local_port_ = 0;
}

deskmate::protocol::IoResult UdpSocket::send_to(
    std::span<const std::uint8_t> data, std::string_view peer_ip,
    std::uint16_t peer_port, bool allow_loopback) noexcept {
  if (fd_ == kInvalidNativeSocket) {
    return {deskmate::protocol::IoStatus::Closed, 0};
  }
  if (peer_port == 0 ||
      deskmate::lan::validate_lan_address(peer_ip, allow_loopback) !=
          deskmate::lan::LanPolicyError::Ok) {
    return {deskmate::protocol::IoStatus::Error, 0};
  }
  sockaddr_in addr{};
  if (!build_sockaddr_ipv4(peer_ip, peer_port, addr)) {
    return {deskmate::protocol::IoStatus::Error, 0};
  }

  while (true) {
#if defined(_WIN32)
    const int n = ::sendto(static_cast<SOCKET>(fd_),
                           reinterpret_cast<const char*>(data.data()),
                           static_cast<int>(data.size()), 0,
                           reinterpret_cast<const sockaddr*>(&addr),
                           sizeof(addr));
#else
    const ssize_t n =
        ::sendto(fd_, data.data(), data.size(), 0,
                 reinterpret_cast<const sockaddr*>(&addr), sizeof(addr));
#endif
    if (n >= 0) {
      return {deskmate::protocol::IoStatus::Ok, static_cast<std::size_t>(n)};
    }
    if (is_interrupted_error()) {
      continue;
    }
    if (is_would_block_error()) {
      return {deskmate::protocol::IoStatus::WouldBlock, 0};
    }
    return {deskmate::protocol::IoStatus::Error, 0};
  }
}

deskmate::protocol::IoResult UdpSocket::send_limited_broadcast(
    std::span<const std::uint8_t> data, std::uint16_t port) noexcept {
  if (fd_ == kInvalidNativeSocket) {
    return {deskmate::protocol::IoStatus::Closed, 0};
  }
  if (port == 0) {
    return {deskmate::protocol::IoStatus::Error, 0};
  }
  sockaddr_in addr{};
  std::memset(&addr, 0, sizeof(addr));
  addr.sin_family = AF_INET;
  addr.sin_port = htons(port);
  addr.sin_addr.s_addr = htonl(INADDR_BROADCAST);

  while (true) {
#if defined(_WIN32)
    const int n = ::sendto(static_cast<SOCKET>(fd_),
                           reinterpret_cast<const char*>(data.data()),
                           static_cast<int>(data.size()), 0,
                           reinterpret_cast<const sockaddr*>(&addr),
                           sizeof(addr));
#else
    const ssize_t n =
        ::sendto(fd_, data.data(), data.size(), 0,
                 reinterpret_cast<const sockaddr*>(&addr), sizeof(addr));
#endif
    if (n >= 0) {
      return {deskmate::protocol::IoStatus::Ok, static_cast<std::size_t>(n)};
    }
    if (is_interrupted_error()) {
      continue;
    }
    if (is_would_block_error()) {
      return {deskmate::protocol::IoStatus::WouldBlock, 0};
    }
    return {deskmate::protocol::IoStatus::Error, 0};
  }
}

deskmate::protocol::IoResult UdpSocket::recv_from(
    std::span<std::uint8_t> out, std::string& peer_ip,
    std::uint16_t& peer_port, bool allow_loopback) {
  if (fd_ == kInvalidNativeSocket) {
    return {deskmate::protocol::IoStatus::Closed, 0};
  }

  while (true) {
    sockaddr_in peer{};
    SocketLen peer_len = static_cast<SocketLen>(sizeof(peer));
#if defined(_WIN32)
    const int n = ::recvfrom(static_cast<SOCKET>(fd_),
                             reinterpret_cast<char*>(out.data()),
                             static_cast<int>(out.size()), 0,
                             reinterpret_cast<sockaddr*>(&peer), &peer_len);
#else
    const ssize_t n =
        ::recvfrom(fd_, out.data(), out.size(), 0,
                   reinterpret_cast<sockaddr*>(&peer), &peer_len);
#endif
    if (n >= 0) {
      std::string ip;
      std::uint16_t port = 0;
      if (!format_sockaddr_ipv4(peer, ip, port) ||
          deskmate::lan::validate_lan_address(ip, allow_loopback) !=
              deskmate::lan::LanPolicyError::Ok) {
        // Strictly drop packets from disallowed / public addresses.
        continue;
      }
      peer_ip = std::move(ip);
      peer_port = port;
      return {deskmate::protocol::IoStatus::Ok, static_cast<std::size_t>(n)};
    }
    if (is_interrupted_error()) {
      continue;
    }
    if (is_would_block_error()) {
      return {deskmate::protocol::IoStatus::WouldBlock, 0};
    }
    return {deskmate::protocol::IoStatus::Error, 0};
  }
}

}  // namespace deskmate::platform
