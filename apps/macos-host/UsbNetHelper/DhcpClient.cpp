#include "DhcpClient.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace deskmate::usbnet {

namespace {

inline constexpr std::uint16_t kEtherTypeIpv4 = 0x0800u;
inline constexpr std::uint16_t kEtherTypeArp = 0x0806u;
inline constexpr std::uint8_t kIpProtoUdp = 17u;
inline constexpr std::uint16_t kDhcpServerPort = 67u;
inline constexpr std::uint16_t kDhcpClientPort = 68u;
inline constexpr std::array<std::uint8_t, 6> kBroadcastMac = {
    0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu};
inline constexpr std::array<std::uint8_t, 4> kDhcpMagicCookie = {
    0x63u, 0x82u, 0x53u, 0x63u};

inline constexpr std::uint8_t kDhcpMsgDiscover = 1u;
inline constexpr std::uint8_t kDhcpMsgOffer = 2u;
inline constexpr std::uint8_t kDhcpMsgRequest = 3u;
inline constexpr std::uint8_t kDhcpMsgAck = 5u;
inline constexpr std::uint8_t kDhcpMsgNak = 6u;

inline constexpr std::uint8_t kOptPad = 0u;
inline constexpr std::uint8_t kOptSubnetMask = 1u;
inline constexpr std::uint8_t kOptRouter = 3u;
inline constexpr std::uint8_t kOptDns = 6u;
inline constexpr std::uint8_t kOptHostName = 12u;
inline constexpr std::uint8_t kOptRequestedIp = 50u;
inline constexpr std::uint8_t kOptLeaseTime = 51u;
inline constexpr std::uint8_t kOptMessageType = 53u;
inline constexpr std::uint8_t kOptServerId = 54u;
inline constexpr std::uint8_t kOptParamReqList = 55u;
inline constexpr std::uint8_t kOptT1 = 58u;
inline constexpr std::uint8_t kOptT2 = 59u;
inline constexpr std::uint8_t kOptClientId = 61u;
inline constexpr std::uint8_t kOptEnd = 255u;

inline constexpr std::size_t kEthHeaderLen = 14u;
inline constexpr std::size_t kIpv4MinHeaderLen = 20u;
inline constexpr std::size_t kUdpHeaderLen = 8u;
inline constexpr std::size_t kBootpFixedLen = 236u;
inline constexpr std::size_t kArpFrameLen = 42u;

inline std::uint16_t read_be16(const std::uint8_t *p) {
  return static_cast<std::uint16_t>((static_cast<std::uint16_t>(p[0]) << 8) |
                                    static_cast<std::uint16_t>(p[1]));
}

inline std::uint32_t read_be32(const std::uint8_t *p) {
  return (static_cast<std::uint32_t>(p[0]) << 24) |
         (static_cast<std::uint32_t>(p[1]) << 16) |
         (static_cast<std::uint32_t>(p[2]) << 8) |
         static_cast<std::uint32_t>(p[3]);
}

inline void write_be16(std::uint8_t *p, std::uint16_t v) {
  p[0] = static_cast<std::uint8_t>((v >> 8) & 0xFFu);
  p[1] = static_cast<std::uint8_t>(v & 0xFFu);
}

inline void write_be32(std::uint8_t *p, std::uint32_t v) {
  p[0] = static_cast<std::uint8_t>((v >> 24) & 0xFFu);
  p[1] = static_cast<std::uint8_t>((v >> 16) & 0xFFu);
  p[2] = static_cast<std::uint8_t>((v >> 8) & 0xFFu);
  p[3] = static_cast<std::uint8_t>(v & 0xFFu);
}

struct ParsedDhcpPacket {
  std::uint8_t op = 0;
  std::uint32_t xid = 0;
  std::uint32_t yiaddr_be = 0;
  std::uint32_t siaddr_be = 0;
  std::array<std::uint8_t, 6> chaddr{};
  std::array<std::uint8_t, 6> src_mac{};
  std::uint8_t msg_type = 0;
  std::uint32_t subnet_mask_be = 0;
  std::uint32_t router_be = 0;
  std::uint32_t server_id_be = 0;
  std::uint32_t lease_seconds = 0;
  std::uint32_t t1_seconds = 0;
  std::uint32_t t2_seconds = 0;
};

bool parse_dhcp_frame(std::span<const std::uint8_t> frame,
                      ParsedDhcpPacket &out) {
  if (frame.size() < kEthHeaderLen + kIpv4MinHeaderLen + kUdpHeaderLen +
                         kBootpFixedLen + 4u) {
    return false;
  }
  if (read_be16(frame.data() + 12) != kEtherTypeIpv4) {
    return false;
  }
  std::memcpy(out.src_mac.data(), frame.data() + 6, 6u);

  const std::uint8_t *ip = frame.data() + kEthHeaderLen;
  const std::uint8_t version = static_cast<std::uint8_t>(ip[0] >> 4);
  const std::size_t ihl = static_cast<std::size_t>(ip[0] & 0x0Fu) * 4u;
  if (version != 4u || ihl < kIpv4MinHeaderLen ||
      kEthHeaderLen + ihl + kUdpHeaderLen + kBootpFixedLen + 4u >
          frame.size()) {
    return false;
  }
  const std::uint16_t ip_total_len = read_be16(ip + 2);
  if (ip_total_len < ihl + kUdpHeaderLen + kBootpFixedLen + 4u ||
      kEthHeaderLen + ip_total_len > frame.size()) {
    return false;
  }
  if (ip[9] != kIpProtoUdp) {
    return false;
  }

  const std::uint8_t *udp = ip + ihl;
  const std::uint16_t src_port = read_be16(udp + 0);
  const std::uint16_t dst_port = read_be16(udp + 2);
  const std::uint16_t udp_len = read_be16(udp + 4);
  if (!((src_port == kDhcpServerPort && dst_port == kDhcpClientPort) ||
        (src_port == kDhcpClientPort && dst_port == kDhcpServerPort))) {
    return false;
  }
  if (udp_len < kUdpHeaderLen + kBootpFixedLen + 4u ||
      ihl + udp_len > ip_total_len) {
    return false;
  }

  const std::uint8_t *bootp = udp + kUdpHeaderLen;
  const std::size_t bootp_len = udp_len - kUdpHeaderLen;
  if (std::memcmp(bootp + kBootpFixedLen, kDhcpMagicCookie.data(), 4u) != 0) {
    return false;
  }

  out.op = bootp[0];
  out.xid = read_be32(bootp + 4);
  out.yiaddr_be = read_be32(bootp + 16);
  out.siaddr_be = read_be32(bootp + 20);
  std::memcpy(out.chaddr.data(), bootp + 28, 6u);

  std::size_t pos = kBootpFixedLen + 4u;
  while (pos < bootp_len) {
    const std::uint8_t code = bootp[pos++];
    if (code == kOptPad) {
      continue;
    }
    if (code == kOptEnd) {
      break;
    }
    if (pos >= bootp_len) {
      return false;
    }
    const std::uint8_t len = bootp[pos++];
    if (pos + len > bootp_len) {
      return false;
    }
    switch (code) {
      case kOptMessageType:
        if (len == 1u) {
          out.msg_type = bootp[pos];
        }
        break;
      case kOptSubnetMask:
        if (len == 4u) {
          out.subnet_mask_be = read_be32(bootp + pos);
        }
        break;
      case kOptRouter:
        if (len >= 4u) {
          out.router_be = read_be32(bootp + pos);
        }
        break;
      case kOptServerId:
        if (len == 4u) {
          out.server_id_be = read_be32(bootp + pos);
        }
        break;
      case kOptLeaseTime:
        if (len == 4u) {
          out.lease_seconds = read_be32(bootp + pos);
        }
        break;
      case kOptT1:
        if (len == 4u) {
          out.t1_seconds = read_be32(bootp + pos);
        }
        break;
      case kOptT2:
        if (len == 4u) {
          out.t2_seconds = read_be32(bootp + pos);
        }
        break;
      default:
        break;
    }
    pos += len;
  }
  return out.msg_type != 0u;
}

std::vector<std::uint8_t> build_arp_frame(
    std::uint16_t opcode, const std::array<std::uint8_t, 6> &src_mac,
    std::uint32_t src_ip_be, const std::array<std::uint8_t, 6> &dst_mac,
    const std::array<std::uint8_t, 6> &target_mac, std::uint32_t target_ip_be) {
  std::vector<std::uint8_t> frame(kArpFrameLen, 0u);
  std::memcpy(frame.data() + 0, dst_mac.data(), 6u);
  std::memcpy(frame.data() + 6, src_mac.data(), 6u);
  write_be16(frame.data() + 12, kEtherTypeArp);

  std::uint8_t *arp = frame.data() + kEthHeaderLen;
  write_be16(arp + 0, 1u);               // HTYPE Ethernet
  write_be16(arp + 2, kEtherTypeIpv4);   // PTYPE IPv4
  arp[4] = 6u;                           // HLEN
  arp[5] = 4u;                           // PLEN
  write_be16(arp + 6, opcode);
  std::memcpy(arp + 8, src_mac.data(), 6u);
  write_be32(arp + 14, src_ip_be);
  std::memcpy(arp + 18, target_mac.data(), 6u);
  write_be32(arp + 24, target_ip_be);
  return frame;
}

void append_opt_u8(std::vector<std::uint8_t> &buf, std::uint8_t code,
                   std::uint8_t val) {
  buf.push_back(code);
  buf.push_back(1u);
  buf.push_back(val);
}

void append_opt_be32(std::vector<std::uint8_t> &buf, std::uint8_t code,
                     std::uint32_t val_be) {
  buf.push_back(code);
  buf.push_back(4u);
  buf.push_back(static_cast<std::uint8_t>((val_be >> 24) & 0xFFu));
  buf.push_back(static_cast<std::uint8_t>((val_be >> 16) & 0xFFu));
  buf.push_back(static_cast<std::uint8_t>((val_be >> 8) & 0xFFu));
  buf.push_back(static_cast<std::uint8_t>(val_be & 0xFFu));
}

}  // namespace

