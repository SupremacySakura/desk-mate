//! Minimal macOS (Darwin) `libSystem` FFI bindings and verified ABI layouts.
//!
//! All `unsafe extern "C"` declarations for libc/BPF/ifaddrs/libproc live here.
//! Constants and struct layouts are verified against the macOS SDK headers on
//! both `arm64` and `x86_64` (see unit tests and C ABI verification).

use std::ffi::{c_char, c_int, c_short, c_uchar, c_uint, c_ulong, c_void, CStr, CString};
use std::io;
use std::net::Ipv4Addr;

// ---- Errno constants (Darwin) ----
pub const EINTR: c_int = 4;
pub const ENOENT: c_int = 2;
pub const EBUSY: c_int = 16;
pub const EAGAIN: c_int = 35;
pub const EWOULDBLOCK: c_int = 35;

// ---- fcntl / open constants (Darwin) ----
pub const O_RDWR: c_int = 0x2;
pub const O_NONBLOCK: c_int = 0x4;
pub const O_CLOEXEC: c_int = 0x0100_0000;
pub const F_GETFL: c_int = 3;
pub const F_SETFL: c_int = 4;

// ---- Signal constants (Darwin) ----
pub const SIGINT: c_int = 2;
pub const SIGPIPE: c_int = 13;
pub const SIGTERM: c_int = 15;
pub const SIG_IGN: usize = 1;

// ---- poll constants (Darwin) ----
pub const POLLIN: c_short = 0x0001;
pub const POLLERR: c_short = 0x0008;
pub const POLLHUP: c_short = 0x0010;
pub const POLLNVAL: c_short = 0x0020;

// ---- Socket / Address family constants (Darwin) ----
pub const AF_INET: u8 = 2;
pub const AF_LINK: u8 = 18;
pub const IFF_UP: c_uint = 0x1;
pub const IFNAMSIZ: usize = 16;

// ---- BPF ioctl constants (Darwin net/bpf.h) ----
pub const BIOCGBLEN: c_ulong = 0x4004_4266;
pub const BIOCSBLEN: c_ulong = 0xc004_4266;
pub const BIOCSETIF: c_ulong = 0x8020_426c;
pub const BIOCPROMISC: c_ulong = 0x2000_4269;
pub const BIOCIMMEDIATE: c_ulong = 0x8004_4270;
pub const BIOCSSEESENT: c_ulong = 0x8004_4277;
pub const BIOCSHDRCMPLT: c_ulong = 0x8004_4275;
pub const BPF_ALIGNMENT: usize = 4;

/// On macOS XNU, `struct bpf_hdr` has 18 bytes of real fields (`timeval32` 8 +
/// `bh_caplen` 4 + `bh_datalen` 4 + `bh_hdrlen` 2), while C alignment pads
/// `sizeof(struct bpf_hdr)` to 20 bytes.
pub const BPF_HDR_MIN_LEN: usize = 18;
#[allow(dead_code)]
pub const BPF_HDR_SIZEOF: usize = 20;

/// Verified `struct timeval` layout on 64-bit Darwin (`long tv_sec; int tv_usec;`).
#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct Timeval {
    pub tv_sec: i64,
    pub tv_usec: i32,
}

/// Verified `struct pollfd` layout on Darwin.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct PollFd {
    pub fd: c_int,
    pub events: c_short,
    pub revents: c_short,
}

/// Verified `struct ifreq` layout on Darwin (32 bytes, `ifr_name` at offset 0).
#[repr(C)]
#[derive(Clone, Copy)]
pub struct IfReq {
    pub ifr_name: [c_char; IFNAMSIZ],
    pub ifr_ifru: [u8; 16],
}

impl Default for IfReq {
    fn default() -> Self {
        Self {
            ifr_name: [0; IFNAMSIZ],
            ifr_ifru: [0; 16],
        }
    }
}

/// Verified `struct sockaddr` prefix on Darwin.
#[repr(C)]
pub struct SockAddr {
    pub sa_len: u8,
    pub sa_family: u8,
    pub sa_data: [c_char; 14],
}

