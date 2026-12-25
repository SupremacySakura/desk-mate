#include "DhcpClient.hpp"

#include <array>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

using namespace deskmate::usbnet;

namespace {

void write_be16(std::uint8_t *p, std::uint16_t v) {
  p[0] = static_cast<std::uint8_t>((v >> 8) & 0xFFu);
  p[1] = static_cast<std::uint8_t>(v & 0xFFu);
}

void write_be32(std::uint8_t *p, std::uint32_t v) {
  p[0] = static_cast<std::uint8_t>((v >> 24) & 0xFFu);
  p[1] = static_cast<std::uint8_t>((v >> 16) & 0xFFu);
  p[2] = static_cast<std::uint8_t>((v >> 8) & 0xFFu);
  p[3] = static_cast<std::uint8_t>(v & 0xFFu);
}

std::uint16_t read_be16(const std::uint8_t *p) {
  return static_cast<std::uint16_t>((static_cast<std::uint16_t>(p[0]) << 8) |
                                    static_cast<std::uint16_t>(p[1]));
}

std::uint32_t read_be32(const std::uint8_t *p) {
  return (static_cast<std::uint32_t>(p[0]) << 24) |
         (static_cast<std::uint32_t>(p[1]) << 16) |
         (static_cast<std::uint32_t>(p[2]) << 8) |
         static_cast<std::uint32_t>(p[3]);
}

std::vector<std::uint8_t> build_server_reply(
    std::uint8_t msg_type, std::uint32_t xid,
    const std::array<std::uint8_t, 6> &client_mac,
    const std::array<std::uint8_t, 6> &server_mac, std::uint32_t yiaddr_be,
    std::uint32_t mask_be, std::uint32_t router_be, std::uint32_t server_id_be,
    std::uint32_t lease_sec, std::uint32_t t1_sec = 0u,
    std::uint32_t t2_sec = 0u) {
  std::vector<std::uint8_t> bootp(236u, 0u);
  bootp[0] = 2u;  // BOOTREPLY
  bootp[1] = 1u;
  bootp[2] = 6u;
  write_be32(bootp.data() + 4, xid);
  write_be32(bootp.data() + 16, yiaddr_be);
  write_be32(bootp.data() + 20, server_id_be);
  std::memcpy(bootp.data() + 28, client_mac.data(), 6u);
  bootp.insert(bootp.end(), {0x63u, 0x82u, 0x53u, 0x63u});

  auto add_u8 = [&](std::uint8_t code, std::uint8_t v) {
    bootp.push_back(code);
    bootp.push_back(1u);
    bootp.push_back(v);
  };
  auto add_u32 = [&](std::uint8_t code, std::uint32_t v) {
    bootp.push_back(code);
    bootp.push_back(4u);
    bootp.push_back(static_cast<std::uint8_t>((v >> 24) & 0xFFu));
    bootp.push_back(static_cast<std::uint8_t>((v >> 16) & 0xFFu));
    bootp.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFFu));
    bootp.push_back(static_cast<std::uint8_t>(v & 0xFFu));
  };

  add_u8(53u, msg_type);
  add_u32(54u, server_id_be);
  if (mask_be != 0u) add_u32(1u, mask_be);
  if (router_be != 0u) add_u32(3u, router_be);
  if (lease_sec != 0u) add_u32(51u, lease_sec);
  if (t1_sec != 0u) add_u32(58u, t1_sec);
  if (t2_sec != 0u) add_u32(59u, t2_sec);
  bootp.push_back(255u);

  const std::size_t udp_len = 8u + bootp.size();
  const std::size_t ip_len = 20u + udp_len;
  std::vector<std::uint8_t> frame(14u + ip_len, 0u);
  std::memcpy(frame.data() + 0, client_mac.data(), 6u);
  std::memcpy(frame.data() + 6, server_mac.data(), 6u);
  write_be16(frame.data() + 12, 0x0800u);

  std::uint8_t *ip = frame.data() + 14;
  ip[0] = 0x45u;
  write_be16(ip + 2, static_cast<std::uint16_t>(ip_len));
  ip[8] = 64u;
  ip[9] = 17u;
  write_be32(ip + 12, server_id_be);
  write_be32(ip + 16, 0xFFFFFFFFu);
  write_be16(ip + 10, ipv4_checksum({ip, 20u}));

  std::uint8_t *udp = ip + 20;
  write_be16(udp + 0, 67u);
  write_be16(udp + 2, 68u);
  write_be16(udp + 4, static_cast<std::uint16_t>(udp_len));
  std::memcpy(udp + 8, bootp.data(), bootp.size());
  return frame;
}

