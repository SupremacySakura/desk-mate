//! macOS `feth` virtual Ethernet pair & `/dev/bpf*` bridge.

use crate::dhcp::{parse_ipv4_be, validate_direct_ipv4_lease, Ipv4Subnet};
use crate::rndis::{format_mac_address, MAX_ETHERNET_FRAME_SIZE, MIN_ETHERNET_FRAME_SIZE};
use crate::sys::{
    self, BIOCGBLEN, BIOCIMMEDIATE, BIOCPROMISC, BIOCSBLEN, BIOCSHDRCMPLT, BIOCSSEESENT,
    BPF_ALIGNMENT, BPF_HDR_MIN_LEN, EAGAIN, EINTR, EWOULDBLOCK, IFF_UP, POLLERR, POLLHUP,
    POLLIN, POLLNVAL,
};
use std::collections::HashSet;
use std::ffi::{c_int, c_void};
use std::fs;
use std::os::unix::fs::PermissionsExt;
use std::process::{Command, Stdio};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex, RwLock};

const IFCONFIG_PATH: &str = "/sbin/ifconfig";
const IPCONFIG_PATH: &str = "/usr/sbin/ipconfig";

static TRACKING_MUTEX: Mutex<()> = Mutex::new(());

pub fn is_valid_feth_name(name: &str) -> bool {
    let bytes = name.as_bytes();
    if bytes.len() < 5 || bytes.len() > 12 {
        return false;
    }
    if !bytes.starts_with(b"feth") {
        return false;
    }
    bytes[4..].iter().all(|b| b.is_ascii_digit())
}

#[inline]
pub fn bpf_wordalign(x: usize) -> usize {
    (x.saturating_add(BPF_ALIGNMENT - 1)) & !(BPF_ALIGNMENT - 1)
}

/// Parses raw bytes returned by `read()` on a macOS `/dev/bpf*` descriptor into
/// Ethernet II frames, appending decoded frames to `frames_out` and returning
/// the number of frames appended. Correctly handles XNU's 18-byte `bh_hdrlen`
/// (where C struct padding makes `sizeof(struct bpf_hdr) == 20`).
pub fn parse_bpf_read_buffer(raw: &[u8], frames_out: &mut Vec<Vec<u8>>) -> usize {
    let mut appended = 0usize;
    let mut off = 0usize;
    let total = raw.len();

    while off.saturating_add(BPF_HDR_MIN_LEN) <= total {
        let hdr = &raw[off..off + BPF_HDR_MIN_LEN];
        let cap_len = u32::from_ne_bytes([hdr[8], hdr[9], hdr[10], hdr[11]]) as usize;
        let hdr_len = u16::from_ne_bytes([hdr[16], hdr[17]]) as usize;
        if hdr_len < BPF_HDR_MIN_LEN
            || off.saturating_add(hdr_len) > total
            || cap_len > total - (off + hdr_len)
        {
            break;
        }
        if (MIN_ETHERNET_FRAME_SIZE..=MAX_ETHERNET_FRAME_SIZE).contains(&cap_len) {
            let start = off + hdr_len;
            frames_out.push(raw[start..start + cap_len].to_vec());
            appended += 1;
        }
        let Some(sum) = hdr_len.checked_add(cap_len) else {
            break;
        };
        let step = bpf_wordalign(sum);
        if step == 0 || step > total - off {
            break;
        }
        off += step;
    }
    appended
}

fn load_tracked_locked(path: &str) -> Vec<String> {
    if path.is_empty() {
        return Vec::new();
    }
    let Ok(text) = fs::read_to_string(path) else {
        return Vec::new();
    };
    let mut seen = HashSet::new();
    let mut out = Vec::new();
    for line in text.lines() {
        let trimmed = line.trim();
        if is_valid_feth_name(trimmed) && seen.insert(trimmed.to_string()) {
            out.push(trimmed.to_string());
        }
    }
    out
}

