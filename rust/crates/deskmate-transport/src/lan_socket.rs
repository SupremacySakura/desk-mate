use std::io::{self, ErrorKind, Read, Write};
use std::net::{
    IpAddr, Ipv4Addr, Shutdown, SocketAddr, TcpListener as StdTcpListener, TcpStream,
    UdpSocket as StdUdpSocket,
};
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::Arc;
use std::time::{Duration, Instant};

#[cfg(unix)]
use std::os::unix::io::{AsRawFd, FromRawFd, RawFd};
#[cfg(windows)]
use std::os::windows::io::{AsRawSocket, FromRawSocket, RawSocket};

use deskmate_protocol::lan_policy::{validate_lan_address, LanPolicyError};
use deskmate_protocol::{ByteIo, IoResult};

const MAX_REJECTED_PEERS_PER_POLL: usize = 64;
const ENLARGED_SOCKET_BUFFER_BYTES: usize = 4 * 1024 * 1024;
const CONNECT_POLL_SLICE_MS: u64 = 50;

/// Platform-native socket handle.
#[cfg(unix)]
pub type RawSocketHandle = RawFd;
#[cfg(windows)]
pub type RawSocketHandle = RawSocket;

/// Sentinel invalid socket handle.
#[cfg(unix)]
pub const INVALID_RAW_SOCKET: RawSocketHandle = -1;
#[cfg(windows)]
pub const INVALID_RAW_SOCKET: RawSocketHandle = !0 as RawSocketHandle;

/// Enumerated local IPv4 network interface descriptor.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct LocalIpv4Interface {
    pub name: String,
    pub ip: Ipv4Addr,
    pub broadcast: Option<Ipv4Addr>,
    pub netmask: Option<Ipv4Addr>,
    pub is_usb_lan: bool,
    pub is_tailscale_cgnat: bool,
    pub is_loopback: bool,
    pub priority: i32,
}

fn retry_interrupted<T>(mut operation: impl FnMut() -> io::Result<T>) -> io::Result<T> {
    loop {
        match operation() {
            Err(error) if error.kind() == ErrorKind::Interrupted => continue,
            result => return result,
        }
    }
}

fn validate_peer(peer: SocketAddr, allow_loopback: bool) -> io::Result<()> {
    if peer.port() == 0 {
        return Err(io::Error::new(ErrorKind::InvalidInput, "invalid LAN port"));
    }
    match validate_lan_address(&peer.ip().to_string(), allow_loopback, None) {
        LanPolicyError::Ok => Ok(()),
        LanPolicyError::PublicAddressForbidden => Err(io::Error::new(
            ErrorKind::PermissionDenied,
            "peer is outside the allowed LAN address ranges",
        )),
        _ => Err(io::Error::new(ErrorKind::InvalidInput, "invalid LAN peer")),
    }
}

/// Fills `out` with cryptographically secure randomness from the OS CSPRNG:
/// - macOS / iOS / Android: `arc4random_buf`
/// - Other Unix (Linux, HarmonyOS OHOS, BSD): `/dev/urandom`
/// - Windows: `BCryptGenRandom(BCRYPT_USE_SYSTEM_PREFERRED_RNG)`
pub fn fill_os_random(out: &mut [u8]) -> io::Result<()> {
    if out.is_empty() {
        return Ok(());
    }
    #[cfg(any(target_os = "macos", target_os = "ios", target_os = "android"))]
    {
        extern "C" {
            fn arc4random_buf(buf: *mut core::ffi::c_void, nbytes: usize);
        }
        // SAFETY: `out` is a valid writable byte slice of length `out.len()`.
        unsafe {
            arc4random_buf(out.as_mut_ptr().cast(), out.len());
        }
        Ok(())
    }
    #[cfg(all(
        unix,
        not(any(target_os = "macos", target_os = "ios", target_os = "android"))
    ))]
    {
        let mut file = std::fs::File::open("/dev/urandom")?;
        file.read_exact(out)
    }
    #[cfg(windows)]
    {
        const BCRYPT_USE_SYSTEM_PREFERRED_RNG: u32 = 0x0000_0002;
        #[link(name = "bcrypt")]
        extern "system" {
            fn BCryptGenRandom(
                h_algorithm: *mut core::ffi::c_void,
                pb_buffer: *mut u8,
                cb_buffer: u32,
                dw_flags: u32,
            ) -> i32;
        }
        let mut offset = 0usize;
        while offset < out.len() {
            let chunk = (out.len() - offset).min(u32::MAX as usize) as u32;
            // SAFETY: `out[offset..offset + chunk]` is valid writable memory.
            let status = unsafe {
                BCryptGenRandom(
                    core::ptr::null_mut(),
                    out[offset..].as_mut_ptr(),
                    chunk,
                    BCRYPT_USE_SYSTEM_PREFERRED_RNG,
                )
            };
            if status < 0 {
                return Err(io::Error::new(
                    ErrorKind::Other,
                    format!("BCryptGenRandom failed: 0x{:08x}", status as u32),
                ));
            }
            offset += chunk as usize;
        }
        Ok(())
    }
}

fn starts_with_ci(text: &str, prefix: &str) -> bool {
    text.len() >= prefix.len()
        && text
            .bytes()
            .zip(prefix.bytes())
            .all(|(a, b)| a.eq_ignore_ascii_case(&b))
}

fn is_usb_core_if_name(if_name: &str) -> bool {
    starts_with_ci(if_name, "rndis")
        || starts_with_ci(if_name, "ncm")
        || starts_with_ci(if_name, "usb")
        || starts_with_ci(if_name, "ecm")
        || starts_with_ci(if_name, "usbrndis")
        || starts_with_ci(if_name, "tether")
        || starts_with_ci(if_name, "hisi")
}

fn is_wifi_like_if_name(if_name: &str) -> bool {
    starts_with_ci(if_name, "wlan")
        || starts_with_ci(if_name, "wi-fi")
        || starts_with_ci(if_name, "wifi")
        || starts_with_ci(if_name, "p2p")
        || starts_with_ci(if_name, "wl")
}

fn is_known_usb_tether_subnet(o: [u8; 4]) -> bool {
    // DeskMate virtual/USB RNDIS/CDC-ECM: 172.31.198.0/24
    if o[0] == 172 && o[1] == 31 && o[2] == 198 {
        return true;
    }
    // Android / HarmonyOS USB tether: 192.168.42.0/24
    if o[0] == 192 && o[1] == 168 && o[2] == 42 {
        return true;
    }
    // iOS / iPadOS USB hotspot: 172.20.10.0/28
    if o[0] == 172 && o[1] == 20 && o[2] == 10 && o[3] <= 15 {
        return true;
    }
    // Windows ICS / USB tether: 192.168.137.0/24
    if o[0] == 192 && o[1] == 168 && o[2] == 137 {
        return true;
    }
    false
}

/// Returns true if `ip` is in RFC 6598 CGNAT / Tailscale mesh range (`100.64.0.0/10`).
#[must_use]
pub const fn is_tailscale_cgnat_ipv4(ip: Ipv4Addr) -> bool {
    let o = ip.octets();
    o[0] == 100 && o[1] >= 64 && o[1] <= 127
}

/// Returns true if `if_name` / `ip` represents a USB CDC-NCM / RNDIS / ECM /
/// USB-Ethernet or USB tethering network interface.
#[must_use]
pub fn is_usb_network_interface(if_name: &str, ip: Ipv4Addr) -> bool {
    let ip_str = ip.to_string();
    if validate_lan_address(&ip_str, false, None) != LanPolicyError::Ok {
        return false;
    }
    let o = ip.octets();
    let is_link_local = o[0] == 169 && o[1] == 254;
    if is_usb_core_if_name(if_name) {
        return true;
    }
    if (starts_with_ci(if_name, "bridge100") || starts_with_ci(if_name, "feth")) && !is_link_local {
        return true;
    }
    is_known_usb_tether_subnet(o) && !is_wifi_like_if_name(if_name)
}

/// Computes priority tier for a local IPv4 address (0 if not private LAN).
/// RFC1918 (300..320) > USB tether (250) > CGNAT (200) > Link-Local (100).
#[must_use]
pub fn lan_ipv4_priority(ip: Ipv4Addr) -> i32 {
    let ip_str = ip.to_string();
    if validate_lan_address(&ip_str, false, None) != LanPolicyError::Ok {
        return 0;
    }
    let o = ip.octets();
    if is_known_usb_tether_subnet(o) {
        return 250;
    }
    if o[0] == 192 && o[1] == 168 {
        return 320;
    }
    if o[0] == 10 {
        return 310;
    }
    if o[0] == 172 && (16..=31).contains(&o[1]) {
        return 300;
    }
    if o[0] == 100 && (64..=127).contains(&o[1]) {
        return 200;
    }
    if o[0] == 169 && o[1] == 254 {
        return 100;
    }
    50
}

