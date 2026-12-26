//! Safe DHCPv4 client, ARP framing, IPv4 checksum, and direct-mode lease validation.

const ETHER_TYPE_IPV4: u16 = 0x0800;
const ETHER_TYPE_ARP: u16 = 0x0806;
const IP_PROTO_UDP: u8 = 17;
const DHCP_SERVER_PORT: u16 = 67;
const DHCP_CLIENT_PORT: u16 = 68;
const BROADCAST_MAC: [u8; 6] = [0xFF; 6];
const DHCP_MAGIC_COOKIE: [u8; 4] = [0x63, 0x82, 0x53, 0x63];

const DHCP_MSG_DISCOVER: u8 = 1;
const DHCP_MSG_OFFER: u8 = 2;
const DHCP_MSG_REQUEST: u8 = 3;
const DHCP_MSG_ACK: u8 = 5;
const DHCP_MSG_NAK: u8 = 6;

const OPT_PAD: u8 = 0;
const OPT_SUBNET_MASK: u8 = 1;
const OPT_ROUTER: u8 = 3;
const OPT_DNS: u8 = 6;
const OPT_HOST_NAME: u8 = 12;
const OPT_REQUESTED_IP: u8 = 50;
const OPT_LEASE_TIME: u8 = 51;
const OPT_MESSAGE_TYPE: u8 = 53;
const OPT_SERVER_ID: u8 = 54;
const OPT_PARAM_REQ_LIST: u8 = 55;
const OPT_T1: u8 = 58;
const OPT_T2: u8 = 59;
const OPT_CLIENT_ID: u8 = 61;
const OPT_END: u8 = 255;

const ETH_HEADER_LEN: usize = 14;
const IPV4_MIN_HEADER_LEN: usize = 20;
const UDP_HEADER_LEN: usize = 8;
const BOOTP_FIXED_LEN: usize = 236;
const ARP_FRAME_LEN: usize = 42;

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum RoutingMode {
    #[default]
    DirectOnly,
    ShareInternet,
}

impl RoutingMode {
    pub fn as_str(self) -> &'static str {
        match self {
            Self::DirectOnly => "direct_only",
            Self::ShareInternet => "share_internet",
        }
    }

    pub fn parse(s: &str) -> Option<Self> {
        match s {
            "direct_only" => Some(Self::DirectOnly),
            "share_internet" => Some(Self::ShareInternet),
            _ => None,
        }
    }

    #[allow(dead_code)]
    pub fn should_install_default_route(self) -> bool {
        self == Self::ShareInternet
    }

    #[allow(dead_code)]
    pub fn should_overwrite_dns(self) -> bool {
        self == Self::ShareInternet
    }
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum DhcpState {
    #[default]
    Init,
    Selecting,
    Requesting,
    Bound,
    Renewing,
    Rebinding,
}

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct DhcpLease {
    /// Host-order representation matching C++ `ip_be` (`(octet0 << 24) | ... | octet3`).
    pub ip_be: u32,
    pub netmask_be: u32,
    pub router_be: u32,
    pub server_id_be: u32,
    pub lease_seconds: u32,
    pub t1_seconds: u32,
    pub t2_seconds: u32,
    pub server_mac: [u8; 6],
    pub acquired_at_ms: u64,
    pub valid: bool,
}

impl DhcpLease {
    pub fn ip_string(&self) -> String {
        if self.ip_be == 0 {
            String::new()
        } else {
            format_ipv4_be(self.ip_be)
        }
    }

    pub fn netmask_string(&self) -> String {
        if self.netmask_be == 0 {
            String::new()
        } else {
            format_ipv4_be(self.netmask_be)
        }
    }

    pub fn gateway_string(&self) -> String {
        if self.router_be == 0 {
            String::new()
        } else {
            format_ipv4_be(self.router_be)
        }
    }
}