const char *routing_mode_to_string(RoutingMode mode) {
  return mode == RoutingMode::ShareInternet ? "share_internet" : "direct_only";
}

bool parse_routing_mode(const std::string &str, RoutingMode &out) {
  if (str == "direct_only") {
    out = RoutingMode::DirectOnly;
    return true;
  }
  if (str == "share_internet") {
    out = RoutingMode::ShareInternet;
    return true;
  }
  return false;
}

bool should_install_default_route(RoutingMode mode) {
  return mode == RoutingMode::ShareInternet;
}

bool should_overwrite_dns(RoutingMode mode) {
  return mode == RoutingMode::ShareInternet;
}

std::string format_ipv4_be(std::uint32_t ip_be) {
  char buf[24] = {};
  std::snprintf(buf, sizeof(buf), "%u.%u.%u.%u", (ip_be >> 24) & 0xFFu,
                (ip_be >> 16) & 0xFFu, (ip_be >> 8) & 0xFFu, ip_be & 0xFFu);
  return std::string(buf);
}

bool parse_ipv4_be(const std::string &text, std::uint32_t &ip_be_out) {
  unsigned a = 0, b = 0, c = 0, d = 0;
  char extra = 0;
  if (std::sscanf(text.c_str(), "%u.%u.%u.%u%c", &a, &b, &c, &d, &extra) != 4) {
    return false;
  }
  if (a > 255u || b > 255u || c > 255u || d > 255u) {
    return false;
  }
  ip_be_out = (a << 24) | (b << 16) | (c << 8) | d;
  return true;
}