fn save_tracked_locked(path: &str, names: &[String]) {
    if path.is_empty() {
        return;
    }
    let tmp_path = format!("{}.tmp", path);
    let mut content = String::new();
    for name in names {
        if is_valid_feth_name(name) {
            content.push_str(name);
            content.push('\n');
        }
    }
    if fs::write(&tmp_path, content).is_err() {
        let _ = fs::remove_file(&tmp_path);
        return;
    }
    let _ = fs::set_permissions(&tmp_path, fs::Permissions::from_mode(0o644));
    if fs::rename(&tmp_path, path).is_err() {
        let _ = fs::remove_file(&tmp_path);
    }
}

fn run_exec(path: &str, args: &[&str], capture_stdout: bool) -> (bool, String) {
    let mut cmd = Command::new(path);
    cmd.args(args)
        .stdin(Stdio::null())
        .stderr(Stdio::null());
    if capture_stdout {
        cmd.stdout(Stdio::piped());
        match cmd.output() {
            Ok(output) => {
                let ok = output.status.success();
                let text = String::from_utf8_lossy(&output.stdout).into_owned();
                (ok, text)
            }
            Err(_) => (false, String::new()),
        }
    } else {
        cmd.stdout(Stdio::null());
        match cmd.status() {
            Ok(status) => (status.success(), String::new()),
            Err(_) => (false, String::new()),
        }
    }
}

fn create_feth_interface() -> Result<String, String> {
    let (ok, out) = run_exec(IFCONFIG_PATH, &["feth", "create"], true);
    if ok {
        let candidate = out.trim();
        if is_valid_feth_name(candidate) {
            return Ok(candidate.to_string());
        }
    }
    // Fallback for macOS versions requiring explicit interface index.
    for idx in 100..164 {
        let candidate = format!("feth{}", idx);
        if sys::if_exists(&candidate) {
            continue;
        }
        let (created, _) = run_exec(IFCONFIG_PATH, &[&candidate, "create"], false);
        if created {
            return Ok(candidate);
        }
    }
    Err("failed to create feth virtual network interface".to_string())
}

fn destroy_feth_interface(name: &str) {
    if !is_valid_feth_name(name) {
        return;
    }
    let _ = run_exec(IPCONFIG_PATH, &["set", name, "NONE"], false);
    let _ = run_exec(IFCONFIG_PATH, &[name, "down"], false);
    let _ = run_exec(IFCONFIG_PATH, &[name, "destroy"], false);
}

fn collect_active_non_feth_subnets() -> Vec<Ipv4Subnet> {
    let mut subnets = Vec::new();
    for entry in sys::snapshot_ifaddrs() {
        if (entry.flags & IFF_UP) == 0 || is_valid_feth_name(&entry.name) {
            continue;
        }
        if let (Some(ip), Some(nm)) = (entry.ipv4, entry.netmask) {
            let ip_be = u32::from_be_bytes(ip.octets());
            let netmask_be = u32::from_be_bytes(nm.octets());
            if ip_be != 0 && netmask_be != 0 {
                subnets.push(Ipv4Subnet { ip_be, netmask_be });
            }
        }
    }
    subnets
}

fn write_frame_shared(bpf_fd: &RwLock<c_int>, ethernet_frame: &[u8]) -> bool {
    if !(MIN_ETHERNET_FRAME_SIZE..=MAX_ETHERNET_FRAME_SIZE).contains(&ethernet_frame.len()) {
        return false;
    }
    let guard = bpf_fd.read().unwrap_or_else(|e| e.into_inner());
    let fd = *guard;
    if fd < 0 {
        return false;
    }
    let n = unsafe {
        sys::write(
            fd,
            ethernet_frame.as_ptr() as *const c_void,
            ethernet_frame.len(),
        )
    };
    n == ethernet_frame.len() as isize
}

/// Lightweight, cloneable write-side handle to the BPF descriptor.
/// Acquires only a shared read lock on `bpf_fd` so `write_frame()` never blocks
/// behind `FethBpfBridge::read_frames()` (`poll()`) or `ifconfig`/`ipconfig`
/// subprocesses, while still synchronizing safely with `close()` to prevent
/// descriptor-reuse races.
#[derive(Clone)]
pub struct BpfFrameWriter {
    bpf_fd: Arc<RwLock<c_int>>,
}