#[derive(Clone, Debug, Default)]
pub struct DhcpAction {
    pub tx_ethernet_frame: Vec<u8>,
    pub arp_frame: Vec<u8>,
    pub lease_acquired: bool,
    pub lease_lost: bool,
    pub lease: DhcpLease,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Ipv4Subnet {
    pub ip_be: u32,
    pub netmask_be: u32,
}

#[inline]
fn read_be16(data: &[u8], off: usize) -> Option<u16> {
    let bytes: [u8; 2] = data.get(off..off.checked_add(2)?)?.try_into().ok()?;
    Some(u16::from_be_bytes(bytes))
}

#[inline]
fn read_be32(data: &[u8], off: usize) -> Option<u32> {
    let bytes: [u8; 4] = data.get(off..off.checked_add(4)?)?.try_into().ok()?;
    Some(u32::from_be_bytes(bytes))
}

#[inline]
fn write_be16(data: &mut [u8], off: usize, v: u16) {
    data[off..off + 2].copy_from_slice(&v.to_be_bytes());
}

#[inline]
fn write_be32(data: &mut [u8], off: usize, v: u32) {
    data[off..off + 4].copy_from_slice(&v.to_be_bytes());
}

pub fn format_ipv4_be(ip_be: u32) -> String {
    format!(
        "{}.{}.{}.{}",
        (ip_be >> 24) & 0xFF,
        (ip_be >> 16) & 0xFF,
        (ip_be >> 8) & 0xFF,
        ip_be & 0xFF
    )
}

pub fn parse_ipv4_be(text: &str) -> Option<u32> {
    let mut parts = text.split('.');
    let a: u32 = parts.next()?.parse().ok()?;
    let b: u32 = parts.next()?.parse().ok()?;
    let c: u32 = parts.next()?.parse().ok()?;
    let d: u32 = parts.next()?.parse().ok()?;
    if parts.next().is_some() || a > 255 || b > 255 || c > 255 || d > 255 {
        return None;
    }
    Some((a << 24) | (b << 16) | (c << 8) | d)
}

/// Returns CIDR prefix length (0..=32) if `netmask_be` is contiguous, or `None`.
pub fn ipv4_netmask_prefix_length(netmask_be: u32) -> Option<u32> {
    if netmask_be == 0 {
        return Some(0);
    }
    let inv = !netmask_be;
    if (inv & inv.wrapping_add(1)) != 0 {
        return None;
    }
    Some(netmask_be.leading_ones())
}

fn is_allowed_private_unicast_ipv4(ip_be: u32) -> bool {
    let first = (ip_be >> 24) & 0xFF;
    let second = (ip_be >> 16) & 0xFF;
    // RFC 1918: 10.0.0.0/8
    first == 10
        // RFC 1918: 172.16.0.0/12
        || (first == 172 && (16..=31).contains(&second))
        // RFC 1918: 192.168.0.0/16
        || (first == 192 && second == 168)
        // RFC 3927: 169.254.0.0/16 (link-local)
        || (first == 169 && second == 254)
        // RFC 6598: 100.64.0.0/10 (carrier-grade NAT / shared address space)
        || (first == 100 && (64..=127).contains(&second))
}

/// Validates an untrusted USB RNDIS DHCP lease in `direct_only` mode:
/// - `netmask_be` must be a contiguous CIDR mask in `/16..=/30`.
/// - `ip_be` must be a private/link-local/CGNAT unicast IPv4.
/// - `ip_be` must not be the subnet network or broadcast address.
/// - Subnet must not overlap any entry in `existing_subnets`.
pub fn validate_direct_ipv4_lease(
    ip_be: u32,
    netmask_be: u32,
    existing_subnets: &[Ipv4Subnet],
) -> Result<(), String> {
    let Some(prefix) = ipv4_netmask_prefix_length(netmask_be) else {
        return Err("non-contiguous IPv4 netmask".to_string());
    };
    if !(16..=30).contains(&prefix) {
        return Err(format!(
            "IPv4 netmask prefix /{} outside allowed /16../30 range",
            prefix
        ));
    }
    if !is_allowed_private_unicast_ipv4(ip_be) {
        return Err(format!(
            "IPv4 address {} is not in an allowed private/link-local range",
            format_ipv4_be(ip_be)
        ));
    }
    let network = ip_be & netmask_be;
    let broadcast = network | (!netmask_be);
    if ip_be == network || ip_be == broadcast {
        return Err(format!(
            "IPv4 address {} must not be the subnet network or broadcast address",
            format_ipv4_be(ip_be)
        ));
    }
    for existing in existing_subnets {
        if ipv4_netmask_prefix_length(existing.netmask_be).is_none() || existing.netmask_be == 0 {
            continue;
        }
        let common_mask = netmask_be & existing.netmask_be;
        if (ip_be & common_mask) == (existing.ip_be & common_mask) {
            return Err(format!(
                "DHCP subnet {}/{} overlaps existing interface {}",
                format_ipv4_be(network),
                prefix,
                format_ipv4_be(existing.ip_be)
            ));
        }
    }
    Ok(())
}

/// Pure RFC 1071 IPv4 header checksum.
pub fn ipv4_checksum(header: &[u8]) -> u16 {
    let mut sum: u32 = 0;
    let mut i = 0usize;
    while i + 1 < header.len() {
        sum += u16::from_be_bytes([header[i], header[i + 1]]) as u32;
        i += 2;
    }
    if i < header.len() {
        sum += (header[i] as u32) << 8;
    }
    while (sum >> 16) != 0 {
        sum = (sum & 0xFFFF) + (sum >> 16);
    }
    !(sum as u16)
}

fn build_arp_frame(
    opcode: u16,
    src_mac: [u8; 6],
    src_ip_be: u32,
    dst_mac: [u8; 6],
    target_mac: [u8; 6],
    target_ip_be: u32,
) -> Vec<u8> {
    let mut frame = vec![0u8; ARP_FRAME_LEN];
    frame[0..6].copy_from_slice(&dst_mac);
    frame[6..12].copy_from_slice(&src_mac);
    write_be16(&mut frame, 12, ETHER_TYPE_ARP);

    let arp = &mut frame[ETH_HEADER_LEN..];
    write_be16(arp, 0, 1); // HTYPE Ethernet
    write_be16(arp, 2, ETHER_TYPE_IPV4); // PTYPE IPv4
    arp[4] = 6; // HLEN
    arp[5] = 4; // PLEN
    write_be16(arp, 6, opcode);
    arp[8..14].copy_from_slice(&src_mac);
    write_be32(arp, 14, src_ip_be);
    arp[18..24].copy_from_slice(&target_mac);
    write_be32(arp, 24, target_ip_be);
    frame
}

pub fn build_arp_request_frame(src_mac: [u8; 6], src_ip_be: u32, target_ip_be: u32) -> Vec<u8> {
    build_arp_frame(1, src_mac, src_ip_be, BROADCAST_MAC, [0; 6], target_ip_be)
}

pub fn build_gratuitous_arp_frame(src_mac: [u8; 6], src_ip_be: u32) -> Vec<u8> {
    build_arp_frame(1, src_mac, src_ip_be, BROADCAST_MAC, BROADCAST_MAC, src_ip_be)
}

pub fn build_arp_reply_frame(
    src_mac: [u8; 6],
    src_ip_be: u32,
    dst_mac: [u8; 6],
    dst_ip_be: u32,
) -> Vec<u8> {
    build_arp_frame(2, src_mac, src_ip_be, dst_mac, dst_mac, dst_ip_be)
}

#[derive(Default)]
struct ParsedDhcpPacket {
    op: u8,
    xid: u32,
    yiaddr_be: u32,
    siaddr_be: u32,
    chaddr: [u8; 6],
    src_mac: [u8; 6],
    msg_type: u8,
    subnet_mask_be: u32,
    router_be: u32,
    server_id_be: u32,
    lease_seconds: u32,
    t1_seconds: u32,
    t2_seconds: u32,
}

fn parse_dhcp_frame(frame: &[u8]) -> Option<ParsedDhcpPacket> {
    let min_frame = ETH_HEADER_LEN + IPV4_MIN_HEADER_LEN + UDP_HEADER_LEN + BOOTP_FIXED_LEN + 4;
    if frame.len() < min_frame {
        return None;
    }
    if read_be16(frame, 12)? != ETHER_TYPE_IPV4 {
        return None;
    }
    let mut out = ParsedDhcpPacket::default();
    out.src_mac.copy_from_slice(&frame[6..12]);

    let ip = &frame[ETH_HEADER_LEN..];
    let version = ip[0] >> 4;
    let ihl = ((ip[0] & 0x0F) as usize) * 4;
    if version != 4 || ihl < IPV4_MIN_HEADER_LEN {
        return None;
    }
    let header_end = ETH_HEADER_LEN
        .checked_add(ihl)?
        .checked_add(UDP_HEADER_LEN)?
        .checked_add(BOOTP_FIXED_LEN + 4)?;
    if header_end > frame.len() {
        return None;
    }
    let ip_total_len = read_be16(ip, 2)? as usize;
    if ip_total_len < ihl + UDP_HEADER_LEN + BOOTP_FIXED_LEN + 4
        || ETH_HEADER_LEN.checked_add(ip_total_len)? > frame.len()
    {
        return None;
    }
    if ip[9] != IP_PROTO_UDP {
        return None;
    }

    let udp = &ip[ihl..ip_total_len];
    let src_port = read_be16(udp, 0)?;
    let dst_port = read_be16(udp, 2)?;
    let udp_len = read_be16(udp, 4)? as usize;
    let is_dhcp_ports = (src_port == DHCP_SERVER_PORT && dst_port == DHCP_CLIENT_PORT)
        || (src_port == DHCP_CLIENT_PORT && dst_port == DHCP_SERVER_PORT);
    if !is_dhcp_ports || udp_len < UDP_HEADER_LEN + BOOTP_FIXED_LEN + 4 || ihl + udp_len > ip_total_len
    {
        return None;
    }

    let bootp = &udp[UDP_HEADER_LEN..udp_len];
    if bootp.get(BOOTP_FIXED_LEN..BOOTP_FIXED_LEN + 4)? != DHCP_MAGIC_COOKIE {
        return None;
    }

    out.op = bootp[0];
    out.xid = read_be32(bootp, 4)?;
    out.yiaddr_be = read_be32(bootp, 16)?;
    out.siaddr_be = read_be32(bootp, 20)?;
    out.chaddr.copy_from_slice(&bootp[28..34]);

    let mut pos = BOOTP_FIXED_LEN + 4;
    while pos < bootp.len() {
        let code = bootp[pos];
        pos += 1;
        if code == OPT_PAD {
            continue;
        }
        if code == OPT_END {
            break;
        }
        let len = *bootp.get(pos)? as usize;
        pos += 1;
        let val = bootp.get(pos..pos.checked_add(len)?)?;
        match code {
            OPT_MESSAGE_TYPE if len == 1 => out.msg_type = val[0],
            OPT_SUBNET_MASK if len == 4 => out.subnet_mask_be = u32::from_be_bytes(val.try_into().ok()?),
            OPT_ROUTER if len >= 4 => out.router_be = u32::from_be_bytes(val[..4].try_into().ok()?),
            OPT_SERVER_ID if len == 4 => out.server_id_be = u32::from_be_bytes(val.try_into().ok()?),
            OPT_LEASE_TIME if len == 4 => out.lease_seconds = u32::from_be_bytes(val.try_into().ok()?),
            OPT_T1 if len == 4 => out.t1_seconds = u32::from_be_bytes(val.try_into().ok()?),
            OPT_T2 if len == 4 => out.t2_seconds = u32::from_be_bytes(val.try_into().ok()?),
            _ => {}
        }
        pos += len;
    }

    if out.msg_type != 0 {
        Some(out)
    } else {
        None
    }
}

pub fn is_dhcp_ethernet_frame(frame: &[u8]) -> bool {
    parse_dhcp_frame(frame).is_some()
}

pub fn handle_arp_request_for_ip(frame: &[u8], our_mac: [u8; 6], our_ip_be: u32) -> Option<Vec<u8>> {
    if our_ip_be == 0 || frame.len() < ARP_FRAME_LEN {
        return None;
    }
    if read_be16(frame, 12)? != ETHER_TYPE_ARP {
        return None;
    }
    let arp = &frame[ETH_HEADER_LEN..];
    if read_be16(arp, 0)? != 1
        || read_be16(arp, 2)? != ETHER_TYPE_IPV4
        || arp[4] != 6
        || arp[5] != 4
        || read_be16(arp, 6)? != 1
    {
        return None;
    }
    let tpa = read_be32(arp, 24)?;
    if tpa != our_ip_be {
        return None;
    }
    let mut sender_mac = [0u8; 6];
    sender_mac.copy_from_slice(&arp[8..14]);
    let spa = read_be32(arp, 14)?;
    Some(build_arp_reply_frame(our_mac, our_ip_be, sender_mac, spa))
}

fn append_opt_u8(buf: &mut Vec<u8>, code: u8, val: u8) {
    buf.extend_from_slice(&[code, 1, val]);
}

fn append_opt_be32(buf: &mut Vec<u8>, code: u8, val_be: u32) {
    buf.push(code);
    buf.push(4);
    buf.extend_from_slice(&val_be.to_be_bytes());
}

pub struct DhcpClient {
    client_mac: [u8; 6],
    xid: u32,
    hostname: String,
    state: DhcpState,
    lease: DhcpLease,
    offered_ip_be: u32,
    offered_server_id_be: u32,
    offered_netmask_be: u32,
    offered_router_be: u32,
    offered_server_mac: [u8; 6],
    next_action_ms: u64,
    backoff_ms: u64,
    started: bool,
}

impl DhcpClient {
    pub fn new(client_mac: [u8; 6], xid: u32) -> Self {
        Self::with_hostname(client_mac, xid, "DeskMate-Mac".to_string())
    }

