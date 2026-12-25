#include "FethBpfBridge.hpp"

#include "RndisProtocol.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <ifaddrs.h>
#include <mutex>
#include <net/bpf.h>
#include <net/if.h>
#include <net/if_dl.h>
#include <netinet/in.h>
#include <poll.h>
#include <spawn.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <unordered_set>

extern char **environ;

namespace deskmate::usbnet {

namespace {

std::mutex g_tracking_mutex;

constexpr const char *kIfconfigPath = "/sbin/ifconfig";
constexpr const char *kIpconfigPath = "/usr/sbin/ipconfig";

std::string trim_whitespace(std::string s) {
  while (!s.empty() && (s.back() == '\n' || s.back() == '\r' ||
                        s.back() == ' ' || s.back() == '\t')) {
    s.pop_back();
  }
  std::size_t start = 0;
  while (start < s.size() && (s[start] == ' ' || s[start] == '\t' ||
                              s[start] == '\r' || s[start] == '\n')) {
    ++start;
  }
  return start > 0 ? s.substr(start) : s;
}

std::vector<std::string> load_tracked_locked(const std::string &path) {
  std::vector<std::string> out;
  if (path.empty()) {
    return out;
  }
  std::ifstream in(path);
  if (!in.is_open()) {
    return out;
  }
  std::string line;
  std::unordered_set<std::string> seen;
  while (std::getline(in, line)) {
    line = trim_whitespace(std::move(line));
    if (is_valid_feth_name(line) && seen.insert(line).second) {
      out.push_back(std::move(line));
    }
  }
  return out;
}

void save_tracked_locked(const std::string &path,
                         const std::vector<std::string> &names) {
  if (path.empty()) {
    return;
  }
  const std::string tmp_path = path + ".tmp";
  {
    std::ofstream out(tmp_path, std::ios::trunc);
    if (!out.is_open()) {
      return;
    }
    for (const auto &name : names) {
      if (is_valid_feth_name(name)) {
        out << name << '\n';
      }
    }
    out.flush();
    if (!out.good()) {
      ::unlink(tmp_path.c_str());
      return;
    }
  }
  ::chmod(tmp_path.c_str(), 0644);
  if (::rename(tmp_path.c_str(), path.c_str()) != 0) {
    ::unlink(tmp_path.c_str());
  }
}

}  // namespace

bool is_valid_feth_name(const std::string &name) {
  if (name.size() < 5 || name.size() > 12) {
    return false;
  }
  if (name.compare(0, 4, "feth") != 0) {
    return false;
  }
  for (std::size_t i = 4; i < name.size(); ++i) {
    if (name[i] < '0' || name[i] > '9') {
      return false;
    }
  }
  return true;
}

FethBpfBridge::FethBpfBridge(std::string managed_interfaces_path)
    : managed_interfaces_path_(std::move(managed_interfaces_path)) {}

FethBpfBridge::~FethBpfBridge() { close(); }

bool FethBpfBridge::run_exec(const char *path,
                             const std::vector<std::string> &args,
                             std::string *stdout_out, int *exit_code_out) {
  if (stdout_out != nullptr) {
    stdout_out->clear();
  }
  if (exit_code_out != nullptr) {
    *exit_code_out = -1;
  }

  int pipe_fds[2] = {-1, -1};
  posix_spawn_file_actions_t actions;
  posix_spawn_file_actions_init(&actions);
  posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null",
                                   O_RDONLY, 0);
  if (stdout_out != nullptr) {
    if (::pipe(pipe_fds) != 0) {
      posix_spawn_file_actions_destroy(&actions);
      return false;
    }
    posix_spawn_file_actions_adddup2(&actions, pipe_fds[1], STDOUT_FILENO);
    posix_spawn_file_actions_addclose(&actions, pipe_fds[0]);
    posix_spawn_file_actions_addclose(&actions, pipe_fds[1]);
  } else {
    posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null",
                                     O_WRONLY, 0);
  }
  posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null",
                                   O_WRONLY, 0);

  posix_spawnattr_t attr;
  posix_spawnattr_init(&attr);
  posix_spawnattr_setflags(&attr, POSIX_SPAWN_CLOEXEC_DEFAULT);

  std::vector<char *> argv;
  argv.reserve(args.size() + 2);
  argv.push_back(const_cast<char *>(path));
  for (const auto &arg : args) {
    argv.push_back(const_cast<char *>(arg.c_str()));
  }
  argv.push_back(nullptr);

  pid_t pid = -1;
  const int spawn_rc =
      ::posix_spawn(&pid, path, &actions, &attr, argv.data(), environ);
  posix_spawnattr_destroy(&attr);
  posix_spawn_file_actions_destroy(&actions);

  if (stdout_out != nullptr) {
    ::close(pipe_fds[1]);
  }
  if (spawn_rc != 0) {
    if (stdout_out != nullptr) {
      ::close(pipe_fds[0]);
    }
    return false;
  }

  if (stdout_out != nullptr) {
    char buf[256];
    for (;;) {
      const ssize_t n = ::read(pipe_fds[0], buf, sizeof(buf));
      if (n > 0) {
        stdout_out->append(buf, static_cast<std::size_t>(n));
      } else if (n == 0) {
        break;
      } else if (errno != EINTR) {
        break;
      }
    }
    ::close(pipe_fds[0]);
  }

  int status = 0;
  while (::waitpid(pid, &status, 0) < 0) {
    if (errno != EINTR) {
      return false;
    }
  }
  if (WIFEXITED(status)) {
    const int code = WEXITSTATUS(status);
    if (exit_code_out != nullptr) {
      *exit_code_out = code;
    }
    return code == 0;
  }
  return false;
}

