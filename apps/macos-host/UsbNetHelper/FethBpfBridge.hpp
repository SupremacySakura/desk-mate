#pragma once

#include "DhcpClient.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace deskmate::usbnet {

bool is_valid_feth_name(const std::string &name);

// Parses raw bytes returned by read() on a macOS /dev/bpf* descriptor into
// Ethernet II frames, appending decoded frames to `frames_out` and returning
// the number of frames appended. Correctly handles XNU's 18-byte `bh_hdrlen`
// (where C struct padding makes `sizeof(struct bpf_hdr) == 20`).
std::size_t parse_bpf_read_buffer(
    std::span<const std::uint8_t> raw,
    std::vector<std::vector<std::uint8_t>> &frames_out);

class FethBpfBridge {
 public:
  explicit FethBpfBridge(std::string managed_interfaces_path);
  ~FethBpfBridge();

  FethBpfBridge(const FethBpfBridge &) = delete;
  FethBpfBridge &operator=(const FethBpfBridge &) = delete;

  // Creates fethN (system-facing) and fethM (BPF peer), sets peer link, sets
  // MAC on fethN, brings both interfaces UP, and opens/configures /dev/bpf*.
  bool open(const std::array<std::uint8_t, 6> &host_mac, std::string &error_out);

  // Closes BPF fd and destroys the owned feth pair, removing them from the
  // tracking file.
  void close();

  bool is_open() const { return bpf_fd_ >= 0 && !iface_name_.empty(); }
  const std::string &interface_name() const { return iface_name_; }
  const std::string &peer_name() const { return peer_name_; }
  int bpf_fd() const { return bpf_fd_; }

  // direct_only: configures ONLY `fethN inet <ip> netmask <mask> up`
  // (NO default gateway, NO DNS overwrite).
  bool configure_direct_ipv4(const std::string &ip, const std::string &netmask,
                             std::string &error_out);

  // share_internet: delegates IPv4 + default route + DNS to macOS DHCP via
  // `/usr/sbin/ipconfig set fethN DHCP`.
  bool configure_share_internet_dhcp(std::string &error_out);

  // Clears IP configuration (used when switching modes or losing lease).
  void clear_ip_config(const std::string &previous_ip = {});

  // Reads current IPv4 address assigned to `iface_name_` (useful in
  // share_internet mode when macOS ipconfig obtains DHCP lease asynchronously).
  bool query_assigned_ipv4(std::string &ip_out, std::string &netmask_out) const;

  // Reads the actual kernel link-layer (AF_LINK) MAC address of `iface_name_`.
  bool query_link_mac(std::array<std::uint8_t, 6> &mac_out) const;

  // Writes a single raw Ethernet II frame into the peer interface via BPF.
  bool write_frame(std::span<const std::uint8_t> ethernet_frame);

  // Waits up to `timeout_ms` for incoming Ethernet frames from macOS via BPF.
  // Returns >= 0 frames decoded, or -1 on fatal BPF error.
  int read_frames(int timeout_ms,
                  std::vector<std::vector<std::uint8_t>> &frames_out);

  // Destroys any stale/orphaned feth* interfaces listed in `tracking_path`.
  static void cleanup_orphaned_interfaces(const std::string &tracking_path);

 private:
  static bool run_exec(const char *path, const std::vector<std::string> &args,
                       std::string *stdout_out = nullptr,
                       int *exit_code_out = nullptr);
  static bool create_feth_interface(std::string &name_out,
                                    std::string &error_out);
  static void destroy_feth_interface(const std::string &name);
  bool open_bpf(const std::string &bind_ifname, std::string &error_out);
  void track_interface(const std::string &name);
  void untrack_interfaces(const std::vector<std::string> &names);

  std::string managed_interfaces_path_;
  std::string iface_name_;
  std::string peer_name_;
  int bpf_fd_ = -1;
  std::size_t bpf_buf_len_ = 0;
  std::vector<std::uint8_t> bpf_read_buf_;
  std::string last_direct_ip_;
  std::atomic<bool> share_internet_active_{false};
};

}  // namespace deskmate::usbnet