    pub fn with_hostname(client_mac: [u8; 6], xid: u32, hostname: String) -> Self {
        Self {
            client_mac,
            xid,
            hostname,
            state: DhcpState::Init,
            lease: DhcpLease::default(),
            offered_ip_be: 0,
            offered_server_id_be: 0,
            offered_netmask_be: 0,
            offered_router_be: 0,
            offered_server_mac: [0; 6],
            next_action_ms: 0,
            backoff_ms: 1000,
            started: false,
        }
    }

    pub fn reset(&mut self, now_ms: u64) {
        self.state = DhcpState::Init;
        self.lease = DhcpLease::default();
        self.offered_ip_be = 0;
        self.offered_server_id_be = 0;
        self.offered_netmask_be = 0;
        self.offered_router_be = 0;
        self.offered_server_mac = [0; 6];
        self.backoff_ms = 1000;
        self.next_action_ms = now_ms;
        self.started = false;
    }

    #[allow(dead_code)]
    pub fn state(&self) -> DhcpState {
        self.state
    }

    pub fn lease(&self) -> &DhcpLease {
        &self.lease
    }

    fn wrap_bootp_ethernet(
        &self,
        bootp_payload: &[u8],
        src_ip_be: u32,
        dst_ip_be: u32,
        dst_mac: [u8; 6],
    ) -> Vec<u8> {
        let udp_len = UDP_HEADER_LEN + bootp_payload.len();
        let ip_len = IPV4_MIN_HEADER_LEN + udp_len;
        let total_len = ETH_HEADER_LEN + ip_len;

        let mut frame = vec![0u8; total_len];
        frame[0..6].copy_from_slice(&dst_mac);
        frame[6..12].copy_from_slice(&self.client_mac);
        write_be16(&mut frame, 12, ETHER_TYPE_IPV4);

        let ip = &mut frame[ETH_HEADER_LEN..ETH_HEADER_LEN + ip_len];
        ip[0] = 0x45; // IPv4, IHL=5
        ip[1] = 0x00;
        write_be16(ip, 2, ip_len as u16);
        write_be16(ip, 4, (self.xid & 0xFFFF) as u16);
        write_be16(ip, 6, 0);
        ip[8] = 64;
        ip[9] = IP_PROTO_UDP;
        write_be16(ip, 10, 0);
        write_be32(ip, 12, src_ip_be);
        write_be32(ip, 16, dst_ip_be);
        let csum = ipv4_checksum(&ip[..IPV4_MIN_HEADER_LEN]);
        write_be16(ip, 10, csum);

        let udp = &mut ip[IPV4_MIN_HEADER_LEN..];
        write_be16(udp, 0, DHCP_CLIENT_PORT);
        write_be16(udp, 2, DHCP_SERVER_PORT);
        write_be16(udp, 4, udp_len as u16);
        write_be16(udp, 6, 0); // UDP checksum optional for IPv4
        udp[UDP_HEADER_LEN..].copy_from_slice(bootp_payload);
        frame
    }