void test_routing_mode_invariants() {
  RoutingMode mode = RoutingMode::ShareInternet;
  assert(parse_routing_mode("direct_only", mode));
  assert(mode == RoutingMode::DirectOnly);
  assert(std::string(routing_mode_to_string(mode)) == "direct_only");
  assert(!should_install_default_route(mode));
  assert(!should_overwrite_dns(mode));

  assert(parse_routing_mode("share_internet", mode));
  assert(mode == RoutingMode::ShareInternet);
  assert(std::string(routing_mode_to_string(mode)) == "share_internet");
  assert(should_install_default_route(mode));
  assert(should_overwrite_dns(mode));

  assert(!parse_routing_mode("invalid", mode));
}

void test_full_dhcp_handshake_and_renewal() {
  const std::array<std::uint8_t, 6> client_mac = {0x02, 0x44, 0x4D,
                                                  0x10, 0x20, 0x30};
  const std::array<std::uint8_t, 6> server_mac = {0xAA, 0xBB, 0xCC,
                                                  0x01, 0x02, 0x03};
  constexpr std::uint32_t kXid = 0xDEADBEEFu;

  std::uint32_t ip_be = 0, mask_be = 0, gw_be = 0;
  assert(parse_ipv4_be("192.168.42.129", ip_be));
  assert(parse_ipv4_be("255.255.255.0", mask_be));
  assert(parse_ipv4_be("192.168.42.1", gw_be));

  DhcpClient client(client_mac, kXid);
  client.reset(1000u);

  // 1. DISCOVER
  const auto a1 = client.tick(1000u);
  assert(client.state() == DhcpState::Selecting);
  assert(!a1.tx_ethernet_frame.empty());
  assert(is_dhcp_ethernet_frame(a1.tx_ethernet_frame));
  assert(read_be16(a1.tx_ethernet_frame.data() + 12) == 0x0800u);
  // Check IPv4 checksum is valid (sum of header including checksum == 0).
  assert(ipv4_checksum({a1.tx_ethernet_frame.data() + 14, 20u}) == 0u);

  // 2. OFFER (wrong XID ignored)
  const auto wrong_offer = build_server_reply(
      2u, 0x11223344u, client_mac, server_mac, ip_be, mask_be, gw_be, gw_be,
      100u);
  const auto ignored = client.on_ethernet_frame(wrong_offer, 1200u);
  assert(ignored.tx_ethernet_frame.empty());
  assert(client.state() == DhcpState::Selecting);

  // 3. Valid OFFER -> REQUEST
  const auto offer = build_server_reply(2u, kXid, client_mac, server_mac, ip_be,
                                        mask_be, gw_be, gw_be, 100u);
  const auto a2 = client.on_ethernet_frame(offer, 1500u);
  assert(client.state() == DhcpState::Requesting);
  assert(!a2.tx_ethernet_frame.empty());
  assert(is_dhcp_ethernet_frame(a2.tx_ethernet_frame));

  // 4. ACK -> Bound + ARP announcement targeting gateway
  const auto ack = build_server_reply(5u, kXid, client_mac, server_mac, ip_be,
                                      mask_be, gw_be, gw_be, 100u, 50u, 87u);
  const auto a3 = client.on_ethernet_frame(ack, 2000u);
  assert(client.state() == DhcpState::Bound);
  assert(a3.lease_acquired);
  assert(a3.lease.valid);
  assert(a3.lease.ip_string() == "192.168.42.129");
  assert(a3.lease.netmask_string() == "255.255.255.0");
  assert(a3.lease.gateway_string() == "192.168.42.1");
  assert(a3.lease.lease_seconds == 100u);
  assert(a3.lease.t1_seconds == 50u);
  assert(a3.lease.t2_seconds == 87u);
  assert(a3.arp_frame.size() == 42u);
  assert(read_be16(a3.arp_frame.data() + 12) == 0x0806u);
  assert(read_be32(a3.arp_frame.data() + 14 + 14) == ip_be);
  assert(read_be32(a3.arp_frame.data() + 14 + 24) == gw_be);

  // 5. T1 renewal (elapsed = 50s -> 52000ms)
  const auto a4 = client.tick(52000u);
  assert(client.state() == DhcpState::Renewing);
  assert(!a4.tx_ethernet_frame.empty());
  assert(read_be32(a4.tx_ethernet_frame.data() + 14 + 16) == gw_be);

  // 6. T2 rebinding (elapsed = 87s -> 89000ms)
  const auto a5 = client.tick(89000u);
  assert(client.state() == DhcpState::Rebinding);
  assert(!a5.tx_ethernet_frame.empty());
  assert(read_be32(a5.tx_ethernet_frame.data() + 14 + 16) == 0xFFFFFFFFu);

  // 7. Lease expiry -> lease_lost + restart Selecting
  const auto a6 = client.tick(102000u);
  assert(a6.lease_lost);
  assert(client.state() == DhcpState::Selecting);
  assert(!a6.tx_ethernet_frame.empty());
}