bool FethBpfBridge::create_feth_interface(std::string &name_out,
                                          std::string &error_out) {
  name_out.clear();
  std::string out;
  int code = -1;
  if (run_exec(kIfconfigPath, {"feth", "create"}, &out, &code)) {
    std::string candidate = trim_whitespace(std::move(out));
    if (is_valid_feth_name(candidate)) {
      name_out = std::move(candidate);
      return true;
    }
  }

  // Fallback for macOS versions requiring explicit interface index.
  for (int idx = 100; idx < 164; ++idx) {
    const std::string candidate = "feth" + std::to_string(idx);
    if (::if_nametoindex(candidate.c_str()) != 0) {
      continue;
    }
    if (run_exec(kIfconfigPath, {candidate, "create"}, nullptr, &code)) {
      name_out = candidate;
      return true;
    }
  }
  error_out = "failed to create feth virtual network interface";
  return false;
}

void FethBpfBridge::destroy_feth_interface(const std::string &name) {
  if (!is_valid_feth_name(name)) {
    return;
  }
  (void)run_exec(kIpconfigPath, {"set", name, "NONE"});
  (void)run_exec(kIfconfigPath, {name, "down"});
  (void)run_exec(kIfconfigPath, {name, "destroy"});
}

void FethBpfBridge::track_interface(const std::string &name) {
  if (!is_valid_feth_name(name) || managed_interfaces_path_.empty()) {
    return;
  }
  std::lock_guard lock(g_tracking_mutex);
  auto list = load_tracked_locked(managed_interfaces_path_);
  for (const auto &existing : list) {
    if (existing == name) {
      return;
    }
  }
  list.push_back(name);
  save_tracked_locked(managed_interfaces_path_, list);
}

void FethBpfBridge::untrack_interfaces(const std::vector<std::string> &names) {
  if (names.empty() || managed_interfaces_path_.empty()) {
    return;
  }
  std::unordered_set<std::string> remove_set(names.begin(), names.end());
  std::lock_guard lock(g_tracking_mutex);
  auto list = load_tracked_locked(managed_interfaces_path_);
  std::vector<std::string> kept;
  kept.reserve(list.size());
  for (auto &existing : list) {
    if (remove_set.count(existing) == 0) {
      kept.push_back(std::move(existing));
    }
  }
  save_tracked_locked(managed_interfaces_path_, kept);
}

void FethBpfBridge::cleanup_orphaned_interfaces(
    const std::string &tracking_path) {
  if (tracking_path.empty()) {
    return;
  }
  std::vector<std::string> to_destroy;
  {
    std::lock_guard lock(g_tracking_mutex);
    to_destroy = load_tracked_locked(tracking_path);
    save_tracked_locked(tracking_path, {});
  }
  for (const auto &name : to_destroy) {
    if (is_valid_feth_name(name) && ::if_nametoindex(name.c_str()) != 0) {
      destroy_feth_interface(name);
    }
  }
}