    pub fn build_discover_frame(&self) -> Vec<u8> {
        let mut bootp = vec![0u8; BOOTP_FIXED_LEN];
        bootp[0] = 1; // BOOTREQUEST
        bootp[1] = 1; // HTYPE Ethernet
        bootp[2] = 6; // HLEN
        write_be32(&mut bootp, 4, self.xid);
        write_be16(&mut bootp, 10, 0x8000); // broadcast flag
        bootp[28..34].copy_from_slice(&self.client_mac);

        bootp.extend_from_slice(&DHCP_MAGIC_COOKIE);
        append_opt_u8(&mut bootp, OPT_MESSAGE_TYPE, DHCP_MSG_DISCOVER);

        bootp.push(OPT_CLIENT_ID);
        bootp.push(7);
        bootp.push(1);
        bootp.extend_from_slice(&self.client_mac);

        if !self.hostname.is_empty() {
            let hbytes = self.hostname.as_bytes();
            let hlen = hbytes.len().min(32);
            bootp.push(OPT_HOST_NAME);
            bootp.push(hlen as u8);
            bootp.extend_from_slice(&hbytes[..hlen]);
        }

        let params = [
            OPT_SUBNET_MASK,
            OPT_ROUTER,
            OPT_DNS,
            OPT_LEASE_TIME,
            OPT_T1,
            OPT_T2,
        ];
        bootp.push(OPT_PARAM_REQ_LIST);
        bootp.push(params.len() as u8);
        bootp.extend_from_slice(&params);
        bootp.push(OPT_END);

        if bootp.len() < 300 {
            bootp.resize(300, 0);
        }
        self.wrap_bootp_ethernet(&bootp, 0, 0xFFFF_FFFF, BROADCAST_MAC)
    }

    pub fn build_request_frame(
        &self,
        requested_ip_be: u32,
        server_id_be: u32,
        include_server_id: bool,
        ciaddr_be: u32,
        unicast_dst: bool,
    ) -> Vec<u8> {
        let mut bootp = vec![0u8; BOOTP_FIXED_LEN];
        bootp[0] = 1; // BOOTREQUEST
        bootp[1] = 1; // HTYPE Ethernet
        bootp[2] = 6; // HLEN
        write_be32(&mut bootp, 4, self.xid);
        write_be16(&mut bootp, 10, if unicast_dst { 0x0000 } else { 0x8000 });
        write_be32(&mut bootp, 12, ciaddr_be);
        bootp[28..34].copy_from_slice(&self.client_mac);

        bootp.extend_from_slice(&DHCP_MAGIC_COOKIE);
        append_opt_u8(&mut bootp, OPT_MESSAGE_TYPE, DHCP_MSG_REQUEST);

        bootp.push(OPT_CLIENT_ID);
        bootp.push(7);
        bootp.push(1);
        bootp.extend_from_slice(&self.client_mac);

        if ciaddr_be == 0 && requested_ip_be != 0 {
            append_opt_be32(&mut bootp, OPT_REQUESTED_IP, requested_ip_be);
        }
        if include_server_id && server_id_be != 0 {
            append_opt_be32(&mut bootp, OPT_SERVER_ID, server_id_be);
        }

        if !self.hostname.is_empty() {
            let hbytes = self.hostname.as_bytes();
            let hlen = hbytes.len().min(32);
            bootp.push(OPT_HOST_NAME);
            bootp.push(hlen as u8);
            bootp.extend_from_slice(&hbytes[..hlen]);
        }

        let params = [
            OPT_SUBNET_MASK,
            OPT_ROUTER,
            OPT_DNS,
            OPT_LEASE_TIME,
            OPT_T1,
            OPT_T2,
        ];
        bootp.push(OPT_PARAM_REQ_LIST);
        bootp.push(params.len() as u8);
        bootp.extend_from_slice(&params);
        bootp.push(OPT_END);

        if bootp.len() < 300 {
            bootp.resize(300, 0);
        }

        let use_unicast = unicast_dst
            && server_id_be != 0
            && self.lease.server_mac.iter().any(|&b| b != 0);
        self.wrap_bootp_ethernet(
            &bootp,
            ciaddr_be,
            if use_unicast {
                server_id_be
            } else {
                0xFFFF_FFFF
            },
            if use_unicast {
                self.lease.server_mac
            } else {
                BROADCAST_MAC
            },
        )
    }