impl BpfFrameWriter {
    pub fn write_frame(&self, ethernet_frame: &[u8]) -> bool {
        write_frame_shared(&self.bpf_fd, ethernet_frame)
    }
}

pub struct FethBpfBridge {
    managed_interfaces_path: String,
    iface_name: String,
    peer_name: String,
    bpf_fd: Arc<RwLock<c_int>>,
    bpf_read_buf: Vec<u8>,
    last_direct_ip: String,
    share_internet_active: AtomicBool,
}

impl Drop for FethBpfBridge {
    fn drop(&mut self) {
        self.close();
    }
}

impl FethBpfBridge {
    pub fn new(managed_interfaces_path: String) -> Self {
        Self {
            managed_interfaces_path,
            iface_name: String::new(),
            peer_name: String::new(),
            bpf_fd: Arc::new(RwLock::new(-1)),
            bpf_read_buf: Vec::new(),
            last_direct_ip: String::new(),
            share_internet_active: AtomicBool::new(false),
        }
    }

    pub fn writer(&self) -> BpfFrameWriter {
        BpfFrameWriter {
            bpf_fd: Arc::clone(&self.bpf_fd),
        }
    }

    pub fn interface_name(&self) -> &str {
        &self.iface_name
    }

    pub fn peer_name(&self) -> &str {
        &self.peer_name
    }

    fn track_interface(&self, name: &str) {
        if !is_valid_feth_name(name) || self.managed_interfaces_path.is_empty() {
            return;
        }
        let _guard = TRACKING_MUTEX.lock().unwrap_or_else(|e| e.into_inner());
        let mut list = load_tracked_locked(&self.managed_interfaces_path);
        if list.iter().any(|existing| existing == name) {
            return;
        }
        list.push(name.to_string());
        save_tracked_locked(&self.managed_interfaces_path, &list);
    }

    fn untrack_interfaces(&self, names: &[&str]) {
        if names.is_empty() || self.managed_interfaces_path.is_empty() {
            return;
        }
        let remove: HashSet<&str> = names.iter().copied().collect();
        let _guard = TRACKING_MUTEX.lock().unwrap_or_else(|e| e.into_inner());
        let list = load_tracked_locked(&self.managed_interfaces_path);
        let kept: Vec<String> = list
            .into_iter()
            .filter(|existing| !remove.contains(existing.as_str()))
            .collect();
        save_tracked_locked(&self.managed_interfaces_path, &kept);
    }

    pub fn cleanup_orphaned_interfaces(tracking_path: &str) {
        if tracking_path.is_empty() {
            return;
        }
        let to_destroy = {
            let _guard = TRACKING_MUTEX.lock().unwrap_or_else(|e| e.into_inner());
            let list = load_tracked_locked(tracking_path);
            save_tracked_locked(tracking_path, &[]);
            list
        };
        for name in to_destroy {
            if is_valid_feth_name(&name) && sys::if_exists(&name) {
                destroy_feth_interface(&name);
            }
        }
    }