fn compute_broadcast_from_mask(ip: Ipv4Addr, netmask: Option<Ipv4Addr>) -> Option<Ipv4Addr> {
    let mask_u32 = netmask
        .map(u32::from)
        .filter(|&m| m != 0)
        .unwrap_or(0xFFFF_FF00);
    if mask_u32 == 0xFFFF_FFFF {
        return None;
    }
    Some(Ipv4Addr::from(u32::from(ip) | !mask_u32))
}

/// Returns true if `peer_ip` shares a subnet (using `netmask` when present,
/// or `/24` fallback when absent) with any `is_usb_lan` interface.
#[must_use]
pub fn is_peer_on_usb_network(peer_ip: &str, local_ifaces: &[LocalIpv4Interface]) -> bool {
    if validate_lan_address(peer_ip, false, None) != LanPolicyError::Ok {
        return false;
    }
    let Ok(peer) = peer_ip.trim().parse::<Ipv4Addr>() else {
        return false;
    };
    let peer_u32 = u32::from(peer);
    for iface in local_ifaces {
        if !iface.is_usb_lan {
            continue;
        }
        let mask_u32 = iface
            .netmask
            .map(u32::from)
            .filter(|&m| m != 0)
            .unwrap_or(0xFFFF_FF00);
        if (peer_u32 & mask_u32) == (u32::from(iface.ip) & mask_u32) {
            return true;
        }
    }
    false
}

/// Returns true if `peer_ip` is the IPv4 loopback address used for explicit
/// local HDC/ADB port-forward tunnels (`127.0.0.1`).
#[must_use]
pub fn is_local_usb_tunnel_peer(peer_ip: &str) -> bool {
    peer_ip == "127.0.0.1"
}

fn is_all_zero_mac(hw_addr: &str) -> bool {
    hw_addr.bytes().all(|b| b == b':' || b == b'-' || b == b'0')
}

fn parse_arp_flags_has_complete(flags_str: &str) -> bool {
    let Some(hex) = flags_str
        .strip_prefix("0x")
        .or_else(|| flags_str.strip_prefix("0X"))
    else {
        return false;
    };
    u64::from_str_radix(hex, 16).is_ok_and(|val| (val & 0x2) != 0)
}

/// Parses Linux `/proc/net/arp` text and returns deduplicated active (`ATF_COM`
/// `0x2`, non-zero MAC) private IPv4 peers on USB tethering interfaces/subnets.
#[must_use]
pub fn parse_proc_net_arp_usb_peers(
    arp_text: &str,
    local_ifaces: &[LocalIpv4Interface],
) -> Vec<String> {
    let mut peers = Vec::new();
    let mut seen = std::collections::BTreeSet::new();
    for line in arp_text.lines().skip(1) {
        let tokens: Vec<&str> = line.split_ascii_whitespace().collect();
        if tokens.len() < 6 {
            continue;
        }
        let ip_str = tokens[0];
        let flags = tokens[2];
        let hw_addr = tokens[3];
        let device = tokens[5];
        if !parse_arp_flags_has_complete(flags) || is_all_zero_mac(hw_addr) {
            continue;
        }
        if validate_lan_address(ip_str, false, None) != LanPolicyError::Ok {
            continue;
        }
        let Ok(ip) = ip_str.parse::<Ipv4Addr>() else {
            continue;
        };
        if is_wifi_like_if_name(device) {
            continue;
        }
        if !is_usb_network_interface(device, ip) && !is_peer_on_usb_network(ip_str, local_ifaces) {
            continue;
        }
        if seen.insert(ip_str.to_string()) {
            peers.push(ip_str.to_string());
        }
    }
    peers
}

/// Reads `/proc/net/arp` on Linux/HarmonyOS/Android and returns active USB
/// tethering peer IPv4 addresses (empty on other OSes or on error).
#[must_use]
pub fn enumerate_active_usb_arp_peers(local_ifaces: &[LocalIpv4Interface]) -> Vec<String> {
    #[cfg(any(target_os = "linux", target_os = "android"))]
    {
        if let Ok(text) = std::fs::read_to_string("/proc/net/arp") {
            return parse_proc_net_arp_usb_peers(&text, local_ifaces);
        }
        Vec::new()
    }
    #[cfg(not(any(target_os = "linux", target_os = "android")))]
    {
        let _ = local_ifaces;
        Vec::new()
    }
}

/// Maps a platform socket error from TCP connect into a normalized diagnostic token.
#[must_use]
pub fn format_tcp_connect_error(error: &io::Error) -> String {
    match error.kind() {
        ErrorKind::ConnectionRefused => "connect_refused".to_string(),
        ErrorKind::PermissionDenied => "connect_permission_denied".to_string(),
        ErrorKind::TimedOut => "connect_timeout".to_string(),
        _ => match error.raw_os_error() {
            Some(code) => format_tcp_connect_os_error(code),
            None => "tcp_connect_failed".to_string(),
        },
    }
}

fn format_tcp_connect_os_error(os_error: i32) -> String {
    if os_error == 0 {
        return "tcp_connect_failed".to_string();
    }
    #[cfg(windows)]
    {
        match os_error {
            10061 => return "connect_refused".to_string(),
            10051 | 10065 => return "connect_unreachable".to_string(),
            10013 => return "connect_permission_denied".to_string(),
            10060 => return "connect_timeout".to_string(),
            _ => {}
        }
    }
    #[cfg(any(target_os = "macos", target_os = "ios", target_os = "freebsd"))]
    {
        match os_error {
            61 => return "connect_refused".to_string(),
            51 | 65 => return "connect_unreachable".to_string(),
            13 | 1 => return "connect_permission_denied".to_string(),
            60 => return "connect_timeout".to_string(),
            _ => {}
        }
    }
    #[cfg(any(target_os = "linux", target_os = "android"))]
    {
        match os_error {
            111 => return "connect_refused".to_string(),
            101 | 113 => return "connect_unreachable".to_string(),
            13 | 1 => return "connect_permission_denied".to_string(),
            110 => return "connect_timeout".to_string(),
            _ => {}
        }
    }
    format!("connect_error_{os_error}")
}

/// Enumerates all UP local IPv4 interfaces (including loopback and CGNAT/USB-LAN).
#[must_use]
pub fn local_ipv4_interfaces() -> Vec<LocalIpv4Interface> {
    let mut results = local_ipv4_interfaces_impl();
    results.sort_by(|a, b| {
        b.priority
            .cmp(&a.priority)
            .then_with(|| a.name.cmp(&b.name))
            .then_with(|| a.ip.cmp(&b.ip))
    });
    results
}

/// Enumerates UP, non-loopback private LAN IPv4 interfaces sorted by priority.
#[must_use]
pub fn enumerate_local_lan_ipv4() -> Vec<LocalIpv4Interface> {
    local_ipv4_interfaces()
        .into_iter()
        .filter(|iface| !iface.is_loopback && iface.priority > 0)
        .collect()
}

#[cfg(unix)]
mod os_sock {
    use super::*;

    pub const AF_INET: i32 = 2;
    pub const SOCK_STREAM: i32 = 1;
    pub const SOCK_DGRAM: i32 = 2;
    pub const F_GETFL: i32 = 3;
    pub const F_SETFL: i32 = 4;