bool FethBpfBridge::open_bpf(const std::string &bind_ifname,
                             std::string &error_out) {
  int fd = -1;
  for (int i = 0; i < 256; ++i) {
    char path[32] = {};
    std::snprintf(path, sizeof(path), "/dev/bpf%d", i);
    fd = ::open(path, O_RDWR | O_CLOEXEC);
    if (fd >= 0) {
      break;
    }
    if (errno == EBUSY) {
      continue;
    }
    if (errno == ENOENT) {
      break;
    }
  }
  if (fd < 0) {
    error_out = std::string("failed to open /dev/bpf*: ") + std::strerror(errno);
    return false;
  }

  // Configure a generous buffer for high-throughput (120+ Mbps) frames.
  unsigned int chosen_len = 0;
  for (unsigned int candidate : {262144u, 131072u, 65536u}) {
    unsigned int len = candidate;
    if (::ioctl(fd, BIOCSBLEN, &len) == 0) {
      chosen_len = len;
      break;
    }
  }
  if (chosen_len == 0) {
    unsigned int queried = 0;
    if (::ioctl(fd, BIOCGBLEN, &queried) == 0 && queried > 0) {
      chosen_len = queried;
    } else {
      chosen_len = 65536u;
    }
  }

  struct ifreq ifr{};
  std::strncpy(ifr.ifr_name, bind_ifname.c_str(), IFNAMSIZ - 1);
  if (::ioctl(fd, BIOCSETIF, &ifr) != 0) {
    error_out = std::string("BIOCSETIF(") + bind_ifname +
                ") failed: " + std::strerror(errno);
    ::close(fd);
    return false;
  }

  // Re-query the actual kernel BPF buffer length after BIOCSETIF so read()
  // buffer size always matches what the kernel expects.
  {
    unsigned int actual_len = 0;
    if (::ioctl(fd, BIOCGBLEN, &actual_len) == 0 && actual_len > 0) {
      chosen_len = actual_len;
    }
  }

  // Promiscuous mode on the peer feth interface is mandatory: unicast frames
  // sent out of the system-facing feth carry the phone/tablet's destination
  // MAC (not the peer feth's own MAC) and would otherwise be dropped before
  // BPF sees them.
  if (::ioctl(fd, BIOCPROMISC, nullptr) != 0) {
    error_out = std::string("BIOCPROMISC(") + bind_ifname +
                ") failed: " + std::strerror(errno);
    ::close(fd);
    return false;
  }

  unsigned int one = 1u;
  unsigned int zero = 0u;
  if (::ioctl(fd, BIOCSHDRCMPLT, &one) != 0) {
    error_out = std::string("BIOCSHDRCMPLT failed: ") + std::strerror(errno);
    ::close(fd);
    return false;
  }
  if (::ioctl(fd, BIOCIMMEDIATE, &one) != 0) {
    error_out = std::string("BIOCIMMEDIATE failed: ") + std::strerror(errno);
    ::close(fd);
    return false;
  }
  (void)::ioctl(fd, BIOCSSEESENT, &zero);

  const int flags = ::fcntl(fd, F_GETFL, 0);
  if (flags >= 0) {
    (void)::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
  }

  bpf_fd_ = fd;
  bpf_buf_len_ = chosen_len;
  bpf_read_buf_.resize(bpf_buf_len_);
  return true;
}

bool FethBpfBridge::open(const std::array<std::uint8_t, 6> &host_mac,
                         std::string &error_out) {
  close();

  std::string sys_if;
  std::string peer_if;
  if (!create_feth_interface(sys_if, error_out)) {
    return false;
  }
  track_interface(sys_if);

  if (!create_feth_interface(peer_if, error_out)) {
    destroy_feth_interface(sys_if);
    untrack_interfaces({sys_if});
    return false;
  }
  track_interface(peer_if);

  const std::string mac_str = format_mac_address(host_mac);
  if (!run_exec(kIfconfigPath, {peer_if, "peer", sys_if})) {
    error_out = "failed to pair " + peer_if + " <-> " + sys_if;
    destroy_feth_interface(peer_if);
    destroy_feth_interface(sys_if);
    untrack_interfaces({peer_if, sys_if});
    return false;
  }

  // Best-effort MAC assignment so peer ARP matches our DHCP chaddr.
  (void)run_exec(kIfconfigPath, {sys_if, "lladdr", mac_str});
  (void)run_exec(kIfconfigPath, {sys_if, "mtu", "1500"});
  (void)run_exec(kIfconfigPath, {peer_if, "mtu", "1500"});

  if (!run_exec(kIfconfigPath, {sys_if, "up"}) ||
      !run_exec(kIfconfigPath, {peer_if, "up"})) {
    error_out = "failed to bring up feth pair " + sys_if + "/" + peer_if;
    destroy_feth_interface(peer_if);
    destroy_feth_interface(sys_if);
    untrack_interfaces({peer_if, sys_if});
    return false;
  }

  if (!open_bpf(peer_if, error_out)) {
    destroy_feth_interface(peer_if);
    destroy_feth_interface(sys_if);
    untrack_interfaces({peer_if, sys_if});
    return false;
  }

  iface_name_ = std::move(sys_if);
  peer_name_ = std::move(peer_if);
  return true;
}