int ipv4_netmask_prefix_length(std::uint32_t netmask_be) {
  if (netmask_be == 0u) {
    return 0;
  }
  // A contiguous mask has all 1s in the MSB followed by all 0s in the LSB.
  // Inverting gives 0...01...1, so (inv & (inv + 1)) == 0.
  const std::uint32_t inv = ~netmask_be;
  if ((inv & (inv + 1u)) != 0u) {
    return -1;
  }
  int prefix = 0;
  std::uint32_t m = netmask_be;
  while ((m & 0x80000000u) != 0u) {
    ++prefix;
    m <<= 1;
  }
  return prefix;
}

namespace {

bool is_allowed_private_unicast_ipv4(std::uint32_t ip_be) {
  const std::uint32_t first = (ip_be >> 24) & 0xFFu;
  const std::uint32_t second = (ip_be >> 16) & 0xFFu;
  // RFC 1918: 10.0.0.0/8
  if (first == 10u) {
    return true;
  }
  // RFC 1918: 172.16.0.0/12
  if (first == 172u && second >= 16u && second <= 31u) {
    return true;
  }
  // RFC 1918: 192.168.0.0/16
  if (first == 192u && second == 168u) {
    return true;
  }
  // RFC 3927: 169.254.0.0/16 (link-local)
  if (first == 169u && second == 254u) {
    return true;
  }
  // RFC 6598: 100.64.0.0/10 (carrier-grade NAT / shared address space)
  if (first == 100u && second >= 64u && second <= 127u) {
    return true;
  }
  return false;
}

}  // namespace