    #[cfg(any(
        target_os = "macos",
        target_os = "ios",
        target_os = "freebsd",
        target_os = "openbsd",
        target_os = "netbsd",
        target_os = "dragonfly"
    ))]
    pub const O_NONBLOCK: i32 = 0x0004;
    #[cfg(any(target_os = "linux", target_os = "android"))]
    pub const O_NONBLOCK: i32 = 0o4000;

    #[cfg(any(
        target_os = "macos",
        target_os = "ios",
        target_os = "freebsd",
        target_os = "openbsd",
        target_os = "netbsd",
        target_os = "dragonfly"
    ))]
    pub const SOL_SOCKET: i32 = 0xFFFF;
    #[cfg(any(target_os = "linux", target_os = "android"))]
    pub const SOL_SOCKET: i32 = 1;

    #[cfg(any(
        target_os = "macos",
        target_os = "ios",
        target_os = "freebsd",
        target_os = "openbsd",
        target_os = "netbsd",
        target_os = "dragonfly"
    ))]
    pub const SO_REUSEADDR: i32 = 0x0004;
    #[cfg(any(target_os = "linux", target_os = "android"))]
    pub const SO_REUSEADDR: i32 = 2;

    #[cfg(any(
        target_os = "macos",
        target_os = "ios",
        target_os = "freebsd",
        target_os = "openbsd",
        target_os = "netbsd",
        target_os = "dragonfly"
    ))]
    pub const SO_KEEPALIVE: i32 = 0x0008;
    #[cfg(any(target_os = "linux", target_os = "android"))]
    pub const SO_KEEPALIVE: i32 = 9;

    #[cfg(any(
        target_os = "macos",
        target_os = "ios",
        target_os = "freebsd",
        target_os = "openbsd",
        target_os = "netbsd",
        target_os = "dragonfly"
    ))]
    pub const SO_BROADCAST: i32 = 0x0020;
    #[cfg(any(target_os = "linux", target_os = "android"))]
    pub const SO_BROADCAST: i32 = 6;

    #[cfg(any(
        target_os = "macos",
        target_os = "ios",
        target_os = "freebsd",
        target_os = "openbsd",
        target_os = "netbsd",
        target_os = "dragonfly"
    ))]
    pub const SO_SNDBUF: i32 = 0x1001;
    #[cfg(any(target_os = "linux", target_os = "android"))]
    pub const SO_SNDBUF: i32 = 7;

    #[cfg(any(
        target_os = "macos",
        target_os = "ios",
        target_os = "freebsd",
        target_os = "openbsd",
        target_os = "netbsd",
        target_os = "dragonfly"
    ))]
    pub const SO_RCVBUF: i32 = 0x1002;
    #[cfg(any(target_os = "linux", target_os = "android"))]
    pub const SO_RCVBUF: i32 = 8;

    #[cfg(any(
        target_os = "macos",
        target_os = "ios",
        target_os = "freebsd",
        target_os = "openbsd",
        target_os = "netbsd",
        target_os = "dragonfly"
    ))]
    pub const SO_ERROR: i32 = 0x1007;
    #[cfg(any(target_os = "linux", target_os = "android"))]
    pub const SO_ERROR: i32 = 4;

    #[cfg(any(target_os = "macos", target_os = "ios"))]
    pub const SO_NOSIGPIPE: i32 = 0x1022;

    pub const SHUT_RDWR: i32 = 2;

    pub const IFF_UP: u32 = 0x1;
    pub const IFF_BROADCAST: u32 = 0x2;
    pub const IFF_LOOPBACK: u32 = 0x8;

    pub const POLLIN: i16 = 0x0001;
    pub const POLLOUT: i16 = 0x0004;
    pub const POLLERR: i16 = 0x0008;
    pub const POLLHUP: i16 = 0x0010;
    pub const POLLNVAL: i16 = 0x0020;

    #[cfg(any(
        target_os = "macos",
        target_os = "ios",
        target_os = "freebsd",
        target_os = "openbsd",
        target_os = "netbsd",
        target_os = "dragonfly"
    ))]
    pub const EINPROGRESS: i32 = 36;
    #[cfg(any(target_os = "linux", target_os = "android"))]
    pub const EINPROGRESS: i32 = 115;

    #[cfg(any(
        target_os = "macos",
        target_os = "ios",
        target_os = "freebsd",
        target_os = "openbsd",
        target_os = "netbsd",
        target_os = "dragonfly"
    ))]
    pub const EINTR: i32 = 4;
    #[cfg(any(target_os = "linux", target_os = "android"))]
    pub const EINTR: i32 = 4;

    #[repr(C)]
    #[derive(Clone, Copy)]
    pub struct PollFd {
        pub fd: i32,
        pub events: i16,
        pub revents: i16,
    }

    #[cfg(any(
        target_os = "macos",
        target_os = "ios",
        target_os = "freebsd",
        target_os = "openbsd",
        target_os = "netbsd",
        target_os = "dragonfly"
    ))]
    #[repr(C)]
    #[derive(Clone, Copy)]
    pub struct SockAddrIn {
        pub sin_len: u8,
        pub sin_family: u8,
        pub sin_port: u16,
        pub sin_addr: [u8; 4],
        pub sin_zero: [u8; 8],
    }

    #[cfg(not(any(
        target_os = "macos",
        target_os = "ios",
        target_os = "freebsd",
        target_os = "openbsd",
        target_os = "netbsd",
        target_os = "dragonfly"
    )))]
    #[repr(C)]
    #[derive(Clone, Copy)]
    pub struct SockAddrIn {
        pub sin_family: u16,
        pub sin_port: u16,
        pub sin_addr: [u8; 4],
        pub sin_zero: [u8; 8],
    }

    impl SockAddrIn {
        pub fn from_ipv4(ip: Ipv4Addr, port: u16) -> Self {
            #[cfg(any(
                target_os = "macos",
                target_os = "ios",
                target_os = "freebsd",
                target_os = "openbsd",
                target_os = "netbsd",
                target_os = "dragonfly"
            ))]
            {
                Self {
                    sin_len: core::mem::size_of::<Self>() as u8,
                    sin_family: AF_INET as u8,
                    sin_port: port.to_be(),
                    sin_addr: ip.octets(),
                    sin_zero: [0u8; 8],
                }
            }
            #[cfg(not(any(
                target_os = "macos",
                target_os = "ios",
                target_os = "freebsd",
                target_os = "openbsd",
                target_os = "netbsd",
                target_os = "dragonfly"
            )))]
            {
                Self {
                    sin_family: AF_INET as u16,
                    sin_port: port.to_be(),
                    sin_addr: ip.octets(),
                    sin_zero: [0u8; 8],
                }
            }
        }
    }

    #[repr(C)]
    pub struct IfAddrs {
        pub ifa_next: *mut IfAddrs,
        pub ifa_name: *mut core::ffi::c_char,
        pub ifa_flags: u32,
        pub ifa_addr: *mut core::ffi::c_void,
        pub ifa_netmask: *mut core::ffi::c_void,
        pub ifa_dstaddr: *mut core::ffi::c_void,
        pub ifa_data: *mut core::ffi::c_void,
    }

    extern "C" {
        pub fn socket(domain: i32, ty: i32, protocol: i32) -> i32;
        pub fn close(fd: i32) -> i32;
        pub fn fcntl(fd: i32, cmd: i32, ...) -> i32;
        pub fn setsockopt(
            fd: i32,
            level: i32,
            name: i32,
            value: *const core::ffi::c_void,
            optlen: u32,
        ) -> i32;
        pub fn getsockopt(
            fd: i32,
            level: i32,
            name: i32,
            value: *mut core::ffi::c_void,
            optlen: *mut u32,
        ) -> i32;
        pub fn bind(fd: i32, addr: *const core::ffi::c_void, addrlen: u32) -> i32;
        pub fn listen(fd: i32, backlog: i32) -> i32;
        pub fn connect(fd: i32, addr: *const core::ffi::c_void, addrlen: u32) -> i32;
        pub fn shutdown(fd: i32, how: i32) -> i32;
        pub fn poll(fds: *mut PollFd, nfds: usize, timeout: i32) -> i32;
        pub fn getifaddrs(ifap: *mut *mut IfAddrs) -> i32;
        pub fn freeifaddrs(ifa: *mut IfAddrs);
    }

    pub fn set_nonblocking(fd: i32, nonblocking: bool) -> io::Result<()> {
        // SAFETY: standard POSIX fcntl F_GETFL/F_SETFL.
        let flags = unsafe { fcntl(fd, F_GETFL, 0) };
        if flags < 0 {
            return Err(io::Error::last_os_error());
        }
        let next = if nonblocking {
            flags | O_NONBLOCK
        } else {
            flags & !O_NONBLOCK
        };
        if unsafe { fcntl(fd, F_SETFL, next) } < 0 {
            return Err(io::Error::last_os_error());
        }
        Ok(())
    }

    pub fn set_int_opt(fd: i32, level: i32, name: i32, value: i32) -> io::Result<()> {
        let rc = unsafe {
            setsockopt(
                fd,
                level,
                name,
                (&value as *const i32).cast(),
                core::mem::size_of::<i32>() as u32,
            )
        };
        if rc == 0 {
            Ok(())
        } else {
            Err(io::Error::last_os_error())
        }
    }

    pub fn sockaddr_in_to_ipv4(ptr: *const core::ffi::c_void) -> Option<Ipv4Addr> {
        if ptr.is_null() {
            return None;
        }
        // SAFETY: Caller guarantees `ptr` points to a valid sockaddr buffer.
        let sa = unsafe { &*ptr.cast::<SockAddrIn>() };
        if sa.sin_family as i32 != AF_INET {
            return None;
        }
        Some(Ipv4Addr::from(sa.sin_addr))
    }

    pub fn wait_poll(fd: i32, events: i16, timeout: Duration) -> io::Result<i16> {
        let ms = timeout.as_millis().min(i32::MAX as u128) as i32;
        let mut pfd = PollFd {
            fd,
            events,
            revents: 0,
        };
        loop {
            // SAFETY: `pfd` is a valid stack PollFd of length 1.
            let rc = unsafe { poll(&mut pfd, 1, ms) };
            if rc < 0 {
                let err = io::Error::last_os_error();
                if err.raw_os_error() == Some(EINTR) {
                    continue;
                }
                return Err(err);
            }
            if rc == 0 {
                return Ok(0);
            }
            return Ok(pfd.revents);
        }
    }
}

#[cfg(windows)]
mod os_sock {
    use super::*;

