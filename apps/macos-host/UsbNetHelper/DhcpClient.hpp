#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace deskmate::usbnet {

enum class RoutingMode {
  DirectOnly,     // Only fethN <ip> netmask <mask> up; no default route or DNS
  ShareInternet,  // System DHCP via `ipconfig set fethN DHCP`
};

const char *routing_mode_to_string(RoutingMode mode);
bool parse_routing_mode(const std::string &str, RoutingMode &out);
bool should_install_default_route(RoutingMode mode);
bool should_overwrite_dns(RoutingMode mode);

enum class DhcpState {
  Init,
  Selecting,
  Requesting,
  Bound,
  Renewing,
  Rebinding,
};

struct DhcpLease {
  std::uint32_t ip_be = 0;       // network byte order
  std::uint32_t netmask_be = 0;  // network byte order
  std::uint32_t router_be = 0;   // network byte order (optional)
  std::uint32_t server_id_be = 0;
  std::uint32_t lease_seconds = 0;
  std::uint32_t t1_seconds = 0;
  std::uint32_t t2_seconds = 0;
  std::array<std::uint8_t, 6> server_mac{};
  std::uint64_t acquired_at_ms = 0;
  bool valid = false;

  std::string ip_string() const;
  std::string netmask_string() const;
  std::string gateway_string() const;
};

struct DhcpAction {
  std::vector<std::uint8_t> tx_ethernet_frame;
  std::vector<std::uint8_t> arp_frame;
  bool lease_acquired = false;
  bool lease_lost = false;
  DhcpLease lease;
};

std::string format_ipv4_be(std::uint32_t ip_be);
bool parse_ipv4_be(const std::string &text, std::uint32_t &ip_be_out);

struct Ipv4Subnet {
  std::uint32_t ip_be = 0;       // network byte order (uint32 MSB=octet 0)
  std::uint32_t netmask_be = 0;  // network byte order (contiguous mask)
};

// Returns CIDR prefix length (0..32) if `netmask_be` is contiguous, or -1 if
// non-contiguous.
int ipv4_netmask_prefix_length(std::uint32_t netmask_be);

// Pure validation for untrusted USB RNDIS DHCP leases in direct_only mode:
// - `netmask_be` must be a contiguous CIDR mask in /16../30.
// - `ip_be` must be a private unicast IPv4 in RFC 1918, RFC 3927, or RFC 6598.
// - `ip_be` must not be the subnet network or broadcast address.
// - Subnet must not overlap any entry in `existing_subnets`.
bool validate_direct_ipv4_lease(std::uint32_t ip_be, std::uint32_t netmask_be,
                                const std::vector<Ipv4Subnet> &existing_subnets,
                                std::string &error_out);

// Pure RFC 1071 IPv4 checksum (returns host-order 16-bit value ready to write
// big-endian).
std::uint16_t ipv4_checksum(std::span<const std::uint8_t> header);

// Builds an Ethernet II ARP frame (request or gratuitous announcement/reply).
std::vector<std::uint8_t> build_arp_request_frame(
    const std::array<std::uint8_t, 6> &src_mac, std::uint32_t src_ip_be,
    std::uint32_t target_ip_be);

std::vector<std::uint8_t> build_gratuitous_arp_frame(
    const std::array<std::uint8_t, 6> &src_mac, std::uint32_t src_ip_be);

std::vector<std::uint8_t> build_arp_reply_frame(
    const std::array<std::uint8_t, 6> &src_mac, std::uint32_t src_ip_be,
    const std::array<std::uint8_t, 6> &dst_mac, std::uint32_t dst_ip_be);

// Inspects an Ethernet frame and returns true if it is an IPv4/UDP DHCP packet
// (ports 67/68).
bool is_dhcp_ethernet_frame(std::span<const std::uint8_t> frame);

// Inspects an Ethernet frame and replies if it is an ARP request targeting
// `our_ip_be`.
std::vector<std::uint8_t> handle_arp_request_for_ip(
    std::span<const std::uint8_t> frame,
    const std::array<std::uint8_t, 6> &our_mac, std::uint32_t our_ip_be);

class DhcpClient {
 public:
  DhcpClient(std::array<std::uint8_t, 6> client_mac, std::uint32_t xid,
             std::string hostname = "DeskMate-Mac");

  void reset(std::uint64_t now_ms);
  void set_xid(std::uint32_t xid);

  DhcpState state() const { return state_; }
  const DhcpLease &lease() const { return lease_; }
  std::uint32_t xid() const { return xid_; }

  // Advances timers / retransmissions / T1 / T2 renewals.
  DhcpAction tick(std::uint64_t now_ms);

  // Processes an incoming Ethernet frame (handles DHCP OFFER/ACK/NAK).
  DhcpAction on_ethernet_frame(std::span<const std::uint8_t> frame,
                               std::uint64_t now_ms);

  // Exposed for direct unit testing.
  std::vector<std::uint8_t> build_discover_frame() const;
  std::vector<std::uint8_t> build_request_frame(std::uint32_t requested_ip_be,
                                                std::uint32_t server_id_be,
                                                bool include_server_id,
                                                std::uint32_t ciaddr_be,
                                                bool unicast_dst) const;

 private:
  std::vector<std::uint8_t> wrap_bootp_ethernet(
      std::span<const std::uint8_t> bootp_payload, std::uint32_t src_ip_be,
      std::uint32_t dst_ip_be,
      const std::array<std::uint8_t, 6> &dst_mac) const;

  std::array<std::uint8_t, 6> client_mac_{};
  std::uint32_t xid_ = 0;
  std::string hostname_;
  DhcpState state_ = DhcpState::Init;
  DhcpLease lease_{};
  std::uint32_t offered_ip_be_ = 0;
  std::uint32_t offered_server_id_be_ = 0;
  std::uint32_t offered_netmask_be_ = 0;
  std::uint32_t offered_router_be_ = 0;
  std::array<std::uint8_t, 6> offered_server_mac_{};
  std::uint64_t next_action_ms_ = 0;
  std::uint64_t backoff_ms_ = 1000;
  bool started_ = false;
};

}  // namespace deskmate::usbnet