bool validate_direct_ipv4_lease(std::uint32_t ip_be, std::uint32_t netmask_be,
                                const std::vector<Ipv4Subnet> &existing_subnets,
                                std::string &error_out) {
  error_out.clear();
  const int prefix = ipv4_netmask_prefix_length(netmask_be);
  if (prefix < 0) {
    error_out = "non-contiguous IPv4 netmask";
    return false;
  }
  if (prefix < 16 || prefix > 30) {
    error_out = "IPv4 netmask prefix /" + std::to_string(prefix) +
                " outside allowed /16../30 range";
    return false;
  }
  if (!is_allowed_private_unicast_ipv4(ip_be)) {
    error_out = "IPv4 address " + format_ipv4_be(ip_be) +
                " is not in an allowed private/link-local range";
    return false;
  }
  const std::uint32_t network = ip_be & netmask_be;
  const std::uint32_t broadcast = network | (~netmask_be);
  if (ip_be == network || ip_be == broadcast) {
    error_out = "IPv4 address " + format_ipv4_be(ip_be) +
                " must not be the subnet network or broadcast address";
    return false;
  }
  for (const auto &existing : existing_subnets) {
    if (ipv4_netmask_prefix_length(existing.netmask_be) < 0 ||
        existing.netmask_be == 0u) {
      continue;
    }
    const std::uint32_t common_mask = netmask_be & existing.netmask_be;
    if ((ip_be & common_mask) == (existing.ip_be & common_mask)) {
      error_out = "DHCP subnet " + format_ipv4_be(network) + "/" +
                  std::to_string(prefix) + " overlaps existing interface " +
                  format_ipv4_be(existing.ip_be);
      return false;
    }
  }
  return true;
}

std::string DhcpLease::ip_string() const {
  return ip_be == 0u ? std::string{} : format_ipv4_be(ip_be);
}

std::string DhcpLease::netmask_string() const {
  return netmask_be == 0u ? std::string{} : format_ipv4_be(netmask_be);
}

std::string DhcpLease::gateway_string() const {
  return router_be == 0u ? std::string{} : format_ipv4_be(router_be);
}

std::uint16_t ipv4_checksum(std::span<const std::uint8_t> header) {
  std::uint32_t sum = 0u;
  std::size_t i = 0u;
  while (i + 1u < header.size()) {
    sum += read_be16(header.data() + i);
    i += 2u;
  }
  if (i < header.size()) {
    sum += static_cast<std::uint32_t>(header[i]) << 8;
  }
  while ((sum >> 16) != 0u) {
    sum = (sum & 0xFFFFu) + (sum >> 16);
  }
  return static_cast<std::uint16_t>(~sum & 0xFFFFu);
}

std::vector<std::uint8_t> build_arp_request_frame(
    const std::array<std::uint8_t, 6> &src_mac, std::uint32_t src_ip_be,
    std::uint32_t target_ip_be) {
  const std::array<std::uint8_t, 6> zero_mac{};
  return build_arp_frame(1u, src_mac, src_ip_be, kBroadcastMac, zero_mac,
                         target_ip_be);
}

std::vector<std::uint8_t> build_gratuitous_arp_frame(
    const std::array<std::uint8_t, 6> &src_mac, std::uint32_t src_ip_be) {
  return build_arp_frame(1u, src_mac, src_ip_be, kBroadcastMac, kBroadcastMac,
                         src_ip_be);
}

std::vector<std::uint8_t> build_arp_reply_frame(
    const std::array<std::uint8_t, 6> &src_mac, std::uint32_t src_ip_be,
    const std::array<std::uint8_t, 6> &dst_mac, std::uint32_t dst_ip_be) {
  return build_arp_frame(2u, src_mac, src_ip_be, dst_mac, dst_mac, dst_ip_be);
}

bool is_dhcp_ethernet_frame(std::span<const std::uint8_t> frame) {
  ParsedDhcpPacket tmp;
  return parse_dhcp_frame(frame, tmp);
}