    pub const AF_INET: i32 = 2;
    pub const SOCK_STREAM: i32 = 1;
    pub const SOCK_DGRAM: i32 = 2;
    pub const IPPROTO_TCP: i32 = 6;
    pub const IPPROTO_UDP: i32 = 17;
    pub const SOL_SOCKET: i32 = 0xFFFF;
    pub const SO_REUSEADDR: i32 = 0x0004;
    pub const SO_KEEPALIVE: i32 = 0x0008;
    pub const SO_BROADCAST: i32 = 0x0020;
    pub const SO_SNDBUF: i32 = 0x1001;
    pub const SO_RCVBUF: i32 = 0x1002;
    pub const SO_ERROR: i32 = 0x1007;
    pub const SO_EXCLUSIVEADDRUSE: i32 = !SO_REUSEADDR;
    pub const SD_BOTH: i32 = 2;
    pub const FIONBIO: u32 = 0x8004_667E;
    pub const SIO_UDP_CONNRESET: u32 = 0x9800_000C;
    pub const SIO_GET_INTERFACE_LIST: u32 = 0x4004_747F;
    pub const IFF_UP: u32 = 0x0000_0001;
    pub const IFF_BROADCAST: u32 = 0x0000_0002;
    pub const IFF_LOOPBACK: u32 = 0x0000_0004;
    pub const WSAEINTR: i32 = 10004;
    pub const WSAEWOULDBLOCK: i32 = 10035;
    pub const WSAEINPROGRESS: i32 = 10036;
    pub const INVALID_SOCKET: usize = !0usize;

    #[repr(C)]
    #[derive(Clone, Copy)]
    pub struct SockAddrIn {
        pub sin_family: u16,
        pub sin_port: u16,
        pub sin_addr: [u8; 4],
        pub sin_zero: [u8; 8],
    }

    impl SockAddrIn {
        pub fn from_ipv4(ip: Ipv4Addr, port: u16) -> Self {
            Self {
                sin_family: AF_INET as u16,
                sin_port: port.to_be(),
                sin_addr: ip.octets(),
                sin_zero: [0u8; 8],
            }
        }
    }

    #[repr(C)]
    #[derive(Clone, Copy)]
    pub struct InterfaceInfo {
        pub ii_flags: u32,
        pub ii_address: [u8; 24],
        pub ii_broadcast_address: [u8; 24],
        pub ii_netmask: [u8; 24],
    }

    #[repr(C)]
    #[derive(Clone, Copy)]
    pub struct FdSet {
        pub fd_count: u32,
        pub fd_array: [usize; 64],
    }

    #[repr(C)]
    #[derive(Clone, Copy)]
    pub struct TimeVal {
        pub tv_sec: i32,
        pub tv_usec: i32,
    }

    #[link(name = "ws2_32")]
    extern "system" {
        pub fn socket(af: i32, ty: i32, protocol: i32) -> usize;
        pub fn closesocket(s: usize) -> i32;
        pub fn ioctlsocket(s: usize, cmd: u32, argp: *mut u32) -> i32;
        pub fn setsockopt(
            s: usize,
            level: i32,
            optname: i32,
            optval: *const u8,
            optlen: i32,
        ) -> i32;
        pub fn getsockopt(
            s: usize,
            level: i32,
            optname: i32,
            optval: *mut u8,
            optlen: *mut i32,
        ) -> i32;
        pub fn bind(s: usize, name: *const u8, namelen: i32) -> i32;
        pub fn listen(s: usize, backlog: i32) -> i32;
        pub fn connect(s: usize, name: *const u8, namelen: i32) -> i32;
        pub fn shutdown(s: usize, how: i32) -> i32;
        pub fn select(
            nfds: i32,
            readfds: *mut FdSet,
            writefds: *mut FdSet,
            exceptfds: *mut FdSet,
            timeout: *const TimeVal,
        ) -> i32;
        pub fn WSAIoctl(
            s: usize,
            dw_io_control_code: u32,
            lpv_in_buffer: *mut core::ffi::c_void,
            cb_in_buffer: u32,
            lpv_out_buffer: *mut core::ffi::c_void,
            cb_out_buffer: u32,
            lpcb_bytes_returned: *mut u32,
            lp_overlapped: *mut core::ffi::c_void,
            lp_completion_routine: *mut core::ffi::c_void,
        ) -> i32;
        pub fn WSAGetLastError() -> i32;
    }

    pub fn set_nonblocking(s: usize, nonblocking: bool) -> io::Result<()> {
        let mut mode: u32 = u32::from(nonblocking);
        let rc = unsafe { ioctlsocket(s, FIONBIO, &mut mode) };
        if rc == 0 {
            Ok(())
        } else {
            Err(io::Error::from_raw_os_error(unsafe { WSAGetLastError() }))
        }
    }

    pub fn set_int_opt(s: usize, level: i32, name: i32, value: i32) -> io::Result<()> {
        let rc = unsafe {
            setsockopt(
                s,
                level,
                name,
                (&value as *const i32).cast(),
                core::mem::size_of::<i32>() as i32,
            )
        };
        if rc == 0 {
            Ok(())
        } else {
            Err(io::Error::from_raw_os_error(unsafe { WSAGetLastError() }))
        }
    }

    pub fn sockaddr_gen_to_ipv4(bytes: &[u8; 24]) -> Option<Ipv4Addr> {
        let family = u16::from_ne_bytes([bytes[0], bytes[1]]);
        if family as i32 != AF_INET {
            return None;
        }
        Some(Ipv4Addr::new(bytes[4], bytes[5], bytes[6], bytes[7]))
    }

    pub fn wait_select(
        s: usize,
        read: bool,
        write: bool,
        except: bool,
        timeout: Duration,
    ) -> io::Result<(bool, bool, bool)> {
        let mut rfds = FdSet {
            fd_count: 1,
            fd_array: [0; 64],
        };
        rfds.fd_array[0] = s;
        let mut wfds = rfds;
        let mut efds = rfds;
        let tv = TimeVal {
            tv_sec: timeout.as_secs().min(i32::MAX as u64) as i32,
            tv_usec: timeout.subsec_micros() as i32,
        };
        let rptr = if read {
            &mut rfds as *mut FdSet
        } else {
            core::ptr::null_mut()
        };
        let wptr = if write {
            &mut wfds as *mut FdSet
        } else {
            core::ptr::null_mut()
        };
        let eptr = if except {
            &mut efds as *mut FdSet
        } else {
            core::ptr::null_mut()
        };
        loop {
            let rc = unsafe { select(0, rptr, wptr, eptr, &tv) };
            if rc < 0 {
                let code = unsafe { WSAGetLastError() };
                if code == WSAEINTR {
                    continue;
                }
                return Err(io::Error::from_raw_os_error(code));
            }
            if rc == 0 {
                return Ok((false, false, false));
            }
            return Ok((
                read && rfds.fd_count > 0,
                write && wfds.fd_count > 0,
                except && efds.fd_count > 0,
            ));
        }
    }
}

#[cfg(unix)]
fn local_ipv4_interfaces_impl() -> Vec<LocalIpv4Interface> {
    let mut results = Vec::new();
    let mut seen = std::collections::BTreeSet::new();
    let mut ifaddr: *mut os_sock::IfAddrs = core::ptr::null_mut();
    // SAFETY: `getifaddrs` writes a heap-allocated linked list freed by `freeifaddrs`.
    if unsafe { os_sock::getifaddrs(&mut ifaddr) } != 0 || ifaddr.is_null() {
        return results;
    }
    let mut cur = ifaddr;
    while !cur.is_null() {
        // SAFETY: `cur` is a valid node in the linked list until null.
        let ifa = unsafe { &*cur };
        cur = ifa.ifa_next;
        if (ifa.ifa_flags & os_sock::IFF_UP) == 0 {
            continue;
        }
        let Some(ip) = os_sock::sockaddr_in_to_ipv4(ifa.ifa_addr) else {
            continue;
        };
        let name = if ifa.ifa_name.is_null() {
            String::new()
        } else {
            // SAFETY: `ifa_name` is a NUL-terminated C string when non-null.
            unsafe { core::ffi::CStr::from_ptr(ifa.ifa_name) }
                .to_string_lossy()
                .into_owned()
        };
        if !seen.insert((name.clone(), ip)) {
            continue;
        }
        let is_loopback = (ifa.ifa_flags & os_sock::IFF_LOOPBACK) != 0 || ip.is_loopback();
        let netmask = os_sock::sockaddr_in_to_ipv4(ifa.ifa_netmask);
        let broadcast = if is_loopback {
            None
        } else if (ifa.ifa_flags & os_sock::IFF_BROADCAST) != 0 {
            os_sock::sockaddr_in_to_ipv4(ifa.ifa_dstaddr)
                .or_else(|| compute_broadcast_from_mask(ip, netmask))
        } else {
            compute_broadcast_from_mask(ip, netmask)
        };
        let is_usb_lan = !is_loopback && is_usb_network_interface(&name, ip);
        let is_tailscale_cgnat = is_tailscale_cgnat_ipv4(ip);
        let priority = if is_loopback {
            0
        } else if is_usb_lan {
            250
        } else {
            lan_ipv4_priority(ip)
        };
        results.push(LocalIpv4Interface {
            name,
            ip,
            broadcast,
            netmask,
            is_usb_lan,
            is_tailscale_cgnat,
            is_loopback,
            priority,
        });
    }
    // SAFETY: Matches the successful `getifaddrs` call above.
    unsafe { os_sock::freeifaddrs(ifaddr) };
    results
}