void FethBpfBridge::close() {
  if (bpf_fd_ >= 0) {
    ::close(bpf_fd_);
    bpf_fd_ = -1;
  }
  bpf_read_buf_.clear();
  bpf_buf_len_ = 0;

  std::vector<std::string> owned;
  if (!peer_name_.empty()) {
    owned.push_back(peer_name_);
    destroy_feth_interface(peer_name_);
    peer_name_.clear();
  }
  if (!iface_name_.empty()) {
    owned.push_back(iface_name_);
    destroy_feth_interface(iface_name_);
    iface_name_.clear();
  }
  last_direct_ip_.clear();
  share_internet_active_.store(false, std::memory_order_release);
  if (!owned.empty()) {
    untrack_interfaces(owned);
  }
}

namespace {

std::vector<Ipv4Subnet> collect_active_non_feth_subnets() {
  std::vector<Ipv4Subnet> subnets;
  struct ifaddrs *ifap = nullptr;
  if (::getifaddrs(&ifap) != 0 || ifap == nullptr) {
    return subnets;
  }
  for (auto *ifa = ifap; ifa != nullptr; ifa = ifa->ifa_next) {
    if (ifa->ifa_name == nullptr || ifa->ifa_addr == nullptr ||
        ifa->ifa_netmask == nullptr) {
      continue;
    }
    if ((ifa->ifa_flags & IFF_UP) == 0) {
      continue;
    }
    if (is_valid_feth_name(ifa->ifa_name)) {
      continue;
    }
    if (ifa->ifa_addr->sa_family != AF_INET ||
        ifa->ifa_netmask->sa_family != AF_INET) {
      continue;
    }
    const auto *sin = reinterpret_cast<const struct sockaddr_in *>(ifa->ifa_addr);
    const auto *nm =
        reinterpret_cast<const struct sockaddr_in *>(ifa->ifa_netmask);
    Ipv4Subnet sub;
    sub.ip_be = ntohl(sin->sin_addr.s_addr);
    sub.netmask_be = ntohl(nm->sin_addr.s_addr);
    if (sub.ip_be != 0u && sub.netmask_be != 0u) {
      subnets.push_back(sub);
    }
  }
  ::freeifaddrs(ifap);
  return subnets;
}

}  // namespace

bool FethBpfBridge::configure_direct_ipv4(const std::string &ip,
                                          const std::string &netmask,
                                          std::string &error_out) {
  if (!is_valid_feth_name(iface_name_)) {
    error_out = "feth interface is not open";
    return false;
  }
  std::uint32_t tmp_ip = 0, tmp_mask = 0;
  if (!parse_ipv4_be(ip, tmp_ip) || tmp_ip == 0u ||
      !parse_ipv4_be(netmask, tmp_mask) || tmp_mask == 0u) {
    error_out = "invalid IPv4 address or netmask";
    return false;
  }
  const auto existing_subnets = collect_active_non_feth_subnets();
  if (!validate_direct_ipv4_lease(tmp_ip, tmp_mask, existing_subnets,
                                  error_out)) {
    return false;
  }

  if (share_internet_active_.exchange(false, std::memory_order_acq_rel)) {
    (void)run_exec(kIpconfigPath, {"set", iface_name_, "NONE"});
  }

  if (!last_direct_ip_.empty() && last_direct_ip_ != ip) {
    (void)run_exec(kIfconfigPath,
                   {iface_name_, "inet", last_direct_ip_, "delete"});
  }

  // Strictly assign IPv4 + subnet mask ONLY (no default gateway, no DNS).
  if (!run_exec(kIfconfigPath,
                {iface_name_, "inet", ip, "netmask", netmask, "up"})) {
    error_out = "ifconfig failed to set " + iface_name_ + " " + ip + "/" +
                netmask;
    return false;
  }
  last_direct_ip_ = ip;
  return true;
}

