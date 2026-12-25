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
#include <mswsock.h>
#include <mstcpip.h>
#include <iphlpapi.h>
#include <bcrypt.h>
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <netinet/ip.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>
#if defined(__APPLE__) || defined(__ANDROID__)
#include <stdlib.h>
#elif defined(__linux__) && !defined(__ANDROID__)
#include <sys/random.h>
#endif
#if defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOBSD.h>
#include <IOKit/IOKitLib.h>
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

namespace {

[[nodiscard]] char ascii_lower(char c) noexcept {
  return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

[[nodiscard]] bool starts_with_ci(std::string_view text,
                                  std::string_view prefix) noexcept {
  if (text.size() < prefix.size()) {
    return false;
  }
  for (std::size_t i = 0; i < prefix.size(); ++i) {
    if (ascii_lower(text[i]) != ascii_lower(prefix[i])) {
      return false;
    }
  }
  return true;
}

[[nodiscard]] bool is_usb_core_if_name(std::string_view if_name) noexcept {
  return starts_with_ci(if_name, "rndis") || starts_with_ci(if_name, "ncm") ||
         starts_with_ci(if_name, "usb") || starts_with_ci(if_name, "ecm") ||
         starts_with_ci(if_name, "usbrndis") ||
         starts_with_ci(if_name, "tether") ||
         starts_with_ci(if_name, "hisi");
}

[[nodiscard]] bool is_wifi_like_if_name(std::string_view if_name) noexcept {
  return starts_with_ci(if_name, "wlan") ||
         starts_with_ci(if_name, "wi-fi") || starts_with_ci(if_name, "wifi") ||
         starts_with_ci(if_name, "p2p") || starts_with_ci(if_name, "wl");
}

[[nodiscard]] bool is_known_usb_tether_subnet(
    const std::array<std::uint8_t, 4>& o) noexcept {
  // Android / HarmonyOS USB tether: 192.168.42.0/24
  if (o[0] == 192 && o[1] == 168 && o[2] == 42) {
    return true;
  }
  // iOS / iPadOS USB hotspot: 172.20.10.0/28
  if (o[0] == 172 && o[1] == 20 && o[2] == 10 && o[3] <= 15) {
    return true;
  }
  // Windows ICS / USB tether: 192.168.137.0/24
  if (o[0] == 192 && o[1] == 168 && o[2] == 137) {
    return true;
  }
  return false;
}

#if defined(_WIN32)
std::string narrow_ascii_prefix(const wchar_t* wide) {
  std::string out;
  if (wide == nullptr) {
    return out;
  }
  for (std::size_t i = 0; i < 128 && wide[i] != L'\0'; ++i) {
    const wchar_t ch = wide[i];
    out.push_back((ch >= 0 && ch <= 0x7F) ? static_cast<char>(ch) : '?');
  }
  return out;
}

bool contains_ci(std::string_view haystack, std::string_view needle) noexcept {
  if (needle.empty() || haystack.size() < needle.size()) {
    return false;
  }
  for (std::size_t i = 0; i + needle.size() <= haystack.size(); ++i) {
    if (starts_with_ci(haystack.substr(i), needle)) {
      return true;
    }
  }
  return false;
}
#endif

#if defined(__APPLE__)
[[nodiscard]] bool is_macos_usb_backed_interface(
    const std::string& iface_name) noexcept {
  if (iface_name.empty()) {
    return false;
  }
  CFMutableDictionaryRef matching = ::IOServiceMatching("IONetworkInterface");
  if (matching == nullptr) {
    return false;
  }
  CFStringRef bsd_name = ::CFStringCreateWithCString(
      kCFAllocatorDefault, iface_name.c_str(), kCFStringEncodingUTF8);
  if (bsd_name == nullptr) {
    ::CFRelease(matching);
    return false;
  }
  const void* keys[] = {CFSTR(kIOBSDNameKey)};
  const void* vals[] = {bsd_name};
  CFDictionaryRef prop_match = ::CFDictionaryCreate(
      kCFAllocatorDefault, keys, vals, 1, &kCFTypeDictionaryKeyCallBacks,
      &kCFTypeDictionaryValueCallBacks);
  ::CFRelease(bsd_name);
  if (prop_match == nullptr) {
    ::CFRelease(matching);
    return false;
  }
  ::CFDictionarySetValue(matching, CFSTR(kIOPropertyMatchKey), prop_match);
  ::CFRelease(prop_match);

  // IOServiceGetMatchingService consumes one reference to `matching`.
  io_service_t service =
      ::IOServiceGetMatchingService(kIOMainPortDefault, matching);
  if (service == IO_OBJECT_NULL) {
    return false;
  }

  bool is_usb = false;
  io_registry_entry_t current = service;
  for (int depth = 0; depth < 16; ++depth) {
    if (::IOObjectConformsTo(current, "IOUSBHostInterface") ||
        ::IOObjectConformsTo(current, "IOUSBHostDevice") ||
        ::IOObjectConformsTo(current, "IOUSBInterface") ||
        ::IOObjectConformsTo(current, "IOUSBDevice") ||
        ::IOObjectConformsTo(current, "AppleUSBHostInterface")) {
      is_usb = true;
      break;
    }
    io_registry_entry_t parent = IO_OBJECT_NULL;
    const kern_return_t kr =
        ::IORegistryEntryGetParentEntry(current, kIOServicePlane, &parent);
    if (current != service) {
      ::IOObjectRelease(current);
    }
    if (kr != KERN_SUCCESS || parent == IO_OBJECT_NULL) {
      current = IO_OBJECT_NULL;
      break;
    }
    current = parent;
  }
  if (current != IO_OBJECT_NULL && current != service) {
    ::IOObjectRelease(current);
  }
  ::IOObjectRelease(service);
  return is_usb;
}
#endif

}  // namespace

bool is_usb_network_interface(std::string_view if_name,
                              std::string_view ipv4) noexcept {
  if (deskmate::lan::validate_lan_address(ipv4, false) !=
      deskmate::lan::LanPolicyError::Ok) {
    return false;
  }
  std::array<std::uint8_t, 4> o{};
  if (!parse_ipv4_octets(ipv4, o)) {
    return false;
  }
  const bool is_link_local = (o[0] == 169 && o[1] == 254);
  if (is_usb_core_if_name(if_name)) {
    return true;
  }
  if ((starts_with_ci(if_name, "bridge100") ||
       starts_with_ci(if_name, "feth")) &&
      !is_link_local) {
    return true;
  }
  if (is_known_usb_tether_subnet(o) && !is_wifi_like_if_name(if_name)) {
    return true;
  }
  return false;
}

bool is_peer_on_usb_network(std::string_view peer_ip,
                            const LocalLanInterfaces& local_ifaces) noexcept {
  if (deskmate::lan::validate_lan_address(peer_ip, false) !=
      deskmate::lan::LanPolicyError::Ok) {
    return false;
  }
  std::array<std::uint8_t, 4> peer_oct{};
  if (!parse_ipv4_octets(peer_ip, peer_oct)) {
    return false;
  }
  for (const auto& cand : local_ifaces.candidates) {
    if (!cand.is_usb_tether) {
      continue;
    }
    std::array<std::uint8_t, 4> cand_oct{};
    if (!parse_ipv4_octets(cand.ipv4, cand_oct)) {
      continue;
    }
    std::array<std::uint8_t, 4> mask_oct{255, 255, 255, 0};
    if (!cand.ipv4_mask.empty()) {
      std::array<std::uint8_t, 4> parsed_mask{};
      if (parse_ipv4_octets(cand.ipv4_mask, parsed_mask) &&
          (parsed_mask[0] != 0 || parsed_mask[1] != 0 ||
           parsed_mask[2] != 0 || parsed_mask[3] != 0)) {
        mask_oct = parsed_mask;
      }
    }
    bool same_subnet = true;
    for (std::size_t i = 0; i < 4; ++i) {
      if ((peer_oct[i] & mask_oct[i]) != (cand_oct[i] & mask_oct[i])) {
        same_subnet = false;
        break;
      }
    }
    if (same_subnet) {
      return true;
    }
  }
  return false;
}

namespace {

bool is_all_zero_mac(std::string_view hw_addr) noexcept {
  for (char c : hw_addr) {
    if (c == ':' || c == '-') {
      continue;
    }
    if (c != '0') {
      return false;
    }
  }
  return true;
}

bool parse_arp_flags_has_complete(std::string_view flags_str) noexcept {
  if (flags_str.size() < 3 || flags_str[0] != '0' ||
      (flags_str[1] != 'x' && flags_str[1] != 'X')) {
    return false;
  }
  unsigned long val = 0;
  for (std::size_t i = 2; i < flags_str.size(); ++i) {
    const char c = flags_str[i];
    unsigned int digit = 0;
    if (c >= '0' && c <= '9') {
      digit = static_cast<unsigned int>(c - '0');
    } else if (c >= 'a' && c <= 'f') {
      digit = static_cast<unsigned int>(c - 'a' + 10);
    } else if (c >= 'A' && c <= 'F') {
      digit = static_cast<unsigned int>(c - 'A' + 10);
    } else {
      return false;
    }
    val = (val << 4) | digit;
  }
  return (val & 0x2UL) != 0UL;
}

std::vector<std::string_view> split_ws_tokens(std::string_view line) {
  std::vector<std::string_view> tokens;
  std::size_t pos = 0;
  while (pos < line.size()) {
    while (pos < line.size() &&
           (line[pos] == ' ' || line[pos] == '\t' || line[pos] == '\r')) {
      ++pos;
    }
    if (pos >= line.size()) {
      break;
    }
    const std::size_t start = pos;
    while (pos < line.size() && line[pos] != ' ' && line[pos] != '\t' &&
           line[pos] != '\r') {
      ++pos;
    }
    tokens.push_back(line.substr(start, pos - start));
  }
  return tokens;
}

}  // namespace

std::vector<std::string> parse_proc_net_arp_usb_peers(
    std::string_view arp_text, const LocalLanInterfaces& local_ifaces) {
  std::vector<std::string> peers;
  std::set<std::string> seen;

  bool skipped_header = false;
  std::size_t line_start = 0;
  while (line_start < arp_text.size()) {
    const std::size_t nl = arp_text.find('\n', line_start);
    const std::string_view line =
        (nl == std::string_view::npos)
            ? arp_text.substr(line_start)
            : arp_text.substr(line_start, nl - line_start);
    line_start = (nl == std::string_view::npos) ? arp_text.size() : (nl + 1);

    if (!skipped_header) {
      skipped_header = true;
      continue;
    }

    const auto tokens = split_ws_tokens(line);
    if (tokens.size() < 6) {
      continue;
    }
    const std::string_view ip = tokens[0];
    const std::string_view flags = tokens[2];
    const std::string_view hw_addr = tokens[3];
    const std::string_view device = tokens[5];

    if (!parse_arp_flags_has_complete(flags)) {
      continue;
    }
    if (is_all_zero_mac(hw_addr)) {
      continue;
    }
    if (deskmate::lan::validate_lan_address(ip, false) !=
        deskmate::lan::LanPolicyError::Ok) {
      continue;
    }
    if (is_wifi_like_if_name(device)) {
      continue;
    }
    if (!is_usb_network_interface(device, ip) &&
        !is_peer_on_usb_network(ip, local_ifaces)) {
      continue;
    }
    std::string ip_str(ip);
    if (seen.insert(ip_str).second) {
      peers.push_back(std::move(ip_str));
    }
  }
  return peers;
}

std::vector<std::string> enumerate_active_usb_arp_peers(
    const LocalLanInterfaces& local_ifaces) {
#if defined(__linux__) || defined(__OHOS__) || defined(__ANDROID__)
  const int fd = ::open("/proc/net/arp", O_RDONLY);
  if (fd < 0) {
    return {};
  }
  constexpr std::size_t kMaxArpBytes = 256 * 1024;
  std::string content;
  char chunk[4096];
  while (content.size() < kMaxArpBytes) {
    const std::size_t to_read =
        std::min(sizeof(chunk), kMaxArpBytes - content.size());
    const ssize_t n = ::read(fd, chunk, to_read);
    if (n > 0) {
      content.append(chunk, static_cast<std::size_t>(n));
      continue;
    }
    if (n < 0 && errno == EINTR) {
      continue;
    }
    if (n < 0) {
      ::close(fd);
      return {};
    }
    break;
  }
  ::close(fd);
  return parse_proc_net_arp_usb_peers(content, local_ifaces);
#else
  (void)local_ifaces;
  return {};
#endif
}

bool is_local_usb_tunnel_peer(std::string_view peer_ip) noexcept {
  return peer_ip == "127.0.0.1";
}

int lan_ipv4_priority(std::string_view ipv4) noexcept {
  if (deskmate::lan::validate_lan_address(ipv4, false) !=
      deskmate::lan::LanPolicyError::Ok) {
    return 0;
  }
  std::array<std::uint8_t, 4> o{};
  if (!parse_ipv4_octets(ipv4, o)) {
    return 0;
  }
  // Known USB tether subnets get a dedicated tier: below standard RFC1918 LAN
  // (so Wi-Fi pairing QR codes stay default) and above CGNAT / link-local.
  if (is_known_usb_tether_subnet(o)) {
    return 250;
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
      const std::string desc_ascii = narrow_ascii_prefix(adapter->Description);
      const std::string friendly_ascii =
          narrow_ascii_prefix(adapter->FriendlyName);
      const bool is_wifi_adapter =
          (adapter->IfType == IF_TYPE_IEEE80211) ||
          is_wifi_like_if_name(friendly_ascii) ||
          is_wifi_like_if_name(desc_ascii);
      const bool win_usb_desc =
          !is_wifi_adapter &&
          (contains_ci(desc_ascii, "rndis") ||
           contains_ci(desc_ascii, "remote ndis") ||
           contains_ci(desc_ascii, "cdc ncm") ||
           contains_ci(desc_ascii, "usb ethernet") ||
           contains_ci(desc_ascii, "usb ncm") ||
           contains_ci(desc_ascii, "usb network") ||
           contains_ci(desc_ascii, "hisilicon") ||
           contains_ci(desc_ascii, "huawei mobile") ||
           contains_ci(desc_ascii, "android"));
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
        int prio = lan_ipv4_priority(ip);
        if (prio <= 0 || !seen_ips.insert(ip).second) {
          continue;
        }
        std::string ipv4_mask;
        const UINT8 prefix_len = unicast->OnLinkPrefixLength;
        if (prefix_len >= 1 && prefix_len <= 32) {
          const std::uint32_t mask =
              (prefix_len == 32)
                  ? 0xFFFFFFFFu
                  : (0xFFFFFFFFu << (32u - static_cast<unsigned>(prefix_len)));
          char mask_buf[INET_ADDRSTRLEN]{};
          std::snprintf(mask_buf, sizeof(mask_buf), "%u.%u.%u.%u",
                        (mask >> 24) & 0xFFu, (mask >> 16) & 0xFFu,
                        (mask >> 8) & 0xFFu, mask & 0xFFu);
          ipv4_mask.assign(mask_buf);
        }
        const bool is_usb =
            !is_wifi_adapter &&
            (is_usb_network_interface(iface_name, ip) ||
             is_usb_network_interface(friendly_ascii, ip) ||
             (win_usb_desc &&
              deskmate::lan::validate_lan_address(ip, false) ==
                  deskmate::lan::LanPolicyError::Ok));
        if (is_usb) {
          prio = 250;
        }
        result.candidates.push_back(LocalLanInterface{
            iface_name, std::move(ip), prio, is_usb, std::move(ipv4_mask)});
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
      int prio = lan_ipv4_priority(ip);
      if (prio <= 0 || !seen_ips.insert(ip).second) {
        continue;
      }
      std::string iface_name = ifa->ifa_name != nullptr ? ifa->ifa_name : "";
      std::string ipv4_mask;
      if (ifa->ifa_netmask != nullptr &&
          ifa->ifa_netmask->sa_family == AF_INET) {
        const auto* mask_sin =
            reinterpret_cast<const sockaddr_in*>(ifa->ifa_netmask);
        char mask_buf[INET_ADDRSTRLEN]{};
        if (::inet_ntop(AF_INET, &mask_sin->sin_addr, mask_buf,
                        sizeof(mask_buf)) != nullptr) {
          ipv4_mask.assign(mask_buf);
        }
      }
      bool is_usb = is_usb_network_interface(iface_name, ip);
#if defined(__APPLE__)
      if (!is_usb && is_macos_usb_backed_interface(iface_name)) {
        is_usb = true;
      }
#endif
      if (is_usb) {
        prio = 250;
      }
      result.candidates.push_back(
          LocalLanInterface{std::move(iface_name), std::move(ip), prio,
                            is_usb, std::move(ipv4_mask)});
    }
    ::freeifaddrs(ifaddr);
  }
#if defined(__linux__) || defined(__OHOS__) || defined(__ANDROID__)
  // Supplement getifaddrs() with plain AF_INET ioctl(SIOCGIFCONF) for sandboxed
  // HarmonyOS/Android environments where AF_NETLINK enumeration may be restricted.
  const int ioctl_fd = ::socket(AF_INET, SOCK_DGRAM, 0);
  if (ioctl_fd >= 0) {
    constexpr std::size_t kMaxIoctlBuf = 65536;
    std::size_t buf_size = 8192;
    std::vector<char> buf;
    struct ifconf ifc{};
    while (buf_size <= kMaxIoctlBuf) {
      buf.assign(buf_size, 0);
      ifc.ifc_len = static_cast<int>(buf.size());
      ifc.ifc_buf = buf.data();
      if (::ioctl(ioctl_fd, SIOCGIFCONF, &ifc) != 0) {
        ifc.ifc_len = 0;
        break;
      }
      if (static_cast<std::size_t>(ifc.ifc_len) < buf_size ||
          buf_size == kMaxIoctlBuf) {
        break;
      }
      buf_size *= 2;
    }
    if (ifc.ifc_len > 0) {
      const std::size_t count =
          static_cast<std::size_t>(ifc.ifc_len) / sizeof(struct ifreq);
      const auto* reqs = reinterpret_cast<const struct ifreq*>(buf.data());
      for (std::size_t i = 0; i < count; ++i) {
        const struct ifreq& entry = reqs[i];
        if (entry.ifr_addr.sa_family != AF_INET) {
          continue;
        }
        const auto* sin =
            reinterpret_cast<const sockaddr_in*>(&entry.ifr_addr);
        char ip_buf[INET_ADDRSTRLEN]{};
        if (::inet_ntop(AF_INET, &sin->sin_addr, ip_buf, sizeof(ip_buf)) ==
            nullptr) {
          continue;
        }
        std::string ip(ip_buf);
        int prio = lan_ipv4_priority(ip);
        if (prio <= 0 || seen_ips.count(ip) > 0) {
          continue;
        }
        struct ifreq flags_req{};
        std::memcpy(flags_req.ifr_name, entry.ifr_name, IFNAMSIZ);
        if (::ioctl(ioctl_fd, SIOCGIFFLAGS, &flags_req) != 0) {
          continue;
        }
        if ((flags_req.ifr_flags & IFF_UP) == 0 ||
            (flags_req.ifr_flags & IFF_LOOPBACK) != 0) {
          continue;
        }
        if (!seen_ips.insert(ip).second) {
          continue;
        }
        std::string ipv4_mask;
        struct ifreq mask_req{};
        std::memcpy(mask_req.ifr_name, entry.ifr_name, IFNAMSIZ);
        if (::ioctl(ioctl_fd, SIOCGIFNETMASK, &mask_req) == 0 &&
            mask_req.ifr_addr.sa_family == AF_INET) {
          const auto* mask_sin =
              reinterpret_cast<const sockaddr_in*>(&mask_req.ifr_addr);
          char mask_buf[INET_ADDRSTRLEN]{};
          if (::inet_ntop(AF_INET, &mask_sin->sin_addr, mask_buf,
                          sizeof(mask_buf)) != nullptr) {
            ipv4_mask.assign(mask_buf);
          }
        }
        const std::size_t name_len = ::strnlen(entry.ifr_name, IFNAMSIZ);
        std::string iface_name(entry.ifr_name, name_len);
        const bool is_usb = is_usb_network_interface(iface_name, ip);
        if (is_usb) {
          prio = 250;
        }
        result.candidates.push_back(
            LocalLanInterface{std::move(iface_name), std::move(ip), prio,
                              is_usb, std::move(ipv4_mask)});
      }
    }
    ::close(ioctl_fd);
  }
#endif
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
    : peer_ip_(std::move(other.peer_ip_)),
      peer_port_(other.peer_port_),
      cancelled_(other.cancelled_.load(std::memory_order_relaxed)),
      rx_bytes_(other.rx_bytes_.load(std::memory_order_relaxed)),
      tx_bytes_(other.tx_bytes_.load(std::memory_order_relaxed)) {
  std::lock_guard<std::mutex> lock(other.fd_mutex_);
  fd_ = other.fd_;
  other.fd_ = kInvalidNativeSocket;
  other.peer_port_ = 0;
  other.cancelled_.store(false, std::memory_order_relaxed);
  other.rx_bytes_.store(0, std::memory_order_relaxed);
  other.tx_bytes_.store(0, std::memory_order_relaxed);
}

TcpByteIo& TcpByteIo::operator=(TcpByteIo&& other) noexcept {
  if (this != &other) {
    NativeSocketHandle old_fd = kInvalidNativeSocket;
    {
      std::scoped_lock lock(fd_mutex_, other.fd_mutex_);
      old_fd = fd_;
      fd_ = other.fd_;
      other.fd_ = kInvalidNativeSocket;
      peer_ip_ = std::move(other.peer_ip_);
      peer_port_ = other.peer_port_;
      other.peer_port_ = 0;
      cancelled_.store(other.cancelled_.load(std::memory_order_relaxed),
                       std::memory_order_relaxed);
      rx_bytes_.store(other.rx_bytes_.load(std::memory_order_relaxed),
                      std::memory_order_relaxed);
      tx_bytes_.store(other.tx_bytes_.load(std::memory_order_relaxed),
                      std::memory_order_relaxed);
      other.cancelled_.store(false, std::memory_order_relaxed);
      other.rx_bytes_.store(0, std::memory_order_relaxed);
      other.tx_bytes_.store(0, std::memory_order_relaxed);
    }
    if (old_fd != kInvalidNativeSocket) {
      close_native_socket(old_fd);
    }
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
      // Use select() with both writefds and exceptfds for non-blocking connect()
      // on Windows: WSAPoll has well-known quirks reporting failed connects
      // (WSAECONNREFUSED), whereas select() reliably signals exceptfds.
      fd_set write_fds;
      fd_set except_fds;
      FD_ZERO(&write_fds);
      FD_ZERO(&except_fds);
      FD_SET(static_cast<SOCKET>(fd), &write_fds);
      FD_SET(static_cast<SOCKET>(fd), &except_fds);
      timeval tv{};
      tv.tv_sec = slice_ms / 1000;
      tv.tv_usec = (slice_ms % 1000) * 1000;
      const int pr = ::select(0, nullptr, &write_fds, &except_fds, &tv);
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
      if (FD_ISSET(static_cast<SOCKET>(fd), &except_fds)) {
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
  const NativeSocketHandle fd = native_handle();
  if (cancelled_.load(std::memory_order_acquire) ||
      fd == kInvalidNativeSocket) {
    return {deskmate::protocol::IoStatus::Closed, 0};
  }
  if (destination.empty()) {
    return {deskmate::protocol::IoStatus::Ok, 0};
  }

  while (true) {
#if defined(_WIN32)
    const int to_read = static_cast<int>(
        std::min<std::size_t>(destination.size(), 1024U * 1024U));
    const int n = ::recv(static_cast<SOCKET>(fd),
                         reinterpret_cast<char*>(destination.data()), to_read,
                         0);
#else
    const ssize_t n = ::recv(fd, destination.data(), destination.size(), 0);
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
  const NativeSocketHandle fd = native_handle();
  if (cancelled_.load(std::memory_order_acquire) ||
      fd == kInvalidNativeSocket) {
    return {deskmate::protocol::IoStatus::Closed, 0};
  }
  if (source.empty()) {
    return {deskmate::protocol::IoStatus::Ok, 0};
  }

  while (true) {
#if defined(_WIN32)
    const int to_send = static_cast<int>(
        std::min<std::size_t>(source.size(), 1024U * 1024U));
    const int n = ::send(static_cast<SOCKET>(fd),
                         reinterpret_cast<const char*>(source.data()), to_send,
                         0);
#elif defined(MSG_NOSIGNAL)
    const ssize_t n = ::send(fd, source.data(), source.size(), MSG_NOSIGNAL);
#else
    const ssize_t n = ::send(fd, source.data(), source.size(), 0);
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
  std::lock_guard<std::mutex> lock(fd_mutex_);
  shutdown_native_socket_for_interrupt(fd_);
}

void TcpByteIo::cancel() {
  shutdown_for_interrupt();
}

void TcpByteIo::close() noexcept {
  cancelled_.store(true, std::memory_order_release);
  NativeSocketHandle fd_to_close = kInvalidNativeSocket;
  {
    std::lock_guard<std::mutex> lock(fd_mutex_);
    fd_to_close = fd_;
    fd_ = kInvalidNativeSocket;
    peer_port_ = 0;
  }
  if (fd_to_close != kInvalidNativeSocket) {
    close_native_socket(fd_to_close);
  }
}

bool TcpByteIo::is_open() const noexcept {
  std::lock_guard<std::mutex> lock(fd_mutex_);
  return fd_ != kInvalidNativeSocket;
}

NativeSocketHandle TcpByteIo::native_handle() const noexcept {
  std::lock_guard<std::mutex> lock(fd_mutex_);
  return fd_;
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
  (void)::setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE,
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
  (void)::setsockopt(
      s, SOL_SOCKET,
      allow_broadcast ? SO_REUSEADDR : SO_EXCLUSIVEADDRUSE,
      reinterpret_cast<const char*>(&one), sizeof(one));
  if (allow_broadcast) {
    (void)::setsockopt(s, SOL_SOCKET, SO_BROADCAST,
                       reinterpret_cast<const char*>(&one), sizeof(one));
  }
  BOOL new_behavior = FALSE;
  DWORD bytes_returned = 0;
  (void)::WSAIoctl(s, SIO_UDP_CONNRESET, &new_behavior, sizeof(new_behavior),
                   nullptr, 0, &bytes_returned, nullptr, nullptr);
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
    // Keep UDP video in the same default WMM best-effort class as the encrypted
    // TCP control/heartbeat socket: tagging UDP with DSCP CS4 / NET_SERVICE_TYPE_VI
    // pushes bursts into tiny consumer-router AC_VI rings, causing whole-frame
    // tail drops and TCP heartbeat starvation.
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
#if defined(_WIN32)
    if (::WSAGetLastError() == WSAECONNRESET) {
      continue;
    }
#endif
    if (is_would_block_error()) {
      return {deskmate::protocol::IoStatus::WouldBlock, 0};
    }
    return {deskmate::protocol::IoStatus::Error, 0};
  }
}

}  // namespace deskmate::platform