#[cfg(windows)]
fn local_ipv4_interfaces_impl() -> Vec<LocalIpv4Interface> {
    let mut results = Vec::new();
    // Binding an ephemeral UDP socket guarantees WSAStartup was called by `std`.
    let Ok(sock) = StdUdpSocket::bind(SocketAddr::new(IpAddr::V4(Ipv4Addr::UNSPECIFIED), 0)) else {
        return results;
    };
    let raw = sock.as_raw_socket() as usize;
    let mut buf = vec![
        os_sock::InterfaceInfo {
            ii_flags: 0,
            ii_address: [0; 24],
            ii_broadcast_address: [0; 24],
            ii_netmask: [0; 24],
        };
        64
    ];
    let mut bytes_returned: u32 = 0;
    let out_len = (buf.len() * core::mem::size_of::<os_sock::InterfaceInfo>()) as u32;
    let rc = unsafe {
        os_sock::WSAIoctl(
            raw,
            os_sock::SIO_GET_INTERFACE_LIST,
            core::ptr::null_mut(),
            0,
            buf.as_mut_ptr().cast(),
            out_len,
            &mut bytes_returned,
            core::ptr::null_mut(),
            core::ptr::null_mut(),
        )
    };
    if rc != 0 {
        return results;
    }
    let count = (bytes_returned as usize) / core::mem::size_of::<os_sock::InterfaceInfo>();
    let mut seen = std::collections::BTreeSet::new();
    for (idx, info) in buf.iter().take(count).enumerate() {
        if (info.ii_flags & os_sock::IFF_UP) == 0 {
            continue;
        }
        let Some(ip) = os_sock::sockaddr_gen_to_ipv4(&info.ii_address) else {
            continue;
        };
        if !seen.insert(ip) {
            continue;
        }
        let is_loopback = (info.ii_flags & os_sock::IFF_LOOPBACK) != 0 || ip.is_loopback();
        let netmask = os_sock::sockaddr_gen_to_ipv4(&info.ii_netmask);
        let broadcast = if is_loopback {
            None
        } else if (info.ii_flags & os_sock::IFF_BROADCAST) != 0 {
            os_sock::sockaddr_gen_to_ipv4(&info.ii_broadcast_address)
                .filter(|b| *b != Ipv4Addr::UNSPECIFIED && *b != Ipv4Addr::BROADCAST)
                .or_else(|| compute_broadcast_from_mask(ip, netmask))
        } else {
            compute_broadcast_from_mask(ip, netmask)
        };
        let name = if is_loopback {
            "lo".to_string()
        } else {
            format!("if{idx}")
        };
        let is_usb_lan = !is_loopback && is_usb_network_interface(&name, ip);
        let is_tailscale_cgnat = is_tailscale_cgnat_ipv4(ip);
        let priority = if is_loopback {
            0
        } else if is_usb_lan {
            250
        } else {
            lan_ipv4_priority(ip)
        };
        results.push(LocalIpv4Interface {
            name,
            ip,
            broadcast,
            netmask,
            is_usb_lan,
            is_tailscale_cgnat,
            is_loopback,
            priority,
        });
    }
    results
}

/// Sets `TCP_NODELAY` on a `TcpStream`.
pub fn set_tcp_nodelay(stream: &TcpStream, nodelay: bool) -> io::Result<()> {
    stream.set_nodelay(nodelay)
}

/// Sets read and write timeouts on a `TcpStream`.
pub fn set_read_write_timeouts(
    stream: &TcpStream,
    read_timeout: Option<Duration>,
    write_timeout: Option<Duration>,
) -> io::Result<()> {
    stream.set_read_timeout(read_timeout)?;
    stream.set_write_timeout(write_timeout)
}

/// Sets `SO_SNDBUF` and `SO_RCVBUF` on a raw socket handle, falling back to half
/// size when the OS rejects the full requested buffer size.
pub fn set_send_recv_buffers(
    handle: RawSocketHandle,
    sndbuf_bytes: usize,
    rcvbuf_bytes: usize,
) -> io::Result<()> {
    let apply = |opt: i32, desired: usize| -> io::Result<()> {
        if desired == 0 {
            return Ok(());
        }
        let full = desired.min(i32::MAX as usize) as i32;
        #[cfg(unix)]
        {
            if os_sock::set_int_opt(handle, os_sock::SOL_SOCKET, opt, full).is_ok() {
                return Ok(());
            }
            let half = (full / 2).max(1);
            os_sock::set_int_opt(handle, os_sock::SOL_SOCKET, opt, half)
        }
        #[cfg(windows)]
        {
            if os_sock::set_int_opt(handle as usize, os_sock::SOL_SOCKET, opt, full).is_ok() {
                return Ok(());
            }
            let half = (full / 2).max(1);
            os_sock::set_int_opt(handle as usize, os_sock::SOL_SOCKET, opt, half)
        }
    };
    let snd_res = apply(os_sock::SO_SNDBUF, sndbuf_bytes);
    let rcv_res = apply(os_sock::SO_RCVBUF, rcvbuf_bytes);
    snd_res.and(rcv_res)
}

/// Sets `SO_REUSEADDR` on a raw socket handle.
pub fn set_socket_reuse_addr(handle: RawSocketHandle, reuse: bool) -> io::Result<()> {
    #[cfg(unix)]
    {
        os_sock::set_int_opt(
            handle,
            os_sock::SOL_SOCKET,
            os_sock::SO_REUSEADDR,
            i32::from(reuse),
        )
    }
    #[cfg(windows)]
    {
        os_sock::set_int_opt(
            handle as usize,
            os_sock::SOL_SOCKET,
            os_sock::SO_REUSEADDR,
            i32::from(reuse),
        )
    }
}

/// Sets `SO_KEEPALIVE` on a raw socket handle.
pub fn set_socket_keepalive(handle: RawSocketHandle, keepalive: bool) -> io::Result<()> {
    #[cfg(unix)]
    {
        os_sock::set_int_opt(
            handle,
            os_sock::SOL_SOCKET,
            os_sock::SO_KEEPALIVE,
            i32::from(keepalive),
        )
    }
    #[cfg(windows)]
    {
        os_sock::set_int_opt(
            handle as usize,
            os_sock::SOL_SOCKET,
            os_sock::SO_KEEPALIVE,
            i32::from(keepalive),
        )
    }
}

/// Non-destructive shutdown (`SHUT_RDWR` / `SD_BOTH`) to wake blocked I/O on a raw socket handle.
pub fn shutdown_raw_socket_for_interrupt(handle: RawSocketHandle) {
    if handle == INVALID_RAW_SOCKET {
        return;
    }
    #[cfg(unix)]
    // SAFETY: Non-destructive shutdown on an externally owned fd.
    unsafe {
        let _ = os_sock::shutdown(handle, os_sock::SHUT_RDWR);
    }
    #[cfg(windows)]
    // SAFETY: Non-destructive shutdown on an externally owned socket.
    unsafe {
        let _ = os_sock::shutdown(handle as usize, os_sock::SD_BOTH);
    }
}

/// Waits until `handle` becomes readable (or errored/hung up) or `timeout` elapses.
pub fn wait_readable(handle: RawSocketHandle, timeout: Duration) -> io::Result<bool> {
    if handle == INVALID_RAW_SOCKET {
        return Err(io::Error::new(ErrorKind::NotConnected, "invalid socket"));
    }
    #[cfg(unix)]
    {
        let revents = os_sock::wait_poll(handle, os_sock::POLLIN, timeout)?;
        Ok((revents & (os_sock::POLLIN | os_sock::POLLERR | os_sock::POLLHUP)) != 0)
    }
    #[cfg(windows)]
    {
        let (r, _, e) = os_sock::wait_select(handle as usize, true, false, true, timeout)?;
        Ok(r || e)
    }
}

/// Waits until `handle` becomes writable (or errored/hung up) or `timeout` elapses.
pub fn wait_writable(handle: RawSocketHandle, timeout: Duration) -> io::Result<bool> {
    if handle == INVALID_RAW_SOCKET {
        return Err(io::Error::new(ErrorKind::NotConnected, "invalid socket"));
    }
    #[cfg(unix)]
    {
        let revents = os_sock::wait_poll(handle, os_sock::POLLOUT, timeout)?;
        Ok((revents & (os_sock::POLLOUT | os_sock::POLLERR | os_sock::POLLHUP)) != 0)
    }
    #[cfg(windows)]
    {
        let (_, w, e) = os_sock::wait_select(handle as usize, false, true, true, timeout)?;
        Ok(w || e)
    }
}