bool FethBpfBridge::configure_share_internet_dhcp(std::string &error_out) {
  if (!is_valid_feth_name(iface_name_)) {
    error_out = "feth interface is not open";
    return false;
  }
  if (!last_direct_ip_.empty()) {
    (void)run_exec(kIfconfigPath,
                   {iface_name_, "inet", last_direct_ip_, "delete"});
    last_direct_ip_.clear();
  }
  (void)run_exec(kIfconfigPath, {iface_name_, "up"});
  if (!run_exec(kIpconfigPath, {"set", iface_name_, "DHCP"})) {
    error_out = "ipconfig set " + iface_name_ + " DHCP failed";
    return false;
  }
  share_internet_active_.store(true, std::memory_order_release);
  return true;
}

void FethBpfBridge::clear_ip_config(const std::string &previous_ip) {
  if (!is_valid_feth_name(iface_name_)) {
    return;
  }
  if (share_internet_active_.exchange(false, std::memory_order_acq_rel)) {
    (void)run_exec(kIpconfigPath, {"set", iface_name_, "NONE"});
  }
  const std::string target_ip =
      !previous_ip.empty() ? previous_ip : last_direct_ip_;
  if (!target_ip.empty()) {
    std::uint32_t tmp = 0;
    if (parse_ipv4_be(target_ip, tmp)) {
      (void)run_exec(kIfconfigPath, {iface_name_, "inet", target_ip, "delete"});
    }
  }
  last_direct_ip_.clear();
}

bool FethBpfBridge::query_assigned_ipv4(std::string &ip_out,
                                        std::string &netmask_out) const {
  ip_out.clear();
  netmask_out.clear();
  if (!is_valid_feth_name(iface_name_)) {
    return false;
  }
  struct ifaddrs *ifap = nullptr;
  if (::getifaddrs(&ifap) != 0 || ifap == nullptr) {
    return false;
  }
  bool found = false;
  for (auto *ifa = ifap; ifa != nullptr; ifa = ifa->ifa_next) {
    if (ifa->ifa_name == nullptr || ifa->ifa_addr == nullptr) {
      continue;
    }
    if (iface_name_ != ifa->ifa_name) {
      continue;
    }
    if (ifa->ifa_addr->sa_family != AF_INET) {
      continue;
    }
    auto *sin = reinterpret_cast<struct sockaddr_in *>(ifa->ifa_addr);
    char ip_buf[INET_ADDRSTRLEN] = {};
    if (::inet_ntop(AF_INET, &sin->sin_addr, ip_buf, sizeof(ip_buf)) ==
        nullptr) {
      continue;
    }
    ip_out = ip_buf;
    if (ifa->ifa_netmask != nullptr &&
        ifa->ifa_netmask->sa_family == AF_INET) {
      auto *nm = reinterpret_cast<struct sockaddr_in *>(ifa->ifa_netmask);
      char nm_buf[INET_ADDRSTRLEN] = {};
      if (::inet_ntop(AF_INET, &nm->sin_addr, nm_buf, sizeof(nm_buf)) !=
          nullptr) {
        netmask_out = nm_buf;
      }
    }
    found = true;
    break;
  }
  ::freeifaddrs(ifap);
  return found;
}

bool FethBpfBridge::query_link_mac(std::array<std::uint8_t, 6> &mac_out) const {
  mac_out.fill(0u);
  if (!is_valid_feth_name(iface_name_)) {
    return false;
  }
  struct ifaddrs *ifap = nullptr;
  if (::getifaddrs(&ifap) != 0 || ifap == nullptr) {
    return false;
  }
  bool found = false;
  for (auto *ifa = ifap; ifa != nullptr; ifa = ifa->ifa_next) {
    if (ifa->ifa_name == nullptr || ifa->ifa_addr == nullptr) {
      continue;
    }
    if (iface_name_ != ifa->ifa_name || ifa->ifa_addr->sa_family != AF_LINK) {
      continue;
    }
    const auto *sdl = reinterpret_cast<const struct sockaddr_dl *>(ifa->ifa_addr);
    if (sdl->sdl_alen == 6u) {
      const auto *ll = reinterpret_cast<const std::uint8_t *>(LLADDR(sdl));
      bool all_zero = true;
      for (std::size_t i = 0; i < 6u; ++i) {
        if (ll[i] != 0u) {
          all_zero = false;
          break;
        }
      }
      if (!all_zero && (ll[0] & 0x01u) == 0u) {
        std::memcpy(mac_out.data(), ll, 6u);
        found = true;
        break;
      }
    }
  }
  ::freeifaddrs(ifap);
  return found;
}