/// Verified `struct sockaddr_in` on Darwin (16 bytes).
#[repr(C)]
#[derive(Clone, Copy)]
pub struct SockAddrIn {
    pub sin_len: u8,
    pub sin_family: u8,
    pub sin_port: u16,
    pub sin_addr: [u8; 4],
    pub sin_zero: [u8; 8],
}

/// Verified `struct ifaddrs` on 64-bit Darwin (56 bytes).
#[repr(C)]
pub struct IfAddrs {
    pub ifa_next: *mut IfAddrs,
    pub ifa_name: *mut c_char,
    pub ifa_flags: c_uint,
    pub ifa_addr: *mut SockAddr,
    pub ifa_netmask: *mut SockAddr,
    pub ifa_dstaddr: *mut SockAddr,
    pub ifa_data: *mut c_void,
}

extern "C" {
    pub fn __error() -> *mut c_int;
    pub fn geteuid() -> c_uint;
    pub fn getpid() -> c_int;
    pub fn getpeereid(socket: c_int, euid: *mut c_uint, egid: *mut c_uint) -> c_int;
    pub fn chown(path: *const c_char, owner: c_uint, group: c_uint) -> c_int;
    pub fn signal(sig: c_int, handler: usize) -> usize;

    pub fn open(path: *const c_char, oflag: c_int, ...) -> c_int;
    pub fn close(fd: c_int) -> c_int;
    pub fn read(fd: c_int, buf: *mut c_void, count: usize) -> isize;
    pub fn write(fd: c_int, buf: *const c_void, count: usize) -> isize;
    pub fn fcntl(fd: c_int, cmd: c_int, ...) -> c_int;
    pub fn ioctl(fd: c_int, request: c_ulong, ...) -> c_int;
    pub fn poll(fds: *mut PollFd, nfds: c_uint, timeout: c_int) -> c_int;

    pub fn if_nametoindex(ifname: *const c_char) -> c_uint;
    pub fn getifaddrs(ifap: *mut *mut IfAddrs) -> c_int;
    pub fn freeifaddrs(ifa: *mut IfAddrs);

    pub fn proc_listallpids(buffer: *mut c_void, buffersize: c_int) -> c_int;
    pub fn proc_name(pid: c_int, buffer: *mut c_void, buffersize: u32) -> c_int;
}

pub fn last_errno() -> c_int {
    unsafe { *__error() }
}

pub fn last_io_error() -> io::Error {
    io::Error::from_raw_os_error(last_errno())
}

pub fn current_euid() -> u32 {
    unsafe { geteuid() }
}

pub fn current_pid() -> i32 {
    unsafe { getpid() }
}

pub fn peer_uid(fd: c_int) -> Option<u32> {
    let mut uid: c_uint = u32::MAX;
    let mut gid: c_uint = u32::MAX;
    let rc = unsafe { getpeereid(fd, &mut uid, &mut gid) };
    if rc == 0 {
        Some(uid)
    } else {
        None
    }
}

pub fn chown_path(path: &str, owner: u32, group: u32) -> bool {
    let Ok(cpath) = CString::new(path) else {
        return false;
    };
    unsafe { chown(cpath.as_ptr(), owner, group) == 0 }
}

pub fn ignore_sigpipe() {
    unsafe {
        signal(SIGPIPE, SIG_IGN);
    }
}

pub fn install_signal_handler(sig: c_int, handler: extern "C" fn(c_int)) {
    unsafe {
        signal(sig, handler as *const () as usize);
    }
}

pub fn if_exists(name: &str) -> bool {
    let Ok(cname) = CString::new(name) else {
        return false;
    };
    unsafe { if_nametoindex(cname.as_ptr()) != 0 }
}

pub fn poll_readable(fd: c_int, timeout_ms: c_int) -> Result<c_short, io::Error> {
    let mut pfd = PollFd {
        fd,
        events: POLLIN,
        revents: 0,
    };
    let rc = unsafe { poll(&mut pfd, 1, timeout_ms) };
    if rc == 0 {
        return Ok(0);
    }
    if rc < 0 {
        let e = last_errno();
        if e == EINTR {
            return Ok(0);
        }
        return Err(io::Error::from_raw_os_error(e));
    }
    Ok(pfd.revents)
}