fn configure_tcp_stream(stream: &TcpStream) -> io::Result<()> {
    stream.set_nonblocking(true)?;
    stream.set_nodelay(true)?;
    #[cfg(unix)]
    {
        let fd = stream.as_raw_fd();
        let _ = os_sock::set_int_opt(fd, os_sock::SOL_SOCKET, os_sock::SO_KEEPALIVE, 1);
        #[cfg(any(target_os = "macos", target_os = "ios"))]
        let _ = os_sock::set_int_opt(fd, os_sock::SOL_SOCKET, os_sock::SO_NOSIGPIPE, 1);
    }
    #[cfg(windows)]
    {
        let s = stream.as_raw_socket() as usize;
        let _ = os_sock::set_int_opt(s, os_sock::SOL_SOCKET, os_sock::SO_KEEPALIVE, 1);
    }
    Ok(())
}

fn connect_ipv4_interruptible(
    ip: Ipv4Addr,
    port: u16,
    timeout: Duration,
    cancel_flag: Option<&AtomicBool>,
    secondary_cancel_flag: Option<&AtomicBool>,
) -> io::Result<TcpStream> {
    let is_cancelled = || {
        cancel_flag.is_some_and(|f| f.load(Ordering::Acquire))
            || secondary_cancel_flag.is_some_and(|f| f.load(Ordering::Acquire))
    };
    if is_cancelled() {
        return Err(io::Error::new(ErrorKind::Interrupted, "cancelled"));
    }

    #[cfg(unix)]
    {
        let fd = unsafe { os_sock::socket(os_sock::AF_INET, os_sock::SOCK_STREAM, 0) };
        if fd < 0 {
            return Err(io::Error::last_os_error());
        }
        if let Err(err) = os_sock::set_nonblocking(fd, true) {
            unsafe { os_sock::close(fd) };
            return Err(err);
        }
        let addr = os_sock::SockAddrIn::from_ipv4(ip, port);
        let rc = unsafe {
            os_sock::connect(
                fd,
                (&addr as *const os_sock::SockAddrIn).cast(),
                core::mem::size_of::<os_sock::SockAddrIn>() as u32,
            )
        };
        if rc != 0 {
            let err = io::Error::last_os_error();
            if err.raw_os_error() != Some(os_sock::EINPROGRESS) {
                unsafe { os_sock::close(fd) };
                return Err(err);
            }
            let deadline = Instant::now() + timeout;
            loop {
                if is_cancelled() {
                    unsafe { os_sock::close(fd) };
                    return Err(io::Error::new(ErrorKind::Interrupted, "cancelled"));
                }
                let now = Instant::now();
                if now >= deadline {
                    unsafe { os_sock::close(fd) };
                    return Err(io::Error::new(ErrorKind::TimedOut, "connect_timeout"));
                }
                let slice = (deadline - now).min(Duration::from_millis(CONNECT_POLL_SLICE_MS));
                let revents = match os_sock::wait_poll(fd, os_sock::POLLOUT, slice) {
                    Ok(r) => r,
                    Err(e) => {
                        unsafe { os_sock::close(fd) };
                        return Err(e);
                    }
                };
                if revents == 0 {
                    continue;
                }
                let mut so_error: i32 = 0;
                let mut opt_len: u32 = core::mem::size_of::<i32>() as u32;
                let gso = unsafe {
                    os_sock::getsockopt(
                        fd,
                        os_sock::SOL_SOCKET,
                        os_sock::SO_ERROR,
                        (&mut so_error as *mut i32).cast(),
                        &mut opt_len,
                    )
                };
                if gso != 0 {
                    let e = io::Error::last_os_error();
                    unsafe { os_sock::close(fd) };
                    return Err(e);
                }
                if so_error != 0 {
                    unsafe { os_sock::close(fd) };
                    return Err(io::Error::from_raw_os_error(so_error));
                }
                if (revents & (os_sock::POLLERR | os_sock::POLLHUP | os_sock::POLLNVAL)) != 0 {
                    unsafe { os_sock::close(fd) };
                    return Err(io::Error::new(
                        ErrorKind::ConnectionAborted,
                        "tcp_connect_failed",
                    ));
                }
                break;
            }
        }
        // SAFETY: `fd` is a freshly created, connected socket transferred to `TcpStream`.
        Ok(unsafe { TcpStream::from_raw_fd(fd) })
    }

    #[cfg(windows)]
    {
        // Ensure WSAStartup is initialized by `std`.
        let _ = StdUdpSocket::bind(SocketAddr::new(IpAddr::V4(Ipv4Addr::UNSPECIFIED), 0));
        let s = unsafe {
            os_sock::socket(os_sock::AF_INET, os_sock::SOCK_STREAM, os_sock::IPPROTO_TCP)
        };
        if s == os_sock::INVALID_SOCKET {
            return Err(io::Error::from_raw_os_error(unsafe {
                os_sock::WSAGetLastError()
            }));
        }
        if let Err(err) = os_sock::set_nonblocking(s, true) {
            unsafe { os_sock::closesocket(s) };
            return Err(err);
        }
        let addr = os_sock::SockAddrIn::from_ipv4(ip, port);
        let rc = unsafe {
            os_sock::connect(
                s,
                (&addr as *const os_sock::SockAddrIn).cast(),
                core::mem::size_of::<os_sock::SockAddrIn>() as i32,
            )
        };
        if rc != 0 {
            let code = unsafe { os_sock::WSAGetLastError() };
            if code != os_sock::WSAEWOULDBLOCK && code != os_sock::WSAEINPROGRESS {
                unsafe { os_sock::closesocket(s) };
                return Err(io::Error::from_raw_os_error(code));
            }
            let deadline = Instant::now() + timeout;
            loop {
                if is_cancelled() {
                    unsafe { os_sock::closesocket(s) };
                    return Err(io::Error::new(ErrorKind::Interrupted, "cancelled"));
                }
                let now = Instant::now();
                if now >= deadline {
                    unsafe { os_sock::closesocket(s) };
                    return Err(io::Error::new(ErrorKind::TimedOut, "connect_timeout"));
                }
                let slice = (deadline - now).min(Duration::from_millis(CONNECT_POLL_SLICE_MS));
                let (_, writable, except) = match os_sock::wait_select(s, false, true, true, slice)
                {
                    Ok(res) => res,
                    Err(e) => {
                        unsafe { os_sock::closesocket(s) };
                        return Err(e);
                    }
                };
                if !writable && !except {
                    continue;
                }
                let mut so_error: i32 = 0;
                let mut opt_len: i32 = core::mem::size_of::<i32>() as i32;
                let gso = unsafe {
                    os_sock::getsockopt(
                        s,
                        os_sock::SOL_SOCKET,
                        os_sock::SO_ERROR,
                        (&mut so_error as *mut i32).cast(),
                        &mut opt_len,
                    )
                };
                if gso != 0 {
                    let e = io::Error::from_raw_os_error(unsafe { os_sock::WSAGetLastError() });
                    unsafe { os_sock::closesocket(s) };
                    return Err(e);
                }
                if so_error != 0 {
                    unsafe { os_sock::closesocket(s) };
                    return Err(io::Error::from_raw_os_error(so_error));
                }
                if except {
                    unsafe { os_sock::closesocket(s) };
                    return Err(io::Error::new(
                        ErrorKind::ConnectionAborted,
                        "tcp_connect_failed",
                    ));
                }
                break;
            }
        }
        // SAFETY: `s` is a freshly created, connected socket transferred to `TcpStream`.
        Ok(unsafe { TcpStream::from_raw_socket(s as RawSocket) })
    }
}

#[derive(Debug)]
pub struct TcpByteIo {
    stream: TcpStream,
    peer: SocketAddr,
    bytes_read: Arc<AtomicU64>,
    bytes_written: Arc<AtomicU64>,
    cancelled: bool,
}

impl TcpByteIo {
    pub fn connect(peer: SocketAddr, allow_loopback: bool, timeout: Duration) -> io::Result<Self> {
        validate_peer(peer, allow_loopback)?;
        Self::from_stream(TcpStream::connect_timeout(&peer, timeout)?, peer)
    }