bool FethBpfBridge::write_frame(std::span<const std::uint8_t> ethernet_frame) {
  if (bpf_fd_ < 0 || ethernet_frame.size() < kMinEthernetFrameSize ||
      ethernet_frame.size() > kMaxEthernetFrameSize) {
    return false;
  }
  const ssize_t n =
      ::write(bpf_fd_, ethernet_frame.data(), ethernet_frame.size());
  return n == static_cast<ssize_t>(ethernet_frame.size());
}

std::size_t parse_bpf_read_buffer(
    std::span<const std::uint8_t> raw,
    std::vector<std::vector<std::uint8_t>> &frames_out) {
  // On macOS XNU, `struct bpf_hdr` has 18 bytes of real fields (8 + 4 + 4 + 2),
  // while C struct alignment pads `sizeof(struct bpf_hdr)` to 20 bytes. For
  // Ethernet (14-byte header), XNU sets `bh_hdrlen = 18` so the IP header at
  // 18 + 14 = 32 is 4-byte aligned. Using `sizeof(struct bpf_hdr)` (20) would
  // reject every single Ethernet frame read from /dev/bpf*!
  constexpr std::size_t kMinBpfHeaderSize =
      offsetof(struct bpf_hdr, bh_hdrlen) + sizeof(u_short);
  static_assert(kMinBpfHeaderSize == 18u,
                "Unexpected macOS struct bpf_hdr field layout");

  std::size_t appended = 0;
  std::size_t off = 0;
  const std::size_t total = raw.size();
  while (off + kMinBpfHeaderSize <= total) {
    struct bpf_hdr hdr{};
    std::memcpy(&hdr, raw.data() + off, kMinBpfHeaderSize);
    const std::size_t hdr_len = hdr.bh_hdrlen;
    const std::size_t cap_len = hdr.bh_caplen;
    if (hdr_len < kMinBpfHeaderSize || off + hdr_len > total ||
        cap_len > total - (off + hdr_len)) {
      break;
    }
    if (cap_len >= kMinEthernetFrameSize && cap_len <= kMaxEthernetFrameSize) {
      const std::uint8_t *frame_ptr = raw.data() + off + hdr_len;
      frames_out.emplace_back(frame_ptr, frame_ptr + cap_len);
      ++appended;
    }
    const std::size_t step = BPF_WORDALIGN(hdr_len + cap_len);
    if (step == 0 || step > total - off) {
      break;
    }
    off += step;
  }
  return appended;
}

int FethBpfBridge::read_frames(
    int timeout_ms, std::vector<std::vector<std::uint8_t>> &frames_out) {
  frames_out.clear();
  if (bpf_fd_ < 0) {
    return -1;
  }
  struct pollfd pfd{};
  pfd.fd = bpf_fd_;
  pfd.events = POLLIN;
  const int prc = ::poll(&pfd, 1, timeout_ms);
  if (prc == 0) {
    return 0;
  }
  if (prc < 0) {
    return errno == EINTR ? 0 : -1;
  }
  if ((pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) != 0) {
    return -1;
  }
  if ((pfd.revents & POLLIN) == 0) {
    return 0;
  }

  for (;;) {
    const ssize_t n =
        ::read(bpf_fd_, bpf_read_buf_.data(), bpf_read_buf_.size());
    if (n < 0) {
      if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
        break;
      }
      return -1;
    }
    if (n == 0) {
      break;
    }
    (void)parse_bpf_read_buffer(
        std::span<const std::uint8_t>(bpf_read_buf_.data(),
                                      static_cast<std::size_t>(n)),
        frames_out);
    // Avoid starving timers/control path on continuous line-rate floods.
    if (frames_out.size() >= 128) {
      break;
    }
  }
  return static_cast<int>(frames_out.size());
}

}  // namespace deskmate::usbnet