pub fn set_nonblocking(fd: c_int) {
    let flags = unsafe { fcntl(fd, F_GETFL, 0) };
    if flags >= 0 {
        unsafe {
            fcntl(fd, F_SETFL, flags | O_NONBLOCK);
        }
    }
}

pub fn open_bpf_device() -> Result<c_int, io::Error> {
    let mut last_err = io::Error::from_raw_os_error(ENOENT);
    for i in 0..256 {
        let path = format!("/dev/bpf{}", i);
        let Ok(cpath) = CString::new(path) else {
            continue;
        };
        let fd = unsafe { open(cpath.as_ptr(), O_RDWR | O_CLOEXEC) };
        if fd >= 0 {
            return Ok(fd);
        }
        let e = last_errno();
        last_err = io::Error::from_raw_os_error(e);
        if e == EBUSY {
            continue;
        }
        if e == ENOENT {
            break;
        }
    }
    Err(last_err)
}

pub fn ioctl_u32(fd: c_int, request: c_ulong, val: &mut u32) -> io::Result<()> {
    let rc = unsafe { ioctl(fd, request, val as *mut u32) };
    if rc == 0 {
        Ok(())
    } else {
        Err(last_io_error())
    }
}

pub fn ioctl_void(fd: c_int, request: c_ulong) -> io::Result<()> {
    let rc = unsafe { ioctl(fd, request, std::ptr::null_mut::<c_void>()) };
    if rc == 0 {
        Ok(())
    } else {
        Err(last_io_error())
    }
}

pub fn ioctl_set_if(fd: c_int, ifname: &str) -> io::Result<()> {
    let mut ifr = IfReq::default();
    let bytes = ifname.as_bytes();
    let copy_len = bytes.len().min(IFNAMSIZ - 1);
    for (i, &b) in bytes[..copy_len].iter().enumerate() {
        ifr.ifr_name[i] = b as c_char;
    }
    let rc = unsafe { ioctl(fd, BIOCSETIF, &mut ifr as *mut IfReq) };
    if rc == 0 {
        Ok(())
    } else {
        Err(last_io_error())
    }
}

/// Safe wrapper around `getifaddrs` snapshot entries.
pub struct InterfaceAddrSnapshot {
    pub name: String,
    pub flags: u32,
    pub ipv4: Option<Ipv4Addr>,
    pub netmask: Option<Ipv4Addr>,
    pub link_mac: Option<[u8; 6]>,
}

pub fn snapshot_ifaddrs() -> Vec<InterfaceAddrSnapshot> {
    let mut result = Vec::new();
    let mut ifap: *mut IfAddrs = std::ptr::null_mut();
    let rc = unsafe { getifaddrs(&mut ifap) };
    if rc != 0 || ifap.is_null() {
        return result;
    }

    struct Guard(*mut IfAddrs);
    impl Drop for Guard {
        fn drop(&mut self) {
            unsafe { freeifaddrs(self.0) };
        }
    }
    let _guard = Guard(ifap);

    let mut cur = ifap;
    while !cur.is_null() {
        unsafe {
            let ifa = &*cur;
            if !ifa.ifa_name.is_null() && !ifa.ifa_addr.is_null() {
                let name = CStr::from_ptr(ifa.ifa_name)
                    .to_string_lossy()
                    .into_owned();
                let sa_family = (*ifa.ifa_addr).sa_family;
                let mut entry = InterfaceAddrSnapshot {
                    name,
                    flags: ifa.ifa_flags,
                    ipv4: None,
                    netmask: None,
                    link_mac: None,
                };
                if sa_family == AF_INET {
                    let sin = &*(ifa.ifa_addr as *const SockAddrIn);
                    entry.ipv4 = Some(Ipv4Addr::from(sin.sin_addr));
                    if !ifa.ifa_netmask.is_null() && (*ifa.ifa_netmask).sa_family == AF_INET {
                        let nm = &*(ifa.ifa_netmask as *const SockAddrIn);
                        entry.netmask = Some(Ipv4Addr::from(nm.sin_addr));
                    }
                    result.push(entry);
                } else if sa_family == AF_LINK {
                    let raw = ifa.ifa_addr as *const u8;
                    let sdl_len = *raw as usize;
                    let sdl_nlen = *raw.add(5) as usize;
                    let sdl_alen = *raw.add(6) as usize;
                    if sdl_alen == 6 {
                        let mac_off = 8usize.saturating_add(sdl_nlen);
                        if mac_off.saturating_add(6) <= sdl_len {
                            let mut mac = [0u8; 6];
                            std::ptr::copy_nonoverlapping(raw.add(mac_off), mac.as_mut_ptr(), 6);
                            let all_zero = mac.iter().all(|&b| b == 0);
                            if !all_zero && (mac[0] & 0x01) == 0 {
                                entry.link_mac = Some(mac);
                                result.push(entry);
                            }
                        }
                    }
                }
            }
            cur = ifa.ifa_next;
        }
    }
    result
}