    /// Connects to a validated LAN peer while polling in <=50 ms slices so
    /// either cancel flag aborts promptly.
    pub fn connect_interruptible(
        peer: SocketAddr,
        allow_loopback: bool,
        timeout: Duration,
        cancel_flag: Option<&AtomicBool>,
        secondary_cancel_flag: Option<&AtomicBool>,
    ) -> io::Result<Self> {
        validate_peer(peer, allow_loopback)?;
        let stream = match peer.ip() {
            IpAddr::V4(ipv4) => connect_ipv4_interruptible(
                ipv4,
                peer.port(),
                timeout,
                cancel_flag,
                secondary_cancel_flag,
            )?,
            IpAddr::V6(_) => {
                if cancel_flag.is_some_and(|f| f.load(Ordering::Acquire))
                    || secondary_cancel_flag.is_some_and(|f| f.load(Ordering::Acquire))
                {
                    return Err(io::Error::new(ErrorKind::Interrupted, "cancelled"));
                }
                TcpStream::connect_timeout(&peer, timeout)?
            }
        };
        Self::from_stream(stream, peer)
    }

    fn from_stream(stream: TcpStream, peer: SocketAddr) -> io::Result<Self> {
        configure_tcp_stream(&stream)?;
        Ok(Self {
            stream,
            peer,
            bytes_read: Arc::new(AtomicU64::new(0)),
            bytes_written: Arc::new(AtomicU64::new(0)),
            cancelled: false,
        })
    }

    #[must_use]
    pub const fn peer(&self) -> SocketAddr {
        self.peer
    }

    #[must_use]
    pub fn peer_ip(&self) -> String {
        self.peer.ip().to_string()
    }

    #[must_use]
    pub const fn peer_port(&self) -> u16 {
        self.peer.port()
    }

    #[must_use]
    pub fn bytes_read(&self) -> u64 {
        self.bytes_read.load(Ordering::Relaxed)
    }

    #[must_use]
    pub fn bytes_written(&self) -> u64 {
        self.bytes_written.load(Ordering::Relaxed)
    }

    #[must_use]
    pub fn bytes_read_counter(&self) -> Arc<AtomicU64> {
        Arc::clone(&self.bytes_read)
    }

    #[must_use]
    pub fn bytes_written_counter(&self) -> Arc<AtomicU64> {
        Arc::clone(&self.bytes_written)
    }

    /// Clones the underlying `TcpStream` handle for safe cross-thread `shutdown`.
    pub fn try_clone_stream(&self) -> io::Result<TcpStream> {
        self.stream.try_clone()
    }

    #[must_use]
    pub const fn is_cancelled(&self) -> bool {
        self.cancelled
    }

    #[must_use]
    pub fn raw_handle(&self) -> RawSocketHandle {
        #[cfg(unix)]
        {
            self.stream.as_raw_fd()
        }
        #[cfg(windows)]
        {
            self.stream.as_raw_socket()
        }
    }

    pub fn set_nodelay(&self, nodelay: bool) -> io::Result<()> {
        set_tcp_nodelay(&self.stream, nodelay)
    }

    pub fn set_read_write_timeouts(
        &self,
        read_timeout: Option<Duration>,
        write_timeout: Option<Duration>,
    ) -> io::Result<()> {
        set_read_write_timeouts(&self.stream, read_timeout, write_timeout)
    }

    pub fn set_buffers(&self, sndbuf_bytes: usize, rcvbuf_bytes: usize) -> io::Result<()> {
        set_send_recv_buffers(self.raw_handle(), sndbuf_bytes, rcvbuf_bytes)
    }

    pub fn set_keepalive(&self, keepalive: bool) -> io::Result<()> {
        set_socket_keepalive(self.raw_handle(), keepalive)
    }

    pub fn wait_readable(&self, timeout: Duration) -> io::Result<bool> {
        wait_readable(self.raw_handle(), timeout)
    }

    pub fn wait_writable(&self, timeout: Duration) -> io::Result<bool> {
        wait_writable(self.raw_handle(), timeout)
    }

    /// Wakes I/O that is waiting on the same socket, without closing its fd.
    pub fn shutdown_for_interrupt(&self) -> io::Result<()> {
        self.stream.shutdown(Shutdown::Both)
    }
}

impl ByteIo for TcpByteIo {
    fn read(&mut self, destination: &mut [u8]) -> IoResult {
        if self.cancelled {
            return IoResult::closed();
        }
        if destination.is_empty() {
            return IoResult::would_block();
        }
        match retry_interrupted(|| self.stream.read(destination)) {
            Ok(0) => IoResult::closed(),
            Ok(count) => {
                self.bytes_read.fetch_add(count as u64, Ordering::Relaxed);
                IoResult::ok(count)
            }
            Err(error) if error.kind() == ErrorKind::WouldBlock => IoResult::would_block(),
            Err(_) if self.cancelled => IoResult::closed(),
            Err(_) => IoResult::error(),
        }
    }

    fn write(&mut self, source: &[u8]) -> IoResult {
        if self.cancelled {
            return IoResult::closed();
        }
        if source.is_empty() {
            return IoResult::ok(0);
        }
        match retry_interrupted(|| self.stream.write(source)) {
            Ok(0) => IoResult::would_block(),
            Ok(count) => {
                self.bytes_written
                    .fetch_add(count as u64, Ordering::Relaxed);
                IoResult::ok(count)
            }
            Err(error) if error.kind() == ErrorKind::WouldBlock => IoResult::would_block(),
            Err(_) if self.cancelled => IoResult::closed(),
            Err(_) => IoResult::error(),
        }
    }

    fn cancel(&mut self) {
        if !self.cancelled {
            self.cancelled = true;
            let _ = self.shutdown_for_interrupt();
        }
    }
}

#[derive(Debug)]
pub struct TcpListener {
    socket: StdTcpListener,
    allow_loopback: bool,
}

impl TcpListener {
    pub fn bind(local: SocketAddr, allow_loopback: bool) -> io::Result<Self> {
        let socket = StdTcpListener::bind(local)?;
        socket.set_nonblocking(true)?;
        Ok(Self {
            socket,
            allow_loopback,
        })
    }

    /// Binds a non-blocking TCP listener with explicit `SO_REUSEADDR` (POSIX)
    /// or `SO_EXCLUSIVEADDRUSE` (Windows), matching `lan_socket.cpp`.
    pub fn bind_with_reuse(local: SocketAddr, allow_loopback: bool) -> io::Result<Self> {
        let IpAddr::V4(ipv4) = local.ip() else {
            return Self::bind(local, allow_loopback);
        };
        #[cfg(unix)]
        {
            let fd = unsafe { os_sock::socket(os_sock::AF_INET, os_sock::SOCK_STREAM, 0) };
            if fd < 0 {
                return Err(io::Error::last_os_error());
            }
            let _ = os_sock::set_int_opt(fd, os_sock::SOL_SOCKET, os_sock::SO_REUSEADDR, 1);
            let addr = os_sock::SockAddrIn::from_ipv4(ipv4, local.port());
            if unsafe {
                os_sock::bind(
                    fd,
                    (&addr as *const os_sock::SockAddrIn).cast(),
                    core::mem::size_of::<os_sock::SockAddrIn>() as u32,
                )
            } != 0
            {
                let err = io::Error::last_os_error();
                unsafe { os_sock::close(fd) };
                return Err(err);
            }
            if unsafe { os_sock::listen(fd, 16) } != 0 {
                let err = io::Error::last_os_error();
                unsafe { os_sock::close(fd) };
                return Err(err);
            }
            if let Err(err) = os_sock::set_nonblocking(fd, true) {
                unsafe { os_sock::close(fd) };
                return Err(err);
            }
            let socket = unsafe { StdTcpListener::from_raw_fd(fd) };
            Ok(Self {
                socket,
                allow_loopback,
            })
        }
        #[cfg(windows)]
        {
            let _ = StdUdpSocket::bind(SocketAddr::new(IpAddr::V4(Ipv4Addr::UNSPECIFIED), 0));
            let s = unsafe {
                os_sock::socket(os_sock::AF_INET, os_sock::SOCK_STREAM, os_sock::IPPROTO_TCP)
            };
            if s == os_sock::INVALID_SOCKET {
                return Err(io::Error::from_raw_os_error(unsafe {
                    os_sock::WSAGetLastError()
                }));
            }
            let _ = os_sock::set_int_opt(s, os_sock::SOL_SOCKET, os_sock::SO_EXCLUSIVEADDRUSE, 1);
            let addr = os_sock::SockAddrIn::from_ipv4(ipv4, local.port());
            if unsafe {
                os_sock::bind(
                    s,
                    (&addr as *const os_sock::SockAddrIn).cast(),
                    core::mem::size_of::<os_sock::SockAddrIn>() as i32,
                )
            } != 0
            {
                let err = io::Error::from_raw_os_error(unsafe { os_sock::WSAGetLastError() });
                unsafe { os_sock::closesocket(s) };
                return Err(err);
            }
            if unsafe { os_sock::listen(s, 16) } != 0 {
                let err = io::Error::from_raw_os_error(unsafe { os_sock::WSAGetLastError() });
                unsafe { os_sock::closesocket(s) };
                return Err(err);
            }
            if let Err(err) = os_sock::set_nonblocking(s, true) {
                unsafe { os_sock::closesocket(s) };
                return Err(err);
            }
            let socket = unsafe { StdTcpListener::from_raw_socket(s as RawSocket) };
            Ok(Self {
                socket,
                allow_loopback,
            })
        }
    }