std::vector<std::uint8_t> handle_arp_request_for_ip(
    std::span<const std::uint8_t> frame,
    const std::array<std::uint8_t, 6> &our_mac, std::uint32_t our_ip_be) {
  if (our_ip_be == 0u || frame.size() < kArpFrameLen) {
    return {};
  }
  if (read_be16(frame.data() + 12) != kEtherTypeArp) {
    return {};
  }
  const std::uint8_t *arp = frame.data() + kEthHeaderLen;
  if (read_be16(arp + 0) != 1u || read_be16(arp + 2) != kEtherTypeIpv4 ||
      arp[4] != 6u || arp[5] != 4u || read_be16(arp + 6) != 1u) {
    return {};
  }
  const std::uint32_t tpa = read_be32(arp + 24);
  if (tpa != our_ip_be) {
    return {};
  }
  std::array<std::uint8_t, 6> sender_mac{};
  std::memcpy(sender_mac.data(), arp + 8, 6u);
  const std::uint32_t spa = read_be32(arp + 14);
  return build_arp_reply_frame(our_mac, our_ip_be, sender_mac, spa);
}

DhcpClient::DhcpClient(std::array<std::uint8_t, 6> client_mac,
                       std::uint32_t xid, std::string hostname)
    : client_mac_(client_mac), xid_(xid), hostname_(std::move(hostname)) {}

void DhcpClient::reset(std::uint64_t now_ms) {
  state_ = DhcpState::Init;
  lease_ = {};
  offered_ip_be_ = 0u;
  offered_server_id_be_ = 0u;
  offered_netmask_be_ = 0u;
  offered_router_be_ = 0u;
  offered_server_mac_ = {};
  backoff_ms_ = 1000u;
  next_action_ms_ = now_ms;
  started_ = false;
}

void DhcpClient::set_xid(std::uint32_t xid) { xid_ = xid; }

std::vector<std::uint8_t> DhcpClient::wrap_bootp_ethernet(
    std::span<const std::uint8_t> bootp_payload, std::uint32_t src_ip_be,
    std::uint32_t dst_ip_be,
    const std::array<std::uint8_t, 6> &dst_mac) const {
  const std::size_t udp_len = kUdpHeaderLen + bootp_payload.size();
  const std::size_t ip_len = kIpv4MinHeaderLen + udp_len;
  const std::size_t total_len = kEthHeaderLen + ip_len;

  std::vector<std::uint8_t> frame(total_len, 0u);
  std::memcpy(frame.data() + 0, dst_mac.data(), 6u);
  std::memcpy(frame.data() + 6, client_mac_.data(), 6u);
  write_be16(frame.data() + 12, kEtherTypeIpv4);

  std::uint8_t *ip = frame.data() + kEthHeaderLen;
  ip[0] = 0x45u;  // IPv4, IHL=5
  ip[1] = 0x00u;
  write_be16(ip + 2, static_cast<std::uint16_t>(ip_len));
  write_be16(ip + 4, static_cast<std::uint16_t>(xid_ & 0xFFFFu));
  write_be16(ip + 6, 0x0000u);
  ip[8] = 64u;
  ip[9] = kIpProtoUdp;
  write_be16(ip + 10, 0u);
  write_be32(ip + 12, src_ip_be);
  write_be32(ip + 16, dst_ip_be);
  const std::uint16_t csum = ipv4_checksum({ip, kIpv4MinHeaderLen});
  write_be16(ip + 10, csum);

  std::uint8_t *udp = ip + kIpv4MinHeaderLen;
  write_be16(udp + 0, kDhcpClientPort);
  write_be16(udp + 2, kDhcpServerPort);
  write_be16(udp + 4, static_cast<std::uint16_t>(udp_len));
  write_be16(udp + 6, 0u);  // UDP checksum optional for IPv4

  std::memcpy(udp + kUdpHeaderLen, bootp_payload.data(), bootp_payload.size());
  return frame;
}