void test_arp_helpers() {
  const std::array<std::uint8_t, 6> our_mac = {0x02, 0x44, 0x4D,
                                               0x00, 0x00, 0x01};
  const std::array<std::uint8_t, 6> peer_mac = {0xAA, 0xBB, 0xCC,
                                                0xDD, 0xEE, 0xFF};
  std::uint32_t our_ip = 0, peer_ip = 0;
  assert(parse_ipv4_be("192.168.42.50", our_ip));
  assert(parse_ipv4_be("192.168.42.1", peer_ip));

  const auto req = build_arp_request_frame(peer_mac, peer_ip, our_ip);
  const auto reply = handle_arp_request_for_ip(req, our_mac, our_ip);
  assert(reply.size() == 42u);
  assert(read_be16(reply.data() + 12) == 0x0806u);
  assert(read_be16(reply.data() + 14 + 6) == 2u);  // ARP reply
  assert(read_be32(reply.data() + 14 + 14) == our_ip);
  assert(read_be32(reply.data() + 14 + 24) == peer_ip);

  // Request for a different IP yields no reply.
  assert(handle_arp_request_for_ip(req, our_mac, peer_ip).empty());

  const auto garp = build_gratuitous_arp_frame(our_mac, our_ip);
  assert(garp.size() == 42u);
  assert(read_be32(garp.data() + 14 + 14) == our_ip);
  assert(read_be32(garp.data() + 14 + 24) == our_ip);
}