    fn open_bpf(&mut self, bind_ifname: &str) -> Result<(), String> {
        let fd = sys::open_bpf_device().map_err(|e| format!("failed to open /dev/bpf*: {}", e))?;

        let mut chosen_len: u32 = 0;
        for candidate in [262_144u32, 131_072u32, 65_536u32] {
            let mut len = candidate;
            if sys::ioctl_u32(fd, BIOCSBLEN, &mut len).is_ok() {
                chosen_len = len;
                break;
            }
        }
        if chosen_len == 0 {
            let mut queried = 0u32;
            if sys::ioctl_u32(fd, BIOCGBLEN, &mut queried).is_ok() && queried > 0 {
                chosen_len = queried;
            } else {
                chosen_len = 65_536;
            }
        }

        if let Err(e) = sys::ioctl_set_if(fd, bind_ifname) {
            unsafe {
                sys::close(fd);
            }
            return Err(format!("BIOCSETIF({}) failed: {}", bind_ifname, e));
        }

        // Re-query the actual kernel BPF buffer length after BIOCSETIF.
        let mut actual_len = 0u32;
        if sys::ioctl_u32(fd, BIOCGBLEN, &mut actual_len).is_ok() && actual_len > 0 {
            chosen_len = actual_len;
        }

        // Promiscuous mode on the peer feth interface is mandatory so unicast
        // frames sent out of the system-facing feth are visible to BPF.
        if let Err(e) = sys::ioctl_void(fd, BIOCPROMISC) {
            unsafe {
                sys::close(fd);
            }
            return Err(format!("BIOCPROMISC({}) failed: {}", bind_ifname, e));
        }

        let mut one = 1u32;
        let mut zero = 0u32;
        if let Err(e) = sys::ioctl_u32(fd, BIOCSHDRCMPLT, &mut one) {
            unsafe {
                sys::close(fd);
            }
            return Err(format!("BIOCSHDRCMPLT failed: {}", e));
        }
        if let Err(e) = sys::ioctl_u32(fd, BIOCIMMEDIATE, &mut one) {
            unsafe {
                sys::close(fd);
            }
            return Err(format!("BIOCIMMEDIATE failed: {}", e));
        }
        let _ = sys::ioctl_u32(fd, BIOCSSEESENT, &mut zero);

        sys::set_nonblocking(fd);
        {
            let mut guard = self.bpf_fd.write().unwrap_or_else(|e| e.into_inner());
            if *guard >= 0 {
                unsafe {
                    sys::close(*guard);
                }
            }
            *guard = fd;
        }
        self.bpf_read_buf = vec![0u8; chosen_len as usize];
        Ok(())
    }

    pub fn open(&mut self, host_mac: [u8; 6]) -> Result<(), String> {
        self.close();

        let sys_if = create_feth_interface()?;
        self.track_interface(&sys_if);

        let peer_if = match create_feth_interface() {
            Ok(name) => name,
            Err(e) => {
                destroy_feth_interface(&sys_if);
                self.untrack_interfaces(&[&sys_if]);
                return Err(e);
            }
        };
        self.track_interface(&peer_if);

        let mac_str = format_mac_address(&host_mac);
        let (paired, _) = run_exec(IFCONFIG_PATH, &[&peer_if, "peer", &sys_if], false);
        if !paired {
            destroy_feth_interface(&peer_if);
            destroy_feth_interface(&sys_if);
            self.untrack_interfaces(&[&peer_if, &sys_if]);
            return Err(format!("failed to pair {} <-> {}", peer_if, sys_if));
        }

        let _ = run_exec(IFCONFIG_PATH, &[&sys_if, "lladdr", &mac_str], false);
        let _ = run_exec(IFCONFIG_PATH, &[&sys_if, "mtu", "1500"], false);
        let _ = run_exec(IFCONFIG_PATH, &[&peer_if, "mtu", "1500"], false);

        let (sys_up, _) = run_exec(IFCONFIG_PATH, &[&sys_if, "up"], false);
        let (peer_up, _) = run_exec(IFCONFIG_PATH, &[&peer_if, "up"], false);
        if !sys_up || !peer_up {
            destroy_feth_interface(&peer_if);
            destroy_feth_interface(&sys_if);
            self.untrack_interfaces(&[&peer_if, &sys_if]);
            return Err(format!("failed to bring up feth pair {}/{}", sys_if, peer_if));
        }

        if let Err(e) = self.open_bpf(&peer_if) {
            destroy_feth_interface(&peer_if);
            destroy_feth_interface(&sys_if);
            self.untrack_interfaces(&[&peer_if, &sys_if]);
            return Err(e);
        }

        self.iface_name = sys_if;
        self.peer_name = peer_if;
        Ok(())
    }