std::vector<std::uint8_t> DhcpClient::build_discover_frame() const {
  std::vector<std::uint8_t> bootp(kBootpFixedLen, 0u);
  bootp[0] = 1u;  // BOOTREQUEST
  bootp[1] = 1u;  // HTYPE Ethernet
  bootp[2] = 6u;  // HLEN
  write_be32(bootp.data() + 4, xid_);
  write_be16(bootp.data() + 10, 0x8000u);  // broadcast flag
  std::memcpy(bootp.data() + 28, client_mac_.data(), 6u);

  bootp.insert(bootp.end(), kDhcpMagicCookie.begin(), kDhcpMagicCookie.end());
  append_opt_u8(bootp, kOptMessageType, kDhcpMsgDiscover);

  bootp.push_back(kOptClientId);
  bootp.push_back(7u);
  bootp.push_back(1u);
  bootp.insert(bootp.end(), client_mac_.begin(), client_mac_.end());

  if (!hostname_.empty()) {
    const std::size_t hlen = std::min<std::size_t>(hostname_.size(), 32u);
    bootp.push_back(kOptHostName);
    bootp.push_back(static_cast<std::uint8_t>(hlen));
    bootp.insert(bootp.end(), hostname_.begin(),
                 hostname_.begin() + static_cast<std::ptrdiff_t>(hlen));
  }

  // Request mask, router, DNS (kept unused in direct_only), lease, T1, T2.
  const std::array<std::uint8_t, 6> params = {
      kOptSubnetMask, kOptRouter, kOptDns, kOptLeaseTime, kOptT1, kOptT2};
  bootp.push_back(kOptParamReqList);
  bootp.push_back(static_cast<std::uint8_t>(params.size()));
  bootp.insert(bootp.end(), params.begin(), params.end());
  bootp.push_back(kOptEnd);

  // Pad to minimum BOOTP length (300 bytes) for strict DHCP servers.
  if (bootp.size() < 300u) {
    bootp.resize(300u, 0u);
  }
  return wrap_bootp_ethernet(bootp, 0u, 0xFFFFFFFFu, kBroadcastMac);
}

std::vector<std::uint8_t> DhcpClient::build_request_frame(
    std::uint32_t requested_ip_be, std::uint32_t server_id_be,
    bool include_server_id, std::uint32_t ciaddr_be, bool unicast_dst) const {
  std::vector<std::uint8_t> bootp(kBootpFixedLen, 0u);
  bootp[0] = 1u;  // BOOTREQUEST
  bootp[1] = 1u;  // HTYPE Ethernet
  bootp[2] = 6u;  // HLEN
  write_be32(bootp.data() + 4, xid_);
  write_be16(bootp.data() + 10, unicast_dst ? 0x0000u : 0x8000u);
  write_be32(bootp.data() + 12, ciaddr_be);
  std::memcpy(bootp.data() + 28, client_mac_.data(), 6u);

  bootp.insert(bootp.end(), kDhcpMagicCookie.begin(), kDhcpMagicCookie.end());
  append_opt_u8(bootp, kOptMessageType, kDhcpMsgRequest);

  bootp.push_back(kOptClientId);
  bootp.push_back(7u);
  bootp.push_back(1u);
  bootp.insert(bootp.end(), client_mac_.begin(), client_mac_.end());

  if (ciaddr_be == 0u && requested_ip_be != 0u) {
    append_opt_be32(bootp, kOptRequestedIp, requested_ip_be);
  }
  if (include_server_id && server_id_be != 0u) {
    append_opt_be32(bootp, kOptServerId, server_id_be);
  }

  if (!hostname_.empty()) {
    const std::size_t hlen = std::min<std::size_t>(hostname_.size(), 32u);
    bootp.push_back(kOptHostName);
    bootp.push_back(static_cast<std::uint8_t>(hlen));
    bootp.insert(bootp.end(), hostname_.begin(),
                 hostname_.begin() + static_cast<std::ptrdiff_t>(hlen));
  }

  const std::array<std::uint8_t, 6> params = {
      kOptSubnetMask, kOptRouter, kOptDns, kOptLeaseTime, kOptT1, kOptT2};
  bootp.push_back(kOptParamReqList);
  bootp.push_back(static_cast<std::uint8_t>(params.size()));
  bootp.insert(bootp.end(), params.begin(), params.end());
  bootp.push_back(kOptEnd);

  if (bootp.size() < 300u) {
    bootp.resize(300u, 0u);
  }

  const bool use_unicast =
      unicast_dst && server_id_be != 0u &&
      std::any_of(lease_.server_mac.begin(), lease_.server_mac.end(),
                  [](std::uint8_t b) { return b != 0u; });
  return wrap_bootp_ethernet(
      bootp, ciaddr_be, use_unicast ? server_id_be : 0xFFFFFFFFu,
      use_unicast ? lease_.server_mac : kBroadcastMac);
}