    pub fn tick(&mut self, now_ms: u64) -> DhcpAction {
        let mut action = DhcpAction::default();

        if self.state == DhcpState::Init {
            if !self.started || now_ms >= self.next_action_ms {
                self.started = true;
                self.state = DhcpState::Selecting;
                self.backoff_ms = 1000;
                self.next_action_ms = now_ms.saturating_add(self.backoff_ms);
                action.tx_ethernet_frame = self.build_discover_frame();
            }
            return action;
        }

        if self.state == DhcpState::Selecting {
            if now_ms >= self.next_action_ms {
                self.backoff_ms = (self.backoff_ms.saturating_mul(2)).min(8000);
                self.next_action_ms = now_ms.saturating_add(self.backoff_ms);
                action.tx_ethernet_frame = self.build_discover_frame();
            }
            return action;
        }

        if self.state == DhcpState::Requesting {
            if now_ms >= self.next_action_ms {
                self.backoff_ms = (self.backoff_ms.saturating_mul(2)).min(8000);
                if self.backoff_ms >= 8000 {
                    self.state = DhcpState::Selecting;
                    self.backoff_ms = 1000;
                    self.next_action_ms = now_ms.saturating_add(self.backoff_ms);
                    action.tx_ethernet_frame = self.build_discover_frame();
                } else {
                    self.next_action_ms = now_ms.saturating_add(self.backoff_ms);
                    action.tx_ethernet_frame = self.build_request_frame(
                        self.offered_ip_be,
                        self.offered_server_id_be,
                        true,
                        0,
                        false,
                    );
                }
            }
            return action;
        }

        if !self.lease.valid {
            self.reset(now_ms);
            return self.tick(now_ms);
        }

        let elapsed_ms = now_ms.saturating_sub(self.lease.acquired_at_ms);
        let lease_ms = (self.lease.lease_seconds as u64).saturating_mul(1000);
        let t1_ms = (self.lease.t1_seconds as u64).saturating_mul(1000);
        let t2_ms = (self.lease.t2_seconds as u64).saturating_mul(1000);

        if elapsed_ms >= lease_ms {
            action.lease_lost = true;
            self.reset(now_ms);
            self.state = DhcpState::Selecting;
            self.started = true;
            self.backoff_ms = 1000;
            self.next_action_ms = now_ms.saturating_add(self.backoff_ms);
            action.tx_ethernet_frame = self.build_discover_frame();
            return action;
        }

        if self.state == DhcpState::Bound && elapsed_ms >= t1_ms {
            self.state = DhcpState::Renewing;
            self.backoff_ms = 2000;
            self.next_action_ms = now_ms.saturating_add(self.backoff_ms);
            action.tx_ethernet_frame = self.build_request_frame(
                self.lease.ip_be,
                self.lease.server_id_be,
                false,
                self.lease.ip_be,
                true,
            );
            return action;
        }

        if self.state == DhcpState::Renewing {
            if elapsed_ms >= t2_ms {
                self.state = DhcpState::Rebinding;
                self.backoff_ms = 2000;
                self.next_action_ms = now_ms.saturating_add(self.backoff_ms);
                action.tx_ethernet_frame =
                    self.build_request_frame(self.lease.ip_be, 0, false, self.lease.ip_be, false);
            } else if now_ms >= self.next_action_ms {
                self.backoff_ms = (self.backoff_ms.saturating_mul(2)).min(15_000);
                self.next_action_ms = now_ms.saturating_add(self.backoff_ms);
                action.tx_ethernet_frame = self.build_request_frame(
                    self.lease.ip_be,
                    self.lease.server_id_be,
                    false,
                    self.lease.ip_be,
                    true,
                );
            }
            return action;
        }

        if self.state == DhcpState::Rebinding && now_ms >= self.next_action_ms {
            self.backoff_ms = (self.backoff_ms.saturating_mul(2)).min(15_000);
            self.next_action_ms = now_ms.saturating_add(self.backoff_ms);
            action.tx_ethernet_frame =
                self.build_request_frame(self.lease.ip_be, 0, false, self.lease.ip_be, false);
        }

        action
    }