void test_direct_ipv4_lease_validation() {
  auto parse = [](const char *s) {
    std::uint32_t out = 0;
    assert(parse_ipv4_be(s, out));
    return out;
  };
  std::string err;

  // Prefix length helper.
  assert(ipv4_netmask_prefix_length(parse("255.255.255.0")) == 24);
  assert(ipv4_netmask_prefix_length(parse("255.255.0.0")) == 16);
  assert(ipv4_netmask_prefix_length(parse("255.255.255.252")) == 30);
  assert(ipv4_netmask_prefix_length(parse("128.0.0.0")) == 1);
  assert(ipv4_netmask_prefix_length(parse("255.255.0.255")) == -1);
  assert(ipv4_netmask_prefix_length(parse("255.0.255.0")) == -1);

  // Allowed private / link-local / CGNAT ranges with /16../30.
  assert(validate_direct_ipv4_lease(parse("192.168.42.129"),
                                    parse("255.255.255.0"), {}, err));
  assert(validate_direct_ipv4_lease(parse("10.12.34.56"),
                                    parse("255.255.0.0"), {}, err));
  assert(validate_direct_ipv4_lease(parse("172.16.10.2"),
                                    parse("255.255.255.252"), {}, err));
  assert(validate_direct_ipv4_lease(parse("169.254.10.2"),
                                    parse("255.255.0.0"), {}, err));
  assert(validate_direct_ipv4_lease(parse("100.64.5.2"),
                                    parse("255.255.255.0"), {}, err));

  // Rejected masks: /1, /8, /15, /31, /32, non-contiguous.
  assert(!validate_direct_ipv4_lease(parse("10.0.0.2"), parse("128.0.0.0"), {},
                                     err));
  assert(!validate_direct_ipv4_lease(parse("10.0.0.2"), parse("255.0.0.0"), {},
                                     err));
  assert(!validate_direct_ipv4_lease(parse("10.0.0.2"), parse("255.254.0.0"),
                                     {}, err));
  assert(!validate_direct_ipv4_lease(parse("192.168.42.1"),
                                     parse("255.255.255.254"), {}, err));
  assert(!validate_direct_ipv4_lease(parse("192.168.42.1"),
                                     parse("255.255.255.255"), {}, err));
  assert(!validate_direct_ipv4_lease(parse("192.168.42.2"),
                                     parse("255.255.0.255"), {}, err));

  // Rejected IPs: loopback, 0/8, public, multicast, network, broadcast.
  assert(!validate_direct_ipv4_lease(parse("127.0.0.2"), parse("255.0.0.0"), {},
                                     err));
  assert(!validate_direct_ipv4_lease(parse("127.0.0.2"), parse("255.255.255.0"),
                                     {}, err));
  assert(!validate_direct_ipv4_lease(parse("0.0.0.1"), parse("255.255.255.0"),
                                     {}, err));
  assert(!validate_direct_ipv4_lease(parse("8.8.8.8"), parse("255.255.255.0"),
                                     {}, err));
  assert(!validate_direct_ipv4_lease(parse("172.32.0.2"),
                                     parse("255.255.255.0"), {}, err));
  assert(!validate_direct_ipv4_lease(parse("100.63.0.2"),
                                     parse("255.255.255.0"), {}, err));
  assert(!validate_direct_ipv4_lease(parse("224.0.0.1"), parse("255.255.255.0"),
                                     {}, err));
  assert(!validate_direct_ipv4_lease(parse("192.168.42.0"),
                                     parse("255.255.255.0"), {}, err));
  assert(!validate_direct_ipv4_lease(parse("192.168.42.255"),
                                     parse("255.255.255.0"), {}, err));
  assert(!validate_direct_ipv4_lease(parse("172.16.10.0"),
                                     parse("255.255.255.252"), {}, err));
  assert(!validate_direct_ipv4_lease(parse("172.16.10.3"),
                                     parse("255.255.255.252"), {}, err));

  // Rejected overlapping subnets.
  const std::vector<Ipv4Subnet> existing = {
      {parse("192.168.1.5"), parse("255.255.255.0")},
      {parse("10.20.30.40"), parse("255.255.0.0")},
  };
  assert(!validate_direct_ipv4_lease(parse("192.168.1.100"),
                                     parse("255.255.255.0"), existing, err));
  assert(!validate_direct_ipv4_lease(parse("192.168.99.2"),
                                     parse("255.255.0.0"), existing, err));
  assert(!validate_direct_ipv4_lease(parse("10.20.1.2"),
                                     parse("255.255.255.0"), existing, err));
  assert(validate_direct_ipv4_lease(parse("192.168.42.129"),
                                    parse("255.255.255.0"), existing, err));

  // DhcpClient rejects malicious OFFER/ACK leases.
  const std::array<std::uint8_t, 6> client_mac = {0x02, 0x44, 0x4D,
                                                  0x10, 0x20, 0x30};
  const std::array<std::uint8_t, 6> server_mac = {0xAA, 0xBB, 0xCC,
                                                  0x01, 0x02, 0x03};
  constexpr std::uint32_t kXid = 0xCAFEBABEu;
  DhcpClient client(client_mac, kXid);
  client.reset(1000u);
  (void)client.tick(1000u);
  assert(client.state() == DhcpState::Selecting);

  const auto bad_slash1 = build_server_reply(
      2u, kXid, client_mac, server_mac, parse("10.0.0.2"), parse("128.0.0.0"),
      parse("10.0.0.1"), parse("10.0.0.1"), 3600u);
  assert(client.on_ethernet_frame(bad_slash1, 1100u).tx_ethernet_frame.empty());
  assert(client.state() == DhcpState::Selecting);

  const auto bad_loopback = build_server_reply(
      2u, kXid, client_mac, server_mac, parse("127.0.0.2"),
      parse("255.255.255.0"), parse("127.0.0.1"), parse("127.0.0.1"), 3600u);
  assert(
      client.on_ethernet_frame(bad_loopback, 1150u).tx_ethernet_frame.empty());
  assert(client.state() == DhcpState::Selecting);

  const auto bad_public = build_server_reply(
      2u, kXid, client_mac, server_mac, parse("1.2.3.4"),
      parse("255.255.255.0"), parse("1.2.3.1"), parse("1.2.3.1"), 3600u);
  assert(client.on_ethernet_frame(bad_public, 1200u).tx_ethernet_frame.empty());
  assert(client.state() == DhcpState::Selecting);

  // Valid OFFER advances to Requesting, then malicious ACK is rejected.
  const auto good_offer = build_server_reply(
      2u, kXid, client_mac, server_mac, parse("192.168.42.129"),
      parse("255.255.255.0"), parse("192.168.42.1"), parse("192.168.42.1"),
      3600u);
  assert(!client.on_ethernet_frame(good_offer, 1300u).tx_ethernet_frame.empty());
  assert(client.state() == DhcpState::Requesting);

  const auto bad_ack_bcast = build_server_reply(
      5u, kXid, client_mac, server_mac, parse("192.168.42.255"),
      parse("255.255.255.0"), parse("192.168.42.1"), parse("192.168.42.1"),
      3600u);
  assert(!client.on_ethernet_frame(bad_ack_bcast, 1400u).lease_acquired);
  assert(client.state() == DhcpState::Requesting);
}

}  // namespace

int main() {
  test_routing_mode_invariants();
  test_full_dhcp_handshake_and_renewal();
  test_direct_ipv4_lease_validation();
  test_arp_helpers();
  std::printf("PASS dhcp-client-test\n");
  return 0;
}