DhcpAction DhcpClient::tick(std::uint64_t now_ms) {
  DhcpAction action;

  if (state_ == DhcpState::Init) {
    if (!started_ || now_ms >= next_action_ms_) {
      started_ = true;
      state_ = DhcpState::Selecting;
      backoff_ms_ = 1000u;
      next_action_ms_ = now_ms + backoff_ms_;
      action.tx_ethernet_frame = build_discover_frame();
    }
    return action;
  }

  if (state_ == DhcpState::Selecting) {
    if (now_ms >= next_action_ms_) {
      backoff_ms_ = std::min<std::uint64_t>(backoff_ms_ * 2u, 8000u);
      next_action_ms_ = now_ms + backoff_ms_;
      action.tx_ethernet_frame = build_discover_frame();
    }
    return action;
  }

  if (state_ == DhcpState::Requesting) {
    if (now_ms >= next_action_ms_) {
      backoff_ms_ = std::min<std::uint64_t>(backoff_ms_ * 2u, 8000u);
      if (backoff_ms_ >= 8000u) {
        // Restart discovery if REQUEST repeatedly fails.
        state_ = DhcpState::Selecting;
        backoff_ms_ = 1000u;
        next_action_ms_ = now_ms + backoff_ms_;
        action.tx_ethernet_frame = build_discover_frame();
      } else {
        next_action_ms_ = now_ms + backoff_ms_;
        action.tx_ethernet_frame = build_request_frame(
            offered_ip_be_, offered_server_id_be_, true, 0u, false);
      }
    }
    return action;
  }

  if (!lease_.valid) {
    reset(now_ms);
    return tick(now_ms);
  }

  const std::uint64_t elapsed_ms =
      now_ms >= lease_.acquired_at_ms ? (now_ms - lease_.acquired_at_ms) : 0u;
  const std::uint64_t lease_ms =
      static_cast<std::uint64_t>(lease_.lease_seconds) * 1000u;
  const std::uint64_t t1_ms =
      static_cast<std::uint64_t>(lease_.t1_seconds) * 1000u;
  const std::uint64_t t2_ms =
      static_cast<std::uint64_t>(lease_.t2_seconds) * 1000u;

  if (elapsed_ms >= lease_ms) {
    action.lease_lost = true;
    reset(now_ms);
    state_ = DhcpState::Selecting;
    started_ = true;
    backoff_ms_ = 1000u;
    next_action_ms_ = now_ms + backoff_ms_;
    action.tx_ethernet_frame = build_discover_frame();
    return action;
  }

  if (state_ == DhcpState::Bound && elapsed_ms >= t1_ms) {
    state_ = DhcpState::Renewing;
    backoff_ms_ = 2000u;
    next_action_ms_ = now_ms + backoff_ms_;
    action.tx_ethernet_frame = build_request_frame(
        lease_.ip_be, lease_.server_id_be, false, lease_.ip_be, true);
    return action;
  }

  if (state_ == DhcpState::Renewing) {
    if (elapsed_ms >= t2_ms) {
      state_ = DhcpState::Rebinding;
      backoff_ms_ = 2000u;
      next_action_ms_ = now_ms + backoff_ms_;
      action.tx_ethernet_frame =
          build_request_frame(lease_.ip_be, 0u, false, lease_.ip_be, false);
    } else if (now_ms >= next_action_ms_) {
      backoff_ms_ = std::min<std::uint64_t>(backoff_ms_ * 2u, 15000u);
      next_action_ms_ = now_ms + backoff_ms_;
      action.tx_ethernet_frame = build_request_frame(
          lease_.ip_be, lease_.server_id_be, false, lease_.ip_be, true);
    }
    return action;
  }

  if (state_ == DhcpState::Rebinding && now_ms >= next_action_ms_) {
    backoff_ms_ = std::min<std::uint64_t>(backoff_ms_ * 2u, 15000u);
    next_action_ms_ = now_ms + backoff_ms_;
    action.tx_ethernet_frame =
        build_request_frame(lease_.ip_be, 0u, false, lease_.ip_be, false);
    return action;
  }

  return action;
}