    pub fn close(&mut self) {
        {
            let mut guard = self.bpf_fd.write().unwrap_or_else(|e| e.into_inner());
            if *guard >= 0 {
                unsafe {
                    sys::close(*guard);
                }
                *guard = -1;
            }
        }
        self.bpf_read_buf.clear();

        let mut owned: Vec<String> = Vec::new();
        if !self.peer_name.is_empty() {
            let name = std::mem::take(&mut self.peer_name);
            destroy_feth_interface(&name);
            owned.push(name);
        }
        if !self.iface_name.is_empty() {
            let name = std::mem::take(&mut self.iface_name);
            destroy_feth_interface(&name);
            owned.push(name);
        }
        self.last_direct_ip.clear();
        self.share_internet_active.store(false, Ordering::Release);
        if !owned.is_empty() {
            let refs: Vec<&str> = owned.iter().map(String::as_str).collect();
            self.untrack_interfaces(&refs);
        }
    }

    /// `direct_only`: configures ONLY `fethN inet <ip> netmask <mask> up`
    /// (no default gateway, no DNS overwrite).
    pub fn configure_direct_ipv4(&mut self, ip: &str, netmask: &str) -> Result<(), String> {
        if !is_valid_feth_name(&self.iface_name) {
            return Err("feth interface is not open".to_string());
        }
        let Some(tmp_ip) = parse_ipv4_be(ip).filter(|&v| v != 0) else {
            return Err("invalid IPv4 address or netmask".to_string());
        };
        let Some(tmp_mask) = parse_ipv4_be(netmask).filter(|&v| v != 0) else {
            return Err("invalid IPv4 address or netmask".to_string());
        };
        let existing_subnets = collect_active_non_feth_subnets();
        validate_direct_ipv4_lease(tmp_ip, tmp_mask, &existing_subnets)?;

        if self.share_internet_active.swap(false, Ordering::AcqRel) {
            let _ = run_exec(IPCONFIG_PATH, &["set", &self.iface_name, "NONE"], false);
        }
        if !self.last_direct_ip.is_empty() && self.last_direct_ip != ip {
            let _ = run_exec(
                IFCONFIG_PATH,
                &[&self.iface_name, "inet", &self.last_direct_ip, "delete"],
                false,
            );
        }

        let (ok, _) = run_exec(
            IFCONFIG_PATH,
            &[&self.iface_name, "inet", ip, "netmask", netmask, "up"],
            false,
        );
        if !ok {
            return Err(format!(
                "ifconfig failed to set {} {}/{}",
                self.iface_name, ip, netmask
            ));
        }
        self.last_direct_ip = ip.to_string();
        Ok(())
    }

    /// `share_internet`: delegates IPv4 + default route + DNS to macOS DHCP via
    /// `/usr/sbin/ipconfig set fethN DHCP`.
    pub fn configure_share_internet_dhcp(&mut self) -> Result<(), String> {
        if !is_valid_feth_name(&self.iface_name) {
            return Err("feth interface is not open".to_string());
        }
        if !self.last_direct_ip.is_empty() {
            let _ = run_exec(
                IFCONFIG_PATH,
                &[&self.iface_name, "inet", &self.last_direct_ip, "delete"],
                false,
            );
            self.last_direct_ip.clear();
        }
        let _ = run_exec(IFCONFIG_PATH, &[&self.iface_name, "up"], false);
        let (ok, _) = run_exec(IPCONFIG_PATH, &["set", &self.iface_name, "DHCP"], false);
        if !ok {
            return Err(format!("ipconfig set {} DHCP failed", self.iface_name));
        }
        self.share_internet_active.store(true, Ordering::Release);
        Ok(())
    }

    pub fn clear_ip_config(&mut self, previous_ip: &str) {
        if !is_valid_feth_name(&self.iface_name) {
            return;
        }
        if self.share_internet_active.swap(false, Ordering::AcqRel) {
            let _ = run_exec(IPCONFIG_PATH, &["set", &self.iface_name, "NONE"], false);
        }
        let target_ip = if !previous_ip.is_empty() {
            previous_ip
        } else {
            &self.last_direct_ip
        };
        if !target_ip.is_empty() && parse_ipv4_be(target_ip).is_some() {
            let _ = run_exec(
                IFCONFIG_PATH,
                &[&self.iface_name, "inet", target_ip, "delete"],
                false,
            );
        }
        self.last_direct_ip.clear();
    }

