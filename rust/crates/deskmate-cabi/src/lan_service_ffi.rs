//! C-ABI bindings for `lan_socket`, `lan_discovery`, `lan_service`, and
//! `lan_host_service`, backed 100% by `deskmate_transport`.

use std::io;
use std::net::{IpAddr, Ipv4Addr, Shutdown, SocketAddr, TcpStream};
use std::ptr;
use std::sync::atomic::{AtomicBool, AtomicI64, AtomicU16, AtomicU64, Ordering};
use std::sync::{Arc, Mutex};
use std::time::Duration;

use deskmate_protocol::io::{ByteIo, IoResult, MonotonicClock};
use deskmate_protocol::lan_crypto::{secure_zero, AEAD_KEY_SIZE, ED25519_PUBLIC_KEY_SIZE};
use deskmate_protocol::lan_transport::LanPeerIdentity;

use deskmate_transport::lan_discovery::{
    build_udp_bind_packet, verify_udp_bind_packet, LanDiscoveryResponder,
    K_LAN_UDP_BIND_PACKET_SIZE,
};
use deskmate_transport::lan_host_service::{
    finalize_lan_udp_frame_send_accounting, format_lan_udp_diagnostics,
    lan_udp_bind_timeout_path_name, lan_udp_fallback_reason_name, lan_udp_state_name,
    AcceptedLanPeer, LanHostConfig, LanHostServer, LanHostServerConfig, LanHostService,
    LanLinkMetrics, LanUdpBindTimeoutPath, LanUdpFallbackReason, LanUdpState, LanUdpVideoSender,
    PrevStreamLanSummary,
};
use deskmate_transport::lan_service::{
    compute_lan_udp_pacing_plan, lan_udp_datagram_is_parity, record_lan_udp_shard_result,
    LanIdentityStore, LanPairingSessionManager, LanUdpFrameSendAccounting, LanUdpPacingPlan,
    LanVideoSendOutcome, TrustedLanDevice,
};
use deskmate_transport::lan_socket::{
    enumerate_active_usb_arp_peers, enumerate_local_lan_ipv4, fill_os_random,
    format_tcp_connect_error, is_local_usb_tunnel_peer, is_peer_on_usb_network,
    is_tailscale_cgnat_ipv4, is_usb_network_interface, lan_ipv4_priority, local_ipv4_interfaces,
    parse_proc_net_arp_usb_peers, shutdown_raw_socket_for_interrupt, LocalIpv4Interface,
    RawSocketHandle, TcpByteIo, TcpListener, UdpSocket, INVALID_RAW_SOCKET,
};

use crate::ffi_util::{borrow_bytes, is_valid_slice_len, DmOwnedBytes, DmSlice};

const K_MAX_FFI_LOCAL_IFACES: usize = 256;
const K_MAX_FFI_USB_IPS: usize = 64;
use crate::lan_ffi::DmLanPeerIdentity;
use crate::protocol_ffi::{DmAudioFrame, DmLanTransportFeedbackMessage, DmLanVideoConfigMessage};
use crate::session_ffi::{
    client_platform_from_u8, io_status_from_u8, io_status_to_u8, CallbackClock, DmClockVTable,
    DmHostSession, DmIoResult,
};

fn raw_handle_to_i64(handle: RawSocketHandle) -> i64 {
    #[cfg(unix)]
    {
        i64::from(handle)
    }
    #[cfg(windows)]
    {
        handle as usize as i64
    }
}

fn raw_handle_from_i64(handle: i64) -> RawSocketHandle {
    #[cfg(unix)]
    {
        handle as RawSocketHandle
    }
    #[cfg(windows)]
    {
        handle as usize as RawSocketHandle
    }
}

fn invalid_raw_handle_i64() -> i64 {
    raw_handle_to_i64(INVALID_RAW_SOCKET)
}

fn parse_ip_str(s: &str) -> Option<Ipv4Addr> {
    s.trim().parse::<Ipv4Addr>().ok()
}

fn parse_sockaddr(peer_ip: &str, peer_port: u16) -> Option<SocketAddr> {
    let ip: IpAddr = peer_ip.trim().parse().ok()?;
    Some(SocketAddr::new(ip, peer_port))
}