DhcpAction DhcpClient::on_ethernet_frame(std::span<const std::uint8_t> frame,
                                         std::uint64_t now_ms) {
  DhcpAction action;
  ParsedDhcpPacket pkt;
  if (!parse_dhcp_frame(frame, pkt)) {
    return action;
  }
  if (pkt.op != 2u || pkt.xid != xid_ || pkt.chaddr != client_mac_) {
    return action;
  }

  if (pkt.msg_type == kDhcpMsgOffer && state_ == DhcpState::Selecting) {
    if (pkt.yiaddr_be == 0u) {
      return action;
    }
    const std::uint32_t candidate_mask =
        pkt.subnet_mask_be != 0u ? pkt.subnet_mask_be : 0xFFFFFF00u;
    std::string lease_err;
    if (!validate_direct_ipv4_lease(pkt.yiaddr_be, candidate_mask, {},
                                    lease_err)) {
      return action;
    }
    offered_ip_be_ = pkt.yiaddr_be;
    offered_server_id_be_ =
        pkt.server_id_be != 0u ? pkt.server_id_be : pkt.siaddr_be;
    offered_netmask_be_ = candidate_mask;
    offered_router_be_ = pkt.router_be;
    offered_server_mac_ = pkt.src_mac;
    state_ = DhcpState::Requesting;
    backoff_ms_ = 1000u;
    next_action_ms_ = now_ms + backoff_ms_;
    action.tx_ethernet_frame = build_request_frame(
        offered_ip_be_, offered_server_id_be_, true, 0u, false);
    return action;
  }

  if (pkt.msg_type == kDhcpMsgAck &&
      (state_ == DhcpState::Requesting || state_ == DhcpState::Renewing ||
       state_ == DhcpState::Rebinding)) {
    if (pkt.yiaddr_be == 0u) {
      return action;
    }
    const std::uint32_t candidate_mask =
        pkt.subnet_mask_be != 0u
            ? pkt.subnet_mask_be
            : (offered_netmask_be_ != 0u ? offered_netmask_be_ : 0xFFFFFF00u);
    std::string lease_err;
    if (!validate_direct_ipv4_lease(pkt.yiaddr_be, candidate_mask, {},
                                    lease_err)) {
      return action;
    }
    DhcpLease new_lease;
    new_lease.ip_be = pkt.yiaddr_be;
    new_lease.netmask_be = candidate_mask;
    new_lease.router_be =
        pkt.router_be != 0u ? pkt.router_be : offered_router_be_;
    new_lease.server_id_be = pkt.server_id_be != 0u
                                 ? pkt.server_id_be
                                 : (offered_server_id_be_ != 0u
                                        ? offered_server_id_be_
                                        : pkt.siaddr_be);
    new_lease.lease_seconds =
        pkt.lease_seconds > 0u ? pkt.lease_seconds : 3600u;
    new_lease.t1_seconds =
        (pkt.t1_seconds > 0u && pkt.t1_seconds < new_lease.lease_seconds)
            ? pkt.t1_seconds
            : std::max<std::uint32_t>(1u, new_lease.lease_seconds / 2u);
    new_lease.t2_seconds =
        (pkt.t2_seconds > new_lease.t1_seconds &&
         pkt.t2_seconds < new_lease.lease_seconds)
            ? pkt.t2_seconds
            : std::max<std::uint32_t>(
                  new_lease.t1_seconds + 1u,
                  static_cast<std::uint32_t>(
                      (static_cast<std::uint64_t>(new_lease.lease_seconds) *
                       7u) /
                      8u));
    new_lease.server_mac = pkt.src_mac;
    new_lease.acquired_at_ms = now_ms;
    new_lease.valid = true;

    lease_ = new_lease;
    state_ = DhcpState::Bound;
    backoff_ms_ = 1000u;
    action.lease_acquired = true;
    action.lease = lease_;
    // Send ARP targeting gateway if known so /proc/net/arp learns our MAC/IP
    // immediately; otherwise send a gratuitous ARP announcement.
    if (lease_.router_be != 0u) {
      action.arp_frame =
          build_arp_request_frame(client_mac_, lease_.ip_be, lease_.router_be);
    } else {
      action.arp_frame = build_gratuitous_arp_frame(client_mac_, lease_.ip_be);
    }
    return action;
  }

  if (pkt.msg_type == kDhcpMsgNak &&
      (state_ == DhcpState::Requesting || state_ == DhcpState::Renewing ||
       state_ == DhcpState::Rebinding)) {
    const bool had_lease = lease_.valid;
    reset(now_ms);
    action.lease_lost = had_lease;
    state_ = DhcpState::Selecting;
    started_ = true;
    backoff_ms_ = 1000u;
    next_action_ms_ = now_ms + backoff_ms_;
    action.tx_ethernet_frame = build_discover_frame();
    return action;
  }

  return action;
}

}  // namespace deskmate::usbnet