    pub fn on_ethernet_frame(&mut self, frame: &[u8], now_ms: u64) -> DhcpAction {
        let mut action = DhcpAction::default();
        let Some(pkt) = parse_dhcp_frame(frame) else {
            return action;
        };
        if pkt.op != 2 || pkt.xid != self.xid || pkt.chaddr != self.client_mac {
            return action;
        }

        if pkt.msg_type == DHCP_MSG_OFFER && self.state == DhcpState::Selecting {
            if pkt.yiaddr_be == 0 {
                return action;
            }
            let candidate_mask = if pkt.subnet_mask_be != 0 {
                pkt.subnet_mask_be
            } else {
                0xFFFF_FF00
            };
            if validate_direct_ipv4_lease(pkt.yiaddr_be, candidate_mask, &[]).is_err() {
                return action;
            }
            self.offered_ip_be = pkt.yiaddr_be;
            self.offered_server_id_be = if pkt.server_id_be != 0 {
                pkt.server_id_be
            } else {
                pkt.siaddr_be
            };
            self.offered_netmask_be = candidate_mask;
            self.offered_router_be = pkt.router_be;
            self.offered_server_mac = pkt.src_mac;
            self.state = DhcpState::Requesting;
            self.backoff_ms = 1000;
            self.next_action_ms = now_ms.saturating_add(self.backoff_ms);
            action.tx_ethernet_frame = self.build_request_frame(
                self.offered_ip_be,
                self.offered_server_id_be,
                true,
                0,
                false,
            );
            return action;
        }

        if pkt.msg_type == DHCP_MSG_ACK
            && matches!(
                self.state,
                DhcpState::Requesting | DhcpState::Renewing | DhcpState::Rebinding
            )
        {
            if pkt.yiaddr_be == 0 {
                return action;
            }
            let candidate_mask = if pkt.subnet_mask_be != 0 {
                pkt.subnet_mask_be
            } else if self.offered_netmask_be != 0 {
                self.offered_netmask_be
            } else {
                0xFFFF_FF00
            };
            if validate_direct_ipv4_lease(pkt.yiaddr_be, candidate_mask, &[]).is_err() {
                return action;
            }
            let lease_seconds = if pkt.lease_seconds > 0 {
                pkt.lease_seconds
            } else {
                3600
            };
            let t1_seconds = if pkt.t1_seconds > 0 && pkt.t1_seconds < lease_seconds {
                pkt.t1_seconds
            } else {
                (lease_seconds / 2).max(1)
            };
            let t2_seconds = if pkt.t2_seconds > t1_seconds && pkt.t2_seconds < lease_seconds {
                pkt.t2_seconds
            } else {
                (((lease_seconds as u64) * 7) / 8)
                    .max((t1_seconds as u64) + 1) as u32
            };
            let server_id_be = if pkt.server_id_be != 0 {
                pkt.server_id_be
            } else if self.offered_server_id_be != 0 {
                self.offered_server_id_be
            } else {
                pkt.siaddr_be
            };
            let new_lease = DhcpLease {
                ip_be: pkt.yiaddr_be,
                netmask_be: candidate_mask,
                router_be: if pkt.router_be != 0 {
                    pkt.router_be
                } else {
                    self.offered_router_be
                },
                server_id_be,
                lease_seconds,
                t1_seconds,
                t2_seconds,
                server_mac: pkt.src_mac,
                acquired_at_ms: now_ms,
                valid: true,
            };

            self.lease = new_lease.clone();
            self.state = DhcpState::Bound;
            self.backoff_ms = 1000;
            action.lease_acquired = true;
            action.lease = new_lease;
            action.arp_frame = if self.lease.router_be != 0 {
                build_arp_request_frame(self.client_mac, self.lease.ip_be, self.lease.router_be)
            } else {
                build_gratuitous_arp_frame(self.client_mac, self.lease.ip_be)
            };
            return action;
        }

        if pkt.msg_type == DHCP_MSG_NAK
            && matches!(
                self.state,
                DhcpState::Requesting | DhcpState::Renewing | DhcpState::Rebinding
            )
        {
            let had_lease = self.lease.valid;
            self.reset(now_ms);
            action.lease_lost = had_lease;
            self.state = DhcpState::Selecting;
            self.started = true;
            self.backoff_ms = 1000;
            self.next_action_ms = now_ms.saturating_add(self.backoff_ms);
            action.tx_ethernet_frame = self.build_discover_frame();
        }

        action
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[allow(clippy::too_many_arguments)]
    fn build_server_reply(
        msg_type: u8,
        xid: u32,
        client_mac: [u8; 6],
        server_mac: [u8; 6],
        yiaddr_be: u32,
        mask_be: u32,
        router_be: u32,
        server_id_be: u32,
        lease_sec: u32,
        t1_sec: u32,
        t2_sec: u32,
    ) -> Vec<u8> {
        let mut bootp = vec![0u8; 236];
        bootp[0] = 2; // BOOTREPLY
        bootp[1] = 1;
        bootp[2] = 6;
        write_be32(&mut bootp, 4, xid);
        write_be32(&mut bootp, 16, yiaddr_be);
        write_be32(&mut bootp, 20, server_id_be);
        bootp[28..34].copy_from_slice(&client_mac);
        bootp.extend_from_slice(&DHCP_MAGIC_COOKIE);

        append_opt_u8(&mut bootp, 53, msg_type);
        append_opt_be32(&mut bootp, 54, server_id_be);
        if mask_be != 0 {
            append_opt_be32(&mut bootp, 1, mask_be);
        }
        if router_be != 0 {
            append_opt_be32(&mut bootp, 3, router_be);
        }
        if lease_sec != 0 {
            append_opt_be32(&mut bootp, 51, lease_sec);
        }
        if t1_sec != 0 {
            append_opt_be32(&mut bootp, 58, t1_sec);
        }
        if t2_sec != 0 {
            append_opt_be32(&mut bootp, 59, t2_sec);
        }
        bootp.push(255);

        let udp_len = 8 + bootp.len();
        let ip_len = 20 + udp_len;
        let mut frame = vec![0u8; 14 + ip_len];
        frame[0..6].copy_from_slice(&client_mac);
        frame[6..12].copy_from_slice(&server_mac);
        write_be16(&mut frame, 12, 0x0800);

        let ip = &mut frame[14..14 + ip_len];
        ip[0] = 0x45;
        write_be16(ip, 2, ip_len as u16);
        ip[8] = 64;
        ip[9] = 17;
        write_be32(ip, 12, server_id_be);
        write_be32(ip, 16, 0xFFFF_FFFF);
        let csum = ipv4_checksum(&ip[..20]);
        write_be16(ip, 10, csum);

        let udp = &mut ip[20..];
        write_be16(udp, 0, 67);
        write_be16(udp, 2, 68);
        write_be16(udp, 4, udp_len as u16);
        udp[8..].copy_from_slice(&bootp);
        frame
    }

    fn parse(s: &str) -> u32 {
        parse_ipv4_be(s).unwrap()
    }

    #[test]
    fn routing_mode_invariants() {
        let m = RoutingMode::parse("direct_only").unwrap();
        assert_eq!(m, RoutingMode::DirectOnly);
        assert_eq!(m.as_str(), "direct_only");
        assert!(!m.should_install_default_route());
        assert!(!m.should_overwrite_dns());

        let m = RoutingMode::parse("share_internet").unwrap();
        assert_eq!(m, RoutingMode::ShareInternet);
        assert_eq!(m.as_str(), "share_internet");
        assert!(m.should_install_default_route());
        assert!(m.should_overwrite_dns());

        assert!(RoutingMode::parse("invalid").is_none());
    }

    #[test]
    fn full_dhcp_handshake_and_renewal() {
        let client_mac = [0x02, 0x44, 0x4D, 0x10, 0x20, 0x30];
        let server_mac = [0xAA, 0xBB, 0xCC, 0x01, 0x02, 0x03];
        const XID: u32 = 0xDEAD_BEEF;

        let ip_be = parse("192.168.42.129");
        let mask_be = parse("255.255.255.0");
        let gw_be = parse("192.168.42.1");

        let mut client = DhcpClient::new(client_mac, XID);
        client.reset(1000);

        // 1. DISCOVER
        let a1 = client.tick(1000);
        assert_eq!(client.state(), DhcpState::Selecting);
        assert!(!a1.tx_ethernet_frame.is_empty());
        assert!(is_dhcp_ethernet_frame(&a1.tx_ethernet_frame));
        assert_eq!(read_be16(&a1.tx_ethernet_frame, 12), Some(0x0800));
        assert_eq!(ipv4_checksum(&a1.tx_ethernet_frame[14..34]), 0);

        // 2. OFFER (wrong XID ignored)
        let wrong_offer = build_server_reply(
            2,
            0x1122_3344,
            client_mac,
            server_mac,
            ip_be,
            mask_be,
            gw_be,
            gw_be,
            100,
            0,
            0,
        );
        let ignored = client.on_ethernet_frame(&wrong_offer, 1200);
        assert!(ignored.tx_ethernet_frame.is_empty());
        assert_eq!(client.state(), DhcpState::Selecting);

        // 3. Valid OFFER -> REQUEST
        let offer = build_server_reply(
            2,
            XID,
            client_mac,
            server_mac,
            ip_be,
            mask_be,
            gw_be,
            gw_be,
            100,
            0,
            0,
        );
        let a2 = client.on_ethernet_frame(&offer, 1500);
        assert_eq!(client.state(), DhcpState::Requesting);
        assert!(!a2.tx_ethernet_frame.is_empty());
        assert!(is_dhcp_ethernet_frame(&a2.tx_ethernet_frame));

        // 4. ACK -> Bound + ARP targeting gateway
        let ack = build_server_reply(
            5,
            XID,
            client_mac,
            server_mac,
            ip_be,
            mask_be,
            gw_be,
            gw_be,
            100,
            50,
            87,
        );
        let a3 = client.on_ethernet_frame(&ack, 2000);
        assert_eq!(client.state(), DhcpState::Bound);
        assert!(a3.lease_acquired);
        assert!(a3.lease.valid);
        assert_eq!(a3.lease.ip_string(), "192.168.42.129");
        assert_eq!(a3.lease.netmask_string(), "255.255.255.0");
        assert_eq!(a3.lease.gateway_string(), "192.168.42.1");
        assert_eq!(a3.lease.lease_seconds, 100);
        assert_eq!(a3.lease.t1_seconds, 50);
        assert_eq!(a3.lease.t2_seconds, 87);
        assert_eq!(a3.arp_frame.len(), 42);
        assert_eq!(read_be16(&a3.arp_frame, 12), Some(0x0806));
        assert_eq!(read_be32(&a3.arp_frame, 28), Some(ip_be));
        assert_eq!(read_be32(&a3.arp_frame, 38), Some(gw_be));

        // 5. T1 renewal (elapsed = 50s -> 52000ms)
        let a4 = client.tick(52_000);
        assert_eq!(client.state(), DhcpState::Renewing);
        assert!(!a4.tx_ethernet_frame.is_empty());
        assert_eq!(read_be32(&a4.tx_ethernet_frame, 30), Some(gw_be));

        // 6. T2 rebinding (elapsed = 87s -> 89000ms)
        let a5 = client.tick(89_000);
        assert_eq!(client.state(), DhcpState::Rebinding);
        assert!(!a5.tx_ethernet_frame.is_empty());
        assert_eq!(read_be32(&a5.tx_ethernet_frame, 30), Some(0xFFFF_FFFF));

        // 7. Lease expiry -> lease_lost + restart Selecting
        let a6 = client.tick(102_000);
        assert!(a6.lease_lost);
        assert_eq!(client.state(), DhcpState::Selecting);
        assert!(!a6.tx_ethernet_frame.is_empty());
    }

    #[test]
    fn arp_helpers() {
        let our_mac = [0x02, 0x44, 0x4D, 0x00, 0x00, 0x01];
        let peer_mac = [0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF];
        let our_ip = parse("192.168.42.50");
        let peer_ip = parse("192.168.42.1");

        let req = build_arp_request_frame(peer_mac, peer_ip, our_ip);
        let reply = handle_arp_request_for_ip(&req, our_mac, our_ip).unwrap();
        assert_eq!(reply.len(), 42);
        assert_eq!(read_be16(&reply, 12), Some(0x0806));
        assert_eq!(read_be16(&reply, 20), Some(2)); // ARP reply
        assert_eq!(read_be32(&reply, 28), Some(our_ip));
        assert_eq!(read_be32(&reply, 38), Some(peer_ip));

        // Request for different IP yields no reply.
        assert!(handle_arp_request_for_ip(&req, our_mac, peer_ip).is_none());

        let garp = build_gratuitous_arp_frame(our_mac, our_ip);
        assert_eq!(garp.len(), 42);
        assert_eq!(read_be32(&garp, 28), Some(our_ip));
        assert_eq!(read_be32(&garp, 38), Some(our_ip));
    }

    #[test]
    fn direct_ipv4_lease_validation() {
        // Prefix length helper.
        assert_eq!(ipv4_netmask_prefix_length(parse("255.255.255.0")), Some(24));
        assert_eq!(ipv4_netmask_prefix_length(parse("255.255.0.0")), Some(16));
        assert_eq!(
            ipv4_netmask_prefix_length(parse("255.255.255.252")),
            Some(30)
        );
        assert_eq!(ipv4_netmask_prefix_length(parse("128.0.0.0")), Some(1));
        assert_eq!(ipv4_netmask_prefix_length(parse("255.255.0.255")), None);
        assert_eq!(ipv4_netmask_prefix_length(parse("255.0.255.0")), None);

        // Allowed private / link-local / CGNAT ranges with /16../30.
        assert!(
            validate_direct_ipv4_lease(parse("192.168.42.129"), parse("255.255.255.0"), &[])
                .is_ok()
        );
        assert!(
            validate_direct_ipv4_lease(parse("10.12.34.56"), parse("255.255.0.0"), &[]).is_ok()
        );
        assert!(
            validate_direct_ipv4_lease(parse("172.16.10.2"), parse("255.255.255.252"), &[]).is_ok()
        );
        assert!(
            validate_direct_ipv4_lease(parse("169.254.10.2"), parse("255.255.0.0"), &[]).is_ok()
        );
        assert!(
            validate_direct_ipv4_lease(parse("100.64.5.2"), parse("255.255.255.0"), &[]).is_ok()
        );

        // Rejected masks.
        for bad_mask in [
            "128.0.0.0",
            "255.0.0.0",
            "255.254.0.0",
            "255.255.255.254",
            "255.255.255.255",
            "255.255.0.255",
        ] {
            assert!(
                validate_direct_ipv4_lease(parse("192.168.42.2"), parse(bad_mask), &[]).is_err(),
                "expected mask {} rejected",
                bad_mask
            );
        }

        // Rejected IPs.
        assert!(
            validate_direct_ipv4_lease(parse("127.0.0.2"), parse("255.0.0.0"), &[]).is_err()
        );
        assert!(
            validate_direct_ipv4_lease(parse("127.0.0.2"), parse("255.255.255.0"), &[]).is_err()
        );
        assert!(
            validate_direct_ipv4_lease(parse("0.0.0.1"), parse("255.255.255.0"), &[]).is_err()
        );
        assert!(
            validate_direct_ipv4_lease(parse("8.8.8.8"), parse("255.255.255.0"), &[]).is_err()
        );
        assert!(
            validate_direct_ipv4_lease(parse("172.32.0.2"), parse("255.255.255.0"), &[]).is_err()
        );
        assert!(
            validate_direct_ipv4_lease(parse("100.63.0.2"), parse("255.255.255.0"), &[]).is_err()
        );
        assert!(
            validate_direct_ipv4_lease(parse("224.0.0.1"), parse("255.255.255.0"), &[]).is_err()
        );
        assert!(
            validate_direct_ipv4_lease(parse("192.168.42.0"), parse("255.255.255.0"), &[]).is_err()
        );
        assert!(
            validate_direct_ipv4_lease(parse("192.168.42.255"), parse("255.255.255.0"), &[])
                .is_err()
        );
        assert!(
            validate_direct_ipv4_lease(parse("172.16.10.0"), parse("255.255.255.252"), &[]).is_err()
        );
        assert!(
            validate_direct_ipv4_lease(parse("172.16.10.3"), parse("255.255.255.252"), &[]).is_err()
        );

        // Overlapping subnets.
        let existing = [
            Ipv4Subnet {
                ip_be: parse("192.168.1.5"),
                netmask_be: parse("255.255.255.0"),
            },
            Ipv4Subnet {
                ip_be: parse("10.20.30.40"),
                netmask_be: parse("255.255.0.0"),
            },
        ];
        assert!(validate_direct_ipv4_lease(
            parse("192.168.1.100"),
            parse("255.255.255.0"),
            &existing
        )
        .is_err());
        assert!(validate_direct_ipv4_lease(
            parse("192.168.99.2"),
            parse("255.255.0.0"),
            &existing
        )
        .is_err());
        assert!(validate_direct_ipv4_lease(
            parse("10.20.1.2"),
            parse("255.255.255.0"),
            &existing
        )
        .is_err());
        assert!(validate_direct_ipv4_lease(
            parse("192.168.42.129"),
            parse("255.255.255.0"),
            &existing
        )
        .is_ok());

        // DhcpClient rejects malicious OFFER/ACK leases.
        let client_mac = [0x02, 0x44, 0x4D, 0x10, 0x20, 0x30];
        let server_mac = [0xAA, 0xBB, 0xCC, 0x01, 0x02, 0x03];
        const XID: u32 = 0xCAFE_BABE;
        let mut client = DhcpClient::new(client_mac, XID);
        client.reset(1000);
        let _ = client.tick(1000);
        assert_eq!(client.state(), DhcpState::Selecting);

        let bad_slash1 = build_server_reply(
            2,
            XID,
            client_mac,
            server_mac,
            parse("10.0.0.2"),
            parse("128.0.0.0"),
            parse("10.0.0.1"),
            parse("10.0.0.1"),
            3600,
            0,
            0,
        );
        assert!(client
            .on_ethernet_frame(&bad_slash1, 1100)
            .tx_ethernet_frame
            .is_empty());
        assert_eq!(client.state(), DhcpState::Selecting);

        let bad_loopback = build_server_reply(
            2,
            XID,
            client_mac,
            server_mac,
            parse("127.0.0.2"),
            parse("255.255.255.0"),
            parse("127.0.0.1"),
            parse("127.0.0.1"),
            3600,
            0,
            0,
        );
        assert!(client
            .on_ethernet_frame(&bad_loopback, 1150)
            .tx_ethernet_frame
            .is_empty());
        assert_eq!(client.state(), DhcpState::Selecting);

        let bad_public = build_server_reply(
            2,
            XID,
            client_mac,
            server_mac,
            parse("1.2.3.4"),
            parse("255.255.255.0"),
            parse("1.2.3.1"),
            parse("1.2.3.1"),
            3600,
            0,
            0,
        );
        assert!(client
            .on_ethernet_frame(&bad_public, 1200)
            .tx_ethernet_frame
            .is_empty());
        assert_eq!(client.state(), DhcpState::Selecting);

        let good_offer = build_server_reply(
            2,
            XID,
            client_mac,
            server_mac,
            parse("192.168.42.129"),
            parse("255.255.255.0"),
            parse("192.168.42.1"),
            parse("192.168.42.1"),
            3600,
            0,
            0,
        );
        assert!(!client
            .on_ethernet_frame(&good_offer, 1300)
            .tx_ethernet_frame
            .is_empty());
        assert_eq!(client.state(), DhcpState::Requesting);

        let bad_ack_bcast = build_server_reply(
            5,
            XID,
            client_mac,
            server_mac,
            parse("192.168.42.255"),
            parse("255.255.255.0"),
            parse("192.168.42.1"),
            parse("192.168.42.1"),
            3600,
            0,
            0,
        );
        assert!(!client.on_ethernet_frame(&bad_ack_bcast, 1400).lease_acquired);
        assert_eq!(client.state(), DhcpState::Requesting);
    }
}