// ---------------------------------------------------------------------------
// LAN socket helpers & interface enumeration
// ---------------------------------------------------------------------------

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct DmLocalLanInterface {
    pub name: DmSlice,
    pub ipv4: DmSlice,
    pub ipv4_mask: DmSlice,
    pub priority: i32,
    pub is_usb_tether: bool,
    pub is_tailscale_cgnat: bool,
    pub is_loopback: bool,
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_fill_os_random(out: *mut u8, len: usize) -> bool {
    if len == 0 {
        return true;
    }
    if out.is_null() || len > isize::MAX as usize {
        return false;
    }
    let slice = unsafe { std::slice::from_raw_parts_mut(out, len) };
    fill_os_random(slice).is_ok()
}

fn emit_local_ifaces(
    ifaces: &[LocalIpv4Interface],
    ctx: *mut core::ffi::c_void,
    cb: Option<unsafe extern "C" fn(*mut core::ffi::c_void, *const DmLocalLanInterface, usize)>,
) {
    let Some(cb) = cb else {
        return;
    };
    let ip_strings: Vec<String> = ifaces.iter().map(|i| i.ip.to_string()).collect();
    let mask_strings: Vec<String> = ifaces
        .iter()
        .map(|i| i.netmask.map(|m| m.to_string()).unwrap_or_default())
        .collect();
    let views: Vec<DmLocalLanInterface> = ifaces
        .iter()
        .enumerate()
        .map(|(idx, i)| DmLocalLanInterface {
            name: DmSlice::from_str(&i.name),
            ipv4: DmSlice::from_str(&ip_strings[idx]),
            ipv4_mask: DmSlice::from_str(&mask_strings[idx]),
            priority: i.priority,
            is_usb_tether: i.is_usb_lan,
            is_tailscale_cgnat: i.is_tailscale_cgnat,
            is_loopback: i.is_loopback,
        })
        .collect();
    unsafe {
        cb(
            ctx,
            if views.is_empty() {
                ptr::null()
            } else {
                views.as_ptr()
            },
            views.len(),
        );
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_enumerate_local_ipv4(
    ctx: *mut core::ffi::c_void,
    cb: Option<unsafe extern "C" fn(*mut core::ffi::c_void, *const DmLocalLanInterface, usize)>,
) {
    let ifaces = enumerate_local_lan_ipv4();
    emit_local_ifaces(&ifaces, ctx, cb);
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_all_local_ipv4_interfaces(
    ctx: *mut core::ffi::c_void,
    cb: Option<unsafe extern "C" fn(*mut core::ffi::c_void, *const DmLocalLanInterface, usize)>,
) {
    let ifaces = local_ipv4_interfaces();
    emit_local_ifaces(&ifaces, ctx, cb);
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_ipv4_priority(ipv4: DmSlice) -> i32 {
    let Ok(s) = (unsafe { ipv4.as_str() }) else {
        return 0;
    };
    let Some(ip) = parse_ip_str(s) else {
        return 0;
    };
    lan_ipv4_priority(ip)
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_is_usb_network_interface(if_name: DmSlice, ipv4: DmSlice) -> bool {
    let (Ok(name), Ok(ip_str)) = (unsafe { if_name.as_str() }, unsafe { ipv4.as_str() }) else {
        return false;
    };
    let Some(ip) = parse_ip_str(ip_str) else {
        return false;
    };
    is_usb_network_interface(name, ip)
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_is_tailscale_cgnat_ipv4(ipv4: DmSlice) -> bool {
    let Ok(s) = (unsafe { ipv4.as_str() }) else {
        return false;
    };
    let Some(ip) = parse_ip_str(s) else {
        return false;
    };
    is_tailscale_cgnat_ipv4(ip)
}

unsafe fn decode_local_ifaces(
    ifaces: *const DmLocalLanInterface,
    count: usize,
) -> Vec<LocalIpv4Interface> {
    if ifaces.is_null()
        || count == 0
        || !is_valid_slice_len::<DmLocalLanInterface>(count, K_MAX_FFI_LOCAL_IFACES)
    {
        return Vec::new();
    }
    let slice = unsafe { std::slice::from_raw_parts(ifaces, count) };
    let mut out = Vec::with_capacity(count);
    for item in slice {
        let name = unsafe { item.name.as_str() }
            .unwrap_or_default()
            .to_string();
        let ip_str = unsafe { item.ipv4.as_str() }.unwrap_or_default();
        let Some(ip) = parse_ip_str(ip_str) else {
            continue;
        };
        let netmask = unsafe { item.ipv4_mask.as_str() }.ok().and_then(|m| {
            if m.is_empty() {
                None
            } else {
                parse_ip_str(m)
            }
        });
        out.push(LocalIpv4Interface {
            name,
            ip,
            broadcast: None,
            netmask,
            is_usb_lan: item.is_usb_tether,
            is_tailscale_cgnat: item.is_tailscale_cgnat || is_tailscale_cgnat_ipv4(ip),
            is_loopback: item.is_loopback || ip.is_loopback(),
            priority: item.priority,
        });
    }
    out
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_is_peer_on_usb_network(
    peer_ip: DmSlice,
    ifaces: *const DmLocalLanInterface,
    count: usize,
) -> bool {
    let Ok(peer) = (unsafe { peer_ip.as_str() }) else {
        return false;
    };
    let list = unsafe { decode_local_ifaces(ifaces, count) };
    is_peer_on_usb_network(peer, &list)
}

fn emit_string_slice(
    items: &[String],
    ctx: *mut core::ffi::c_void,
    cb: Option<unsafe extern "C" fn(*mut core::ffi::c_void, *const DmSlice, usize)>,
) {
    let Some(cb) = cb else {
        return;
    };
    let views: Vec<DmSlice> = items.iter().map(|s| DmSlice::from_str(s)).collect();
    unsafe {
        cb(
            ctx,
            if views.is_empty() {
                ptr::null()
            } else {
                views.as_ptr()
            },
            views.len(),
        );
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_parse_proc_net_arp_usb_peers(
    arp_text: DmSlice,
    ifaces: *const DmLocalLanInterface,
    count: usize,
    ctx: *mut core::ffi::c_void,
    cb: Option<unsafe extern "C" fn(*mut core::ffi::c_void, *const DmSlice, usize)>,
) {
    let Ok(text) = (unsafe { arp_text.as_str() }) else {
        emit_string_slice(&[], ctx, cb);
        return;
    };
    let list = unsafe { decode_local_ifaces(ifaces, count) };
    let peers = parse_proc_net_arp_usb_peers(text, &list);
    emit_string_slice(&peers, ctx, cb);
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_enumerate_active_usb_arp_peers(
    ifaces: *const DmLocalLanInterface,
    count: usize,
    ctx: *mut core::ffi::c_void,
    cb: Option<unsafe extern "C" fn(*mut core::ffi::c_void, *const DmSlice, usize)>,
) {
    let list = unsafe { decode_local_ifaces(ifaces, count) };
    let peers = enumerate_active_usb_arp_peers(&list);
    emit_string_slice(&peers, ctx, cb);
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_is_local_usb_tunnel_peer(peer_ip: DmSlice) -> bool {
    let Ok(peer) = (unsafe { peer_ip.as_str() }) else {
        return false;
    };
    is_local_usb_tunnel_peer(peer)
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_format_tcp_connect_error(
    os_error: i32,
    out: *mut DmOwnedBytes,
) -> bool {
    if out.is_null() {
        return false;
    }
    let text = if os_error == 0 {
        "tcp_connect_failed".to_string()
    } else {
        format_tcp_connect_error(&io::Error::from_raw_os_error(os_error))
    };
    unsafe { *out = DmOwnedBytes::from_string(text) };
    true
}

#[no_mangle]
pub extern "C" fn dm_lan_shutdown_raw_socket_for_interrupt(handle: i64) {
    shutdown_raw_socket_for_interrupt(raw_handle_from_i64(handle));
}

// ---------------------------------------------------------------------------
// TcpByteIo
// ---------------------------------------------------------------------------

pub struct DmTcpByteIo {
    inner: Mutex<Option<TcpByteIo>>,
    interrupt_stream: Mutex<Option<TcpStream>>,
    raw_handle: AtomicI64,
    cancelled: AtomicBool,
    rx_bytes: AtomicU64,
    tx_bytes: AtomicU64,
    peer_ip: String,
    peer_port: u16,
}

impl DmTcpByteIo {
    fn from_tcp(tcp: TcpByteIo) -> Self {
        let raw_handle = raw_handle_to_i64(tcp.raw_handle());
        let interrupt_stream = tcp.try_clone_stream().ok();
        let peer_ip = tcp.peer_ip();
        let peer_port = tcp.peer_port();
        Self {
            inner: Mutex::new(Some(tcp)),
            interrupt_stream: Mutex::new(interrupt_stream),
            raw_handle: AtomicI64::new(raw_handle),
            cancelled: AtomicBool::new(false),
            rx_bytes: AtomicU64::new(0),
            tx_bytes: AtomicU64::new(0),
            peer_ip,
            peer_port,
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_tcp_connect(
    peer_ip: DmSlice,
    peer_port: u16,
    allow_loopback: bool,
    timeout_ms: i32,
    cancel_flag: *const bool,
    secondary_cancel_flag: *const bool,
    out_error_detail: *mut DmOwnedBytes,
) -> *mut DmTcpByteIo {
    let Ok(ip_str) = (unsafe { peer_ip.as_str() }) else {
        if !out_error_detail.is_null() {
            unsafe { *out_error_detail = DmOwnedBytes::from_string("invalid_peer_ip".to_string()) };
        }
        return ptr::null_mut();
    };
    let Some(addr) = parse_sockaddr(ip_str, peer_port) else {
        if !out_error_detail.is_null() {
            unsafe { *out_error_detail = DmOwnedBytes::from_string("invalid_peer_ip".to_string()) };
        }
        return ptr::null_mut();
    };
    let timeout = Duration::from_millis(timeout_ms.max(1) as u64);
    let c1 = if cancel_flag.is_null() {
        None
    } else {
        // SAFETY: Caller guarantees `cancel_flag` points to a valid live 1-byte
        // atomic bool (`std::atomic<bool>`) for the duration of this call.
        Some(unsafe { AtomicBool::from_ptr(cancel_flag.cast_mut()) })
    };
    let c2 = if secondary_cancel_flag.is_null() {
        None
    } else {
        // SAFETY: Caller guarantees `secondary_cancel_flag` points to a valid live
        // 1-byte atomic bool (`std::atomic<bool>`) for the duration of this call.
        Some(unsafe { AtomicBool::from_ptr(secondary_cancel_flag.cast_mut()) })
    };
    match TcpByteIo::connect_interruptible(addr, allow_loopback, timeout, c1, c2) {
        Ok(tcp) => Box::into_raw(Box::new(DmTcpByteIo::from_tcp(tcp))),
        Err(err) => {
            if !out_error_detail.is_null() {
                unsafe {
                    *out_error_detail = DmOwnedBytes::from_string(format_tcp_connect_error(&err))
                };
            }
            ptr::null_mut()
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_tcp_free(io: *mut DmTcpByteIo) {
    if !io.is_null() {
        let _ = unsafe { Box::from_raw(io) };
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_tcp_read(
    io: *mut DmTcpByteIo,
    dst: *mut u8,
    len: usize,
) -> DmIoResult {
    if io.is_null() {
        return DmIoResult {
            status: io_status_to_u8(deskmate_protocol::io::IoStatus::Closed),
            bytes: 0,
        };
    }
    let obj = unsafe { &*io };
    if obj.cancelled.load(Ordering::Acquire) {
        return DmIoResult {
            status: io_status_to_u8(deskmate_protocol::io::IoStatus::Closed),
            bytes: 0,
        };
    }
    let mut guard = obj.inner.lock().unwrap();
    let Some(tcp) = guard.as_mut() else {
        return DmIoResult {
            status: io_status_to_u8(deskmate_protocol::io::IoStatus::Closed),
            bytes: 0,
        };
    };
    if len > 0 && (dst.is_null() || !is_valid_slice_len::<u8>(len, isize::MAX as usize)) {
        return DmIoResult {
            status: io_status_to_u8(deskmate_protocol::io::IoStatus::Error),
            bytes: 0,
        };
    }
    let slice = if len == 0 {
        &mut [][..]
    } else {
        unsafe { std::slice::from_raw_parts_mut(dst, len) }
    };
    let res = tcp.read(slice);
    obj.rx_bytes.store(tcp.bytes_read(), Ordering::Relaxed);
    DmIoResult {
        status: io_status_to_u8(res.status),
        bytes: res.bytes,
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_tcp_write(io: *mut DmTcpByteIo, src: DmSlice) -> DmIoResult {
    if io.is_null() {
        return DmIoResult {
            status: io_status_to_u8(deskmate_protocol::io::IoStatus::Closed),
            bytes: 0,
        };
    }
    let obj = unsafe { &*io };
    if obj.cancelled.load(Ordering::Acquire) {
        return DmIoResult {
            status: io_status_to_u8(deskmate_protocol::io::IoStatus::Closed),
            bytes: 0,
        };
    }
    let Ok(bytes) = (unsafe { src.as_bytes() }) else {
        return DmIoResult {
            status: io_status_to_u8(deskmate_protocol::io::IoStatus::Error),
            bytes: 0,
        };
    };
    let mut guard = obj.inner.lock().unwrap();
    let Some(tcp) = guard.as_mut() else {
        return DmIoResult {
            status: io_status_to_u8(deskmate_protocol::io::IoStatus::Closed),
            bytes: 0,
        };
    };
    let res = tcp.write(bytes);
    obj.tx_bytes.store(tcp.bytes_written(), Ordering::Relaxed);
    DmIoResult {
        status: io_status_to_u8(res.status),
        bytes: res.bytes,
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_tcp_cancel(io: *mut DmTcpByteIo) {
    if io.is_null() {
        return;
    }
    let obj = unsafe { &*io };
    obj.cancelled.store(true, Ordering::Release);
    if let Some(stream) = obj.interrupt_stream.lock().unwrap().as_ref() {
        let _ = stream.shutdown(Shutdown::Both);
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_tcp_shutdown_for_interrupt(io: *const DmTcpByteIo) {
    if io.is_null() {
        return;
    }
    let obj = unsafe { &*io };
    if let Some(stream) = obj.interrupt_stream.lock().unwrap().as_ref() {
        let _ = stream.shutdown(Shutdown::Both);
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_tcp_close(io: *mut DmTcpByteIo) {
    if io.is_null() {
        return;
    }
    let obj = unsafe { &*io };
    obj.cancelled.store(true, Ordering::Release);
    *obj.interrupt_stream.lock().unwrap() = None;
    let mut guard = obj.inner.lock().unwrap();
    obj.raw_handle
        .store(invalid_raw_handle_i64(), Ordering::Release);
    *guard = None;
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_tcp_is_open(io: *const DmTcpByteIo) -> bool {
    if io.is_null() {
        return false;
    }
    let obj = unsafe { &*io };
    obj.raw_handle.load(Ordering::Acquire) != invalid_raw_handle_i64()
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_tcp_native_handle(io: *const DmTcpByteIo) -> i64 {
    if io.is_null() {
        return invalid_raw_handle_i64();
    }
    unsafe { (*io).raw_handle.load(Ordering::Acquire) }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_tcp_peer_ip(
    io: *const DmTcpByteIo,
    out: *mut DmOwnedBytes,
) -> bool {
    if io.is_null() || out.is_null() {
        return false;
    }
    let s = unsafe { (*io).peer_ip.clone() };
    unsafe { *out = DmOwnedBytes::from_string(s) };
    true
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_tcp_peer_port(io: *const DmTcpByteIo) -> u16 {
    if io.is_null() {
        return 0;
    }
    unsafe { (*io).peer_port }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_tcp_rx_bytes(io: *const DmTcpByteIo) -> u64 {
    if io.is_null() {
        return 0;
    }
    unsafe { (*io).rx_bytes.load(Ordering::Relaxed) }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_tcp_tx_bytes(io: *const DmTcpByteIo) -> u64 {
    if io.is_null() {
        return 0;
    }
    unsafe { (*io).tx_bytes.load(Ordering::Relaxed) }
}

// ---------------------------------------------------------------------------
// TcpListener
// ---------------------------------------------------------------------------

pub struct DmTcpListener {
    inner: Mutex<Option<TcpListener>>,
    local_port: AtomicU16,
}

#[no_mangle]
pub extern "C" fn dm_lan_tcp_listener_new() -> *mut DmTcpListener {
    Box::into_raw(Box::new(DmTcpListener {
        inner: Mutex::new(None),
        local_port: AtomicU16::new(0),
    }))
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_tcp_listener_free(listener: *mut DmTcpListener) {
    if !listener.is_null() {
        let _ = unsafe { Box::from_raw(listener) };
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_tcp_listener_listen(
    listener: *mut DmTcpListener,
    port: u16,
    bind_ip: DmSlice,
    allow_loopback: bool,
) -> bool {
    if listener.is_null() {
        return false;
    }
    let ip_str = unsafe { bind_ip.as_str() }.unwrap_or_default().trim();
    let ip: IpAddr = if ip_str.is_empty() {
        IpAddr::V4(Ipv4Addr::UNSPECIFIED)
    } else if let Ok(parsed) = ip_str.parse() {
        parsed
    } else {
        return false;
    };
    let effective_loopback = allow_loopback || ip.is_loopback();
    match TcpListener::bind_with_reuse(SocketAddr::new(ip, port), effective_loopback) {
        Ok(l) => {
            let local_port = l.local_addr().map_or(0, |a| a.port());
            let obj = unsafe { &*listener };
            let mut guard = obj.inner.lock().unwrap();
            obj.local_port.store(local_port, Ordering::Release);
            *guard = Some(l);
            true
        }
        Err(_) => false,
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_tcp_listener_close(listener: *mut DmTcpListener) {
    if listener.is_null() {
        return;
    }
    let obj = unsafe { &*listener };
    let mut guard = obj.inner.lock().unwrap();
    obj.local_port.store(0, Ordering::Release);
    *guard = None;
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_tcp_listener_is_open(listener: *const DmTcpListener) -> bool {
    if listener.is_null() {
        return false;
    }
    unsafe { (*listener).inner.lock().unwrap().is_some() }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_tcp_listener_local_port(listener: *const DmTcpListener) -> u16 {
    if listener.is_null() {
        return 0;
    }
    unsafe { (*listener).local_port.load(Ordering::Acquire) }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_tcp_listener_accept(
    listener: *mut DmTcpListener,
) -> *mut DmTcpByteIo {
    if listener.is_null() {
        return ptr::null_mut();
    }
    let guard = unsafe { (*listener).inner.lock().unwrap() };
    let Some(l) = guard.as_ref() else {
        return ptr::null_mut();
    };
    match l.accept() {
        Ok(Some(tcp)) => Box::into_raw(Box::new(DmTcpByteIo::from_tcp(tcp))),
        _ => ptr::null_mut(),
    }
}

// ---------------------------------------------------------------------------
// UdpSocket
// ---------------------------------------------------------------------------

pub struct DmUdpSocket {
    inner: Mutex<Option<Arc<UdpSocket>>>,
    interrupt_sock: Mutex<Option<Arc<UdpSocket>>>,
    raw_handle: AtomicI64,
    local_port: AtomicU16,
}

#[no_mangle]
pub extern "C" fn dm_lan_udp_socket_new() -> *mut DmUdpSocket {
    Box::into_raw(Box::new(DmUdpSocket {
        inner: Mutex::new(None),
        interrupt_sock: Mutex::new(None),
        raw_handle: AtomicI64::new(invalid_raw_handle_i64()),
        local_port: AtomicU16::new(0),
    }))
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_udp_socket_free(sock: *mut DmUdpSocket) {
    if !sock.is_null() {
        let _ = unsafe { Box::from_raw(sock) };
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_udp_socket_bind(
    sock: *mut DmUdpSocket,
    port: u16,
    allow_broadcast: bool,
    bind_ip: DmSlice,
    enlarge_buffers: bool,
    allow_loopback: bool,
) -> bool {
    if sock.is_null() {
        return false;
    }
    let ip_str = unsafe { bind_ip.as_str() }.unwrap_or_default().trim();
    let ip: IpAddr = if ip_str.is_empty() {
        IpAddr::V4(Ipv4Addr::UNSPECIFIED)
    } else if let Ok(parsed) = ip_str.parse() {
        parsed
    } else {
        return false;
    };
    match UdpSocket::bind_with_options(
        SocketAddr::new(ip, port),
        allow_broadcast,
        allow_loopback,
        enlarge_buffers,
    ) {
        Ok(s) => {
            let raw = raw_handle_to_i64(s.raw_handle());
            let local_port = s.local_addr().map_or(0, |a| a.port());
            let arc = Arc::new(s);
            let obj = unsafe { &*sock };
            *obj.interrupt_sock.lock().unwrap() = Some(Arc::clone(&arc));
            let mut guard = obj.inner.lock().unwrap();
            obj.raw_handle.store(raw, Ordering::Release);
            obj.local_port.store(local_port, Ordering::Release);
            *guard = Some(arc);
            true
        }
        Err(_) => false,
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_udp_socket_close(sock: *mut DmUdpSocket) {
    if sock.is_null() {
        return;
    }
    let obj = unsafe { &*sock };
    *obj.interrupt_sock.lock().unwrap() = None;
    let mut guard = obj.inner.lock().unwrap();
    obj.raw_handle
        .store(invalid_raw_handle_i64(), Ordering::Release);
    obj.local_port.store(0, Ordering::Release);
    *guard = None;
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_udp_socket_shutdown_for_interrupt(sock: *const DmUdpSocket) {
    if sock.is_null() {
        return;
    }
    let obj = unsafe { &*sock };
    if let Some(s) = obj.interrupt_sock.lock().unwrap().as_ref() {
        s.shutdown_for_interrupt();
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_udp_socket_is_open(sock: *const DmUdpSocket) -> bool {
    if sock.is_null() {
        return false;
    }
    unsafe { (*sock).raw_handle.load(Ordering::Acquire) != invalid_raw_handle_i64() }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_udp_socket_native_handle(sock: *const DmUdpSocket) -> i64 {
    if sock.is_null() {
        return invalid_raw_handle_i64();
    }
    unsafe { (*sock).raw_handle.load(Ordering::Acquire) }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_udp_socket_local_port(sock: *const DmUdpSocket) -> u16 {
    if sock.is_null() {
        return 0;
    }
    unsafe { (*sock).local_port.load(Ordering::Acquire) }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_udp_socket_send_to(
    sock: *const DmUdpSocket,
    data: DmSlice,
    peer_ip: DmSlice,
    peer_port: u16,
    allow_loopback: bool,
) -> DmIoResult {
    let err = DmIoResult {
        status: io_status_to_u8(deskmate_protocol::io::IoStatus::Error),
        bytes: 0,
    };
    if sock.is_null() {
        return err;
    }
    let (Ok(bytes), Ok(ip_str)) = (unsafe { data.as_bytes() }, unsafe { peer_ip.as_str() }) else {
        return err;
    };
    let Some(peer_addr) = parse_sockaddr(ip_str, peer_port) else {
        return err;
    };
    if !allow_loopback && peer_addr.ip().is_loopback() {
        return err;
    }
    let guard = unsafe { (*sock).inner.lock().unwrap() };
    let Some(s) = guard.as_ref() else {
        return DmIoResult {
            status: io_status_to_u8(deskmate_protocol::io::IoStatus::Closed),
            bytes: 0,
        };
    };
    match s.send_to(bytes, peer_addr) {
        Ok(n) => DmIoResult {
            status: io_status_to_u8(deskmate_protocol::io::IoStatus::Ok),
            bytes: n,
        },
        Err(e) if e.kind() == io::ErrorKind::WouldBlock => DmIoResult {
            status: io_status_to_u8(deskmate_protocol::io::IoStatus::WouldBlock),
            bytes: 0,
        },
        Err(_) => err,
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_udp_socket_send_limited_broadcast(
    sock: *const DmUdpSocket,
    data: DmSlice,
    port: u16,
) -> DmIoResult {
    let err = DmIoResult {
        status: io_status_to_u8(deskmate_protocol::io::IoStatus::Error),
        bytes: 0,
    };
    if sock.is_null() {
        return err;
    }
    let Ok(bytes) = (unsafe { data.as_bytes() }) else {
        return err;
    };
    let guard = unsafe { (*sock).inner.lock().unwrap() };
    let Some(s) = guard.as_ref() else {
        return DmIoResult {
            status: io_status_to_u8(deskmate_protocol::io::IoStatus::Closed),
            bytes: 0,
        };
    };
    match s.send_limited_broadcast(bytes, port) {
        Ok(n) => DmIoResult {
            status: io_status_to_u8(deskmate_protocol::io::IoStatus::Ok),
            bytes: n,
        },
        Err(e) if e.kind() == io::ErrorKind::WouldBlock => DmIoResult {
            status: io_status_to_u8(deskmate_protocol::io::IoStatus::WouldBlock),
            bytes: 0,
        },
        Err(_) => err,
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_udp_socket_recv_from(
    sock: *const DmUdpSocket,
    out: *mut u8,
    out_len: usize,
    out_peer_ip: *mut DmOwnedBytes,
    out_peer_port: *mut u16,
    allow_loopback: bool,
) -> DmIoResult {
    let err = DmIoResult {
        status: io_status_to_u8(deskmate_protocol::io::IoStatus::Error),
        bytes: 0,
    };
    if sock.is_null() {
        return err;
    }
    if out_len > 0 && (out.is_null() || !is_valid_slice_len::<u8>(out_len, isize::MAX as usize)) {
        return err;
    }
    let buf = if out_len == 0 {
        &mut [][..]
    } else {
        unsafe { std::slice::from_raw_parts_mut(out, out_len) }
    };
    let guard = unsafe { (*sock).inner.lock().unwrap() };
    let Some(s) = guard.as_ref() else {
        return DmIoResult {
            status: io_status_to_u8(deskmate_protocol::io::IoStatus::Closed),
            bytes: 0,
        };
    };
    let result = loop {
        match s.recv_from(buf) {
            Ok(Some((_, peer))) if !allow_loopback && peer.ip().is_loopback() => continue,
            result => break result,
        }
    };
    match result {
        Ok(Some((n, peer))) => {
            if !out_peer_ip.is_null() {
                unsafe { *out_peer_ip = DmOwnedBytes::from_string(peer.ip().to_string()) };
            }
            if !out_peer_port.is_null() {
                unsafe { *out_peer_port = peer.port() };
            }
            DmIoResult {
                status: io_status_to_u8(deskmate_protocol::io::IoStatus::Ok),
                bytes: n,
            }
        }
        Ok(None) => DmIoResult {
            status: io_status_to_u8(deskmate_protocol::io::IoStatus::WouldBlock),
            bytes: 0,
        },
        Err(e) if e.kind() == io::ErrorKind::WouldBlock => DmIoResult {
            status: io_status_to_u8(deskmate_protocol::io::IoStatus::WouldBlock),
            bytes: 0,
        },
        Err(_) => err,
    }
}

// ---------------------------------------------------------------------------
// LanIdentityStore
// ---------------------------------------------------------------------------

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct DmTrustedLanDevice {
    pub fingerprint: DmSlice,
    pub ed25519_public: [u8; ED25519_PUBLIC_KEY_SIZE],
    pub device_name: DmSlice,
    pub platform: u8,
    pub last_seen_epoch_s: i64,
}

struct IdentityStoreInner {
    store: LanIdentityStore,
    last_error: String,
}

pub struct DmLanIdentityStore {
    inner: Arc<Mutex<IdentityStoreInner>>,
}

#[no_mangle]
pub extern "C" fn dm_lan_identity_store_new() -> *mut DmLanIdentityStore {
    Box::into_raw(Box::new(DmLanIdentityStore {
        inner: Arc::new(Mutex::new(IdentityStoreInner {
            store: LanIdentityStore::new(),
            last_error: String::new(),
        })),
    }))
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_identity_store_free(store: *mut DmLanIdentityStore) {
    if !store.is_null() {
        let _ = unsafe { Box::from_raw(store) };
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_identity_store_load_or_create(
    store: *mut DmLanIdentityStore,
    path: DmSlice,
) -> bool {
    if store.is_null() {
        return false;
    }
    let Ok(p) = (unsafe { path.as_str() }) else {
        return false;
    };
    let mut guard = unsafe { (*store).inner.lock().unwrap() };
    match guard.store.load_or_create(p) {
        Ok(()) => {
            guard.last_error.clear();
            true
        }
        Err(e) => {
            guard.last_error = e;
            false
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_identity_store_save(store: *const DmLanIdentityStore) -> bool {
    if store.is_null() {
        return false;
    }
    let mut guard = unsafe { (*store).inner.lock().unwrap() };
    match guard.store.save() {
        Ok(()) => {
            guard.last_error.clear();
            true
        }
        Err(e) => {
            guard.last_error = e;
            false
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_identity_store_is_loaded(store: *const DmLanIdentityStore) -> bool {
    if store.is_null() {
        return false;
    }
    unsafe { (*store).inner.lock().unwrap().store.is_loaded() }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_identity_store_storage_path(
    store: *const DmLanIdentityStore,
    out: *mut DmOwnedBytes,
) -> bool {
    if store.is_null() || out.is_null() {
        return false;
    }
    let s = unsafe {
        (*store)
            .inner
            .lock()
            .unwrap()
            .store
            .storage_path()
            .to_string()
    };
    unsafe { *out = DmOwnedBytes::from_string(s) };
    true
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_identity_store_last_error(
    store: *const DmLanIdentityStore,
    out: *mut DmOwnedBytes,
) -> bool {
    if store.is_null() || out.is_null() {
        return false;
    }
    let s = unsafe { (*store).inner.lock().unwrap().last_error.clone() };
    unsafe { *out = DmOwnedBytes::from_string(s) };
    true
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_identity_store_host_seed(
    store: *const DmLanIdentityStore,
    out_seed: *mut u8,
) -> bool {
    if store.is_null() || out_seed.is_null() {
        return false;
    }
    let seed = unsafe { (*store).inner.lock().unwrap().store.host_seed() };
    unsafe { ptr::copy_nonoverlapping(seed.as_ptr(), out_seed, 32) };
    true
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_identity_store_host_public_key(
    store: *const DmLanIdentityStore,
    out_pub: *mut u8,
) -> bool {
    if store.is_null() || out_pub.is_null() {
        return false;
    }
    let pubk = unsafe { (*store).inner.lock().unwrap().store.host_public_key() };
    unsafe { ptr::copy_nonoverlapping(pubk.as_ptr(), out_pub, ED25519_PUBLIC_KEY_SIZE) };
    true
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_identity_store_host_fingerprint(
    store: *const DmLanIdentityStore,
    out: *mut DmOwnedBytes,
) -> bool {
    if store.is_null() || out.is_null() {
        return false;
    }
    let s = unsafe {
        (*store)
            .inner
            .lock()
            .unwrap()
            .store
            .host_fingerprint()
            .to_string()
    };
    unsafe { *out = DmOwnedBytes::from_string(s) };
    true
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_identity_store_is_trusted(
    store: *const DmLanIdentityStore,
    ed25519_pub: *const u8,
) -> bool {
    if store.is_null() || ed25519_pub.is_null() {
        return false;
    }
    let key: &[u8; ED25519_PUBLIC_KEY_SIZE] =
        unsafe { &*(ed25519_pub as *const [u8; ED25519_PUBLIC_KEY_SIZE]) };
    unsafe { (*store).inner.lock().unwrap().store.is_trusted(key) }
}

fn emit_trusted_devices(
    devices: &[TrustedLanDevice],
    ctx: *mut core::ffi::c_void,
    cb: Option<unsafe extern "C" fn(*mut core::ffi::c_void, *const DmTrustedLanDevice, usize)>,
) {
    let Some(cb) = cb else {
        return;
    };
    let views: Vec<DmTrustedLanDevice> = devices
        .iter()
        .map(|d| DmTrustedLanDevice {
            fingerprint: DmSlice::from_str(&d.fingerprint),
            ed25519_public: d.ed25519_public,
            device_name: DmSlice::from_str(&d.device_name),
            platform: d.platform as u8,
            last_seen_epoch_s: d.last_seen_epoch_s,
        })
        .collect();
    unsafe {
        cb(
            ctx,
            if views.is_empty() {
                ptr::null()
            } else {
                views.as_ptr()
            },
            views.len(),
        );
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_identity_store_trusted_devices(
    store: *const DmLanIdentityStore,
    ctx: *mut core::ffi::c_void,
    cb: Option<unsafe extern "C" fn(*mut core::ffi::c_void, *const DmTrustedLanDevice, usize)>,
) {
    if store.is_null() {
        emit_trusted_devices(&[], ctx, cb);
        return;
    }
    let devices: Vec<TrustedLanDevice> = {
        let guard = unsafe { (*store).inner.lock().unwrap() };
        guard.store.trusted_devices().to_vec()
    };
    emit_trusted_devices(&devices, ctx, cb);
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_identity_store_trusted_count(
    store: *const DmLanIdentityStore,
) -> usize {
    if store.is_null() {
        return 0;
    }
    unsafe { (*store).inner.lock().unwrap().store.trusted_count() }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_identity_store_trust_device(
    store: *mut DmLanIdentityStore,
    peer: *const DmLanPeerIdentity,
    last_seen_epoch_s: i64,
) -> bool {
    if store.is_null() || peer.is_null() {
        return false;
    }
    let p = unsafe { &*peer };
    let rust_peer = LanPeerIdentity {
        ed25519_public: p.ed25519_public,
        fingerprint: unsafe { p.fingerprint.as_str() }
            .unwrap_or_default()
            .to_string(),
        device_name: unsafe { p.device_name.as_str() }
            .unwrap_or_default()
            .to_string(),
        platform: client_platform_from_u8(p.platform),
    };
    let mut guard = unsafe { (*store).inner.lock().unwrap() };
    match guard.store.trust_device(&rust_peer, last_seen_epoch_s) {
        Ok(()) => {
            guard.last_error.clear();
            true
        }
        Err(e) => {
            guard.last_error = e;
            false
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_identity_store_revoke_device(
    store: *mut DmLanIdentityStore,
    fingerprint: DmSlice,
) -> bool {
    if store.is_null() {
        return false;
    }
    let Ok(fp) = (unsafe { fingerprint.as_str() }) else {
        return false;
    };
    let mut guard = unsafe { (*store).inner.lock().unwrap() };
    match guard.store.revoke_device(fp) {
        Ok(removed) => {
            guard.last_error.clear();
            removed
        }
        Err(e) => {
            guard.last_error = e;
            false
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_identity_store_clear_trusted_devices(
    store: *mut DmLanIdentityStore,
) -> bool {
    if store.is_null() {
        return false;
    }
    let mut guard = unsafe { (*store).inner.lock().unwrap() };
    match guard.store.clear_trusted_devices() {
        Ok(()) => {
            guard.last_error.clear();
            true
        }
        Err(e) => {
            guard.last_error = e;
            false
        }
    }
}

// ---------------------------------------------------------------------------
// LanPairingSessionManager
// ---------------------------------------------------------------------------

pub struct DmLanPairingSessionManager {
    clock: CallbackClock,
    inner: Arc<Mutex<LanPairingSessionManager<CallbackClock>>>,
}

#[no_mangle]
pub extern "C" fn dm_lan_pairing_manager_new(
    clock: DmClockVTable,
    qr_ttl_ns: u64,
    max_pin_failures: u32,
    pin_cooldown_ns: u64,
) -> *mut DmLanPairingSessionManager {
    let cb_clock = CallbackClock { vtable: clock };
    let mgr = LanPairingSessionManager::with_pin_policy(
        cb_clock,
        qr_ttl_ns,
        max_pin_failures,
        pin_cooldown_ns,
    );
    Box::into_raw(Box::new(DmLanPairingSessionManager {
        clock: cb_clock,
        inner: Arc::new(Mutex::new(mgr)),
    }))
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_pairing_manager_free(mgr: *mut DmLanPairingSessionManager) {
    if !mgr.is_null() {
        let _ = unsafe { Box::from_raw(mgr) };
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_pairing_manager_refresh_pairing(
    mgr: *mut DmLanPairingSessionManager,
) -> bool {
    if mgr.is_null() {
        return false;
    }
    let obj = unsafe { &*mgr };
    let now_ns = obj.clock.now_ns();
    obj.inner
        .lock()
        .unwrap()
        .refresh_pairing_random(now_ns)
        .is_ok()
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_pairing_manager_current_pin(
    mgr: *const DmLanPairingSessionManager,
    out: *mut DmOwnedBytes,
) -> bool {
    if mgr.is_null() || out.is_null() {
        return false;
    }
    let pin = unsafe { (*mgr).inner.lock().unwrap().current_pin().to_string() };
    unsafe { *out = DmOwnedBytes::from_string(pin) };
    true
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_pairing_manager_current_pin_if_valid(
    mgr: *const DmLanPairingSessionManager,
    out_pin: *mut DmOwnedBytes,
    out_generation: *mut u64,
) -> bool {
    if mgr.is_null() {
        return false;
    }
    let Some((pin, generation)) = (unsafe { (*mgr).inner.lock().unwrap().current_pin_if_valid() })
    else {
        return false;
    };
    if !out_pin.is_null() {
        unsafe { *out_pin = DmOwnedBytes::from_string(pin) };
    }
    if !out_generation.is_null() {
        unsafe { *out_generation = generation };
    }
    true
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_pairing_manager_pairing_generation(
    mgr: *const DmLanPairingSessionManager,
) -> u64 {
    if mgr.is_null() {
        return 0;
    }
    unsafe { (*mgr).inner.lock().unwrap().pairing_generation() }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_pairing_manager_current_qr_token(
    mgr: *const DmLanPairingSessionManager,
    out_token: *mut u8,
) -> bool {
    if mgr.is_null() || out_token.is_null() {
        return false;
    }
    let tok = unsafe { (*mgr).inner.lock().unwrap().current_qr_token() };
    unsafe { ptr::copy_nonoverlapping(tok.as_ptr(), out_token, 16) };
    true
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_pairing_manager_current_qr_token_hex(
    mgr: *const DmLanPairingSessionManager,
    out: *mut DmOwnedBytes,
) -> bool {
    if mgr.is_null() || out.is_null() {
        return false;
    }
    let hex = unsafe { (*mgr).inner.lock().unwrap().current_qr_token_hex() };
    unsafe { *out = DmOwnedBytes::from_string(hex) };
    true
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_pairing_manager_is_pin_valid(
    mgr: *const DmLanPairingSessionManager,
) -> bool {
    if mgr.is_null() {
        return false;
    }
    unsafe { (*mgr).inner.lock().unwrap().is_pin_valid() }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_pairing_manager_is_pin_locked_out(
    mgr: *const DmLanPairingSessionManager,
) -> bool {
    if mgr.is_null() {
        return false;
    }
    unsafe { (*mgr).inner.lock().unwrap().is_pin_locked_out() }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_pairing_manager_pin_cooldown_remaining_ns(
    mgr: *const DmLanPairingSessionManager,
) -> u64 {
    if mgr.is_null() {
        return 0;
    }
    unsafe { (*mgr).inner.lock().unwrap().pin_cooldown_remaining_ns() }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_pairing_manager_is_qr_token_valid(
    mgr: *const DmLanPairingSessionManager,
) -> bool {
    if mgr.is_null() {
        return false;
    }
    let obj = unsafe { &*mgr };
    let now_ns = obj.clock.now_ns();
    obj.inner.lock().unwrap().is_qr_token_valid(now_ns)
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_pairing_manager_qr_remaining_seconds(
    mgr: *const DmLanPairingSessionManager,
) -> u64 {
    if mgr.is_null() {
        return 0;
    }
    let obj = unsafe { &*mgr };
    let now_ns = obj.clock.now_ns();
    obj.inner.lock().unwrap().qr_remaining_seconds(now_ns)
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_pairing_manager_try_acquire_qr_token(
    mgr: *mut DmLanPairingSessionManager,
    out_token: *mut u8,
    out_generation: *mut u64,
) -> bool {
    if mgr.is_null() {
        return false;
    }
    let obj = unsafe { &*mgr };
    let now_ns = obj.clock.now_ns();
    let Some((tok, generation)) = obj.inner.lock().unwrap().try_acquire_qr_token(now_ns) else {
        return false;
    };
    if !out_token.is_null() {
        unsafe { ptr::copy_nonoverlapping(tok.as_ptr(), out_token, 16) };
    }
    if !out_generation.is_null() {
        unsafe { *out_generation = generation };
    }
    true
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_pairing_manager_release_qr_token(
    mgr: *mut DmLanPairingSessionManager,
    generation: u64,
) {
    if mgr.is_null() {
        return;
    }
    let mut guard = unsafe { (*mgr).inner.lock().unwrap() };
    let gen_id = if generation == 0 {
        guard.pairing_generation()
    } else {
        generation
    };
    guard.release_qr_token(gen_id);
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_pairing_manager_consume_qr_token(
    mgr: *mut DmLanPairingSessionManager,
    generation: u64,
) {
    if mgr.is_null() {
        return;
    }
    let mut guard = unsafe { (*mgr).inner.lock().unwrap() };
    let gen_id = if generation == 0 {
        guard.pairing_generation()
    } else {
        generation
    };
    guard.consume_qr_token(gen_id);
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_pairing_manager_build_qr_uri(
    mgr: *const DmLanPairingSessionManager,
    local_ip: DmSlice,
    tcp_port: u16,
    host_name: DmSlice,
    host_fingerprint: DmSlice,
    allow_loopback: bool,
    out: *mut DmOwnedBytes,
) -> bool {
    if mgr.is_null() || out.is_null() {
        return false;
    }
    let (Ok(ip), Ok(name), Ok(fp)) = (
        unsafe { local_ip.as_str() },
        unsafe { host_name.as_str() },
        unsafe { host_fingerprint.as_str() },
    ) else {
        return false;
    };
    let uri = unsafe {
        (*mgr)
            .inner
            .lock()
            .unwrap()
            .build_pairing_qr_uri(ip, tcp_port, name, fp, allow_loopback)
    };
    unsafe { *out = DmOwnedBytes::from_string(uri) };
    true
}

// ---------------------------------------------------------------------------
// LanDiscoveryResponder
// ---------------------------------------------------------------------------

pub struct DmLanDiscoveryResponder {
    inner: Mutex<LanDiscoveryResponder>,
}

#[no_mangle]
pub extern "C" fn dm_lan_discovery_responder_new() -> *mut DmLanDiscoveryResponder {
    Box::into_raw(Box::new(DmLanDiscoveryResponder {
        inner: Mutex::new(LanDiscoveryResponder::new()),
    }))
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_discovery_responder_free(r: *mut DmLanDiscoveryResponder) {
    if !r.is_null() {
        let _ = unsafe { Box::from_raw(r) };
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_discovery_responder_start(
    r: *mut DmLanDiscoveryResponder,
    udp_port: u16,
    host_name: DmSlice,
    fingerprint: DmSlice,
    os_tag: DmSlice,
    tcp_port: u16,
    allow_loopback: bool,
    bind_ip: DmSlice,
) -> bool {
    if r.is_null() {
        return false;
    }
    let (Ok(name), Ok(fp), Ok(os), Ok(bind)) = (
        unsafe { host_name.as_str() },
        unsafe { fingerprint.as_str() },
        unsafe { os_tag.as_str() },
        unsafe { bind_ip.as_str() },
    ) else {
        return false;
    };
    unsafe {
        (*r).inner
            .lock()
            .unwrap()
            .start(
                udp_port,
                name.to_string(),
                fp.to_string(),
                os.to_string(),
                tcp_port,
                allow_loopback,
                bind,
            )
            .is_ok()
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_discovery_responder_stop(r: *mut DmLanDiscoveryResponder) {
    if r.is_null() {
        return;
    }
    unsafe { (*r).inner.lock().unwrap().stop() };
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_discovery_responder_update_advertisement(
    r: *mut DmLanDiscoveryResponder,
    host_name: DmSlice,
    fingerprint: DmSlice,
    tcp_port: u16,
) {
    if r.is_null() {
        return;
    }
    let (Ok(name), Ok(fp)) = (unsafe { host_name.as_str() }, unsafe {
        fingerprint.as_str()
    }) else {
        return;
    };
    unsafe {
        (*r).inner
            .lock()
            .unwrap()
            .update_advertisement(name.to_string(), fp.to_string(), tcp_port);
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_discovery_responder_set_usb_ips(
    r: *mut DmLanDiscoveryResponder,
    usb_ips: *const DmSlice,
    count: usize,
) {
    if r.is_null() {
        return;
    }
    if count > 0 && (usb_ips.is_null() || !is_valid_slice_len::<DmSlice>(count, K_MAX_FFI_USB_IPS))
    {
        return;
    }
    let mut list = Vec::with_capacity(count);
    if count > 0 {
        for s in unsafe { std::slice::from_raw_parts(usb_ips, count) } {
            if let Ok(text) = unsafe { s.as_str() } {
                list.push(text.to_string());
            }
        }
    }
    unsafe { (*r).inner.lock().unwrap().set_usb_ips(list) };
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_discovery_responder_pump(r: *mut DmLanDiscoveryResponder) -> usize {
    if r.is_null() {
        return 0;
    }
    unsafe { (*r).inner.lock().unwrap().pump() }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_discovery_responder_is_running(
    r: *const DmLanDiscoveryResponder,
) -> bool {
    if r.is_null() {
        return false;
    }
    unsafe { (*r).inner.lock().unwrap().is_running() }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_discovery_responder_local_port(
    r: *const DmLanDiscoveryResponder,
) -> u16 {
    if r.is_null() {
        return 0;
    }
    unsafe { (*r).inner.lock().unwrap().local_port() }
}

// ---------------------------------------------------------------------------
// UDP bind packet + Diagnostics + Pacing + Accounting
// ---------------------------------------------------------------------------

#[no_mangle]
pub unsafe extern "C" fn dm_lan_build_udp_bind_packet(
    udp_video_key: *const u8,
    session_nonce: u32,
    out_packet: *mut u8,
) -> bool {
    if udp_video_key.is_null() || out_packet.is_null() {
        return false;
    }
    let key: &[u8; AEAD_KEY_SIZE] = unsafe { &*(udp_video_key as *const [u8; AEAD_KEY_SIZE]) };
    let pkt = build_udp_bind_packet(key, session_nonce);
    unsafe { ptr::copy_nonoverlapping(pkt.as_ptr(), out_packet, K_LAN_UDP_BIND_PACKET_SIZE) };
    true
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_verify_udp_bind_packet(
    udp_video_key: *const u8,
    session_nonce: u32,
    datagram: DmSlice,
) -> bool {
    if udp_video_key.is_null() {
        return false;
    }
    let Ok(bytes) = (unsafe { datagram.as_bytes() }) else {
        return false;
    };
    let key: &[u8; AEAD_KEY_SIZE] = unsafe { &*(udp_video_key as *const [u8; AEAD_KEY_SIZE]) };
    verify_udp_bind_packet(key, session_nonce, bytes)
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct DmPrevStreamLanSummary {
    pub valid: bool,
    pub stream_id: u32,
    pub udp_sent_frames: u64,
    pub udp_bytes: u64,
    pub fallback_tcp_queued: u64,
    pub fallback_frame_too_large: u64,
    pub fallback_no_bind: u64,
    pub fallback_session_gate: u64,
    pub fallback_session_pending_tcp_bytes: u64,
    pub cfg_rx: u64,
    pub bind_ok: u64,
    pub first_cfg_ms: i64,
    pub bind_ms: i64,
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct DmLanLinkMetrics {
    pub rtt_us: u32,
    pub jitter_us: u32,
    pub loss_ppm: u32,
    pub fec_recovered_frames: u32,
    pub unrecoverable_frames: u32,
    pub rx_bitrate_kbps: u32,
    pub target_bitrate_kbps: u32,
    pub udp_bound: bool,
    pub fallback_tcp: bool,
    pub udp_frames_sent: u64,
    pub tcp_fallback_frames: u64,
    pub udp_bytes_sent: u64,
    pub udp_data_bytes_sent: u64,
    pub udp_fec_bytes_sent: u64,
    pub udp_datagrams_sent: u64,
    pub udp_frames_failed: u64,
    pub udp_partial_bytes_sent: u64,
    pub fallback_no_bind_frames: u64,
    pub fallback_config_frames: u64,
    pub fallback_frame_too_large_frames: u64,
    pub fallback_session_gate_frames: u64,
    pub fallback_session_not_streaming: u64,
    pub fallback_session_pending_idr: u64,
    pub fallback_session_pending_tcp_bytes: u64,
    pub fallback_stream_mismatch_frames: u64,
    pub fallback_send_error_frames: u64,
    pub fallback_attempts: u64,
    pub fallback_tcp_queued_frames: u64,
    pub fallback_tcp_rejected_frames: u64,
    pub fallback_tcp_sent_frames: u64,
    pub fallback_resolved_attempts: u64,
    pub udp_open: bool,
    pub udp_state: u8,
    pub first_fallback_reason: u8,
    pub active_fallback_reason: u8,
    pub latest_fallback_reason: u8,
    pub host_bind_timeout_path: u8,
    pub udp_open_failed_events: u64,
    pub client_fallback_flag_events: u64,
    pub client_fallback_flag_after_fallback_events: u64,
    pub host_bind_timeout_events: u64,
    pub late_bind_events: u64,
    pub config_received_events: u64,
    pub config_ack_events: u64,
    pub config_ack_send_failed_events: u64,
    pub bind_verified_events: u64,
    pub fallback_udp_open_failed_frames: u64,
    pub fallback_client_flag_frames: u64,
    pub fallback_host_bind_timeout_frames: u64,
    pub has_diag_origin_ns: bool,
    pub diag_origin_ns: u64,
    pub has_first_config_received_ns: bool,
    pub first_config_received_ns: u64,
    pub has_config_received_ns: bool,
    pub last_config_received_ns: u64,
    pub has_first_config_ack_generated_ns: bool,
    pub first_config_ack_generated_ns: u64,
    pub has_config_ack_ns: bool,
    pub last_config_ack_ns: u64,
    pub has_bind_verified_ns: bool,
    pub bind_verified_ns: u64,
    pub has_late_bind_ns: bool,
    pub late_bind_ns: u64,
    pub has_first_udp_sent_ns: bool,
    pub first_udp_sent_ns: u64,
    pub has_first_fallback_ns: bool,
    pub first_fallback_ns: u64,
    pub has_latest_fallback_ns: bool,
    pub latest_fallback_ns: u64,
    pub has_host_bind_timeout_ns: bool,
    pub host_bind_timeout_ns: u64,
    pub diag_video_stream_id: u32,
    pub diag_key_epoch: u8,
    pub prev_stream: DmPrevStreamLanSummary,
    pub udp_audio_active: bool,
    pub udp_audio_sent: u64,
}

fn fallback_reason_from_u8(v: u8) -> LanUdpFallbackReason {
    match v {
        1 => LanUdpFallbackReason::LocalUdpOpenFailed,
        2 => LanUdpFallbackReason::ClientFallbackTcpFlag,
        3 => LanUdpFallbackReason::HostBindTimeout,
        _ => LanUdpFallbackReason::None,
    }
}

fn bind_timeout_path_from_u8(v: u8) -> LanUdpBindTimeoutPath {
    match v {
        1 => LanUdpBindTimeoutPath::PumpBindPackets,
        2 => LanUdpBindTimeoutPath::SendVideoFrame,
        _ => LanUdpBindTimeoutPath::None,
    }
}

fn udp_state_from_u8(v: u8) -> LanUdpState {
    match v {
        1 => LanUdpState::UdpOpenFailed,
        2 => LanUdpState::AwaitingBind,
        3 => LanUdpState::UdpBound,
        4 => LanUdpState::UdpActive,
        5 => LanUdpState::FallbackClientFlag,
        6 => LanUdpState::FallbackHostBindTimeout,
        7 => LanUdpState::LateBindAfterFallback,
        _ => LanUdpState::Idle,
    }
}

fn metrics_to_c(m: &LanLinkMetrics) -> DmLanLinkMetrics {
    DmLanLinkMetrics {
        rtt_us: m.rtt_us,
        jitter_us: m.jitter_us,
        loss_ppm: m.loss_ppm,
        fec_recovered_frames: m.fec_recovered_frames,
        unrecoverable_frames: m.unrecoverable_frames,
        rx_bitrate_kbps: m.rx_bitrate_kbps,
        target_bitrate_kbps: m.target_bitrate_kbps,
        udp_bound: m.udp_bound,
        fallback_tcp: m.fallback_tcp,
        udp_frames_sent: m.udp_frames_sent,
        tcp_fallback_frames: m.tcp_fallback_frames,
        udp_bytes_sent: m.udp_bytes_sent,
        udp_data_bytes_sent: m.udp_data_bytes_sent,
        udp_fec_bytes_sent: m.udp_fec_bytes_sent,
        udp_datagrams_sent: m.udp_datagrams_sent,
        udp_frames_failed: m.udp_frames_failed,
        udp_partial_bytes_sent: m.udp_partial_bytes_sent,
        fallback_no_bind_frames: m.fallback_no_bind_frames,
        fallback_config_frames: m.fallback_config_frames,
        fallback_frame_too_large_frames: m.fallback_frame_too_large_frames,
        fallback_session_gate_frames: m.fallback_session_gate_frames,
        fallback_session_not_streaming: m.fallback_session_not_streaming,
        fallback_session_pending_idr: m.fallback_session_pending_idr,
        fallback_session_pending_tcp_bytes: m.fallback_session_pending_tcp_bytes,
        fallback_stream_mismatch_frames: m.fallback_stream_mismatch_frames,
        fallback_send_error_frames: m.fallback_send_error_frames,
        fallback_attempts: m.fallback_attempts,
        fallback_tcp_queued_frames: m.fallback_tcp_queued_frames,
        fallback_tcp_rejected_frames: m.fallback_tcp_rejected_frames,
        fallback_tcp_sent_frames: m.fallback_tcp_sent_frames,
        fallback_resolved_attempts: m.fallback_resolved_attempts,
        udp_open: m.udp_open,
        udp_state: m.udp_state as u8,
        first_fallback_reason: m.first_fallback_reason as u8,
        active_fallback_reason: m.active_fallback_reason as u8,
        latest_fallback_reason: m.latest_fallback_reason as u8,
        host_bind_timeout_path: m.host_bind_timeout_path as u8,
        udp_open_failed_events: m.udp_open_failed_events,
        client_fallback_flag_events: m.client_fallback_flag_events,
        client_fallback_flag_after_fallback_events: m.client_fallback_flag_after_fallback_events,
        host_bind_timeout_events: m.host_bind_timeout_events,
        late_bind_events: m.late_bind_events,
        config_received_events: m.config_received_events,
        config_ack_events: m.config_ack_events,
        config_ack_send_failed_events: m.config_ack_send_failed_events,
        bind_verified_events: m.bind_verified_events,
        fallback_udp_open_failed_frames: m.fallback_udp_open_failed_frames,
        fallback_client_flag_frames: m.fallback_client_flag_frames,
        fallback_host_bind_timeout_frames: m.fallback_host_bind_timeout_frames,
        has_diag_origin_ns: m.has_diag_origin_ns,
        diag_origin_ns: m.diag_origin_ns,
        has_first_config_received_ns: m.has_first_config_received_ns,
        first_config_received_ns: m.first_config_received_ns,
        has_config_received_ns: m.has_config_received_ns,
        last_config_received_ns: m.last_config_received_ns,
        has_first_config_ack_generated_ns: m.has_first_config_ack_generated_ns,
        first_config_ack_generated_ns: m.first_config_ack_generated_ns,
        has_config_ack_ns: m.has_config_ack_ns,
        last_config_ack_ns: m.last_config_ack_ns,
        has_bind_verified_ns: m.has_bind_verified_ns,
        bind_verified_ns: m.bind_verified_ns,
        has_late_bind_ns: m.has_late_bind_ns,
        late_bind_ns: m.late_bind_ns,
        has_first_udp_sent_ns: m.has_first_udp_sent_ns,
        first_udp_sent_ns: m.first_udp_sent_ns,
        has_first_fallback_ns: m.has_first_fallback_ns,
        first_fallback_ns: m.first_fallback_ns,
        has_latest_fallback_ns: m.has_latest_fallback_ns,
        latest_fallback_ns: m.latest_fallback_ns,
        has_host_bind_timeout_ns: m.has_host_bind_timeout_ns,
        host_bind_timeout_ns: m.host_bind_timeout_ns,
        diag_video_stream_id: m.diag_video_stream_id,
        diag_key_epoch: m.diag_key_epoch,
        prev_stream: DmPrevStreamLanSummary {
            valid: m.prev_stream.valid,
            stream_id: m.prev_stream.stream_id,
            udp_sent_frames: m.prev_stream.udp_sent_frames,
            udp_bytes: m.prev_stream.udp_bytes,
            fallback_tcp_queued: m.prev_stream.fallback_tcp_queued,
            fallback_frame_too_large: m.prev_stream.fallback_frame_too_large,
            fallback_no_bind: m.prev_stream.fallback_no_bind,
            fallback_session_gate: m.prev_stream.fallback_session_gate,
            fallback_session_pending_tcp_bytes: m.prev_stream.fallback_session_pending_tcp_bytes,
            cfg_rx: m.prev_stream.cfg_rx,
            bind_ok: m.prev_stream.bind_ok,
            first_cfg_ms: m.prev_stream.first_cfg_ms,
            bind_ms: m.prev_stream.bind_ms,
        },
        udp_audio_active: m.udp_audio_active,
        udp_audio_sent: m.udp_audio_sent,
    }
}

fn metrics_from_c(m: &DmLanLinkMetrics) -> LanLinkMetrics {
    LanLinkMetrics {
        rtt_us: m.rtt_us,
        jitter_us: m.jitter_us,
        loss_ppm: m.loss_ppm,
        fec_recovered_frames: m.fec_recovered_frames,
        unrecoverable_frames: m.unrecoverable_frames,
        rx_bitrate_kbps: m.rx_bitrate_kbps,
        target_bitrate_kbps: m.target_bitrate_kbps,
        udp_bound: m.udp_bound,
        fallback_tcp: m.fallback_tcp,
        udp_frames_sent: m.udp_frames_sent,
        tcp_fallback_frames: m.tcp_fallback_frames,
        udp_bytes_sent: m.udp_bytes_sent,
        udp_data_bytes_sent: m.udp_data_bytes_sent,
        udp_fec_bytes_sent: m.udp_fec_bytes_sent,
        udp_datagrams_sent: m.udp_datagrams_sent,
        udp_frames_failed: m.udp_frames_failed,
        udp_partial_bytes_sent: m.udp_partial_bytes_sent,
        fallback_no_bind_frames: m.fallback_no_bind_frames,
        fallback_config_frames: m.fallback_config_frames,
        fallback_frame_too_large_frames: m.fallback_frame_too_large_frames,
        fallback_session_gate_frames: m.fallback_session_gate_frames,
        fallback_session_not_streaming: m.fallback_session_not_streaming,
        fallback_session_pending_idr: m.fallback_session_pending_idr,
        fallback_session_pending_tcp_bytes: m.fallback_session_pending_tcp_bytes,
        fallback_stream_mismatch_frames: m.fallback_stream_mismatch_frames,
        fallback_send_error_frames: m.fallback_send_error_frames,
        fallback_attempts: m.fallback_attempts,
        fallback_tcp_queued_frames: m.fallback_tcp_queued_frames,
        fallback_tcp_rejected_frames: m.fallback_tcp_rejected_frames,
        fallback_tcp_sent_frames: m.fallback_tcp_sent_frames,
        fallback_resolved_attempts: m.fallback_resolved_attempts,
        udp_open: m.udp_open,
        udp_state: udp_state_from_u8(m.udp_state),
        first_fallback_reason: fallback_reason_from_u8(m.first_fallback_reason),
        active_fallback_reason: fallback_reason_from_u8(m.active_fallback_reason),
        latest_fallback_reason: fallback_reason_from_u8(m.latest_fallback_reason),
        host_bind_timeout_path: bind_timeout_path_from_u8(m.host_bind_timeout_path),
        udp_open_failed_events: m.udp_open_failed_events,
        client_fallback_flag_events: m.client_fallback_flag_events,
        client_fallback_flag_after_fallback_events: m.client_fallback_flag_after_fallback_events,
        host_bind_timeout_events: m.host_bind_timeout_events,
        late_bind_events: m.late_bind_events,
        config_received_events: m.config_received_events,
        config_ack_events: m.config_ack_events,
        config_ack_send_failed_events: m.config_ack_send_failed_events,
        bind_verified_events: m.bind_verified_events,
        fallback_udp_open_failed_frames: m.fallback_udp_open_failed_frames,
        fallback_client_flag_frames: m.fallback_client_flag_frames,
        fallback_host_bind_timeout_frames: m.fallback_host_bind_timeout_frames,
        has_diag_origin_ns: m.has_diag_origin_ns,
        diag_origin_ns: m.diag_origin_ns,
        has_first_config_received_ns: m.has_first_config_received_ns,
        first_config_received_ns: m.first_config_received_ns,
        has_config_received_ns: m.has_config_received_ns,
        last_config_received_ns: m.last_config_received_ns,
        has_first_config_ack_generated_ns: m.has_first_config_ack_generated_ns,
        first_config_ack_generated_ns: m.first_config_ack_generated_ns,
        has_config_ack_ns: m.has_config_ack_ns,
        last_config_ack_ns: m.last_config_ack_ns,
        has_bind_verified_ns: m.has_bind_verified_ns,
        bind_verified_ns: m.bind_verified_ns,
        has_late_bind_ns: m.has_late_bind_ns,
        late_bind_ns: m.late_bind_ns,
        has_first_udp_sent_ns: m.has_first_udp_sent_ns,
        first_udp_sent_ns: m.first_udp_sent_ns,
        has_first_fallback_ns: m.has_first_fallback_ns,
        first_fallback_ns: m.first_fallback_ns,
        has_latest_fallback_ns: m.has_latest_fallback_ns,
        latest_fallback_ns: m.latest_fallback_ns,
        has_host_bind_timeout_ns: m.has_host_bind_timeout_ns,
        host_bind_timeout_ns: m.host_bind_timeout_ns,
        diag_video_stream_id: m.diag_video_stream_id,
        diag_key_epoch: m.diag_key_epoch,
        prev_stream: PrevStreamLanSummary {
            valid: m.prev_stream.valid,
            stream_id: m.prev_stream.stream_id,
            udp_sent_frames: m.prev_stream.udp_sent_frames,
            udp_bytes: m.prev_stream.udp_bytes,
            fallback_tcp_queued: m.prev_stream.fallback_tcp_queued,
            fallback_frame_too_large: m.prev_stream.fallback_frame_too_large,
            fallback_no_bind: m.prev_stream.fallback_no_bind,
            fallback_session_gate: m.prev_stream.fallback_session_gate,
            fallback_session_pending_tcp_bytes: m.prev_stream.fallback_session_pending_tcp_bytes,
            cfg_rx: m.prev_stream.cfg_rx,
            bind_ok: m.prev_stream.bind_ok,
            first_cfg_ms: m.prev_stream.first_cfg_ms,
            bind_ms: m.prev_stream.bind_ms,
        },
        udp_audio_active: m.udp_audio_active,
        udp_audio_sent: m.udp_audio_sent,
    }
}

#[no_mangle]
pub extern "C" fn dm_lan_udp_fallback_reason_name(reason: u8) -> DmSlice {
    DmSlice::from_str(lan_udp_fallback_reason_name(fallback_reason_from_u8(
        reason,
    )))
}

#[no_mangle]
pub extern "C" fn dm_lan_udp_bind_timeout_path_name(path: u8) -> DmSlice {
    DmSlice::from_str(lan_udp_bind_timeout_path_name(bind_timeout_path_from_u8(
        path,
    )))
}

#[no_mangle]
pub extern "C" fn dm_lan_udp_state_name(state: u8) -> DmSlice {
    DmSlice::from_str(lan_udp_state_name(udp_state_from_u8(state)))
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_format_udp_diagnostics(
    metrics: *const DmLanLinkMetrics,
    has_external_origin_ns: bool,
    external_origin_ns: u64,
    out: *mut DmOwnedBytes,
) -> bool {
    if metrics.is_null() || out.is_null() {
        return false;
    }
    let m = metrics_from_c(unsafe { &*metrics });
    let origin = has_external_origin_ns.then_some(external_origin_ns);
    let formatted = format_lan_udp_diagnostics(&m, origin);
    unsafe { *out = DmOwnedBytes::from_string(formatted) };
    true
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct DmLanUdpFrameSendAccounting {
    pub sent_bytes: u64,
    pub sent_data_bytes: u64,
    pub sent_fec_bytes: u64,
    pub sent_datagrams: u64,
    pub partial_bytes: u64,
    pub failed_shard_index: usize,
    pub failed: bool,
    pub has_failed_is_parity: bool,
    pub failed_is_parity: bool,
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct DmLanUdpPacingPlan {
    pub enabled: bool,
    pub interval_us: u32,
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_udp_datagram_is_parity(
    datagram: DmSlice,
    out_is_parity: *mut bool,
) -> bool {
    let Ok(bytes) = (unsafe { datagram.as_bytes() }) else {
        return false;
    };
    let Some(is_parity) = lan_udp_datagram_is_parity(bytes) else {
        return false;
    };
    if !out_is_parity.is_null() {
        unsafe { *out_is_parity = is_parity };
    }
    true
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_udp_record_shard_result(
    acc: *mut DmLanUdpFrameSendAccounting,
    shard_index: usize,
    data_shards: usize,
    datagram: DmSlice,
    result: DmIoResult,
) -> bool {
    if acc.is_null() {
        return false;
    }
    let Ok(bytes) = (unsafe { datagram.as_bytes() }) else {
        return false;
    };
    let c_acc = unsafe { &mut *acc };
    let mut r_acc = LanUdpFrameSendAccounting {
        sent_bytes: c_acc.sent_bytes,
        sent_data_bytes: c_acc.sent_data_bytes,
        sent_fec_bytes: c_acc.sent_fec_bytes,
        sent_datagrams: c_acc.sent_datagrams,
        partial_bytes: c_acc.partial_bytes,
        failed_shard_index: c_acc.failed_shard_index,
        failed: c_acc.failed,
    };
    let ok = record_lan_udp_shard_result(
        &mut r_acc,
        shard_index,
        data_shards,
        bytes,
        IoResult {
            status: io_status_from_u8(result.status),
            bytes: result.bytes,
        },
    );
    c_acc.sent_bytes = r_acc.sent_bytes;
    c_acc.sent_data_bytes = r_acc.sent_data_bytes;
    c_acc.sent_fec_bytes = r_acc.sent_fec_bytes;
    c_acc.sent_datagrams = r_acc.sent_datagrams;
    c_acc.partial_bytes = r_acc.partial_bytes;
    c_acc.failed_shard_index = r_acc.failed_shard_index;
    c_acc.failed = r_acc.failed;
    if !ok {
        if let Some(p) = lan_udp_datagram_is_parity(bytes) {
            c_acc.has_failed_is_parity = true;
            c_acc.failed_is_parity = p;
        }
    }
    ok
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_udp_finalize_frame_send_accounting(
    metrics: *mut DmLanLinkMetrics,
    acc: *const DmLanUdpFrameSendAccounting,
    _data_shards: usize,
) -> u8 {
    if metrics.is_null() || acc.is_null() {
        return LanVideoSendOutcome::Error as u8;
    }
    let c_metrics = unsafe { &mut *metrics };
    let c_acc = unsafe { &*acc };
    let mut r_metrics = metrics_from_c(c_metrics);
    let r_acc = LanUdpFrameSendAccounting {
        sent_bytes: c_acc.sent_bytes,
        sent_data_bytes: c_acc.sent_data_bytes,
        sent_fec_bytes: c_acc.sent_fec_bytes,
        sent_datagrams: c_acc.sent_datagrams,
        partial_bytes: c_acc.partial_bytes,
        failed_shard_index: c_acc.failed_shard_index,
        failed: c_acc.failed,
    };
    let outcome = finalize_lan_udp_frame_send_accounting(&mut r_metrics, &r_acc);
    *c_metrics = metrics_to_c(&r_metrics);
    outcome as u8
}

#[no_mangle]
pub extern "C" fn dm_lan_udp_compute_pacing_plan(
    total_shards: usize,
    pacing_interval_us: u32,
) -> DmLanUdpPacingPlan {
    let plan: LanUdpPacingPlan = compute_lan_udp_pacing_plan(total_shards, pacing_interval_us);
    DmLanUdpPacingPlan {
        enabled: plan.enabled,
        interval_us: plan.interval_us,
    }
}

// ---------------------------------------------------------------------------
// LanUdpVideoSender
// ---------------------------------------------------------------------------

pub struct DmLanUdpVideoSender {
    inner: Arc<LanUdpVideoSender>,
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_udp_sender_new(
    udp_video_key: *const u8,
    session_nonce: u32,
    initial_bitrate_kbps: u32,
    max_bitrate_kbps: u32,
    min_bitrate_kbps: u32,
) -> *mut DmLanUdpVideoSender {
    if udp_video_key.is_null() {
        return ptr::null_mut();
    }
    let mut key = [0u8; AEAD_KEY_SIZE];
    unsafe { ptr::copy_nonoverlapping(udp_video_key, key.as_mut_ptr(), AEAD_KEY_SIZE) };
    let sender = LanUdpVideoSender::new(
        key,
        session_nonce,
        initial_bitrate_kbps,
        max_bitrate_kbps,
        min_bitrate_kbps,
    );
    secure_zero(&mut key);
    Box::into_raw(Box::new(DmLanUdpVideoSender {
        inner: Arc::new(sender),
    }))
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_udp_sender_free(sender: *mut DmLanUdpVideoSender) {
    if !sender.is_null() {
        let _ = unsafe { Box::from_raw(sender) };
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_udp_sender_start(
    sender: *mut DmLanUdpVideoSender,
    preferred_udp_port: u16,
    allow_loopback: bool,
    bind_ip: DmSlice,
) -> bool {
    if sender.is_null() {
        return false;
    }
    let Ok(ip) = (unsafe { bind_ip.as_str() }) else {
        return false;
    };
    unsafe {
        (*sender)
            .inner
            .start(preferred_udp_port, allow_loopback, ip)
            .is_ok()
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_udp_sender_stop(sender: *mut DmLanUdpVideoSender) {
    if !sender.is_null() {
        unsafe { (*sender).inner.stop() };
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_udp_sender_is_open(sender: *const DmLanUdpVideoSender) -> bool {
    if sender.is_null() {
        return false;
    }
    unsafe { (*sender).inner.is_open() }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_udp_sender_local_port(sender: *const DmLanUdpVideoSender) -> u16 {
    if sender.is_null() {
        return 0;
    }
    unsafe { (*sender).inner.local_port() }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_udp_sender_set_expected_peer_ip(
    sender: *mut DmLanUdpVideoSender,
    peer_ip: DmSlice,
) {
    if sender.is_null() {
        return;
    }
    if let Ok(ip) = unsafe { peer_ip.as_str() } {
        unsafe { (*sender).inner.set_expected_peer_ip(ip.to_string()) };
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_udp_sender_reset_binding(sender: *mut DmLanUdpVideoSender) {
    if !sender.is_null() {
        unsafe { (*sender).inner.reset_binding() };
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_udp_sender_handle_video_config(
    sender: *mut DmLanUdpVideoSender,
    request: *const DmLanVideoConfigMessage,
    now_ns: u64,
    out_ack: *mut DmLanVideoConfigMessage,
) -> bool {
    if sender.is_null() || request.is_null() || out_ack.is_null() {
        return false;
    }
    let Ok(req) = (unsafe { (*request).to_proto() }) else {
        return false;
    };
    let ack = unsafe { (*sender).inner.handle_video_config(&req, now_ns) };
    unsafe { *out_ack = DmLanVideoConfigMessage::from(ack) };
    true
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_udp_sender_pump_bind_packets(
    sender: *mut DmLanUdpVideoSender,
    now_ns: u64,
) -> bool {
    if sender.is_null() {
        return false;
    }
    unsafe { (*sender).inner.pump_bind_packets(now_ns) }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_udp_sender_on_transport_feedback(
    sender: *mut DmLanUdpVideoSender,
    feedback: *const DmLanTransportFeedbackMessage,
) -> u32 {
    if sender.is_null() || feedback.is_null() {
        return 0;
    }
    let fb = (*unsafe { &*feedback }).into();
    unsafe { (*sender).inner.on_transport_feedback(&fb) }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_udp_sender_set_max_bitrate_kbps(
    sender: *mut DmLanUdpVideoSender,
    max_bitrate_kbps: u32,
) {
    if !sender.is_null() {
        unsafe { (*sender).inner.set_max_bitrate_kbps(max_bitrate_kbps) };
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_udp_sender_set_stream_bitrate_limit_mbps(
    sender: *mut DmLanUdpVideoSender,
    max_mbps: u16,
) {
    if !sender.is_null() {
        unsafe { (*sender).inner.set_stream_bitrate_limit_mbps(max_mbps) };
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_udp_sender_try_send_session_frame(
    sender: *mut DmLanUdpVideoSender,
    session: *const DmHostSession,
    annex_b_frame: DmSlice,
    timestamp_us: u64,
    is_keyframe: bool,
    now_ns: u64,
) -> u8 {
    if sender.is_null() || session.is_null() {
        return LanVideoSendOutcome::FallbackToTcp as u8;
    }
    let Ok(bytes) = (unsafe { annex_b_frame.as_bytes() }) else {
        return LanVideoSendOutcome::Error as u8;
    };
    unsafe {
        (*sender).inner.try_send_session_frame(
            (*session).inner(),
            bytes,
            timestamp_us,
            is_keyframe,
            now_ns,
        ) as u8
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_udp_sender_send_video_frame(
    sender: *mut DmLanUdpVideoSender,
    annex_b_frame: DmSlice,
    timestamp_us: u64,
    is_keyframe: bool,
    is_recovery_idr: bool,
    now_ns: u64,
) -> u8 {
    if sender.is_null() {
        return LanVideoSendOutcome::Error as u8;
    }
    let Ok(bytes) = (unsafe { annex_b_frame.as_bytes() }) else {
        return LanVideoSendOutcome::Error as u8;
    };
    unsafe {
        (*sender)
            .inner
            .send_video_frame(bytes, timestamp_us, is_keyframe, is_recovery_idr, now_ns)
            as u8
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_udp_sender_udp_audio_active(
    sender: *const DmLanUdpVideoSender,
) -> bool {
    if sender.is_null() {
        return false;
    }
    unsafe { (*sender).inner.udp_audio_active() }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_udp_sender_send_audio_frame(
    sender: *mut DmLanUdpVideoSender,
    frame: *const DmAudioFrame,
    timestamp_us: u64,
    now_ns: u64,
) -> bool {
    if sender.is_null() || frame.is_null() {
        return false;
    }
    let Ok(af) = (unsafe { (*frame).to_proto() }) else {
        return false;
    };
    unsafe { (*sender).inner.send_audio_frame(&af, timestamp_us, now_ns) }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_udp_sender_is_udp_bound(
    sender: *const DmLanUdpVideoSender,
) -> bool {
    if sender.is_null() {
        return false;
    }
    unsafe { (*sender).inner.is_udp_bound() }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_udp_sender_is_fallback_tcp(
    sender: *const DmLanUdpVideoSender,
) -> bool {
    if sender.is_null() {
        return false;
    }
    unsafe { (*sender).inner.is_fallback_tcp() }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_udp_sender_metrics(
    sender: *const DmLanUdpVideoSender,
    out: *mut DmLanLinkMetrics,
) -> bool {
    if sender.is_null() || out.is_null() {
        return false;
    }
    let m = unsafe { (*sender).inner.metrics() };
    unsafe { *out = metrics_to_c(&m) };
    true
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_udp_sender_reset_stream_metrics(sender: *mut DmLanUdpVideoSender) {
    if !sender.is_null() {
        unsafe { (*sender).inner.reset_stream_metrics() };
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_udp_sender_record_config_ack_send_failed(
    sender: *mut DmLanUdpVideoSender,
) {
    if !sender.is_null() {
        unsafe { (*sender).inner.record_config_ack_send_failed() };
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_udp_sender_record_tcp_fallback_queued(
    sender: *mut DmLanUdpVideoSender,
    queued: bool,
) {
    if !sender.is_null() {
        unsafe { (*sender).inner.record_tcp_fallback_queued(queued) };
    }
}

// ---------------------------------------------------------------------------
// AcceptedLanPeer & LanHostServer
// ---------------------------------------------------------------------------

#[repr(C)]
pub struct DmAcceptedLanPeer {
    pub tcp_io: *mut DmTcpByteIo,
    pub udp_video: *mut DmLanUdpVideoSender,
    pub k_tcp_h2c: [u8; AEAD_KEY_SIZE],
    pub k_tcp_c2h: [u8; AEAD_KEY_SIZE],
    pub peer: DmLanPeerIdentity,
    pub peer_ip: DmSlice,
    pub session_nonce: u32,
    pub handshake_mode: u8,
}

#[repr(C)]
pub struct DmLanHostServerConfig {
    pub tcp_port: u16,
    pub udp_video_port: u16,
    pub host_name: DmSlice,
    pub host_platform: u8,
    pub allow_loopback: bool,
    pub bind_ip: DmSlice,
    pub pbkdf2_iterations: u32,
    pub initial_bitrate_kbps: u32,
    pub max_bitrate_kbps: u32,
    pub min_bitrate_kbps: u32,
}

fn emit_accepted_peers(
    peers: Vec<AcceptedLanPeer>,
    ctx: *mut core::ffi::c_void,
    cb: Option<unsafe extern "C" fn(*mut core::ffi::c_void, *mut DmAcceptedLanPeer)>,
) {
    let Some(cb) = cb else {
        return;
    };
    for mut peer in peers {
        let Some(tcp_io) = peer.tcp_io.take() else {
            continue;
        };
        let tcp_ptr = Box::into_raw(Box::new(DmTcpByteIo::from_tcp(tcp_io)));
        let udp_ptr = Box::into_raw(Box::new(DmLanUdpVideoSender {
            inner: Arc::clone(&peer.udp_video),
        }));
        let mut out = DmAcceptedLanPeer {
            tcp_io: tcp_ptr,
            udp_video: udp_ptr,
            k_tcp_h2c: peer.k_tcp_h2c,
            k_tcp_c2h: peer.k_tcp_c2h,
            peer: DmLanPeerIdentity {
                ed25519_public: peer.peer.ed25519_public,
                fingerprint: DmSlice::from_str(&peer.peer.fingerprint),
                device_name: DmSlice::from_str(&peer.peer.device_name),
                platform: peer.peer.platform as u8,
            },
            peer_ip: DmSlice::from_str(&peer.peer_ip),
            session_nonce: peer.session_nonce,
            handshake_mode: peer.handshake_mode as u8,
        };
        unsafe { cb(ctx, &mut out) };
        secure_zero(&mut out.k_tcp_h2c);
        secure_zero(&mut out.k_tcp_c2h);
    }
}

pub struct DmLanHostServer {
    identity_store: Arc<Mutex<IdentityStoreInner>>,
    pairing_manager: Arc<Mutex<LanPairingSessionManager<CallbackClock>>>,
    clock: CallbackClock,
    inner: Mutex<LanHostServer>,
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_host_server_new(
    identity_store: *const DmLanIdentityStore,
    pairing_manager: *const DmLanPairingSessionManager,
    clock: DmClockVTable,
) -> *mut DmLanHostServer {
    if identity_store.is_null() || pairing_manager.is_null() {
        return ptr::null_mut();
    }
    let id = unsafe { Arc::clone(&(*identity_store).inner) };
    let pm = unsafe { Arc::clone(&(*pairing_manager).inner) };
    Box::into_raw(Box::new(DmLanHostServer {
        identity_store: id,
        pairing_manager: pm,
        clock: CallbackClock { vtable: clock },
        inner: Mutex::new(LanHostServer::new()),
    }))
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_host_server_free(server: *mut DmLanHostServer) {
    if !server.is_null() {
        let _ = unsafe { Box::from_raw(server) };
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_host_server_start(
    server: *mut DmLanHostServer,
    config: *const DmLanHostServerConfig,
) -> bool {
    if server.is_null() || config.is_null() {
        return false;
    }
    let c = unsafe { &*config };
    let host_name = unsafe { c.host_name.as_str() }
        .unwrap_or_default()
        .to_string();
    let bind_ip = unsafe { c.bind_ip.as_str() }
        .unwrap_or_default()
        .to_string();
    let cfg = LanHostServerConfig {
        tcp_port: c.tcp_port,
        udp_video_port: c.udp_video_port,
        host_name,
        host_platform: client_platform_from_u8(c.host_platform),
        allow_loopback: c.allow_loopback,
        bind_ip,
        pbkdf2_iterations: c.pbkdf2_iterations,
        initial_bitrate_kbps: c.initial_bitrate_kbps,
        max_bitrate_kbps: c.max_bitrate_kbps,
        min_bitrate_kbps: c.min_bitrate_kbps,
    };
    unsafe { (*server).inner.lock().unwrap().start(cfg).is_ok() }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_host_server_stop(server: *mut DmLanHostServer) {
    if !server.is_null() {
        unsafe { (*server).inner.lock().unwrap().stop() };
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_host_server_set_host_name(
    server: *mut DmLanHostServer,
    host_name: DmSlice,
) {
    if server.is_null() {
        return;
    }
    if let Ok(name) = unsafe { host_name.as_str() } {
        unsafe {
            (*server)
                .inner
                .lock()
                .unwrap()
                .set_host_name(name.to_string());
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_host_server_pump(server: *mut DmLanHostServer) {
    if server.is_null() {
        return;
    }
    let obj = unsafe { &*server };
    let now_ns = obj.clock.now_ns();
    let mut srv = obj.inner.lock().unwrap();
    let mut id_guard = obj.identity_store.lock().unwrap();
    let mut pm_guard = obj.pairing_manager.lock().unwrap();
    srv.pump(&mut id_guard.store, &mut pm_guard, now_ns);
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_host_server_is_running(server: *const DmLanHostServer) -> bool {
    if server.is_null() {
        return false;
    }
    unsafe { (*server).inner.lock().unwrap().is_running() }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_host_server_local_tcp_port(server: *const DmLanHostServer) -> u16 {
    if server.is_null() {
        return 0;
    }
    unsafe { (*server).inner.lock().unwrap().local_tcp_port() }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_host_server_pending_handshake_count(
    server: *const DmLanHostServer,
) -> usize {
    if server.is_null() {
        return 0;
    }
    unsafe { (*server).inner.lock().unwrap().pending_handshake_count() }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_host_server_take_accepted_peers(
    server: *mut DmLanHostServer,
    ctx: *mut core::ffi::c_void,
    cb: Option<unsafe extern "C" fn(*mut core::ffi::c_void, *mut DmAcceptedLanPeer)>,
) {
    if server.is_null() {
        return;
    }
    let peers = unsafe { (*server).inner.lock().unwrap().take_accepted_peers() };
    emit_accepted_peers(peers, ctx, cb);
}

// ---------------------------------------------------------------------------
// High-level LanHostService
// ---------------------------------------------------------------------------

#[repr(C)]
pub struct DmLanHostConfig {
    pub host_name: DmSlice,
    pub host_os: DmSlice,
    pub host_platform: u8,
    pub tcp_port: u16,
    pub udp_port: u16,
    pub discovery_port: u16,
    pub identity_store_path: DmSlice,
    pub allow_loopback: bool,
    pub bind_ip: DmSlice,
    pub qr_ttl_ns: u64,
    pub max_pin_failures: u32,
    pub pin_cooldown_ns: u64,
    pub pbkdf2_iterations: u32,
    pub initial_bitrate_kbps: u32,
    pub max_bitrate_kbps: u32,
    pub min_bitrate_kbps: u32,
    pub spawn_discovery_thread: bool,
}

#[repr(C)]
pub struct DmLanHostStatus {
    pub running: bool,
    pub tcp_port: u16,
    pub udp_port: u16,
    pub discovery_port: u16,
    pub host_name: DmSlice,
    pub host_fingerprint: DmSlice,
    pub preferred_ip: DmSlice,
    pub current_pin: DmSlice,
    pub pairing_qr_uri: DmSlice,
    pub qr_remaining_seconds: u64,
    pub pin_locked: bool,
    pub pin_lock_remaining_seconds: u64,
    pub pairing_generation: u64,
    pub pending_handshakes: usize,
    pub trusted_count: usize,
}

pub struct DmLanHostService {
    inner: Mutex<LanHostService>,
    last_error: Mutex<String>,
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_host_service_new(
    config: *const DmLanHostConfig,
) -> *mut DmLanHostService {
    if config.is_null() {
        return ptr::null_mut();
    }
    let c = unsafe { &*config };
    let defaults = LanHostConfig::default();
    let cfg = LanHostConfig {
        host_name: unsafe { c.host_name.as_str() }
            .ok()
            .filter(|s| !s.is_empty())
            .map_or(defaults.host_name, str::to_string),
        host_os: unsafe { c.host_os.as_str() }
            .ok()
            .filter(|s| !s.is_empty())
            .map_or(defaults.host_os, str::to_string),
        host_platform: client_platform_from_u8(c.host_platform),
        tcp_port: c.tcp_port,
        udp_port: c.udp_port,
        discovery_port: c.discovery_port,
        identity_store_path: unsafe { c.identity_store_path.as_str() }
            .unwrap_or_default()
            .to_string(),
        allow_loopback: c.allow_loopback,
        bind_ip: unsafe { c.bind_ip.as_str() }
            .unwrap_or_default()
            .to_string(),
        qr_ttl_ns: if c.qr_ttl_ns == 0 {
            defaults.qr_ttl_ns
        } else {
            c.qr_ttl_ns
        },
        max_pin_failures: if c.max_pin_failures == 0 {
            defaults.max_pin_failures
        } else {
            c.max_pin_failures
        },
        pin_cooldown_ns: if c.pin_cooldown_ns == 0 {
            defaults.pin_cooldown_ns
        } else {
            c.pin_cooldown_ns
        },
        pbkdf2_iterations: if c.pbkdf2_iterations == 0 {
            defaults.pbkdf2_iterations
        } else {
            c.pbkdf2_iterations
        },
        initial_bitrate_kbps: if c.initial_bitrate_kbps == 0 {
            defaults.initial_bitrate_kbps
        } else {
            c.initial_bitrate_kbps
        },
        max_bitrate_kbps: if c.max_bitrate_kbps == 0 {
            defaults.max_bitrate_kbps
        } else {
            c.max_bitrate_kbps
        },
        min_bitrate_kbps: if c.min_bitrate_kbps == 0 {
            defaults.min_bitrate_kbps
        } else {
            c.min_bitrate_kbps
        },
        spawn_discovery_thread: c.spawn_discovery_thread,
    };
    Box::into_raw(Box::new(DmLanHostService {
        inner: Mutex::new(LanHostService::new(cfg)),
        last_error: Mutex::new(String::new()),
    }))
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_host_service_free(svc: *mut DmLanHostService) {
    if !svc.is_null() {
        let _ = unsafe { Box::from_raw(svc) };
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_host_service_start(svc: *mut DmLanHostService) -> bool {
    if svc.is_null() {
        return false;
    }
    let obj = unsafe { &*svc };
    match obj.inner.lock().unwrap().start() {
        Ok(()) => {
            obj.last_error.lock().unwrap().clear();
            true
        }
        Err(e) => {
            *obj.last_error.lock().unwrap() = e;
            false
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_host_service_stop(svc: *mut DmLanHostService) {
    if !svc.is_null() {
        unsafe { (*svc).inner.lock().unwrap().stop() };
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_host_service_pump(svc: *mut DmLanHostService) {
    if !svc.is_null() {
        unsafe { (*svc).inner.lock().unwrap().pump() };
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_host_service_is_running(svc: *const DmLanHostService) -> bool {
    if svc.is_null() {
        return false;
    }
    unsafe { (*svc).inner.lock().unwrap().is_running() }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_host_service_tcp_port(svc: *const DmLanHostService) -> u16 {
    if svc.is_null() {
        return 0;
    }
    unsafe { (*svc).inner.lock().unwrap().tcp_port() }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_host_service_udp_port(svc: *const DmLanHostService) -> u16 {
    if svc.is_null() {
        return 0;
    }
    unsafe { (*svc).inner.lock().unwrap().udp_port() }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_host_service_discovery_port(svc: *const DmLanHostService) -> u16 {
    if svc.is_null() {
        return 0;
    }
    unsafe { (*svc).inner.lock().unwrap().discovery_port() }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_host_service_refresh_pairing(svc: *mut DmLanHostService) -> bool {
    if svc.is_null() {
        return false;
    }
    let obj = unsafe { &*svc };
    match obj.inner.lock().unwrap().refresh_pairing() {
        Ok(()) => true,
        Err(e) => {
            *obj.last_error.lock().unwrap() = e;
            false
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_host_service_set_host_name(
    svc: *mut DmLanHostService,
    host_name: DmSlice,
) {
    if svc.is_null() {
        return;
    }
    if let Ok(name) = unsafe { host_name.as_str() } {
        unsafe {
            (*svc).inner.lock().unwrap().set_host_name(name.to_string());
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_host_service_set_usb_ips(
    svc: *mut DmLanHostService,
    usb_ips: *const DmSlice,
    count: usize,
) {
    if svc.is_null() {
        return;
    }
    if count > 0 && (usb_ips.is_null() || !is_valid_slice_len::<DmSlice>(count, K_MAX_FFI_USB_IPS))
    {
        return;
    }
    let mut list = Vec::with_capacity(count);
    if count > 0 {
        for s in unsafe { std::slice::from_raw_parts(usb_ips, count) } {
            if let Ok(text) = unsafe { s.as_str() } {
                list.push(text.to_string());
            }
        }
    }
    unsafe { (*svc).inner.lock().unwrap().set_usb_ips(list) };
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_host_service_revoke_device(
    svc: *mut DmLanHostService,
    fingerprint: DmSlice,
) -> bool {
    if svc.is_null() {
        return false;
    }
    let Ok(fp) = (unsafe { fingerprint.as_str() }) else {
        return false;
    };
    unsafe {
        (*svc)
            .inner
            .lock()
            .unwrap()
            .revoke_device(fp)
            .unwrap_or(false)
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_host_service_clear_trusted_devices(
    svc: *mut DmLanHostService,
) -> bool {
    if svc.is_null() {
        return false;
    }
    unsafe { (*svc).inner.lock().unwrap().clear_trusted_devices().is_ok() }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_host_service_trusted_devices(
    svc: *const DmLanHostService,
    ctx: *mut core::ffi::c_void,
    cb: Option<unsafe extern "C" fn(*mut core::ffi::c_void, *const DmTrustedLanDevice, usize)>,
) {
    if svc.is_null() {
        emit_trusted_devices(&[], ctx, cb);
        return;
    }
    let devices: Vec<TrustedLanDevice> = {
        let guard = unsafe { (*svc).inner.lock().unwrap() };
        guard.trusted_devices().to_vec()
    };
    emit_trusted_devices(&devices, ctx, cb);
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_host_service_take_accepted_peers(
    svc: *mut DmLanHostService,
    ctx: *mut core::ffi::c_void,
    cb: Option<unsafe extern "C" fn(*mut core::ffi::c_void, *mut DmAcceptedLanPeer)>,
) {
    if svc.is_null() {
        return;
    }
    let peers = unsafe { (*svc).inner.lock().unwrap().take_accepted_peers() };
    emit_accepted_peers(peers, ctx, cb);
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_host_service_status(
    svc: *const DmLanHostService,
    ctx: *mut core::ffi::c_void,
    cb: Option<unsafe extern "C" fn(*mut core::ffi::c_void, *const DmLanHostStatus)>,
) {
    if svc.is_null() {
        return;
    }
    let Some(cb) = cb else {
        return;
    };
    let st = unsafe { (*svc).inner.lock().unwrap().status() };
    let view = DmLanHostStatus {
        running: st.running,
        tcp_port: st.tcp_port,
        udp_port: st.udp_port,
        discovery_port: st.discovery_port,
        host_name: DmSlice::from_str(&st.host_name),
        host_fingerprint: DmSlice::from_str(&st.host_fingerprint),
        preferred_ip: DmSlice::from_str(&st.preferred_ip),
        current_pin: DmSlice::from_str(&st.current_pin),
        pairing_qr_uri: DmSlice::from_str(&st.pairing_qr_uri),
        qr_remaining_seconds: st.qr_remaining_seconds,
        pin_locked: st.pin_locked,
        pin_lock_remaining_seconds: st.pin_lock_remaining_seconds,
        pairing_generation: st.pairing_generation,
        pending_handshakes: st.pending_handshakes,
        trusted_count: st.trusted_count,
    };
    unsafe { cb(ctx, &view) };
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_host_service_last_error(
    svc: *const DmLanHostService,
    out: *mut DmOwnedBytes,
) -> bool {
    if svc.is_null() || out.is_null() {
        return false;
    }
    let s = unsafe { (*svc).last_error.lock().unwrap().clone() };
    unsafe { *out = DmOwnedBytes::from_string(s) };
    true
}

// Unused import sanity check (keep borrow_bytes re-exported only if needed).
#[allow(dead_code)]
fn _keep_borrow_bytes() {
    let _ = borrow_bytes;
}