    pub fn local_addr(&self) -> io::Result<SocketAddr> {
        self.socket.local_addr()
    }

    #[must_use]
    pub fn raw_handle(&self) -> RawSocketHandle {
        #[cfg(unix)]
        {
            self.socket.as_raw_fd()
        }
        #[cfg(windows)]
        {
            self.socket.as_raw_socket()
        }
    }

    pub fn wait_readable(&self, timeout: Duration) -> io::Result<bool> {
        wait_readable(self.raw_handle(), timeout)
    }

    pub fn accept(&self) -> io::Result<Option<TcpByteIo>> {
        for _ in 0..MAX_REJECTED_PEERS_PER_POLL {
            match retry_interrupted(|| self.socket.accept()) {
                Ok((stream, peer)) if validate_peer(peer, self.allow_loopback).is_ok() => {
                    return TcpByteIo::from_stream(stream, peer).map(Some);
                }
                Ok(_) => {}
                Err(error) if error.kind() == ErrorKind::WouldBlock => return Ok(None),
                Err(error) => return Err(error),
            }
        }
        Ok(None)
    }
}

#[derive(Debug)]
pub struct UdpSocket {
    socket: StdUdpSocket,
    allow_loopback: bool,
}

impl UdpSocket {
    pub fn bind(local: SocketAddr, broadcast: bool, allow_loopback: bool) -> io::Result<Self> {
        let socket = StdUdpSocket::bind(local)?;
        socket.set_nonblocking(true)?;
        socket.set_broadcast(broadcast)?;
        Ok(Self {
            socket,
            allow_loopback,
        })
    }

    /// Binds a non-blocking UDP socket with `SO_REUSEADDR` (for broadcast sockets
    /// on Windows, all sockets on POSIX), optional 4 MiB / 2 MiB buffer enlargement,
    /// and `SIO_UDP_CONNRESET = FALSE` on Windows.
    pub fn bind_with_options(
        local: SocketAddr,
        broadcast: bool,
        allow_loopback: bool,
        enlarge_buffers: bool,
    ) -> io::Result<Self> {
        let IpAddr::V4(ipv4) = local.ip() else {
            let sock = Self::bind(local, broadcast, allow_loopback)?;
            if enlarge_buffers {
                let _ =
                    sock.set_buffers(ENLARGED_SOCKET_BUFFER_BYTES, ENLARGED_SOCKET_BUFFER_BYTES);
            }
            return Ok(sock);
        };
        #[cfg(unix)]
        {
            let fd = unsafe { os_sock::socket(os_sock::AF_INET, os_sock::SOCK_DGRAM, 0) };
            if fd < 0 {
                return Err(io::Error::last_os_error());
            }
            let _ = os_sock::set_int_opt(fd, os_sock::SOL_SOCKET, os_sock::SO_REUSEADDR, 1);
            if broadcast {
                let _ = os_sock::set_int_opt(fd, os_sock::SOL_SOCKET, os_sock::SO_BROADCAST, 1);
            }
            if enlarge_buffers {
                let _ = set_send_recv_buffers(
                    fd,
                    ENLARGED_SOCKET_BUFFER_BYTES,
                    ENLARGED_SOCKET_BUFFER_BYTES,
                );
            }
            let addr = os_sock::SockAddrIn::from_ipv4(ipv4, local.port());
            if unsafe {
                os_sock::bind(
                    fd,
                    (&addr as *const os_sock::SockAddrIn).cast(),
                    core::mem::size_of::<os_sock::SockAddrIn>() as u32,
                )
            } != 0
            {
                let err = io::Error::last_os_error();
                unsafe { os_sock::close(fd) };
                return Err(err);
            }
            if let Err(err) = os_sock::set_nonblocking(fd, true) {
                unsafe { os_sock::close(fd) };
                return Err(err);
            }
            let socket = unsafe { StdUdpSocket::from_raw_fd(fd) };
            Ok(Self {
                socket,
                allow_loopback,
            })
        }
        #[cfg(windows)]
        {
            let _ = StdUdpSocket::bind(SocketAddr::new(IpAddr::V4(Ipv4Addr::UNSPECIFIED), 0));
            let s = unsafe {
                os_sock::socket(os_sock::AF_INET, os_sock::SOCK_DGRAM, os_sock::IPPROTO_UDP)
            };
            if s == os_sock::INVALID_SOCKET {
                return Err(io::Error::from_raw_os_error(unsafe {
                    os_sock::WSAGetLastError()
                }));
            }
            let opt = if broadcast {
                os_sock::SO_REUSEADDR
            } else {
                os_sock::SO_EXCLUSIVEADDRUSE
            };
            let _ = os_sock::set_int_opt(s, os_sock::SOL_SOCKET, opt, 1);
            if broadcast {
                let _ = os_sock::set_int_opt(s, os_sock::SOL_SOCKET, os_sock::SO_BROADCAST, 1);
            }
            let mut new_behavior: i32 = 0;
            let mut bytes_returned: u32 = 0;
            let _ = unsafe {
                os_sock::WSAIoctl(
                    s,
                    os_sock::SIO_UDP_CONNRESET,
                    (&mut new_behavior as *mut i32).cast(),
                    core::mem::size_of::<i32>() as u32,
                    core::ptr::null_mut(),
                    0,
                    &mut bytes_returned,
                    core::ptr::null_mut(),
                    core::ptr::null_mut(),
                )
            };
            if enlarge_buffers {
                let _ = set_send_recv_buffers(
                    s as RawSocket,
                    ENLARGED_SOCKET_BUFFER_BYTES,
                    ENLARGED_SOCKET_BUFFER_BYTES,
                );
            }
            let addr = os_sock::SockAddrIn::from_ipv4(ipv4, local.port());
            if unsafe {
                os_sock::bind(
                    s,
                    (&addr as *const os_sock::SockAddrIn).cast(),
                    core::mem::size_of::<os_sock::SockAddrIn>() as i32,
                )
            } != 0
            {
                let err = io::Error::from_raw_os_error(unsafe { os_sock::WSAGetLastError() });
                unsafe { os_sock::closesocket(s) };
                return Err(err);
            }
            if let Err(err) = os_sock::set_nonblocking(s, true) {
                unsafe { os_sock::closesocket(s) };
                return Err(err);
            }
            let socket = unsafe { StdUdpSocket::from_raw_socket(s as RawSocket) };
            Ok(Self {
                socket,
                allow_loopback,
            })
        }
    }

    pub fn local_addr(&self) -> io::Result<SocketAddr> {
        self.socket.local_addr()
    }

    #[must_use]
    pub fn raw_handle(&self) -> RawSocketHandle {
        #[cfg(unix)]
        {
            self.socket.as_raw_fd()
        }
        #[cfg(windows)]
        {
            self.socket.as_raw_socket()
        }
    }

    pub fn set_buffers(&self, sndbuf_bytes: usize, rcvbuf_bytes: usize) -> io::Result<()> {
        set_send_recv_buffers(self.raw_handle(), sndbuf_bytes, rcvbuf_bytes)
    }

    pub fn wait_readable(&self, timeout: Duration) -> io::Result<bool> {
        wait_readable(self.raw_handle(), timeout)
    }

    pub fn shutdown_for_interrupt(&self) {
        shutdown_raw_socket_for_interrupt(self.raw_handle());
    }

    pub fn send_to(&self, datagram: &[u8], peer: SocketAddr) -> io::Result<usize> {
        validate_peer(peer, self.allow_loopback)?;
        retry_interrupted(|| self.socket.send_to(datagram, peer))
    }

    pub fn send_limited_broadcast(&self, datagram: &[u8], port: u16) -> io::Result<usize> {
        if port == 0 {
            return Err(io::Error::new(
                ErrorKind::InvalidInput,
                "invalid broadcast port",
            ));
        }
        let destination = SocketAddr::new(IpAddr::V4(Ipv4Addr::BROADCAST), port);
        retry_interrupted(|| self.socket.send_to(datagram, destination))
    }

    pub fn recv_from(&self, buffer: &mut [u8]) -> io::Result<Option<(usize, SocketAddr)>> {
        for _ in 0..MAX_REJECTED_PEERS_PER_POLL {
            match retry_interrupted(|| self.socket.recv_from(buffer)) {
                Ok((count, peer)) if validate_peer(peer, self.allow_loopback).is_ok() => {
                    return Ok(Some((count, peer)));
                }
                Ok(_) => {}
                Err(error) if error.kind() == ErrorKind::WouldBlock => return Ok(None),
                #[cfg(windows)]
                Err(error) if error.kind() == ErrorKind::ConnectionReset => {}
                Err(error) => return Err(error),
            }
        }
        Ok(None)
    }
}