/// Enumerates running process names via Darwin `libproc` (excluding self).
pub fn list_other_process_names() -> Vec<String> {
    let cap = unsafe { proc_listallpids(std::ptr::null_mut(), 0) };
    if cap <= 0 {
        return Vec::new();
    }
    let total_slots = (cap as usize).saturating_add(64);
    let mut pids = vec![0i32; total_slots];
    let byte_len = total_slots.saturating_mul(std::mem::size_of::<i32>());
    let Ok(byte_len_i32) = c_int::try_from(byte_len) else {
        return Vec::new();
    };
    let count = unsafe { proc_listallpids(pids.as_mut_ptr() as *mut c_void, byte_len_i32) };
    if count <= 0 {
        return Vec::new();
    }
    let self_pid = current_pid();
    let limit = (count as usize).min(pids.len());
    let mut names = Vec::new();
    let mut name_buf = [0 as c_uchar; 256];
    for &pid in &pids[..limit] {
        if pid <= 0 || pid == self_pid {
            continue;
        }
        name_buf.fill(0);
        let n = unsafe {
            proc_name(
                pid,
                name_buf.as_mut_ptr() as *mut c_void,
                name_buf.len() as u32,
            )
        };
        if n > 0 {
            let valid_len = (n as usize).min(name_buf.len());
            let end = name_buf[..valid_len]
                .iter()
                .position(|&b| b == 0)
                .unwrap_or(valid_len);
            if let Ok(s) = std::str::from_utf8(&name_buf[..end]) {
                names.push(s.to_string());
            }
        }
    }
    names
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::mem::{offset_of, size_of};

    #[test]
    fn darwin_abi_layouts_match_sdk() {
        assert_eq!(size_of::<Timeval>(), 16);
        assert_eq!(offset_of!(Timeval, tv_sec), 0);
        assert_eq!(offset_of!(Timeval, tv_usec), 8);

        assert_eq!(size_of::<PollFd>(), 8);
        assert_eq!(offset_of!(PollFd, fd), 0);
        assert_eq!(offset_of!(PollFd, events), 4);
        assert_eq!(offset_of!(PollFd, revents), 6);

        assert_eq!(size_of::<IfReq>(), 32);
        assert_eq!(offset_of!(IfReq, ifr_name), 0);

        assert_eq!(size_of::<SockAddr>(), 16);
        assert_eq!(offset_of!(SockAddr, sa_family), 1);

        assert_eq!(size_of::<SockAddrIn>(), 16);
        assert_eq!(offset_of!(SockAddrIn, sin_family), 1);
        assert_eq!(offset_of!(SockAddrIn, sin_port), 2);
        assert_eq!(offset_of!(SockAddrIn, sin_addr), 4);

        assert_eq!(size_of::<IfAddrs>(), 56);
        assert_eq!(offset_of!(IfAddrs, ifa_next), 0);
        assert_eq!(offset_of!(IfAddrs, ifa_name), 8);
        assert_eq!(offset_of!(IfAddrs, ifa_flags), 16);
        assert_eq!(offset_of!(IfAddrs, ifa_addr), 24);
        assert_eq!(offset_of!(IfAddrs, ifa_netmask), 32);
    }
}