    pub fn query_assigned_ipv4(&self) -> Option<(String, String)> {
        if !is_valid_feth_name(&self.iface_name) {
            return None;
        }
        for entry in sys::snapshot_ifaddrs() {
            if entry.name != self.iface_name {
                continue;
            }
            if let Some(ip) = entry.ipv4 {
                let nm = entry.netmask.map(|m| m.to_string()).unwrap_or_default();
                return Some((ip.to_string(), nm));
            }
        }
        None
    }

    pub fn query_link_mac(&self) -> Option<[u8; 6]> {
        if !is_valid_feth_name(&self.iface_name) {
            return None;
        }
        for entry in sys::snapshot_ifaddrs() {
            if entry.name == self.iface_name {
                if let Some(mac) = entry.link_mac {
                    return Some(mac);
                }
            }
        }
        None
    }

    /// Waits up to `timeout_ms` for incoming Ethernet frames via BPF.
    /// Returns `Ok(count)` on success or `Err(())` on fatal BPF error.
    pub fn read_frames(&mut self, timeout_ms: i32, frames_out: &mut Vec<Vec<u8>>) -> Result<usize, ()> {
        frames_out.clear();
        let guard = self.bpf_fd.read().unwrap_or_else(|e| e.into_inner());
        let fd = *guard;
        if fd < 0 {
            return Err(());
        }
        let revents = match sys::poll_readable(fd, timeout_ms) {
            Ok(r) => r,
            Err(_) => return Err(()),
        };
        if revents == 0 {
            return Ok(0);
        }
        if (revents & (POLLERR | POLLHUP | POLLNVAL)) != 0 {
            return Err(());
        }
        if (revents & POLLIN) == 0 {
            return Ok(0);
        }

        loop {
            let n = unsafe {
                sys::read(
                    fd,
                    self.bpf_read_buf.as_mut_ptr() as *mut c_void,
                    self.bpf_read_buf.len(),
                )
            };
            if n < 0 {
                let e = sys::last_errno();
                if e == EAGAIN || e == EWOULDBLOCK || e == EINTR {
                    break;
                }
                return Err(());
            }
            if n == 0 {
                break;
            }
            let valid = &self.bpf_read_buf[..n as usize];
            let _ = parse_bpf_read_buffer(valid, frames_out);
            if frames_out.len() >= 128 {
                break;
            }
        }
        Ok(frames_out.len())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn make_bpf_record(frame: &[u8], hdr_len: u16) -> Vec<u8> {
        let rec_len = bpf_wordalign(hdr_len as usize + frame.len());
        let mut rec = vec![0u8; rec_len];
        let cap = frame.len() as u32;
        rec[8..12].copy_from_slice(&cap.to_ne_bytes()); // bh_caplen
        rec[12..16].copy_from_slice(&cap.to_ne_bytes()); // bh_datalen
        rec[16..18].copy_from_slice(&hdr_len.to_ne_bytes()); // bh_hdrlen
        let start = hdr_len as usize;
        rec[start..start + frame.len()].copy_from_slice(frame);
        rec
    }

    #[test]
    fn bpf_hdr_18_byte_parsing() {
        let mut f1 = vec![0xAAu8; 42];
        f1[0] = 0x12;
        f1[1] = 0x08;
        let mut f2 = vec![0xBBu8; 98];
        f2[0] = 0x7E;
        f2[1] = 0xE2;

        let mut buf = make_bpf_record(&f1, 18);
        buf.extend_from_slice(&make_bpf_record(&f2, 18));

        let mut decoded = Vec::new();
        let count = parse_bpf_read_buffer(&buf, &mut decoded);
        assert_eq!(count, 2);
        assert_eq!(decoded.len(), 2);
        assert_eq!(decoded[0], f1);
        assert_eq!(decoded[1], f2);

        // Reject hdr_len < 18.
        let mut bad_hdr = make_bpf_record(&f1, 18);
        bad_hdr[16] = 16;
        bad_hdr[17] = 0;
        decoded.clear();
        assert_eq!(parse_bpf_read_buffer(&bad_hdr, &mut decoded), 0);
        assert!(decoded.is_empty());
    }

    #[test]
    fn feth_name_validation() {
        assert!(is_valid_feth_name("feth0"));
        assert!(is_valid_feth_name("feth1234"));
        assert!(!is_valid_feth_name("feth"));
        assert!(!is_valid_feth_name("en0"));
        assert!(!is_valid_feth_name("feth0;rm"));
        assert!(!is_valid_feth_name("feth123456789"));
    }

    #[test]
    fn writer_does_not_block_while_read_frames_polls() {
        extern "C" {
            fn pipe(fds: *mut c_int) -> c_int;
        }
        use std::sync::Barrier;
        use std::thread;
        use std::time::{Duration, Instant};

        let mut fds = [-1 as c_int; 2];
        assert_eq!(unsafe { pipe(fds.as_mut_ptr()) }, 0);
        let read_fd = fds[0];
        let write_fd = fds[1];

        let mut bridge = FethBpfBridge::new(String::new());
        {
            let mut guard = bridge.bpf_fd.write().unwrap();
            *guard = read_fd;
        }
        bridge.bpf_read_buf = vec![0u8; 4096];
        let writer = bridge.writer();
        let barrier = Arc::new(Barrier::new(2));
        let barrier_reader = Arc::clone(&barrier);

        let reader_handle = thread::spawn(move || {
            let mut frames = Vec::new();
            barrier_reader.wait();
            let _ = bridge.read_frames(250, &mut frames);
            bridge.close();
        });

        barrier.wait();
        thread::sleep(Duration::from_millis(25));
        let frame = vec![0xAAu8; MIN_ETHERNET_FRAME_SIZE];
        let started = Instant::now();
        // `read_fd` is read-only so write() fails quickly with EBADF, proving
        // the writer handle did not block on read_frames()'s 250ms poll().
        let _ = writer.write_frame(&frame);
        let elapsed = started.elapsed();
        assert!(
            elapsed < Duration::from_millis(100),
            "writer blocked during read_frames poll: {:?}",
            elapsed
        );

        reader_handle.join().unwrap();
        // After close(), writer must return false safely without reusing closed fd.
        assert!(!writer.write_frame(&frame));
        unsafe {
            sys::close(write_fd);
        }
    }

    #[test]
    fn writer_writes_frame_and_close_invalidates() {
        extern "C" {
            fn pipe(fds: *mut c_int) -> c_int;
        }

        let mut fds = [-1 as c_int; 2];
        assert_eq!(unsafe { pipe(fds.as_mut_ptr()) }, 0);
        let read_fd = fds[0];
        let write_fd = fds[1];

        let mut bridge = FethBpfBridge::new(String::new());
        {
            let mut guard = bridge.bpf_fd.write().unwrap();
            *guard = write_fd;
        }
        let writer = bridge.writer();

        let mut frame = vec![0x5Au8; MIN_ETHERNET_FRAME_SIZE];
        frame[0] = 0x11;
        frame[1] = 0x22;
        assert!(writer.write_frame(&frame));

        let mut out = vec![0u8; MIN_ETHERNET_FRAME_SIZE];
        let n = unsafe { sys::read(read_fd, out.as_mut_ptr() as *mut c_void, out.len()) };
        assert_eq!(n, MIN_ETHERNET_FRAME_SIZE as isize);
        assert_eq!(out, frame);

        // Closing the bridge invalidates cloned writers.
        bridge.close();
        assert!(!writer.write_frame(&frame));
        unsafe {
            sys::close(read_fd);
        }
    }
}
